#pragma once
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <memory>
// Alternate complete generations. Neither file is ever written in place.
struct ApbSave {
    std::string dir;
    std::string stem="apb-player-";
    uint64_t owner=0,gen=0;
    static constexpr size_t limit=16*1024*1024;
    static uint64_t hash(const void* ptr,size_t n,uint64_t v=14695981039346656037ull){
        auto p=(const uint8_t*)ptr;while(n--)v=(v^*p++)*1099511628211ull;return v;
    }
    std::string path(unsigned slot)const{return dir+"/"+stem+std::to_string(slot)+".bin";}
    int read(const std::string& base,const std::string& key,std::vector<uint8_t>& out){
        dir=base;owner=hash(key.data(),key.size());gen=0;bool found=false;
        for(unsigned slot=0;slot<2;slot++){
            std::unique_ptr<FILE,decltype(&fclose)> f(fopen(path(slot).c_str(),"rb"),fclose);
            if(!f){if(errno!=ENOENT)return -1;continue;}
            found=true;uint64_t h[5];
            if(fread(h,8,5,f.get())!=5||h[0]!=0x31304e58525041ull||h[1]!=owner||h[2]<=gen||
               h[2]%2!=slot||!h[3]||h[3]>limit)continue;
            std::vector<uint8_t> v(h[3]);
            if(fread(v.data(),1,v.size(),f.get())!=v.size()||fgetc(f.get())!=EOF||ferror(f.get()))continue;
            if(hash(v.data(),v.size(),hash(h,32))!=h[4])continue;
            gen=h[2];out.swap(v);
        }
        return gen?1:found?-1:0;
    }
    bool write(const void* ptr,size_t n){
        if(!n||n>limit||gen==UINT64_MAX)return false;
        uint64_t h[]={0x31304e58525041ull,owner,gen+1,n,0};
        h[4]=hash(ptr,n,hash(h,32));
        auto target=path((gen+1)%2),temp=target+".tmp";
        std::unique_ptr<FILE,decltype(&fclose)> f(fopen(temp.c_str(),"wb"),fclose);
        if(!f||fwrite(h,8,5,f.get())!=5||fwrite(ptr,1,n,f.get())!=n||fflush(f.get())||fclose(f.release()))return false;
        if(rename(temp.c_str(),target.c_str())){
            if(errno!=EEXIST||remove(target.c_str())||rename(temp.c_str(),target.c_str()))return false;
        }
        ++gen;return true;
    }
};
