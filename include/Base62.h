#ifndef SHORT_URL_BASE62_H
#define SHORT_URL_BASE62_H

#include <string>

class Base62 {
public:
    // 将非负整数转换为 Base62 字符串：0-9a-zA-Z。
    static std::string encode(long long id);

private:
    static const char* alphabet();
};

#endif // SHORT_URL_BASE62_H