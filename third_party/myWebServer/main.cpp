#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "CacheStore.h"
#include "ShortUrlService.h"
#include "SqlStore.h"
#include "http_conn.h"
#include "log.h"
#include "threadpool.h"
#include "timer_heap.h"

#define MAX_FD 65536
#define MAX_EVENT_NUMBER 10000
#define TIMESLOT 30

namespace {
std::string getenvOrDefault(const char* name, const std::string& defaultValue) {
    const char* value = std::getenv(name);
    return value == NULL ? defaultValue : std::string(value);
}

int getenvIntOrDefault(const char* name, int defaultValue) {
    const char* value = std::getenv(name);
    return value == NULL ? defaultValue : std::atoi(value);
}
}

void setnonblocking(int fd) {
    int old_option = fcntl(fd, F_GETFL);
    int new_option = old_option | O_NONBLOCK;
    fcntl(fd, F_SETFL, new_option);
}

int main(int argc, char* argv[]) {
    Log::get_instance()->init("ServerLog", 2000, 800000, 8);
    LOG_INFO("========== Server Start ==========");

    if (argc <= 1) {
        LOG_ERROR("usage:%s port_number", argv[0]);
        return 1;
    }
    int port = std::atoi(argv[1]);

    SqlStore sqlStore;
    if (!sqlStore.init(getenvOrDefault("MYSQL_HOST", "127.0.0.1"),
                       getenvIntOrDefault("MYSQL_PORT", 3306),
                       getenvOrDefault("MYSQL_USER", "root"),
                       getenvOrDefault("MYSQL_PASSWORD", ""),
                       getenvOrDefault("MYSQL_DATABASE", "short_url_db"),
                       "utf8mb4",
                       getenvIntOrDefault("MYSQL_POOL_SIZE", 8))) {
        std::cerr << "MySQL init failed: " << sqlStore.lastError() << std::endl;
        return 1;
    }

    CacheStore cacheStore(24 * 60 * 60);
    if (!cacheStore.init(getenvOrDefault("REDIS_HOST", "127.0.0.1"),
                         getenvIntOrDefault("REDIS_PORT", 6379),
                         getenvOrDefault("REDIS_PASSWORD", ""))) {
        std::cerr << "Redis init failed: " << cacheStore.lastError() << std::endl;
        return 1;
    }

    ShortUrlService shortUrlService(&sqlStore,
                                    &cacheStore,
                                    getenvOrDefault("PUBLIC_HOST", "http://127.0.0.1:" + std::string(argv[1])));

    http_conn::addRoute("/api/shorten", [&shortUrlService](const std::string& body) {
        return shortUrlService.shorten(body);
    });
    http_conn::addRoute("/{short_code}", [&shortUrlService](const std::string& shortCode) {
        return shortUrlService.redirect(shortCode);
    });

    threadpool<http_conn>* pool = new threadpool<http_conn>();
    http_conn* users = new http_conn[MAX_FD];
    timer_heap timers(TIMESLOT);

    int listenfd = socket(AF_INET, SOCK_STREAM, 0);
    if (listenfd < 0) {
        perror("socket error");
        delete[] users;
        delete pool;
        return 1;
    }

    int reuse = 1;
    setsockopt(listenfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);

    int ret = bind(listenfd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address));
    if (ret == -1) {
        perror("bind error");
        delete[] users;
        delete pool;
        close(listenfd);
        return 1;
    }
    listen(listenfd, 5);

    int epollfd = epoll_create(5);
    epoll_event events[MAX_EVENT_NUMBER];
    http_conn::m_epollfd = epollfd;
    epoll_event tep;
    tep.events = EPOLLIN | EPOLLET;
    setnonblocking(listenfd);
    tep.data.fd = listenfd;
    epoll_ctl(http_conn::m_epollfd, EPOLL_CTL_ADD, listenfd, &tep);

    while (true) {
        int timeout = timers.get_next_timeout(users);
        int number = epoll_wait(epollfd, events, 1024, timeout);
        if (number < 0 && errno != EINTR) {
            LOG_ERROR("epoll_wait error: %s", strerror(errno));
            break;
        }
        for (int i = 0; i < number; i++) {
            int sockfd = events[i].data.fd;

            if (sockfd == listenfd) {
                while (true) {
                    struct sockaddr_in client_addr;
                    socklen_t client_addr_len = sizeof(client_addr);
                    int cfd = accept(listenfd, reinterpret_cast<struct sockaddr*>(&client_addr), &client_addr_len);
                    if (cfd < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        }
                        break;
                    }
                    if (http_conn::m_user_count >= MAX_FD) {
                        close(cfd);
                        break;
                    } else {
                        users[cfd].init(cfd);
                        users[cfd].refresh_timer();
                        timers.add_timer(cfd, users[cfd].get_timer_version());
                    }
                }
            } else if (events[i].events & (EPOLLRDHUP | EPOLLHUP | EPOLLERR)) {
                users[sockfd].close_conn();
            } else if (events[i].events & EPOLLIN) {
                users[sockfd].refresh_timer();
                timers.add_timer(sockfd, users[sockfd].get_timer_version());
                LOG_ACCESS("Main: Task appended for fd %d\n", sockfd);
                if (!pool->append(users + sockfd)) {
                    users[sockfd].close_conn();
                }
            } else if (events[i].events & EPOLLOUT) {
                users[sockfd].refresh_timer();
                timers.add_timer(sockfd, users[sockfd].get_timer_version());
                if (!users[sockfd].write()) {
                    users[sockfd].close_conn();
                }
            }
        }
        timers.tick(users);
    }

    delete[] users;
    delete pool;
    close(listenfd);
    return 0;
}