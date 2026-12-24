#pragma once
#include <cstdio>
#include <cstdint>
#include <string>

struct Buf {
    std::string s;

    Buf& operator<<(const char* v) { s += v; return *this; }
    Buf& operator<<(const std::string& v) { s += v; return *this; }
    Buf& operator<<(char v) { s.push_back(v); return *this; }
    Buf& operator<<(int v) { s += std::to_string(v); return *this; }
    Buf& operator<<(int64_t v) { s += std::to_string(v); return *this; }
    Buf& operator<<(size_t v) { s += std::to_string(v); return *this; }

    void hex64(uint64_t v) {
        char tmp[32];
        std::snprintf(tmp, sizeof(tmp), "0x%llx", static_cast<unsigned long long>(v));
        s += tmp;
    }
};
