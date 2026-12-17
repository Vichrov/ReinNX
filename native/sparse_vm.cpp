// Commit anonymous Unity data pages through the same process mapping service
// as the ELF loader. Large aligned reservations use the ASLR address space.
#include "sparse_vm.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <vector>
#ifdef __SWITCH__
#include <switch.h>
#include <malloc.h>
extern void compatLogFmt(const char*, ...);
#else
#include <sys/mman.h>
#endif

namespace sparsevm {
namespace {
constexpr size_t page = 4096;
std::atomic<size_t> largestRequest{0}, peakMapped{0};
size_t mapped = 0; // writers hold the VM mutex
std::atomic<unsigned> kernelError{0};
std::atomic<const char*> failedOperation{"none"};
int error(int e) { errno = e; return -1; }
#ifdef __SWITCH__
bool failed(Result rc, const char* name) {
    if (R_SUCCEEDED(rc)) return false;
    failedOperation.store(name); kernelError.store(rc); return true;
}
// Only anonymous GC replacements qualify. Retained aliases remain
// inaccessible until cleared, and count against a fixed process-wide cap.
constexpr size_t retainLimit=32u<<20;
size_t retained=0;
unsigned reused=0, fallbacks=0;
static void describe(const char* role,uintptr_t addr){
    MemoryInfo mi{};u32 pageInfo=0;
    Result rc=svcQueryMemory(&mi,&pageInfo,addr);
    compatLogFmt("VM %s=%p query=%x base=%p size=%llu type=%x perm=%x attr=%x ipc=%u device=%u",
        role,(void*)addr,rc,(void*)mi.addr,(unsigned long long)mi.size,mi.type,mi.perm,mi.attr,mi.ipc_refcount,mi.device_refcount);
}
using Hold = VirtmemReservation*;
struct VmLock { VmLock(){ virtmemLock(); } ~VmLock(){ virtmemUnlock(); } };
#else
using Hold = void*;
#endif
struct Run {
    uintptr_t end;
    Hold hold{};
    std::shared_ptr<void> backing;
    size_t offset = 0;
    int prot = 0;
    bool discarded = false;
    bool parked = false;
    bool direct = false;
};
using Runs = std::map<uintptr_t, Run>;
Runs& runs() { static Runs data; return data; }
auto covering(uintptr_t address) {
    auto& all = runs(); auto it = all.upper_bound(address);
    if (it != all.begin() && address < std::prev(it)->second.end) return std::prev(it);
    return all.end();
}
// Give each remaining subrange its own VA reservation. Trimming a 512 MiB
// request immediately makes its unused prefix and suffix available again.
bool split(uintptr_t pos) {
    auto& all = runs(); auto left = covering(pos);
    if (left == all.end() || left->first == pos) return true;
    auto right = all.emplace(pos, left->second).first;
#ifdef __SWITCH__
    if(!left->second.direct){
    VmLock lock;
    auto a = virtmemAddReservation((void*)left->first, pos - left->first);
    auto b = virtmemAddReservation((void*)pos, right->second.end - pos);
    if (!a || !b) {
        if (a) virtmemRemoveReservation(a);
        if (b) virtmemRemoveReservation(b);
        all.erase(right); return false;
    }
    virtmemRemoveReservation(left->second.hold);
    left->second.hold = a; right->second.hold = b;
    }
#endif
    left->second.end = pos; right->second.offset += pos - left->first;
    return true;
}
bool prepare(uintptr_t a, size_t n) {
    if (!n || a % page || n % page || n > UINTPTR_MAX - a) { error(22); return false; }
    const auto end = a + n; auto it = covering(a);
    for (auto cursor = a; cursor < end; ++it) {
        if (it == runs().end() || it->first > cursor) { error(12); return false; }
        cursor = it->second.end;
    }
    if (!split(a) || !split(end)) { error(12); return false; }
    return true;
}
int change(uintptr_t a, Run& run, int prot, bool retire=false) {
    if (prot == run.prot) return 0;
    void* dst = (void*)a; auto n = run.end - a;
#ifdef __SWITCH__
    if(run.direct){
        // Ordinary heap pages support RW <-> None with svcSetMemoryPermission.
        // Never tear a hole in a contiguous code alias for the GC to fill.
        auto permit=[&](int rights){
            auto rc=svcSetMemoryPermission(dst,n,rights);
            if(!failed(rc,"GC heap permission"))return true;
            compatLogFmt("VM GC permission failure bytes=%zu from=%d to=%d rc=%x",n,run.prot,rights,rc);
            describe("heap",a);
            return false;
        };
        if(!run.prot && run.discarded){
            if(!permit(Perm_Rw))return error(13);
            memset(dst,0,n);
            if(prot!=Perm_Rw && !permit(prot)){
                if(!permit(Perm_None))run.prot=Perm_Rw;
                return error(13);
            }
            static unsigned restored=0;
            if(++restored<=4 || !(restored%1024))
                compatLogFmt("VM GC heap restored #%u bytes=%zu",restored,n);
        }else if(!permit(prot))return error(13);
        run.prot=prot;run.discarded=false;return 0;
    }
    Handle proc=envGetOwnProcessHandle();
    if (run.parked) {
        // Clear only the selected subrange. The VM lock serializes changes.
        if (failed(svcSetProcessMemoryPermission(proc,a,n,Perm_Rw),"restore GC pages"))return error(13);
        std::memset(dst,0,n);
        if(prot!=3 && failed(svcSetProcessMemoryPermission(proc,a,n,prot),"protect GC pages")){
            if(R_FAILED(svcSetProcessMemoryPermission(proc,a,n,Perm_None))){
                run.parked=false;run.prot=3;retained-=n;mapped+=n;
            }
            return error(13);
        }
        run.parked=false;retained-=n;
        if(++reused<=3 || !(reused%1024))
            compatLogFmt("VM GC reuse #%u bytes=%zu retained=%zu",reused,n,retained);
    } else if (run.prot && prot) {
        if (failed(svcSetProcessMemoryPermission(proc,a,n,prot), "data permission")) return error(13);
    } else if (prot) {
        const bool fresh=!run.backing;
        if (!run.backing) {
            void* p = memalign(page, n);
            if (!p) return error(12);
            run.backing = std::shared_ptr<void>(p, std::free); run.offset = 0;
            std::memset(p, 0, n);
        }
        auto src = static_cast<char*>(run.backing.get()) + run.offset;
        Result rc=svcMapProcessCodeMemory(proc,a,(uintptr_t)src,n);
        if(R_FAILED(rc)){
            compatLogFmt("VM map rc=%x bytes=%zu prot=%d fresh=%d retained=%zu",rc,n,prot,(int)fresh,retained);
            describe("src",(uintptr_t)src);describe("dst",a);
            // Retry an uncommitted zero-filled run once with disjoint storage.
            // Never replace live bytes from a previous ordinary mprotect.
            if(rc==0xce01 && fresh){
                auto retry=std::shared_ptr<void>(memalign(page,n),std::free);
                if(retry){
                    memset(retry.get(),0,n);
                    rc=svcMapProcessCodeMemory(proc,a,(uintptr_t)retry.get(),n);
                    if(R_SUCCEEDED(rc)){run.backing=std::move(retry);src=(char*)run.backing.get();}
                    compatLogFmt("VM alternate backing rc=%x",rc);
                }
            }
            if(failed(rc,"map data pages")){
                if(fresh)run.backing.reset();
                return error(12);
            }
        }
        if (failed(svcSetProcessMemoryPermission(proc,a,n,prot), "data permission")) {
            if (failed(svcUnmapProcessCodeMemory(proc,a,(uintptr_t)src,n), "unmap data pages")) { run.prot = 3; mapped += n; peakMapped.store(std::max(mapped, peakMapped.load())); }
            return error(13);
        }
    } else {
        if(retire && n<=retainLimit-retained){
            Result rc=svcSetProcessMemoryPermission(proc,a,n,Perm_None);
            if(R_SUCCEEDED(rc)){
                retained+=n;mapped-=n;run.prot=0;run.parked=true;run.discarded=false;
                return 0;
            }
            if(++fallbacks<=2)compatLogFmt("VM GC park unavailable rc=%x, using unmap",rc);
        }
        auto src = static_cast<char*>(run.backing.get()) + run.offset;
        if (failed(svcUnmapProcessCodeMemory(proc,a,(uintptr_t)src,n), "unmap data pages")) return error(13);
        // A caller may write again between MADV_DONTNEED and PROT_NONE.
        if (run.discarded && std::all_of(src, src + n, [](char c){ return c == 0; })) {
            run.backing.reset(); run.offset = 0;
        }
    }
#else
    if (::mprotect(dst, n, prot) != 0) return -1;
#endif
    if (!run.prot && prot) { mapped += n; peakMapped.store(std::max(mapped, peakMapped.load())); }
    else if (run.prot && !prot) mapped -= n;
    run.prot = prot; run.discarded = false; return 0;
}
}

#ifdef __SWITCH__
static std::atomic<uintptr_t> gcReturn{0};
// Global 3.7.1, original and Bunker. Match the actual mmap call, never
// arbitrary data at a similar offset. No guest instructions are modified.
extern "C" bool nxConfigureGc(uintptr_t image,size_t executableEnd){
    constexpr uint32_t tail[]={0x52800443,0x12800004,0xaa1303e1,0xaa1f03e5,0x97ec6452};
    constexpr uintptr_t site=0x25b2548;
    bool ok=image && executableEnd>=site+sizeof tail &&
        !memcmp((void*)(image+site),tail,sizeof tail);
    gcReturn.store(ok?image+site+sizeof tail:0);
    compatLogFmt("VM GC direct heap enabled=%d",int(ok));
    return ok;
}
bool gcCaller(uintptr_t pc){return pc && pc==gcReturn.load();}
void* allocateGc(size_t n){
    void* ptr=memalign(page,n);
    if(!ptr){error(12);return (void*)-1;}
    try{
        Run run{(uintptr_t)ptr+n};
        run.backing=std::shared_ptr<void>(ptr,std::free);
        run.direct=true;run.prot=3;
        memset(ptr,0,n);
        if(!runs().emplace((uintptr_t)ptr,std::move(run)).second){
            error(12);return (void*)-1;
        }
        static unsigned allocations=0;
        if(++allocations<=4 || !(allocations%128))
            compatLogFmt("VM GC heap allocation #%u bytes=%zu",allocations,n);
        return ptr;
    }catch(const std::bad_alloc&){error(12);return (void*)-1;}
}
#endif
Stats stats() { return {largestRequest.load(), peakMapped.load(), kernelError.load(), failedOperation.load()}; }
void* reserve(size_t n) {
    largestRequest.store(std::max(n, largestRequest.load()));
    void* base = nullptr; Hold hold = nullptr;
#ifdef __SWITCH__
    { VmLock lock;
      base = virtmemFindCodeMemory(n, page);
      if (base) hold = virtmemAddReservation(base, n);
    }
    if (!hold) { error(12); return (void*)-1; }
#else
    base = ::mmap(nullptr, n, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) return base;
#endif
    try { runs().emplace((uintptr_t)base, Run{(uintptr_t)base + n, hold}); }
    catch (...) {
#ifdef __SWITCH__
        VmLock lock; virtmemRemoveReservation(hold);
#else
        ::munmap(base, n);
#endif
        error(12); return (void*)-1;
    }
    return base;
}
bool owns(uintptr_t a) { return covering(a) != runs().end(); }
static int transition(uintptr_t a, size_t n, int prot,bool retire) {
    try {
        if (!prepare(a, n)) return -1;
        std::vector<std::pair<Runs::iterator, int>> changes;
        for (auto it = runs().lower_bound(a); it != runs().end() && it->first < a+n; ++it)
            if (it->second.prot != prot) changes.emplace_back(it, it->second.prot);
        size_t done = 0;
        for (auto [it, old] : changes) {
            try { if (!change(it->first, it->second, prot, retire)) { ++done; continue; } }
            catch (const std::bad_alloc&) { errno = 12; }
            int saved = errno;
            while (done) { auto [prev, was] = changes[--done]; change(prev->first, prev->second, was); }
            return error(saved);
        }
        return 0;
    } catch (const std::bad_alloc&) { return error(12); }
}
int protect(uintptr_t a,size_t n,int prot){return transition(a,n,prot,false);}
// IL2CPP retires free GC pages with an anonymous MAP_FIXED replacement.
int replaceWithNone(uintptr_t a, size_t n) {
    // Park only a single mapped run. Multi-run transitions retain the
    // original transactional rollback, including all pre-discard contents.
    auto first=covering(a);
    bool single=first!=runs().end() && n<=first->second.end-a;
    if (transition(a,n,0,single) != 0) return -1;
#ifdef __SWITCH__
    for (auto it = runs().lower_bound(a); it != runs().end() && it->first < a+n; ++it) {
        if(it->second.direct){it->second.discarded=true;continue;}
        if(it->second.parked)continue;
        it->second.backing.reset();
        it->second.offset = 0;
        it->second.discarded = false;
    }
    return 0;
#else
    return ::madvise((void*)a, n, MADV_DONTNEED);
#endif
}
int unmap(uintptr_t a, size_t n) {
    try {
        if (!prepare(a, n)) return -1;
        for (auto it = runs().lower_bound(a); it != runs().end() && it->first < a+n;) {
#ifdef __SWITCH__
            if(it->second.direct){
                // Restore allocator access before the last split releases storage.
                if(change(it->first,it->second,Perm_Rw))return -1;
                it=runs().erase(it);continue;
            }
            if(it->second.parked){
                auto& r=it->second;
                auto bytes=r.end-it->first;
                auto src=(uintptr_t)r.backing.get()+r.offset;
                if(failed(svcUnmapProcessCodeMemory(envGetOwnProcessHandle(),it->first,src,bytes),"release GC pages"))return error(13);
                retained-=bytes;r.parked=false;
            }else if (change(it->first, it->second, 0)) return -1;
            { VmLock lock; virtmemRemoveReservation(it->second.hold); }
#else
            if (::munmap((void*)it->first, it->second.end - it->first)) return -1;
            if (it->second.prot) mapped -= it->second.end - it->first;
#endif
            it = runs().erase(it);
        }
        return 0;
    } catch (const std::bad_alloc&) { return error(12); }
}
int advise(uintptr_t a, size_t n, int advice) {
    try {
        if (!prepare(a, n)) return -1;
        if (advice >= 0 && advice <= 3) return 0; // Linux normal / access-pattern hints
        if (advice != 4) return error(22);
        for (auto it = runs().lower_bound(a); it != runs().end() && it->first < a+n; ++it) {
            auto& run = it->second;
#ifdef __SWITCH__
            if(run.direct && !run.prot){run.discarded=true;continue;}
            if(run.parked)continue;
            if (!run.prot) { run.backing.reset(); run.offset = 0; continue; }
            const int previous = run.prot;
            if (previous != 3 && change(it->first, run, 3)) return -1;
            std::memset((void*)it->first, 0, run.end - it->first);
            if (previous != 3 && change(it->first, run, previous)) return -1;
            run.discarded = true;
#else
            if (::madvise((void*)it->first, run.end - it->first, MADV_DONTNEED)) return -1;
#endif
        }
        return 0;
    } catch (const std::bad_alloc&) { return error(12); }
}
}
