#include "../native/image.hpp"
#include <sys/mman.h>
namespace nxelf {
bool reserve(Mapping& m,size_t n,std::string&){
    auto p=mmap(nullptr,n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(p==MAP_FAILED)return false;
    m.size=n;m.run=m.write=(uint8_t*)p;return true;
}
bool publish(Mapping& m,const std::vector<Segment>& seg,std::string&){
    __builtin___clear_cache((char*)m.run,(char*)m.run+m.size);
    for(auto s:seg)if(mprotect(m.run+s.address,s.size,PROT_READ|((s.flags&2)?PROT_WRITE:0)|((s.flags&1)?PROT_EXEC:0)))return false;
    return m.published=true;
}
void release(Mapping& m){munmap(m.write,m.size);m={};}
}
