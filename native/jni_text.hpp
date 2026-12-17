#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jnitext {
// JNI modified UTF-8 stores NUL as C0 80 and encodes UTF-16 surrogate units
// separately. Also accept standard four-byte UTF-8 from native file paths.
inline std::vector<uint16_t> decode(const char* data) {
    std::vector<uint16_t> out;
    auto p = reinterpret_cast<const unsigned char*>(data);
    while (p && *p) {
        uint32_t first = *p++, value = first;
        if (first < 0x80) { out.push_back(first); continue; }
        unsigned n;
        if ((first & 0xe0)==0xc0) { n=1; value &= 0x1f; }
        else if ((first & 0xf0)==0xe0) { n=2; value &= 0x0f; }
        else if ((first & 0xf8)==0xf0) { n=3; value &= 7; }
        else { out.push_back(0xfffd); continue; }
        unsigned i=0;
        while (i<n && (*p & 0xc0)==0x80) { value=(value<<6)|(*p++ & 63); ++i; }
        if (i!=n || value>0x10ffff || (n==3 && value<0x10000) ||
            (n==2 && value<0x800) || (n==1 && value!=0 && value<128)) value=0xfffd;
        if (value>0xffff) {
            value-=0x10000;
            out.push_back(uint16_t(0xd800+(value>>10)));
            value=0xdc00+(value&1023);
        }
        out.push_back(uint16_t(value));
    }
    return out;
}
inline std::string encode(const uint16_t* units, size_t count) {
    std::string out;
    for(size_t i=0;i<count;++i) {
        unsigned c=units[i];
        if(c && c<128) { out.push_back(char(c));continue; }
        if(c<2048) out.push_back(char(0xc0|(c>>6)));
        else { out.push_back(char(0xe0|(c>>12)));out.push_back(char(0x80|((c>>6)&63))); }
        out.push_back(char(0x80|(c&63)));
    }
    return out;
}
}
