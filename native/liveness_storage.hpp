#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// Global 3.7.1 has two temporary native vectors in the liveness traversal.
// Neither is a managed object. Keep their payloads out of Unity's allocator.
// Install reserve and destroy as a pair before any constructor runs.
namespace nxlive {
struct Vector { uintptr_t* data; size_t size, capacity; };
static_assert(sizeof(Vector)==24 && offsetof(Vector,capacity)==16);
constexpr size_t borrowed = size_t(1)<<63;
struct Pool {
    uintptr_t* data;
    size_t entries;
    std::atomic<bool> busy{false};
};
struct Stats {
    std::atomic<size_t> pooled{}, overflow{}, failures{}, requested{}, peak{}, peakUsed{};
};
inline Stats stats;
inline void raise(std::atomic<size_t>& target,size_t value){
    auto old=target.load(std::memory_order_relaxed);
    while(value>old && !target.compare_exchange_weak(old,value,std::memory_order_relaxed)){}
}
template<size_t Main,size_t Pending> struct Storage {
    alignas(64) uintptr_t roots[Main], pending[Pending];
    Pool pools[2]{{roots,Main},{pending,Pending}};
    void release(uintptr_t* data){
        if(!data)return;
        for(auto& slot:pools)if(data==slot.data){
            slot.busy.store(false,std::memory_order_release);
            return;
        }
        std::free(data);
    }
    void destroy(Vector& v){
        raise(stats.peakUsed,v.size);
        if(!(v.capacity&borrowed))release(v.data);
        v={};
    }
    bool grow(Vector& v,size_t n,void* (*allocate)(size_t)=std::malloc){
        size_t old=v.capacity & ~borrowed;
        if(n<=old)return true;
        stats.requested.store(n);
        raise(stats.peak,n);
        if(n>SIZE_MAX/sizeof(uintptr_t)){++stats.failures;return false;}
        uintptr_t* dest=nullptr;
        size_t count=n;
        for(auto& slot:pools){
            bool idle=false;
            if(n<=slot.entries && slot.busy.compare_exchange_strong(idle,true,std::memory_order_acquire)){
                dest=slot.data;count=slot.entries;++stats.pooled;break;
            }
        }
        if(!dest){
            dest=static_cast<uintptr_t*>(allocate(n*sizeof(uintptr_t)));
            if(!dest){++stats.failures;return false;}
            ++stats.overflow;
        }
        // push_back can increment size before reserve. Never read a future element.
        if(v.data){
            const auto used=v.size<old?v.size:old;
            std::memcpy(dest,v.data,used*sizeof(uintptr_t));
            if(!(v.capacity&borrowed))release(v.data);
        }
        v.data=dest;v.capacity=count;
        return true;
    }
};
// Largest first. The constructor requests allObjects before processArray.
// Both vectors are released after restarting the world. The common path
// needs no malloc, GC lock, filesystem or global mutex.
inline Storage<1048576,262144> storage;
inline void reserve(Vector* v,size_t n){
    // A void guest ABI cannot report OOM. Preserve the source and trigger the
    // fault reporter rather than resume an out-of-bounds write on actual OOM.
    if(!storage.grow(*v,n))__builtin_trap();
}
inline void destroy(Vector* v){storage.destroy(*v);}
inline bool matches(const uint8_t* image,size_t length){
    if(!image||length!=0x6ad79ec)return false;
    struct Range {unsigned begin,end,signature;};
    constexpr Range sites[]={{0x257d408,0x257d5a8,0xba26578d},{0x257da44,0x257daa8,0x5185c3b2},
        {0x257dbbc,0x257dc7c,0xa6e916df},{0x257dd38,0x257de18,0x860be7d0},{0x259579c,0x25957f4,0x03c40c5f}};
    // Additional layout check after the loader's APK profile verification.
    for(const auto& site:sites){
        uint32_t h=2166136261u;
        for(unsigned i=site.begin;i<site.end;++i)h=(h^image[i])*16777619u;
        if(h!=site.signature)return false;
    }
    return true;
}
inline bool install(uint8_t* image,size_t length){
    if(!matches(image,length))return false;
    auto hook=[&](size_t entry,uintptr_t target){
        const uint32_t jump[]={0x58000050,0xd61f0200,uint32_t(target),uint32_t(target>>32)};
        std::memcpy(image+entry,jump,sizeof(jump));
    };
    hook(0x257d4a8,reinterpret_cast<uintptr_t>(&reserve));
    hook(0x257d578,reinterpret_cast<uintptr_t>(&destroy));
    return true;
}
}
