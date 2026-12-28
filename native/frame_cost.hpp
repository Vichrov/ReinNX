#pragma once
#include <cstdint>
#include <cstddef>

// No heap, syscall or shared write per uncontended lock. Main thread timings
// are subsets of the player's wall time. Other threads never add to them.
namespace nxperf {
struct Phase {
    uint64_t ticks=0,peak=0;
    unsigned count=0;
    void add(uint64_t t){ticks+=t;if(t>peak)peak=t;++count;}
};
struct MainCost {
    Phase locks,stats,opens,cond;
    unsigned fast=0,hits=0;
    uint64_t padNs=0;
};
struct Traffic {
    unsigned invokes=0,known=0,allocs=0,frees=0;
    uint64_t requested=0;
};
inline thread_local Traffic traffic{};
inline thread_local MainCost local{};
inline thread_local bool player=false;
inline bool comparison=false; // frozen before starting the player or its workers
inline bool gpuProbe=false;
inline unsigned int sceneSerial=0; // accessed only on nativeRender thread

// A failed try is followed by the same blocking recursive lock as before.
// Never spin on a Unity worker. Keep the watchdog armed on every slow path.
template<class Attempt,class Block>
inline void acquire(bool fast,Attempt attempt,Block blocked){
    if(fast && attempt()==0){if(player)++local.fast;return;}
    blocked();
}
struct JournalPolicy {
    static constexpr uint64_t ms=1000000;
    static unsigned action(bool dirty,bool force,uint64_t sinceSync,uint64_t sinceWrite,bool base){
        if(!dirty)return 0;
        if(force || sinceSync>=(base?1000:5000)*ms)return 2;
        return sinceWrite>=(base?125:1000)*ms?1:0;
    }
};
// Compact lossless series at the device clock resolution, pre-sort.
// No formatting, IO or stream allocation per presentation.
inline size_t series(char* dst,size_t space,const uint64_t* ticks,unsigned n){
    if(!space)return 0;
    size_t off=0;
    for(unsigned i=0;i<n;++i){
        uint64_t v=ticks[i];
        char tmp[16];unsigned j=0;
        do{tmp[j++]="0123456789abcdef"[v&15];v>>=4;}while(v);
        if(off+(i?1:0)+j>=space){dst[0]='\0';return 0;}
        if(i)dst[off++]=',';
        while(j)dst[off++]=tmp[--j];
    }
    dst[off]='\0';return off;
}
}
