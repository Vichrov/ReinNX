#include "ram_files.hpp"
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <cstdio>
#include <mutex>
#include <new>
namespace ramfiles {
namespace {
using Blob=std::vector<unsigned char>;
constexpr unsigned limit=2048;
constexpr size_t budget=12*1024*1024;
static Blob blobs[limit];
static size_t used=0;
static std::mutex writer;
static std::atomic<unsigned> count{};
static bool ready=false;
struct Handle{const Blob* bytes;off_t pos;};
const Blob* find(const char* path){
    if(!path)return nullptr;
    if(!strncmp(path,"rnxmem:",7))path+=7;
    if(*path=='/')++path;
    if(!*path)return nullptr;
    unsigned id=0;
    for(;*path;path++){
        if(*path<'0' || *path>'9')return nullptr;
        id=id*10+unsigned(*path-'0');if(id>=limit)return nullptr;
    }
    return id<count.load(std::memory_order_acquire)?&blobs[id]:nullptr;
}
int openFile(struct _reent* r,void* raw,const char* path,int flags,int){
    if((flags&O_ACCMODE)!=O_RDONLY || flags&(O_TRUNC|O_CREAT|O_APPEND)){r->_errno=EROFS;return -1;}
    auto data=find(path);
    if(!data){r->_errno=ENOENT;return -1;}
    new(raw) Handle{data,0};return 0;
}
int closeFile(struct _reent*,void*){return 0;}
ssize_t readFile(struct _reent*,void* raw,char* dest,size_t n){
    auto& h=*(Handle*)raw;
    if(uint64_t(h.pos)>=h.bytes->size() || !n)return 0;
    n=std::min(n,h.bytes->size()-size_t(h.pos));
    memcpy(dest,h.bytes->data()+h.pos,n);h.pos+=n;return n;
}
off_t seekFile(struct _reent* r,void* raw,off_t pos,int whence){
    auto& h=*(Handle*)raw;
    off_t base=whence==SEEK_SET?0:whence==SEEK_CUR?h.pos:whence==SEEK_END?off_t(h.bytes->size()):-1;
    off_t next;
    if(base<0 || __builtin_add_overflow(base,pos,&next) || next<0){r->_errno=EINVAL;return -1;}
    return h.pos=next;
}
int info(struct _reent* r,const Blob* b,struct stat* st){
    if(!b){r->_errno=ENOENT;return -1;}
    *st={};st->st_size=b->size();st->st_mode=S_IFREG|0444;st->st_nlink=1;
    st->st_blksize=4096;st->st_blocks=(st->st_size+511)/512;st->st_ino=1+(b-blobs);
    return 0;
}
int descriptor(struct _reent* r,void* raw,struct stat* st){return info(r,((Handle*)raw)->bytes,st);}
int fileStat(struct _reent* r,const char* name,struct stat* st){return info(r,find(name),st);}
}
bool mount(){
    std::lock_guard<std::mutex> hold(writer);
    if(ready)return true;
    static devoptab_t ops{};
    ops.name="rnxmem";ops.structSize=sizeof(Handle);ops.open_r=openFile;ops.close_r=closeFile;
    ops.read_r=readFile;ops.seek_r=seekFile;ops.fstat_r=descriptor;ops.stat_r=fileStat;ops.lstat_r=fileStat;
    return ready=AddDevice(&ops)>=0;
}
std::string publish(Blob&& data){
    std::lock_guard<std::mutex> hold(writer);
    unsigned id=count.load();
    if(!ready || id>=limit || data.capacity()>budget-used)return {};
    used+=data.capacity();blobs[id]=std::move(data);
    count.store(id+1,std::memory_order_release);
    return "rnxmem:/"+std::to_string(id);
}
}
