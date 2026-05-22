#include "SqlStore.h"

#include <algorithm>
#include <cstring>

SqlStore::SqlStore(std::size_t poolSize)
    : closing_(false), configured_pool_size_(poolSize == 0 ? 1 : poolSize) {}

SqlStore::~SqlStore() {
    close();
}

bool SqlStore::init(const std::string& host,
                    unsigned int port,
                    const std::string& user,
                    const std::string& password,
                    const std::string& database,
                    const std::string& charset,
                    std::size_t poolSize) {
    close();

    configured_pool_size_ = poolSize == 0 ? configured_pool_size_ : poolSize;
    if (configured_pool_size_ == 0) configured_pool_size_ = 1;

    {
        std::lock_guard<std::mutex> lock(pool_mutex_);
        closing_ = false;
    }

    std::vector<MYSQL*> created;
    created.reserve(configured_pool_size_);
    for (std::size_t i = 0; i < configured_pool_size_; ++i) {
        MYSQL* conn = createConnection(host, port, user, password, database, charset);
        if (conn == nullptr) {
            for (std::vector<MYSQL*>::iterator it = created.begin(); it != created.end(); ++it) {
                mysql_close(*it);
            }
            return false;
        }
        created.push_back(conn);
    }

    {
        std::lock_guard<std::mutex> lock(pool_mutex_);
        connections_.swap(created);
        std::queue<MYSQL*> empty;
        idle_connections_.swap(empty);
        for (std::vector<MYSQL*>::iterator it = connections_.begin(); it != connections_.end(); ++it) {
            idle_connections_.push(*it);
        }
    }
    pool_cv_.notify_all();
    return true;
}

long long SqlStore::saveUrl(const std::string& longUrl) {
    if (!ensureConnected()) return -1;

    ConnectionGuard guard(this);
    if (!guard.valid()) return -1;
    MYSQL* conn = guard.get();

    const char* sql = "INSERT INTO url_mapping(long_url) VALUES(?)";
    MYSQL_BIND params[1];
    std::memset(params, 0, sizeof(params));

    unsigned long longUrlLen = static_cast<unsigned long>(longUrl.size());
    params[0].buffer_type = MYSQL_TYPE_STRING;
    params[0].buffer = const_cast<char*>(longUrl.data());
    params[0].buffer_length = longUrlLen;
    params[0].length = &longUrlLen;

    MYSQL_STMT* stmt = nullptr;
    if (!executePrepared(conn, sql, params, 1, &stmt)) {
        return -1;
    }

    mysql_stmt_close(stmt);
    return static_cast<long long>(mysql_insert_id(conn));
}

std::string SqlStore::getLongUrl(const std::string& shortCode) {
    if (!ensureConnected()) return std::string();

    ConnectionGuard guard(this);
    if (!guard.valid()) return std::string();
    MYSQL* conn = guard.get();

    const char* sql = "SELECT long_url FROM url_mapping WHERE short_code = ? LIMIT 1";
    MYSQL_STMT* stmt = mysql_stmt_init(conn);
    if (stmt == nullptr) {
        setLastError("mysql_stmt_init failed");
        return std::string();
    }

    if (mysql_stmt_prepare(stmt, sql, static_cast<unsigned long>(std::strlen(sql))) != 0) {
        setLastError(mysql_stmt_error(stmt));
        mysql_stmt_close(stmt);
        return std::string();
    }

    MYSQL_BIND params[1];
    std::memset(params, 0, sizeof(params));
    unsigned long codeLen = static_cast<unsigned long>(shortCode.size());
    params[0].buffer_type = MYSQL_TYPE_STRING;
    params[0].buffer = const_cast<char*>(shortCode.data());
    params[0].buffer_length = codeLen;
    params[0].length = &codeLen;

    if (mysql_stmt_bind_param(stmt, params) != 0 || mysql_stmt_execute(stmt) != 0) {
        setLastError(mysql_stmt_error(stmt));
        mysql_stmt_close(stmt);
        return std::string();
    }

    MYSQL_BIND result[1];
    std::memset(result, 0, sizeof(result));
    char longUrlBuffer[8192];
    unsigned long longUrlLen = 0;
    bool isNull = false;
    bool error = false;

    result[0].buffer_type = MYSQL_TYPE_STRING;
    result[0].buffer = longUrlBuffer;
    result[0].buffer_length = sizeof(longUrlBuffer);
    result[0].length = &longUrlLen;
    result[0].is_null = &isNull;
    result[0].error = &error;

    if (mysql_stmt_bind_result(stmt, result) != 0) {
        setLastError(mysql_stmt_error(stmt));
        mysql_stmt_close(stmt);
        return std::string();
    }

    int fetchRet = mysql_stmt_fetch(stmt);
    if (fetchRet == MYSQL_NO_DATA) {
        mysql_stmt_close(stmt);
        return std::string();
    }
    if (fetchRet != 0 && fetchRet != MYSQL_DATA_TRUNCATED) {
        setLastError(mysql_stmt_error(stmt));
        mysql_stmt_close(stmt);
        return std::string();
    }

    std::string value;
    if (!isNull) {
        if (longUrlLen < sizeof(longUrlBuffer)) {
            value.assign(longUrlBuffer, longUrlLen);
        } else {
            value.resize(longUrlLen);
            result[0].buffer = &value[0];
            result[0].buffer_length = longUrlLen;
            if (mysql_stmt_fetch_column(stmt, &result[0], 0, 0) != 0) {
                setLastError(mysql_stmt_error(stmt));
                mysql_stmt_close(stmt);
                return std::string();
            }
        }
    }

    mysql_stmt_close(stmt);
    return value;
}

