#ifndef SHORT_URL_CACHE_STORE_H
#define SHORT_URL_CACHE_STORE_H

#include <hiredis/hiredis.h>

#include <string>

class CacheStore {
public:
    explicit CacheStore(int ttlSeconds = 24 * 60 * 60);
    ~CacheStore();

    CacheStore(const CacheStore&) = delete;
    CacheStore& operator=(const CacheStore&) = delete;

    // 初始化 Redis 连接；成功返回 true。
    bool init(const std::string& host, int port, const std::string& password = "");

    // SETEX short_code ttl long_url。
    bool setCache(const std::string& shortCode, const std::string& longUrl);

    // 根据 short_code 查询 long_url；未命中或失败返回空字符串。
    std::string getCache(const std::string& shortCode);

    const std::string& lastError() const;

private:
    redisContext* context_;
    int ttl_seconds_;
    std::string last_error_;

    void close();
    bool ensureConnected() const;
};

#endif // SHORT_URL_CACHE_STORE_H