// Host test adapter. The parser, relocations and constructor traversal are shared with Horizon.
#include "../native/image.hpp"
#include <sys/mman.h>
#include <unistd.h>
namespace nxelf {
static uintptr_t publishedBase = 0;
uintptr_t lastTestImageBase() { return publishedBase; }
bool reserve(Mapping& m,size_t n,std::string& err) {
    void* p=mmap(nullptr,n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(p==MAP_FAILED){err="mmap";return false;}m.write=m.run=(uint8_t*)p;m.size=n;return true;
}
bool publish(Mapping& m,const std::vector<Segment>& segs,std::string& err){
    std::vector<int> page(m.size/4096);
    for(auto& s:segs)for(size_t i=s.address/4096;i<(s.address+s.size+4095)/4096;i++)page[i]|=s.flags;
    for(size_t i=0;i<page.size();i++){auto f=page[i];int p=(f&4?PROT_READ:0)|(f&2?PROT_WRITE:0)|(f&1?PROT_EXEC:0);
        if((f&3)==3 || mprotect(m.run+i*4096,4096,p)){err="mprotect";return false;}}
    __builtin___clear_cache((char*)m.run,(char*)m.run+m.size);m.published=true;
    publishedBase=reinterpret_cast<uintptr_t>(m.run);return true;
}
void release(Mapping& m){
    if(publishedBase==reinterpret_cast<uintptr_t>(m.run))publishedBase=0;
    if(m.run)munmap(m.run,m.size);m={};
}
}
