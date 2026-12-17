#include "vm_abi.hpp"
#include "sparse_vm.hpp"
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <unistd.h>
#include <sys/stat.h>
#include <string>
#include <memory>
#include <limits>
#ifdef __SWITCH__
#include <switch.h>
extern void compatLogFmt(const char*, ...);
#else
#include <sys/mman.h>
#endif
namespace {
constexpr size_t page=4096;
struct Area{size_t bytes;bool writable,changedProtection;};
std::mutex guard;
std::map<uintptr_t,Area> areas;
std::map<int,std::string> paths;
int protect(void* p,size_t n,int prot){
#ifdef __SWITCH__
    Result rc=svcSetMemoryPermission(p,n,(u32)prot);
    if(R_FAILED(rc)){
        compatLogFmt("VM permission addr=%p bytes=%zu prot=%d Horizon=0x%x",p,n,prot,rc);
        errno=13;return -1;
    }
    return 0;
#else
    return mprotect(p,n,prot);
#endif
}
void* fail(int code){errno=code;return (void*)-1;}
size_t roundPages(size_t n){return n && n<=SIZE_MAX-page+1?(n+page-1)&~(page-1):0;}
}
void nxTrackFile(int fd,const char* path){
    if(fd>=0 && path){std::lock_guard<std::mutex> lock(guard);paths[fd]=path;}
}
std::string nxTrackedPath(int fd){
    std::lock_guard<std::mutex> lock(guard);
    auto it=paths.find(fd);
    return it==paths.end()?std::string():it->second;
}
void nxMovedPath(const std::string& from,const std::string& to){
    std::lock_guard<std::mutex> lock(guard);
    for(auto& entry:paths)if(entry.second==from)entry.second=to;
}
int nxDup(int fd) {
    std::lock_guard<std::mutex> lock(guard);
    int copy = dup(fd);
    if (copy < 0) return -1;
    auto source = paths.find(fd);
    if (source != paths.end()) {
        try { paths.insert_or_assign(copy, source->second); }
        catch (const std::bad_alloc&) { close(copy); errno = ENOMEM; return -1; }
    } else {
        paths.erase(copy);
    }
#ifdef __SWITCH__
    if(source!=paths.end() && source->second.find("global-metadata.dat")!=std::string::npos)
        compatLogFmt("IL2CPP metadata dup fd=%d copy=%d",fd,copy);
#endif
    return copy;
}
void nxForgetFile(int fd){std::lock_guard<std::mutex> lock(guard);paths.erase(fd);}
ssize_t nxPread64(int fd,void* out,size_t bytes,int64_t offset) {
    if (offset<0 || bytes>size_t(SSIZE_MAX)) { errno=22; return -1; }
    if (!out && bytes) { errno=14; return -1; }
#ifdef __SWITCH__
    std::string path;
    { std::lock_guard<std::mutex> lock(guard); auto it=paths.find(fd); if(it!=paths.end()) path=it->second; }
    if(path.empty()) { errno=9; return -1; }
    FILE* f=fopen(path.c_str(),"rb"); if(!f)return -1;
    ssize_t n=-1;
    if(!fseeko(f,offset,SEEK_SET)){n=fread(out,1,bytes,f);if (!n && ferror(f)) n=-1;}
    int e=errno; fclose(f); if(n<0)errno=e; return n;
#else
    return pread(fd,out,bytes,offset);
#endif
}
void* nxMmap(void* requested,size_t size,int prot,int flags,int fd,int64_t offset){
    auto n=roundPages(size);const bool anonymous=flags&0x20;
    // Private snapshots are enough for Unity's asset files. MAP_SHARED writes,
    // and executable data require other kernel semantics.
    if(!n || offset<0 || (offset&(page-1)) || (prot&~3))return fail(22);
    if (flags & 0x10) {
        if (flags != 0x32 || prot != 0 || fd != -1 || offset != 0) return fail(95);
        std::lock_guard<std::mutex> lock(guard);
        if (sparsevm::replaceWithNone((uintptr_t)requested, n) < 0) {
#ifdef __SWITCH__
            int saved = errno;
            compatLogFmt("GC fixed mmap failed addr=%p bytes=%zu errno=%d", requested, n, saved);
            errno = saved;
#endif
            return (void*)-1;
        }
        return requested;
    }
    if ((flags&3)!=2 && !((flags&3)==1 && !(prot&2))) return fail(95);
    if(!anonymous && fd<0)return fail(9);
    if (anonymous && (flags & 3) == 2) {
        std::lock_guard<std::mutex> lock(guard);
#ifdef __SWITCH__
        if(flags==0x22 && prot==3 && fd==-1 && !offset &&
           sparsevm::gcCaller((uintptr_t)__builtin_return_address(0)))
            return sparsevm::allocateGc(n);
#endif
        void* base = sparsevm::reserve(n);
        if (base != (void*)-1 && prot && sparsevm::protect((uintptr_t)base, n, prot) < 0) {
            int saved = errno;
            sparsevm::unmap((uintptr_t)base, n);
            return fail(saved);
        }
        return base;
    }
    void* memory=aligned_alloc(page,n);if(!memory)return fail(12);
    memset(memory,0,n);
    if(!anonymous){
        if(size>uint64_t(INT64_MAX-offset)){free(memory);return fail(22);}
#ifdef __SWITCH__
        std::string path;{std::lock_guard<std::mutex> lock(guard);auto i=paths.find(fd);if(i!=paths.end())path=i->second;}
        if(path.empty()){free(memory);return fail(95);}
        std::unique_ptr<FILE,decltype(&fclose)> file(fopen(path.c_str(),"rb"),fclose);
        if(!file || fseeko(file.get(),offset,SEEK_SET)){int e=errno;free(memory);return fail(e);}
#endif
        size_t used=0;while(used<size){
#ifdef __SWITCH__
            auto got=(ssize_t)fread((char*)memory+used,1,size-used,file.get());
            if(!got && ferror(file.get()))got=-1;
#else
            auto got=pread(fd,(char*)memory+used,size-used,offset+used);
#endif
            if(got<0 && errno==EINTR)continue;
            if(got<0){auto e=errno;free(memory);return fail(e);}
            if(!got)break;
            used+=got;}
    }
    if(prot!=3 && protect(memory,n,prot)){free(memory);return (void*)-1;}
    try {std::lock_guard<std::mutex> lock(guard);areas.emplace((uintptr_t)memory,Area{n,(flags&3)==2,prot!=3});}
    catch(...){if(prot!=3)protect(memory,n,3);free(memory);return fail(12);}
    return memory;
}
int nxMprotect(void* p,size_t size,int prot){
    auto a=(uintptr_t)p,n=roundPages(size);
    if(!p || a%page || !n || (prot&~3)){errno=22;return -1;}
    std::lock_guard<std::mutex> lock(guard);
    if (sparsevm::owns(a)) return sparsevm::protect(a, n, prot);
    auto i=areas.upper_bound(a);if(i==areas.begin()){errno=12;return -1;}--i;
    if(n>i->second.bytes || a-i->first>i->second.bytes-n){errno=12;return -1;}
    if((prot&2)&&!i->second.writable){errno=13;return -1;}
    int rc=protect(p,n,prot);if(!rc)i->second.changedProtection=true;return rc;
}
int nxMunmap(void* p,size_t size){
    std::lock_guard<std::mutex> lock(guard);
    if (sparsevm::owns((uintptr_t)p)) return sparsevm::unmap((uintptr_t)p, roundPages(size));
    auto i=areas.find((uintptr_t)p);
    if(i==areas.end() || roundPages(size)!=i->second.bytes){errno=22;return -1;}
    if(i->second.changedProtection && protect(p,i->second.bytes,3))return -1;
    areas.erase(i);free(p);return 0;
}

int nxMadvise(void* p, size_t size, int advice) {
    auto a = (uintptr_t)p, n = roundPages(size);
    if (!p || a % page || !n) { errno = 22; return -1; }
    std::lock_guard<std::mutex> lock(guard);
    if (sparsevm::owns(a)) return sparsevm::advise(a, n, advice);
    if (advice >= 0 && advice <= 3) return 0;
    errno = 95; return -1;
}
