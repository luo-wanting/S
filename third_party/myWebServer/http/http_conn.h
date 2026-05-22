#ifndef HTTP_CONN_H
#define HTTP_CONN_H

#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/epoll.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <stdarg.h>
#include <errno.h>
#include <sys/uio.h>
#include <string.h>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <functional>
#include <string>
#include <unordered_map>

class http_conn {
public:
    static const int READ_BUFFER_SIZE = 4096;
    static const int WRITE_BUFFER_SIZE = 1024;
    static const int FILENAME_LEN = 200;

    enum METHOD { GET = 0, POST, HEAD, PUT, DELETE, TRACE, OPTIONS, CONNECT, PATCH };
    enum CHECK_STATE { CHECK_STATE_REQUESTLINE = 0, CHECK_STATE_HEADER, CHECK_STATE_CONTENT };
    enum HTTP_CODE {
        NO_REQUEST,
        GET_REQUEST,
        BAD_REQUEST,
        NO_RESOURCE,
        FORBIDDEN_REQUEST,
        FILE_REQUEST,
        METRICS_REQUEST,
        DYNAMIC_REQUEST,
        INTERNAL_ERROR,
        CLOSED_CONNECTION
    };
    enum LINE_STATUS { LINE_OK = 0, LINE_BAD, LINE_OPEN };

    typedef std::function<std::string(const std::string&)> RouteHandler;

public:
    static int m_epollfd;
    static int m_user_count;
    static std::atomic<long long> m_total_requests;
    static std::atomic<long long> m_success_requests;
    static std::atomic<long long> m_failed_requests;
    static std::atomic<long long> m_bytes_sent;

    // 注册动态业务路由。支持精确路径，例如 /api/shorten；也支持约定通配路径 /{short_code}。
    static void addRoute(const std::string& path, RouteHandler handler);

public:
    http_conn() : m_sockfd(-1), m_timer_version(0) {}
    ~http_conn() {}

    void init_state();
    void init(int sockfd);
    void close_conn();
    void process();
    bool read();
    bool write();
    void refresh_timer();
    int get_timer_version() const;
    bool is_connected() const;

private:
    static std::unordered_map<std::string, RouteHandler> m_routes;

    int m_sockfd;
    int m_timer_version;
    char m_read_buf[READ_BUFFER_SIZE];
    int m_read_idx;
    int m_checked_index;
    int m_start_line;
    char m_write_buf[WRITE_BUFFER_SIZE];
    int m_write_idx;
    CHECK_STATE m_check_state;
    METHOD m_method;
    char* m_url;
    char* m_version;
    char* m_host;
    int m_content_length;
    bool m_linger;
    std::string m_body;
    std::string m_dynamic_response;
    char m_real_file[FILENAME_LEN];
    struct stat m_file_stat;
    char* m_file_address;
    const char* doc_root = "./root";

    struct iovec m_iv[2];
    int m_iv_count;
    long bytes_to_send;
    long bytes_have_send;

    void unmap();
    bool add_response(const char* format, ...);
    bool add_status_line(int status, const char* title);
    bool add_headers(int content_len, const char* content_type = "text/html");
    HTTP_CODE do_request();
    bool process_write(HTTP_CODE ret);
    HTTP_CODE process_read();
    HTTP_CODE parse_request_line(char* text);
    HTTP_CODE parse_header(char* text);
    HTTP_CODE parse_content(char* text);
    LINE_STATUS parse_line();
    void setnonblocking(int fd);
    void addfd(int epollfd, int fd);
    void modfd(int epollfd, int fd, int ev);
    void removefd(int epollfd, int fd);
};

#endif