bool SqlStore::updateShortCode(long long id, const std::string& shortCode) {
    if (!ensureConnected()) return false;

    ConnectionGuard guard(this);
    if (!guard.valid()) return false;
    MYSQL* conn = guard.get();

    const char* sql = "UPDATE url_mapping SET short_code = ? WHERE id = ?";
    MYSQL_BIND params[2];
    std::memset(params, 0, sizeof(params));

    unsigned long codeLen = static_cast<unsigned long>(shortCode.size());
    params[0].buffer_type = MYSQL_TYPE_STRING;
    params[0].buffer = const_cast<char*>(shortCode.data());
    params[0].buffer_length = codeLen;
    params[0].length = &codeLen;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &id;
    params[1].is_unsigned = 0;

    return executePrepared(conn, sql, params, 2, nullptr);
}

const std::string& SqlStore::lastError() const {
    return last_error_;
}

std::size_t SqlStore::poolSize() const {
    std::lock_guard<std::mutex> lock(pool_mutex_);
    return connections_.size();
}

MYSQL* SqlStore::createConnection(const std::string& host,
                                  unsigned int port,
                                  const std::string& user,
                                  const std::string& password,
                                  const std::string& database,
                                  const std::string& charset) {
    MYSQL* conn = mysql_init(nullptr);
    if (conn == nullptr) {
        setLastError("mysql_init failed");
        return nullptr;
    }

    if (mysql_real_connect(conn, host.c_str(), user.c_str(), password.c_str(),
                           database.c_str(), port, nullptr, 0) == nullptr) {
        setLastError(mysql_error(conn));
        mysql_close(conn);
        return nullptr;
    }

    if (mysql_set_character_set(conn, charset.c_str()) != 0) {
        setLastError(mysql_error(conn));
        mysql_close(conn);
        return nullptr;
    }

    return conn;
}

MYSQL* SqlStore::acquire() {
    std::unique_lock<std::mutex> lock(pool_mutex_);
    pool_cv_.wait(lock, [this] { return closing_ || !idle_connections_.empty(); });
    if (closing_ || idle_connections_.empty()) {
        return nullptr;
    }
    MYSQL* conn = idle_connections_.front();
    idle_connections_.pop();
    return conn;
}

void SqlStore::release(MYSQL* conn) {
    if (conn == nullptr) return;
    {
        std::lock_guard<std::mutex> lock(pool_mutex_);
        if (!closing_) {
            idle_connections_.push(conn);
        }
    }
    pool_cv_.notify_one();
}

void SqlStore::close() {
    std::vector<MYSQL*> toClose;
    {
        std::lock_guard<std::mutex> lock(pool_mutex_);
        closing_ = true;
        std::queue<MYSQL*> empty;
        idle_connections_.swap(empty);
        toClose.swap(connections_);
    }
    pool_cv_.notify_all();

    for (std::vector<MYSQL*>::iterator it = toClose.begin(); it != toClose.end(); ++it) {
        if (*it != nullptr) {
            mysql_close(*it);
        }
    }
}

bool SqlStore::ensureConnected() const {
    std::lock_guard<std::mutex> lock(pool_mutex_);
    return !connections_.empty() && !closing_;
}

void SqlStore::setLastError(const std::string& error) {
    last_error_ = error;
}

bool SqlStore::executePrepared(MYSQL* conn,
                               const char* sql,
                               MYSQL_BIND* params,
                               unsigned long paramCount,
                               MYSQL_STMT** outStmt) {
    MYSQL_STMT* stmt = mysql_stmt_init(conn);
    if (stmt == nullptr) {
        setLastError("mysql_stmt_init failed");
        return false;
    }

    if (mysql_stmt_prepare(stmt, sql, static_cast<unsigned long>(std::strlen(sql))) != 0) {
        setLastError(mysql_stmt_error(stmt));
        mysql_stmt_close(stmt);
        return false;
    }

    if (paramCount > 0 && mysql_stmt_bind_param(stmt, params) != 0) {
        setLastError(mysql_stmt_error(stmt));
        mysql_stmt_close(stmt);
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        setLastError(mysql_stmt_error(stmt));
        mysql_stmt_close(stmt);
        return false;
    }

    if (outStmt != nullptr) {
        *outStmt = stmt;
    } else {
        mysql_stmt_close(stmt);
    }
    return true;
}

SqlStore::ConnectionGuard::ConnectionGuard(SqlStore* store)
    : store_(store), conn_(store == nullptr ? nullptr : store->acquire()) {}

SqlStore::ConnectionGuard::~ConnectionGuard() {
    if (store_ != nullptr && conn_ != nullptr) {
        store_->release(conn_);
    }
}

MYSQL* SqlStore::ConnectionGuard::get() const {
    return conn_;
}

bool SqlStore::ConnectionGuard::valid() const {
    return conn_ != nullptr;
}