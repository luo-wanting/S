#include "http_conn.h"
#include <strings.h>

int http_conn::m_epollfd = -1;
int http_conn::m_user_count = 0;
std::atomic<long long> http_conn::m_total_requests(0);
std::atomic<long long> http_conn::m_success_requests(0);
std::atomic<long long> http_conn::m_failed_requests(0);
std::atomic<long long> http_conn::m_bytes_sent(0);
std::unordered_map<std::string, http_conn::RouteHandler> http_conn::m_routes;

namespace {
bool is_base62_char(char c) {
    return (c >= '0' && c <= '9') ||
           (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

bool is_short_code_path(const char* url) {
    if (url == NULL || url[0] != '/' || url[1] == '\0') return false;
    int len = 0;
    for (const char* p = url + 1; *p != '\0'; ++p) {
        if (!is_base62_char(*p)) return false;
        ++len;
        if (len > 10) return false;
    }
    return len > 0;
}
}

void http_conn::addRoute(const std::string& path, RouteHandler handler) {
    m_routes[path] = handler;
}

void http_conn::init_state() {
    m_read_idx = 0;
    m_checked_index = 0;
    m_start_line = 0;
    m_write_idx = 0;
    m_check_state = CHECK_STATE_REQUESTLINE;
    m_method = GET;
    m_url = 0;
    m_version = 0;
    m_content_length = 0;
    m_linger = false;
    m_host = 0;
    m_file_address = 0;
    m_body.clear();
    m_dynamic_response.clear();
    m_iv_count = 0;
    bytes_to_send = 0;
    bytes_have_send = 0;

    memset(m_read_buf, '\0', READ_BUFFER_SIZE);
    memset(m_write_buf, '\0', WRITE_BUFFER_SIZE);
    memset(m_real_file, '\0', FILENAME_LEN);
}

void http_conn::init(int sockfd) {
    m_sockfd = sockfd;
    int reuse = 1;
    setsockopt(m_sockfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    addfd(m_epollfd, m_sockfd);
    m_user_count++;
    init_state();
}

void http_conn::close_conn() {
    if (m_sockfd != -1) {
        removefd(m_epollfd, m_sockfd);
        m_sockfd = -1;
        m_user_count--;
    }
}

void http_conn::refresh_timer() {
    ++m_timer_version;
}

int http_conn::get_timer_version() const {
    return m_timer_version;
}

bool http_conn::is_connected() const {
    return m_sockfd != -1;
}

void http_conn::process() {
    if (!read()) {
        close_conn();
        return;
    }

    HTTP_CODE read_ret = process_read();
    if (read_ret == NO_REQUEST) {
        modfd(m_epollfd, m_sockfd, EPOLLIN);
        return;
    }
    bool write_ret = process_write(read_ret);
    if (!write_ret) {
        close_conn();
        return;
    }
    modfd(m_epollfd, m_sockfd, EPOLLOUT);
}

bool http_conn::read() {
    if (m_read_idx >= READ_BUFFER_SIZE) return false;
    int bytes_read = 0;
    while (true) {
        bytes_read = recv(m_sockfd, m_read_buf + m_read_idx, READ_BUFFER_SIZE - m_read_idx, 0);
        if (bytes_read == -1) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return false;
        } else if (bytes_read == 0) {
            return false;
        }
        m_read_idx += bytes_read;
        if (m_read_idx >= READ_BUFFER_SIZE) break;
    }
    return true;
}

bool http_conn::write() {
    int temp = 0;
    if (bytes_to_send == 0) {
        modfd(m_epollfd, m_sockfd, EPOLLIN);
        init_state();
        return true;
    }

    while (true) {
        temp = writev(m_sockfd, m_iv, m_iv_count);
        if (temp <= -1) {
            if (errno == EAGAIN) {
                modfd(m_epollfd, m_sockfd, EPOLLOUT);
                return true;
            }
            unmap();
            return false;
        }

        bytes_have_send += temp;
        bytes_to_send -= temp;
        m_bytes_sent.fetch_add(temp);

        if (bytes_to_send <= 0) {
            unmap();
            if (m_linger) {
                init_state();
                modfd(m_epollfd, m_sockfd, EPOLLIN);
                return true;
            }
            return false;
        }

        if (m_iv_count == 1) {
            m_iv[0].iov_base = static_cast<char*>(m_iv[0].iov_base) + temp;
            m_iv[0].iov_len -= temp;
        } else if (static_cast<size_t>(bytes_have_send) >= static_cast<size_t>(m_write_idx)) {
            m_iv[0].iov_len = 0;
            m_iv[1].iov_base = m_file_address + (bytes_have_send - m_write_idx);
            m_iv[1].iov_len = bytes_to_send;
        } else {
            m_iv[0].iov_base = m_write_buf + bytes_have_send;
            m_iv[0].iov_len = m_write_idx - bytes_have_send;
        }
    }
}

void http_conn::unmap() {
    if (m_file_address) {
        munmap(m_file_address, m_file_stat.st_size);
        m_file_address = 0;
    }
}

bool http_conn::add_response(const char* format, ...) {
    if (m_write_idx >= WRITE_BUFFER_SIZE) return false;
    va_list arg_list;
    va_start(arg_list, format);
    int len = vsnprintf(m_write_buf + m_write_idx, WRITE_BUFFER_SIZE - 1 - m_write_idx, format, arg_list);
    va_end(arg_list);
    if (len < 0 || len >= (WRITE_BUFFER_SIZE - 1 - m_write_idx)) return false;
    m_write_idx += len;
    return true;
}

bool http_conn::add_status_line(int status, const char* title) {
    return add_response("%s %d %s\r\n", "HTTP/1.1", status, title);
}

bool http_conn::add_headers(int content_len, const char* content_type) {
    return add_response("Content-Length: %d\r\n", content_len) &&
           add_response("Content-Type: %s\r\n", content_type) &&
           add_response("Connection: %s\r\n", (m_linger == true) ? "keep-alive" : "close") &&
           add_response("%s", "\r\n");
}

http_conn::HTTP_CODE http_conn::do_request() {
    if (m_url == NULL) {
        return BAD_REQUEST;
    }
    if (strstr(m_url, "..") != NULL) {
        return FORBIDDEN_REQUEST;
    }

    if (strcmp(m_url, "/metrics") == 0) {
        return METRICS_REQUEST;
    }

    std::unordered_map<std::string, RouteHandler>::iterator exact = m_routes.find(m_url);
    if (exact != m_routes.end()) {
        m_dynamic_response = exact->second(m_body);
        return DYNAMIC_REQUEST;
    }

    std::unordered_map<std::string, RouteHandler>::iterator wildcard = m_routes.find("/{short_code}");
    if (m_method == GET && wildcard != m_routes.end() && is_short_code_path(m_url)) {
        std::string shortCode(m_url + 1);
        m_dynamic_response = wildcard->second(shortCode);
        return DYNAMIC_REQUEST;
    }

    if (strcmp(m_url, "/") == 0) {
        m_url = const_cast<char*>("/index.html");
    }

    strcpy(m_real_file, doc_root);
    int len = strlen(doc_root);
    strncpy(m_real_file + len, m_url, FILENAME_LEN - len - 1);
    m_real_file[FILENAME_LEN - 1] = '\0';
    if (stat(m_real_file, &m_file_stat) < 0) return NO_RESOURCE;
    if (!(m_file_stat.st_mode & S_IROTH)) return FORBIDDEN_REQUEST;
    if (S_ISDIR(m_file_stat.st_mode)) return BAD_REQUEST;
    int fd = open(m_real_file, O_RDONLY);
    if (fd < 0) return NO_RESOURCE;
    m_file_address = static_cast<char*>(mmap(0, m_file_stat.st_size, PROT_READ, MAP_PRIVATE, fd, 0));
    close(fd);
    if (m_file_address == MAP_FAILED) {
        m_file_address = 0;
        return INTERNAL_ERROR;
    }
    return FILE_REQUEST;
}

bool http_conn::process_write(HTTP_CODE ret) {
    const char* error_400 = "<html><body><h1>400 Bad Request</h1></body></html>";
    const char* error_403 = "<html><body><h1>403 Forbidden</h1></body></html>";
    const char* error_404 = "<html><body><h1>404 Not Found</h1></body></html>";
    const char* error_500 = "<html><body><h1>500 Internal Server Error</h1></body></html>";

    ++m_total_requests;

    switch (ret) {
        case FILE_REQUEST:
            ++m_success_requests;
            if (!add_status_line(200, "OK") || !add_headers(m_file_stat.st_size)) return false;
            m_iv[0].iov_base = m_write_buf;
            m_iv[0].iov_len = m_write_idx;
            m_iv[1].iov_base = m_file_address;
            m_iv[1].iov_len = m_file_stat.st_size;
            m_iv_count = 2;
            bytes_to_send = m_write_idx + m_file_stat.st_size;
            return true;
        case DYNAMIC_REQUEST:
            ++m_success_requests;
            m_linger = false;
            if (m_dynamic_response.empty()) return false;
            m_iv[0].iov_base = const_cast<char*>(m_dynamic_response.data());
            m_iv[0].iov_len = m_dynamic_response.size();
            m_iv_count = 1;
            bytes_to_send = m_dynamic_response.size();
            return true;
        case METRICS_REQUEST: {
            ++m_success_requests;
            char metrics[512] = {0};
            int metrics_len = snprintf(
                metrics,
                sizeof(metrics),
                "active_connections %d\n"
                "total_requests %lld\n"
                "success_requests %lld\n"
                "failed_requests %lld\n"
                "bytes_sent %lld\n",
                m_user_count,
                m_total_requests.load(),
                m_success_requests.load(),
                m_failed_requests.load(),
                m_bytes_sent.load()
            );
            if (metrics_len < 0) return false;
            if (metrics_len >= static_cast<int>(sizeof(metrics))) {
                metrics_len = strlen(metrics);
            }
            if (!add_status_line(200, "OK") || !add_headers(metrics_len, "text/plain") || !add_response("%s", metrics)) return false;
            break;
        }
        case BAD_REQUEST:
            ++m_failed_requests;
            if (!add_status_line(400, "Bad Request") || !add_headers(strlen(error_400)) || !add_response("%s", error_400)) return false;
            break;
        case FORBIDDEN_REQUEST:
            ++m_failed_requests;
            if (!add_status_line(403, "Forbidden") || !add_headers(strlen(error_403)) || !add_response("%s", error_403)) return false;
            break;
        case NO_RESOURCE:
            ++m_failed_requests;
            if (!add_status_line(404, "Not Found") || !add_headers(strlen(error_404)) || !add_response("%s", error_404)) return false;
            break;
        case INTERNAL_ERROR:
        default:
            ++m_failed_requests;
            if (!add_status_line(500, "Internal Server Error") || !add_headers(strlen(error_500)) || !add_response("%s", error_500)) return false;
            break;
    }

    m_iv[0].iov_base = m_write_buf;
    m_iv[0].iov_len = m_write_idx;
    m_iv_count = 1;
    bytes_to_send = m_write_idx;
    return true;
}

http_conn::HTTP_CODE http_conn::process_read() {
    LINE_STATUS line_status = LINE_OK;
    HTTP_CODE ret = NO_REQUEST;
    char* text = 0;
    while (((m_check_state == CHECK_STATE_CONTENT) && (line_status == LINE_OK)) ||
           ((line_status = parse_line()) == LINE_OK)) {
        text = m_read_buf + m_start_line;
        m_start_line = m_checked_index;
        switch (m_check_state) {
            case CHECK_STATE_REQUESTLINE:
                ret = parse_request_line(text);
                if (ret == BAD_REQUEST) return BAD_REQUEST;
                break;
            case CHECK_STATE_HEADER:
                ret = parse_header(text);
                if (ret == BAD_REQUEST) return BAD_REQUEST;
                else if (ret == GET_REQUEST) return do_request();
                break;
            case CHECK_STATE_CONTENT:
                ret = parse_content(text);
                if (ret == GET_REQUEST) return do_request();
                line_status = LINE_OPEN;
                break;
            default:
                return INTERNAL_ERROR;
        }
    }
    return NO_REQUEST;
}

http_conn::HTTP_CODE http_conn::parse_request_line(char* text) {
    m_url = strpbrk(text, " \t");
    if (!m_url) return BAD_REQUEST;
    *m_url++ = '\0';
    char* method = text;
    if (strcasecmp(method, "GET") == 0) m_method = GET;
    else if (strcasecmp(method, "POST") == 0) m_method = POST;
    else return BAD_REQUEST;
    m_url += strspn(m_url, " \t");
    m_version = strpbrk(m_url, " \t");
    if (!m_version) return BAD_REQUEST;
    *m_version++ = '\0';
    m_version += strspn(m_version, " \t");
    if (strcasecmp(m_version, "HTTP/1.1") != 0) return BAD_REQUEST;
    if (strncasecmp(m_url, "http://", 7) == 0) {
        m_url += 7;
        m_url = strchr(m_url, '/');
    }
    if (!m_url || m_url[0] != '/') return BAD_REQUEST;
    m_check_state = CHECK_STATE_HEADER;
    return NO_REQUEST;
}

http_conn::HTTP_CODE http_conn::parse_header(char* text) {
    if (text[0] == '\0') {
        if (m_content_length != 0) {
            m_check_state = CHECK_STATE_CONTENT;
            return NO_REQUEST;
        }
        return GET_REQUEST;
    } else if (strncasecmp(text, "Connection:", 11) == 0) {
        text += 11;
        text += strspn(text, " \t");
        if (strcasecmp(text, "keep-alive") == 0) m_linger = true;
    } else if (strncasecmp(text, "Content-Length:", 15) == 0) {
        text += 15;
        text += strspn(text, " \t");
        m_content_length = atol(text);
        if (m_content_length < 0 || m_content_length >= READ_BUFFER_SIZE) return BAD_REQUEST;
    } else if (strncasecmp(text, "Host:", 5) == 0) {
        text += 5;
        text += strspn(text, " \t");
        m_host = text;
    }
    return NO_REQUEST;
}

http_conn::HTTP_CODE http_conn::parse_content(char* text) {
    if (m_read_idx >= (m_content_length + m_checked_index)) {
        m_body.assign(text, m_content_length);
        return GET_REQUEST;
    }
    return NO_REQUEST;
}

http_conn::LINE_STATUS http_conn::parse_line() {
    char temp;
    for (; m_checked_index < m_read_idx; ++m_checked_index) {
        temp = m_read_buf[m_checked_index];
        if (temp == '\r') {
            if ((m_checked_index + 1) == m_read_idx) return LINE_OPEN;
            else if (m_read_buf[m_checked_index + 1] == '\n') {
                m_read_buf[m_checked_index++] = '\0';
                m_read_buf[m_checked_index++] = '\0';
                return LINE_OK;
            }
            return LINE_BAD;
        } else if (temp == '\n') {
            if (m_checked_index > 0 && m_read_buf[m_checked_index - 1] == '\r') {
                m_read_buf[m_checked_index - 1] = '\0';
                m_read_buf[m_checked_index++] = '\0';
                return LINE_OK;
            }
            return LINE_BAD;
        }
    }
    return LINE_OPEN;
}

void http_conn::setnonblocking(int fd) {
    int old_option = fcntl(fd, F_GETFL);
    fcntl(fd, F_SETFL, old_option | O_NONBLOCK);
}

void http_conn::addfd(int epollfd, int fd) {
    epoll_event event;
    event.data.fd = fd;
    event.events = EPOLLIN | EPOLLET | EPOLLRDHUP | EPOLLONESHOT;
    epoll_ctl(epollfd, EPOLL_CTL_ADD, fd, &event);
    setnonblocking(fd);
}

void http_conn::modfd(int epollfd, int fd, int ev) {
    epoll_event event;
    event.data.fd = fd;
    event.events = ev | EPOLLET | EPOLLONESHOT | EPOLLRDHUP;
    epoll_ctl(epollfd, EPOLL_CTL_MOD, fd, &event);
}

void http_conn::removefd(int epollfd, int fd) {
    epoll_ctl(epollfd, EPOLL_CTL_DEL, fd, 0);
    close(fd);
}