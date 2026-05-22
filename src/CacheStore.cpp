#include "CacheStore.h"

#include <cstdlib>

CacheStore::CacheStore(int ttlSeconds)
    : context_(nullptr), ttl_seconds_(ttlSeconds) {}

CacheStore::~CacheStore() {
    close();
}

bool CacheStore::init(const std::string& host, int port, const std::string& password) {
    close();

    context_ = redisConnect(host.c_str(), port);
    if (context_ == nullptr) {
        last_error_ = "redisConnect returned null";
        return false;
    }
    if (context_->err) {
        last_error_ = context_->errstr;
        close();
        return false;
    }

    if (!password.empty()) {
        redisReply* reply = static_cast<redisReply*>(
            redisCommand(context_, "AUTH %b", password.data(), password.size()));
        if (reply == nullptr) {
            last_error_ = context_->errstr;
            close();
            return false;
        }
        bool ok = (reply->type == REDIS_REPLY_STATUS && std::string(reply->str) == "OK");
        if (!ok) {
            last_error_ = (reply->str != nullptr) ? reply->str : "Redis AUTH failed";
        }
        freeReplyObject(reply);
        if (!ok) {
            close();
            return false;
        }
    }

    return true;
}

bool CacheStore::setCache(const std::string& shortCode, const std::string& longUrl) {
    if (!ensureConnected()) return false;

    redisReply* reply = static_cast<redisReply*>(
        redisCommand(context_, "SETEX %b %d %b",
                     shortCode.data(), shortCode.size(),
                     ttl_seconds_,
                     longUrl.data(), longUrl.size()));
    if (reply == nullptr) {
        last_error_ = context_->errstr;
        return false;
    }

    bool ok = (reply->type == REDIS_REPLY_STATUS && std::string(reply->str) == "OK");
    if (!ok) {
        last_error_ = (reply->str != nullptr) ? reply->str : "Redis SETEX failed";
    }
    freeReplyObject(reply);
    return ok;
}

std::string CacheStore::getCache(const std::string& shortCode) {
    if (!ensureConnected()) return std::string();

    redisReply* reply = static_cast<redisReply*>(
        redisCommand(context_, "GET %b", shortCode.data(), shortCode.size()));
    if (reply == nullptr) {
        last_error_ = context_->errstr;
        return std::string();
    }

    std::string value;
    if (reply->type == REDIS_REPLY_STRING && reply->str != nullptr) {
        value.assign(reply->str, reply->len);
    } else if (reply->type != REDIS_REPLY_NIL) {
        last_error_ = (reply->str != nullptr) ? reply->str : "Redis GET failed";
    }

    freeReplyObject(reply);
    return value;
}

const std::string& CacheStore::lastError() const {
    return last_error_;
}

void CacheStore::close() {
    if (context_ != nullptr) {
        redisFree(context_);
        context_ = nullptr;
    }
}

bool CacheStore::ensureConnected() const {
    return context_ != nullptr && context_->err == 0;
}