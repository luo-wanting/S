#include "ShortUrlService.h"

#include "Base62.h"

#include <cstddef>
#include <sstream>

ShortUrlService::ShortUrlService(SqlStore* sqlStore, CacheStore* cacheStore, const std::string& publicHost)
    : sql_store_(sqlStore), cache_store_(cacheStore), public_host_(publicHost) {}

std::string ShortUrlService::shorten(const std::string& requestBody) {
    std::string longUrl = extractLongUrl(requestBody);
    if (!looksLikeHttpUrl(longUrl)) {
        return httpResponse(400, "Bad Request", "invalid long_url");
    }

    long long id = sql_store_->saveUrl(longUrl);
    if (id <= 0) {
        return httpResponse(500, "Internal Server Error", "failed to save url");
    }

    std::string shortCode = Base62::encode(id);
    if (!sql_store_->updateShortCode(id, shortCode)) {
        return httpResponse(500, "Internal Server Error", "failed to update short_code");
    }

    // 缓存失败不影响主流程，后续请求仍可从 MySQL 回源。
    {
        std::lock_guard<std::mutex> cacheLock(cache_mutex_);
        cache_store_->setCache(shortCode, longUrl);
    }

    std::string shortUrl = public_host_ + "/" + shortCode;
    std::string body = "{\"short_code\":\"" + jsonEscape(shortCode) +
                       "\",\"short_url\":\"" + jsonEscape(shortUrl) + "\"}";
    return httpResponse(200, "OK", body, "application/json; charset=utf-8");
}

std::string ShortUrlService::redirect(const std::string& shortCode) {
    if (!validShortCode(shortCode)) {
        return httpResponse(400, "Bad Request", "invalid short_code");
    }

    std::string longUrl;
    {
        std::lock_guard<std::mutex> cacheLock(cache_mutex_);
        longUrl = cache_store_->getCache(shortCode);
    }
    if (longUrl.empty()) {
        longUrl = sql_store_->getLongUrl(shortCode);
        if (longUrl.empty()) {
            return httpResponse(404, "Not Found", "short url not found");
        }
        {
            std::lock_guard<std::mutex> cacheLock(cache_mutex_);
            cache_store_->setCache(shortCode, longUrl);
        }
    }

    return redirect302(longUrl);
}

std::string ShortUrlService::httpResponse(int status,
                                          const std::string& title,
                                          const std::string& body,
                                          const std::string& contentType) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status << " " << title << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    return oss.str();
}

std::string ShortUrlService::redirect302(const std::string& location) {
    std::string body = "Redirecting to " + location;
    std::ostringstream oss;
    oss << "HTTP/1.1 302 Found\r\n"
        << "Location: " << location << "\r\n"
        << "Content-Type: text/plain; charset=utf-8\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    return oss.str();
}

std::string ShortUrlService::extractLongUrl(const std::string& body) {
    const std::string formKey = "long_url=";
    std::size_t pos = body.find(formKey);
    if (pos != std::string::npos) {
        std::size_t begin = pos + formKey.size();
        std::size_t end = body.find('&', begin);
        return urlDecode(body.substr(begin, end == std::string::npos ? end : end - begin));
    }

    const std::string jsonKey = "\"long_url\"";
    pos = body.find(jsonKey);
    if (pos != std::string::npos) {
        pos = body.find(':', pos + jsonKey.size());
        if (pos != std::string::npos) {
            pos = body.find('"', pos + 1);
            if (pos != std::string::npos) {
                std::size_t end = body.find('"', pos + 1);
                if (end != std::string::npos) {
                    return body.substr(pos + 1, end - pos - 1);
                }
            }
        }
    }

    return body;
}

std::string ShortUrlService::urlDecode(const std::string& input) {
    std::string out;
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '+') {
            out.push_back(' ');
        } else if (input[i] == '%' && i + 2 < input.size()) {
            int high = -1;
            int low = -1;
            char h = input[i + 1];
            char l = input[i + 2];
            if (h >= '0' && h <= '9') high = h - '0';
            else if (h >= 'a' && h <= 'f') high = h - 'a' + 10;
            else if (h >= 'A' && h <= 'F') high = h - 'A' + 10;
            if (l >= '0' && l <= '9') low = l - '0';
            else if (l >= 'a' && l <= 'f') low = l - 'a' + 10;
            else if (l >= 'A' && l <= 'F') low = l - 'A' + 10;
            if (high >= 0 && low >= 0) {
                out.push_back(static_cast<char>(high * 16 + low));
                i += 2;
            } else {
                out.push_back(input[i]);
            }
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

std::string ShortUrlService::jsonEscape(const std::string& input) {
    std::string out;
    for (std::string::const_iterator it = input.begin(); it != input.end(); ++it) {
        switch (*it) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += *it; break;
        }
    }
    return out;
}

bool ShortUrlService::looksLikeHttpUrl(const std::string& url) {
    return url.find("http://") == 0 || url.find("https://") == 0;
}

bool ShortUrlService::validShortCode(const std::string& shortCode) {
    if (shortCode.empty() || shortCode.size() > 10) return false;
    for (std::string::const_iterator it = shortCode.begin(); it != shortCode.end(); ++it) {
        char c = *it;
        bool ok = (c >= '0' && c <= '9') ||
                  (c >= 'a' && c <= 'z') ||
                  (c >= 'A' && c <= 'Z');
        if (!ok) return false;
    }
    return true;
}
