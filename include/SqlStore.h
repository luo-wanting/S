#ifndef SHORT_URL_SQL_STORE_H
#define SHORT_URL_SQL_STORE_H

#include <mysql/mysql.h>

#include <cstddef>
#include <condition_variable>
#include <mutex>
#include <queue>
#include <string>
#include <vector>

class SqlStore {
public:
    explicit SqlStore(std::size_t poolSize = 8);
    ~SqlStore();

    SqlStore(const SqlStore&) = delete;
    SqlStore& operator=(const SqlStore&) = delete;

    // 初始化 MySQL 连接池；成功返回 true。
    bool init(const std::string& host,
              unsigned int port,
              const std::string& user,
              const std::string& password,
              const std::string& database,
              const std::string& charset = "utf8mb4",
              std::size_t poolSize = 0);

    // 插入长链，返回 MySQL 自增 id；失败返回 -1。
    long long saveUrl(const std::string& longUrl);

    // 根据短码查询长链；未命中或失败返回空字符串。
    std::string getLongUrl(const std::string& shortCode);

    // 根据自增 id 回填短码；成功返回 true。
    bool updateShortCode(long long id, const std::string& shortCode);

    const std::string& lastError() const;
    std::size_t poolSize() const;

private:
    class ConnectionGuard {
    public:
        explicit ConnectionGuard(SqlStore* store);
        ~ConnectionGuard();

        ConnectionGuard(const ConnectionGuard&) = delete;
        ConnectionGuard& operator=(const ConnectionGuard&) = delete;

        MYSQL* get() const;
        bool valid() const;

    private:
        SqlStore* store_;
        MYSQL* conn_;
    };

    std::vector<MYSQL*> connections_;
    std::queue<MYSQL*> idle_connections_;
    mutable std::mutex pool_mutex_;
    std::condition_variable pool_cv_;
    bool closing_;
    std::size_t configured_pool_size_;
    std::string last_error_;

    MYSQL* createConnection(const std::string& host,
                            unsigned int port,
                            const std::string& user,
                            const std::string& password,
                            const std::string& database,
                            const std::string& charset);
    MYSQL* acquire();
    void release(MYSQL* conn);
    void close();
    bool ensureConnected() const;
    void setLastError(const std::string& error);
    bool executePrepared(MYSQL* conn,
                         const char* sql,
                         MYSQL_BIND* params,
                         unsigned long paramCount,
                         MYSQL_STMT** outStmt = nullptr);
};

#endif // SHORT_URL_SQL_STORE_H