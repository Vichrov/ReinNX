#pragma once
#include "nx_ui_sites.hpp"
#include "nx_ui_text.hpp"
namespace nxui {
inline uintptr_t original[3]{};
inline int32_t (*length)(const void*);
inline const uint16_t* (*chars)(void*);
inline void* (*make)(const uint16_t*,int32_t);
inline void* localize(void* text) noexcept {
    if(!text)return text;
    auto n=length(text);if(n<2 || n>1536)return text;
    try{
        Text scratch;
        auto found=translate(chars(text),size_t(n),scratch);
        if(found){
            if(void* result=make(found->data(),int32_t(found->size()))){
                ++hits;
                if(found==&scratch)++tagged;
                return result;
            }
        }
    }catch(...){/* Rendering must survive a failed scratch allocation. */}
    return text;
}
inline void set(void* self,void* str,bool sync,const void* info){
    reinterpret_cast<decltype(&set)>(original[0])(self,localize(str),sync,info);
}
template<unsigned I> inline void assign(void* self,void* str,const void* info){
    using Fn=void(*)(void*,void*,const void*);
    reinterpret_cast<Fn>(original[I])(self,localize(str),info);
}
template<class Resolve>
int install(uint8_t* mem,uintptr_t run,size_t size,size_t mapped,Resolve resolve){
    if(!load())return 0;
    length=(decltype(length))resolve("il2cpp_string_length");
    chars=(decltype(chars))resolve("il2cpp_string_chars");
    make=(decltype(make))resolve("il2cpp_string_new_utf16");
    if(!length||!chars||!make)return -1;
    const uintptr_t hooks[]={(uintptr_t)&set,(uintptr_t)&assign<1>,(uintptr_t)&assign<2>};
    return route(mem,run,size,mapped,hooks,original)?int(words.size()+fragments.size()):-1;
}
}
