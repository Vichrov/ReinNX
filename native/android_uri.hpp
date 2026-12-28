#pragma once
#include "jni_text.hpp"
#include <atomic>
#include <string_view>

// Unity 2019's Android PlayerPrefs percent-encodes names and string values.
// The bridge holds JNI modified UTF-8. Percent escapes use ordinary UTF-8.
namespace nxuri {
inline std::atomic<unsigned> encodes{},decodes{};
inline constexpr char signature[]="(Ljava/lang/String;)Ljava/lang/String;";

inline bool safe(unsigned c){
    return (c>='a'&&c<='z') || (c>='A'&&c<='Z') || (c>='0'&&c<='9') ||
           (c<128 && std::string_view("_-!.~'()*").find(char(c))!=std::string_view::npos);
}
inline std::string encode(const char* text){
    static constexpr char hex[]="0123456789ABCDEF";
    std::string out;
    auto byte=[&](unsigned b){
        out.push_back('%');out.push_back(hex[b>>4]);out.push_back(hex[b&15]);
    };
    auto u=jnitext::decode(text);
    out.reserve(u.size());
    for(size_t i=0;i<u.size();++i){
        unsigned c=u[i];
        if(safe(c)){out.push_back(char(c));continue;}
        if(c>=0xd800 && c<=0xdbff && i+1<u.size() && u[i+1]>=0xdc00 && u[i+1]<=0xdfff)
            c=0x10000+((c-0xd800)<<10)+(u[++i]-0xdc00);
        else if(c>=0xd800 && c<=0xdfff)c='?';
        if(c<128)byte(c);
        else{
            if(c<2048)byte(0xc0|(c>>6));
            else{
                if(c<65536)byte(0xe0|(c>>12));
                else{byte(0xf0|(c>>18));byte(0x80|((c>>12)&63));}
                byte(0x80|((c>>6)&63));
            }
            byte(0x80|(c&63));
        }
    }
    return out;
}
inline int hexDigit(unsigned c){
    if(c>='0' && c<='9')return int(c-'0');
    if(c>='A' && c<='F')return 10+int(c-'A');
    if(c>='a' && c<='f')return 10+int(c-'a');
    return -1;
}
inline std::string decode(const char* text){
    auto in=jnitext::decode(text);
    std::vector<uint16_t> out;
    out.reserve(in.size());
    // Read one escaped octet at a time. Never interpret a literal '+' as
    // whitespace or the result of %25 as another escape.
    auto octet=[&](size_t i)->int{
        if(i+2>=in.size() || in[i]!='%')return -1;
        int a=hexDigit(in[i+1]),b=hexDigit(in[i+2]);
        return a<0 || b<0 ? -1 : (a<<4)|b;
    };
    for(size_t i=0;i<in.size();){
        if(in[i]!='%'){out.push_back(in[i++]);continue;}
        int first=octet(i);
        if(first<0){out.push_back(0xfffd);++i;continue;}
        i+=3;
        if(first<128){out.push_back(uint16_t(first));continue;}
        if(first<0xc2 || first>0xf4){out.push_back(0xfffd);continue;}
        unsigned n=first<0xe0?1:first<0xf0?2:3;
        unsigned cp=unsigned(first)&(0x3f>>n);
        for(unsigned j=0;j<n;++j){
            int b=octet(i);
            if(b<0x80 || b>0xbf || (j==0 && ((first==0xe0 && b<0xa0) ||
               (first==0xf0 && b<0x90) || (first==0xf4 && b>=0x90)))){
                cp=0xfffd;break;
            }
            cp=(cp<<6)|unsigned(b&63);
            i+=3;
        }
        if(cp>=0xd800 && cp<=0xdfff)cp=0xfffd;
        if(cp>0xffff){
            cp-=0x10000;
            out.push_back(uint16_t(0xd800+(cp>>10)));
            cp=0xdc00+(cp&1023);
        }
        out.push_back(uint16_t(cp));
    }
    return jnitext::encode(out.data(),out.size());
}
}
