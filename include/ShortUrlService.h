#ifndef SHORT_URL_SERVICE_H
#define SHORT_URL_SERVICE_H

#include "CacheStore.h"
#include "SqlStore.h"

#include <mutex>
#include <string>

class ShortUrlService {
public:
    ShortUrlService(SqlStore* sqlStore, CacheStore* cacheStore, const std::string& publicHost);

    // 处理 POST /api/shorten 的请求体，返回完整 HTTP 响应。
    std::string shorten(const std::string& requestBody);

    // 处理 GET /{short_code}，返回完整 HTTP 302/错误响应。
    std::string redirect(const std::string& shortCode);

private:
    SqlStore* sql_store_;
    CacheStore* cache_store_;
    std::string public_host_;
    std::mutex cache_mutex_;

    static std::string httpResponse(int status,
                                    const std::string& title,
                                    const std::string& body,
                                    const std::string& contentType = "text/plain; charset=utf-8");
    static std::string redirect302(const std::string& location);
    static std::string extractLongUrl(const std::string& body);
    static std::string urlDecode(const std::string& input);
    static std::string jsonEscape(const std::string& input);
    static bool looksLikeHttpUrl(const std::string& url);
    static bool validShortCode(const std::string& shortCode);
};

#endif // SHORT_URL_SERVICE_H