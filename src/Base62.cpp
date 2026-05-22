#include "Base62.h"

#include <algorithm>
#include <stdexcept>

const char* Base62::alphabet() {
    return "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
}

std::string Base62::encode(long long id) {
    if (id < 0) {
        throw std::invalid_argument("Base62::encode requires a non-negative id");
    }

    if (id == 0) {
        return "0";
    }

    const char* table = alphabet();
    std::string result;
    while (id > 0) {
        result.push_back(table[id % 62]);
        id /= 62;
    }
    std::reverse(result.begin(), result.end());
    return result;
}