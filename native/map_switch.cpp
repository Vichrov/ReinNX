// Memory mapping adapted from NaGaa95/vln_nx (Andy Nguyen and fgsfds, MIT).
// Keep one contiguous virtual image; this preserves ADRP and readonly-data references.
#include "image.hpp"
#include <switch.h>
#include <cstdlib>
#include <malloc.h>
#include <cstdio>

namespace nxelf {
static bool result(Result rc,const char* operation,std::string& why) {
    if(R_SUCCEEDED(rc))return true;
    char detail[100];snprintf(detail,sizeof(detail),"%s rc=0x%08x",operation,rc);why=detail;return false;
}
bool reserve(Mapping& m,size_t size,std::string& why) {
    if(envGetOwnProcessHandle()==INVALID_HANDLE){why="hbloader did not provide a process handle";return false;}
    m.size=size;m.write=(uint8_t*)memalign(4096,size);
    if(!m.write){why="out of process memory";return false;}
    virtmemLock();
    m.run=(uint8_t*)virtmemFindCodeMemory(size,0x1000);
    if(m.run)m.reservation=virtmemAddReservation(m.run,size);
    virtmemUnlock();
    if(!m.reservation){why="code VA reservation failed";return false;}
    return true;
}
bool publish(Mapping& m,const std::vector<Segment>& segments,std::string& why) {
    std::vector<unsigned> flags(m.size/4096,0);
    for(const auto& s:segments)for(size_t pg=s.address/4096;pg<(s.address+s.size+4095)/4096;pg++)flags[pg]|=s.flags;
    for(unsigned f:flags)if((f&3)==3){why="writable/executable pages overlap";return false;}
    Handle proc=envGetOwnProcessHandle();armDCacheFlush(m.write,m.size);
    if(!result(svcMapProcessCodeMemory(proc,(u64)m.run,(u64)m.write,m.size),"MapProcessCodeMemory",why))return false;
    m.published=true;
    for(int exec=1;exec>=0;exec--)for(size_t i=0;i<flags.size();) {
        size_t j=i+1;while(j<flags.size() && flags[j]==flags[i])++j;
        if(flags[i] && bool(flags[i]&1)==bool(exec)) {
            Permission perm=flags[i]&1?Perm_Rx:flags[i]&2?Perm_Rw:Perm_R;
            if(!result(svcSetProcessMemoryPermission(proc,(u64)m.run+i*4096,(j-i)*4096,perm),"SetProcessMemoryPermission",why))return false;
            if(exec)armICacheInvalidate(m.run+i*4096,(j-i)*4096);
        }
        i=j;
    }
    return true;
}
void release(Mapping& m) {
    if(m.published){
        if(R_FAILED(svcUnmapProcessCodeMemory(envGetOwnProcessHandle(),(u64)m.run,(u64)m.write,m.size))){
            svcSetProcessMemoryPermission(envGetOwnProcessHandle(),(u64)m.run,m.size,Perm_Rw);
            if(R_FAILED(svcUnmapProcessCodeMemory(envGetOwnProcessHandle(),(u64)m.run,(u64)m.write,m.size)))return;
        }
    }
    if(m.reservation){virtmemLock();virtmemRemoveReservation((VirtmemReservation*)m.reservation);virtmemUnlock();}
    free(m.write);m={};
}
}
