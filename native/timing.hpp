#pragma once
#ifdef __SWITCH__
#include <switch.h>
#include <atomic>
namespace timing {
struct Metric {
    std::atomic<uint64_t> ns{},bytes{};
    std::atomic<unsigned> calls{};
    void add(uint64_t start,uint64_t size=0){
        ns.fetch_add(armTicksToNs(armGetSystemTick()-start),std::memory_order_relaxed);
        bytes.fetch_add(size,std::memory_order_relaxed);
        calls.fetch_add(1,std::memory_order_relaxed);
    }
};
inline Metric sd,hash,zip,assets,pathStat,compile,link,net,sent,received,managed;
struct Scope {
    Metric& metric;
    uint64_t start=armGetSystemTick();
    ~Scope(){metric.add(start);}
};
}
#endif
