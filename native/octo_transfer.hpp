#pragma once
#include "server.hpp"
#include <cstdio>
#include <climits>
#include <sys/stat.h>
#include <cerrno>
#include <memory>
#include <algorithm>
#include <vector>
#include <mbedtls/md5.h>

namespace octolocal {
struct Stream {
    FILE *src=nullptr,*dst=nullptr;
    std::string temp,finalPath;
    mbedtls_md5_context hash;
    Stream(){mbedtls_md5_init(&hash);}
    ~Stream(){
        if(src)fclose(src);
        if(dst)fclose(dst);
        if(!temp.empty())std::remove(temp.c_str());
        mbedtls_md5_free(&hash);
    }
};
// This value can be published independently of the stream and digest.
struct Progress {
    int length=0,written=0,status=0;
    bool complete=false,ioError=false;
    const char* error=nullptr;
    const char* code=nullptr;
    char md5[33]{};
};
struct Result : Progress {
    std::unique_ptr<Stream> io;
    void fail(int http,const char* why,bool disk=true){
        if(complete)return;
        status=http;error=why;ioError=disk;
        code=disk?(errno==ENOSPC?"octo.io.storage_full":"octo.io.unknown_reason"):
             (http==404?"octo.network.not_found":"octo.network.cancel");
        io.reset();complete=true;
    }
    void start(const std::string& root,const std::string& url,const std::string& path){
        errno=0;
        constexpr char cache[]="sdmc:/rein-nx/save/octo/";
        if(path.rfind(cache,0)!=0 || path.size()>=750 || path.back()=='/' ||
           path.find("..")!=path.npos || path.find_first_of("\\:",sizeof(cache)-1)!=path.npos ||
           path.find("/./")!=path.npos || path.find("//")!=path.npos){
            fail(0,"invalid Octo cache path");return;
        }
        std::string file;
        uint64_t off=0,size=0;
        if(!localOctoSlice(root,url,file,off,size)){fail(404,"resource missing from local index",false);return;}
        if(size>INT_MAX){fail(0,"resource too large");return;}
        length=int(size);
        io=std::make_unique<Stream>();
        auto& s=*io;
        s.src=fopen(file.c_str(),"rb");
        if(!s.src || fseeko(s.src,off,SEEK_SET)){fail(0,"source open failed");return;}
        for(size_t i=sizeof(cache)-2;i<path.size();++i)
            if(path[i]=='/' && mkdir(path.substr(0,i).c_str(),0777) && errno!=EEXIST){
                fail(0,"mkdir failed");return;
            }
        s.finalPath=path;
        s.temp=path+".nxpart-"+std::to_string(reinterpret_cast<uintptr_t>(this));
        s.dst=fopen(s.temp.c_str(),"wb");
        if(!s.dst || mbedtls_md5_starts_ret(&s.hash)){fail(0,"cache open failed");return;}
        status=200;
    }
    void step(){
        if(complete || !io)return;
        std::vector<unsigned char> data(std::min(262144,length-written));
        advance(data.data(),data.size(),[]{return true;});
    }
    template<class Commit>
    void advance(unsigned char* data,size_t capacity,Commit reserve){
        if(complete || !io)return;
        auto& s=*io;
        const size_t n=std::min(capacity,size_t(length-written));
        if(n){
            if(fread(data,1,n,s.src)!=n || fwrite(data,1,n,s.dst)!=n ||
               mbedtls_md5_update_ret(&s.hash,data,n)){
                fail(200,"cache transfer failed");return;
            }
            written+=int(n);
        }
        if(written!=length)return;
        unsigned char digest[16];
        int rc=fclose(s.dst);s.dst=nullptr;
        if(rc || mbedtls_md5_finish_ret(&s.hash,digest)){
            fail(200,"cache commit failed");return;
        }
        if(!reserve()){fail(0,"Connection is aborted by user",false);return;}
        if(std::rename(s.temp.c_str(),s.finalPath.c_str())){
            fail(200,"cache commit failed");return;
        }
        s.temp.clear();
        for(unsigned i=0;i<16;++i)snprintf(md5+2*i,3,"%02x",unsigned(digest[i]));
        io.reset();complete=true;
    }
};
}
