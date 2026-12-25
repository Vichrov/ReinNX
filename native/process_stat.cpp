#include "process_stat.hpp"
#include <switch.h>
#include <sys/stat.h>
#include <cerrno>
#include <cstdio>
#include <string>

extern void compatLogFmt(const char*, ...);

namespace processstat {
namespace {
constexpr char record[]="sdmc:/rein-nx/apk-cache/process.stat";
bool ready=false;
}
const char* path(){return ready?record:nullptr;}
void prepare(){
    ready=false;
    Thread* thread=threadGetSelf();
    if(!thread || !thread->stack_mirror || !thread->stack_sz)return;
    const auto low=reinterpret_cast<uintptr_t>(thread->stack_mirror);
    const auto high=low+thread->stack_sz;
    uintptr_t sp;
    asm volatile("mov %0, sp":"=r"(sp));
    if(high<=low || sp<low || sp>=high){compatLogFmt("GC invalid main stack range, sp=%p",(void*)sp);return;}
    if(mkdir("sdmc:/rein-nx/apk-cache",0777) && errno!=EEXIST)return;
    FILE* f=std::fopen(record,"wb");if(!f)return;
    // The guest PID and main TID are both 1. Its Boehm GC reads field 28,
    // startstack, before registering the main thread. Unsupported Linux
    // accounting fields are zero. This single-launch snapshot precedes workers.
    bool ok=std::fprintf(f,"1 (rein-nx) R")>0;
    for(unsigned field=4;field<=52 && ok;++field){
        unsigned long long value=field==28?high:field==20?1:0;
        ok=std::fprintf(f," %llu",value)>0;
    }
    if(std::fputc('\n',f)==EOF)ok=false;
    if(std::fclose(f)!=0)ok=false;
    ready=ok;
    compatLogFmt("GC main stack %p..%p stat snapshot=%s",(void*)low,(void*)high,ok?"ready":"failed");
}
}

#include "ram_files.hpp"
#include "image.hpp"
#include <algorithm>
#include <elf.h>
#include <mutex>
#include <cstring>
extern int nxIterateHeaders(nxelf::PhdrCallback,void*);
namespace processstat {
namespace {
struct Mapping {uintptr_t lo,hi,base,file;unsigned flags;const char* name;};
using List=std::vector<Mapping>;
int collect(nxelf::PhdrInfo* module,size_t,void* context){
    auto headers=static_cast<const Elf64_Phdr*>(module->headers);
    for(unsigned i=0;i<module->count;i++){
        const auto& h=headers[i];
        if(h.p_type!=PT_LOAD || !h.p_memsz)continue;
        uintptr_t va=module->base+h.p_vaddr;
        ((List*)context)->push_back({va&~4095ull,(va+h.p_memsz+4095)&~4095ull,
            module->base,h.p_offset&~4095ull,h.p_flags,module->name});
    }
    return 0;
}
std::string publish(const std::string& data){
    return ramfiles::publish({data.begin(),data.end()});
}
struct Info {const char* name;void* base;const char* sym;void* symaddr;};
struct Lookup {uintptr_t pc;Info result;};
int find(nxelf::PhdrInfo* module,size_t,void* context){
    auto headers=static_cast<const Elf64_Phdr*>(module->headers);
    auto& lookup=*(Lookup*)context;
    for(unsigned i=0;i<module->count;i++){
        const auto& h=headers[i];
        if(h.p_type!=PT_LOAD || lookup.pc-(module->base+h.p_vaddr)>=h.p_memsz)continue;
        lookup.result={module->name,(void*)module->base,nullptr,nullptr};
        return 1;
    }
    return 0;
}
}
int address(const void* pc,void* out){
    if(!out)return 0;
    Lookup q{(uintptr_t)pc,{}};
    int found=nxIterateHeaders(find,&q);
    memcpy(out,&q.result,sizeof(q.result));
    return found;
}
std::string snapshot(const char* path){
    static std::mutex guard;
    static std::string maps,last,cpu,mem;
    std::lock_guard<std::mutex> hold(guard);
    if(!strcmp(path,"/proc/self/maps") || !strcmp(path,"/proc/1/maps")){
        List ranges;nxIterateHeaders(collect,&ranges);
        std::sort(ranges.begin(),ranges.end(),[](auto& a,auto& b){return a.lo<b.lo;});
        std::string text;
        for(auto& m:ranges){
            char line[384];
            snprintf(line,sizeof(line),"%llx-%llx %c%c%cp %08llx 00:00 0 /data/app/lib/arm64/%s\n",
                     (unsigned long long)m.lo,(unsigned long long)m.hi,(m.flags&PF_R)?'r':'-',
                     (m.flags&PF_W)?'w':'-',(m.flags&PF_X)?'x':'-',(unsigned long long)m.file,m.name);
            text+=line;
        }
        if(text.empty())return {};
        if(last!=text){
            maps=publish(text);
            if(!maps.empty()){last=text;compatLogFmt("PROC maps ELF segments=%zu",ranges.size());}
        }
        return maps;
    }
    if(!strcmp(path,"/sys/devices/system/cpu/possible") ||
       !strcmp(path,"/sys/devices/system/cpu/present") ||
       !strcmp(path,"/sys/devices/system/cpu/online")){
        static std::string topology;
        if(topology.empty()){
            u64 mask=0;
            if(R_FAILED(svcGetInfo(&mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0)) || !mask)return {};
            std::string list;
            for(unsigned i=0;i<64;i++){
                if(!(mask&(1ULL<<i)))continue;
                if(!list.empty())list+=",";
                list+=std::to_string(i);
                unsigned start=i;
                while(i<63 && (mask&(1ULL<<(i+1))))++i;
                if(i!=start)list+="-"+std::to_string(i);
            }
            topology=publish(list+"\n");
            compatLogFmt("CPU application cores=%s snapshot=%d",list.c_str(),int(!topology.empty()));
        }
        return topology;
    }
    if(!strcmp(path,"/proc/cpuinfo")){
        if(cpu.empty()){
            u64 mask=0;
            if(R_FAILED(svcGetInfo(&mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0)))return {};
            std::string text;
            for(unsigned i=0;i<64;i++)if(mask&(1ull<<i)){
                text+="processor\t: "+std::to_string(i)+"\n";
                text+="Features\t: fp asimd aes pmull sha1 sha2 crc32\nCPU architecture: 8\nCPU implementer\t: 0x41\nCPU part\t: 0xd07\n\n";
            }
            if(!text.empty())cpu=publish(text+"Hardware\t: NVIDIA Tegra X1\n");
        }
        return cpu;
    }
    if(!strcmp(path,"/proc/meminfo")){
        // Stable process limit. Do not claim that free memory equals the limit.
        if(mem.empty()){
            u64 total=0;
            if(R_FAILED(svcGetInfo(&total,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0)))return {};
            mem=publish("MemTotal:       "+std::to_string(total>>10)+" kB\n");
        }
        return mem;
    }
    return {};
}
}
