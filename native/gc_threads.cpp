// The Global GC table layout and hash follow reincomp's native_gc.cpp (MIT,
// notices/reincomp.txt). The delivery and root capture here are native Horizon.
#include "gc_threads.hpp"
#include "guest_sem.hpp"
#include <atomic>
#include <malloc.h>
#include <cstddef>
#include <cstring>

extern void compatLogFmt(const char*, ...);

namespace gcthreads {
namespace {
constexpr uintptr_t initRva = 0x254d094;
constexpr uintptr_t stopCaller = 0x25b2d1c, restartCaller = 0x25b2f74;
constexpr uintptr_t epochOffset = 0x79a6b08, stoppedOffset = 0x79a6b10;
constexpr uintptr_t retryOffset = 0x7984e10, stopSigOffset = 0x7984e14, startSigOffset = 0x7984e18;
constexpr uintptr_t bucketsOffset = 0x79a6b28, mainHighOffset = 0x79a6ac0, ackOffset = 0x7cb1e68;
struct Record {
    Record* next;
    Thread* id;
    uint64_t lastStop;
    uintptr_t stackPointer;
    uint8_t flags, blocked;
    uintptr_t stackEnd, altStack, altSize;
};
static_assert(offsetof(Record, stackPointer)==0x18 && offsetof(Record, flags)==0x20 &&
              offsetof(Record, stackEnd)==0x28 && offsetof(Record, altSize)==0x38);

struct Member {
    Thread* thread;
    Member* next;
    Record* record;
    uintptr_t previousSp, frame, interruptedPc, interruptedSp, scanHigh;
    uint64_t previousEpoch, epoch;
    bool paused;
    alignas(16) unsigned char saved[sizeof(ThreadContext)];
};
static_assert(sizeof(ThreadContext)%16==0);
thread_local Member local{};
Member* members{};
Mutex gate{};
std::atomic<uintptr_t> image{0};
bool haveServices{};
std::atomic<uintptr_t> allocator{0};
struct Counters {
    std::atomic<const char*> phase{"idle"};
    std::atomic<uint64_t> epoch{}, parks{}, starts{}, active{};
    std::atomic<uintptr_t> target{}, pc{}, sp{}, low{}, high{}, scanHigh{};
    std::atomic<Result> kernel{};
    std::atomic<uint64_t> startTick{}, endTick{}, peakTicks{}, retries{}, overdue{};
} stats;

template<class T> T* at(uintptr_t offset) { return reinterpret_cast<T*>(image.load(std::memory_order_relaxed)+offset); }
// Both accepted send sites run under the original collector lock.
Record* recordFor(Thread* target) {
    auto id=reinterpret_cast<uintptr_t>(target);
    uint32_t hash=uint32_t(id>>8)^uint32_t(id);
    hash ^= hash>>16;
    auto* entry=at<Record*>(bucketsOffset)[hash & 255];
    for (;entry;entry=entry->next)
        if (entry->id==target && !(entry->flags&1)) return entry;
    return nullptr;
}
Member* memberFor(Thread* target) {
    for (auto* p=members;p;p=p->next) if (p->thread==target) return p;
    return nullptr;
}
int failure(const char* reason, Result kernel=0) {
    stats.kernel.store(kernel); stats.phase.store(reason);
    return 5; // Android EIO; ESRCH would tell Boehm to skip a live thread.
}
bool release(Member& m) {
    if (m.frame) {
        std::memcpy(reinterpret_cast<void*>(m.frame),m.saved,sizeof(m.saved));
        m.record->stackPointer=m.previousSp;
        m.frame=0;
    }
    const Result rc=threadResume(m.thread);
    if (R_FAILED(rc)) { failure("resume failed",rc); return false; }
    m.paused=false;
    --stats.active;
    return true;
}
void unwindAll() {
    // The guest aborts this collection on EIO. Undo each outstanding pause
    // before allowing its error reporter to allocate or write to the journal.
    for (auto* p=members;p;p=p->next) {
        if (!p->paused) continue;
        if (p->record) __atomic_store_n(&p->record->lastStop,p->previousEpoch,__ATOMIC_RELEASE);
        if (release(*p)) p->record=nullptr;
    }
}
int stop(Member& m, Record& record, uint64_t epoch) {
    if (m.paused || record.blocked || (record.flags&1)) return failure("unexpected stop state");
    // Match the stack end selected by this image's GC_push_all_stacks.
    const uintptr_t lo=reinterpret_cast<uintptr_t>(m.thread->stack_mirror);
    const uintptr_t hi=lo+m.thread->stack_sz;
    const uintptr_t top=(record.flags&4) ? *at<uintptr_t>(mainHighOffset) : record.stackEnd;
    stats.low.store(lo); stats.high.store(hi); stats.scanHigh.store(top);
    if (!lo || hi<=lo || top<=lo || top>hi) return failure("GC stack end outside native stack");

    if(!stats.active.load()){
        stats.startTick.store(armGetSystemTick());
        stats.endTick.store(0);
    }
    // A suspended owner cannot service Unity allocation requests. Observe
    // ownership *after* pausing. Only use the known, lifetime-mapped lock,
    // never a sampled stack address or a global guest mutex count.
    // Retry before touching the interrupted stack or sending an acknowledgement.
    const auto* lock=reinterpret_cast<const uint32_t*>(allocator.load(std::memory_order_acquire));
    ThreadContext ctx{};
    uint64_t first=0;
    Result rc;
    for(;;){
        stats.phase.store("pausing");
        // libnx uses newlib's recursive malloc lock. No heap operation may
        // straddle the capture. Drop it before retries, stack copying or GC.
        __malloc_lock(nullptr);
        rc=threadPause(m.thread);
        const Result dump=R_SUCCEEDED(rc)?threadDumpContext(&ctx,m.thread):0;
        __malloc_unlock(nullptr);
        if(R_FAILED(rc))return failure("pause failed",rc);
        m.paused=true; ++stats.active;
        m.record=&record; m.previousSp=record.stackPointer; m.previousEpoch=record.lastStop; m.epoch=epoch;
        if(R_FAILED(dump))return failure("context failed",dump);
        if(!lock || !m.thread->handle ||
           (__atomic_load_n(lock,__ATOMIC_ACQUIRE)&~0x40000000u)!=m.thread->handle)break;
        const auto now=armGetSystemTick();
        if(!first)first=now;
        if(armTicksToNs(now-first)>=50000000){++stats.overdue;break;}
        stats.phase.store("retry Unity allocator owner");
        if(!release(m))return 5;
        m.record=nullptr;
        ++stats.retries;
        svcSleepThread(50000);
    }
    m.interruptedPc=ctx.pc.x; m.interruptedSp=ctx.sp; m.scanHigh=top;
    stats.pc.store(ctx.pc.x); stats.sp.store(ctx.sp);
    if (ctx.sp<lo || ctx.sp-lo<sizeof(ctx) || ctx.sp>top || (ctx.sp&15) || !ctx.pc.x)
        return failure("invalid paused context");
    const uintptr_t frame=ctx.sp-sizeof(ctx);
    // Alternate-stack endpoints have different scan rules in this build.
    if (record.altStack && record.altSize &&
        (record.altStack+record.altSize<record.altStack ||
         (frame<record.altStack+record.altSize && top>record.altStack)))
        return failure("overlapping alternate stack");

    // AAPCS64 has no red zone on either platform. No code runs on this stack
    // until release(). Keep general and SIMD roots in its normal scan range.
    auto* memory=reinterpret_cast<void*>(frame);
    std::memcpy(m.saved,memory,sizeof(ctx));
    std::memcpy(memory,&ctx,sizeof(ctx));
    m.frame=frame;
    record.stackPointer=frame;
    __atomic_store_n(&record.lastStop,epoch,__ATOMIC_RELEASE);
    // This private semaphore has one consumer, the collector now executing
    // pthread_kill. It starts waiting only after all sends have returned.
    if (!guestsem::addToken(at<guestsem::Sem>(ackOffset))) return failure("stop acknowledgement overflow");
    ++stats.parks;
    stats.phase.store("parked for root scan");
    return 0;
}
int restart(Member& m, Record& record, uint64_t epoch) {
    if (!m.paused || m.record!=&record || m.epoch!=epoch) return failure("unexpected restart state");
    stats.phase.store("resuming");
    stats.pc.store(m.interruptedPc); stats.sp.store(m.interruptedSp);
    const auto lo=reinterpret_cast<uintptr_t>(m.thread->stack_mirror);
    stats.low.store(lo); stats.high.store(lo+m.thread->stack_sz); stats.scanHigh.store(m.scanHigh);
    if (!release(m)) return 5;
    m.record=nullptr;
    if (*at<int>(retryOffset)) {
        __atomic_store_n(&record.lastStop,epoch|1,__ATOMIC_RELEASE);
        if (!guestsem::addToken(at<guestsem::Sem>(ackOffset))) return failure("restart acknowledgement overflow");
    }
    ++stats.starts;
    if(!stats.active.load()){
        const auto end=armGetSystemTick();
        stats.endTick.store(end);
        const auto elapsed=end-stats.startTick.load();
        if(elapsed>stats.peakTicks.load())stats.peakTicks.store(elapsed);
    }
    stats.phase.store(stats.active.load() ? "restarting workers" : "resumed");
    return 0;
}
}

void configure(uintptr_t il2cppInit) {
    haveServices=envIsSyscallHinted(0x32) && envIsSyscallHinted(0x33);
    image.store(il2cppInit>initRva ? il2cppInit-initRva : 0,std::memory_order_release);
}
void watchAllocator(uintptr_t address){allocator.store(address,std::memory_order_release);}
void attachCurrent() {
    if (local.thread) return;
    mutexLock(&gate);
    local.thread=threadGetSelf(); local.next=members; members=&local;
    mutexUnlock(&gate);
}
void detachCurrent() {
    if (!local.thread) return;
    mutexLock(&gate);
    Member** cursor=&members;
    while (*cursor && *cursor!=&local) cursor=&(*cursor)->next;
    if (*cursor) *cursor=local.next;
    local.thread=nullptr; local.next=nullptr;
    mutexUnlock(&gate);
}
int signal(Thread* target, int number, uintptr_t caller) {
    const auto base=image.load(std::memory_order_acquire);
    if (!base || (caller-base!=stopCaller && caller-base!=restartCaller)) return -1;
    const bool stopping=caller-base==stopCaller;
    mutexLock(&gate);
    const auto epoch=__atomic_load_n(at<uint64_t>(epochOffset),__ATOMIC_ACQUIRE);
    stats.phase.store("checking GC request");
    stats.target.store(reinterpret_cast<uintptr_t>(target)); stats.epoch.store(epoch); stats.kernel.store(0);
    stats.pc.store(0); stats.sp.store(0); stats.low.store(0); stats.high.store(0); stats.scanHigh.store(0);
    int rc;
    auto* m=memberFor(target);
    auto* r=recordFor(target);
    if (!haveServices) rc=failure("thread services unavailable");
    else if (!m || !r || target==threadGetSelf()) rc=failure("unregistered GC target");
    else if (number<=0 || number>64 || number!=*at<int>(stopping?stopSigOffset:startSigOffset) ||
             bool(__atomic_load_n(at<uint64_t>(stoppedOffset),__ATOMIC_ACQUIRE))!=stopping || (epoch&1))
        rc=failure("signal or GC epoch mismatch");
    else rc=stopping ? stop(*m,*r,epoch) : restart(*m,*r,epoch);
    if (rc) {
        unwindAll();
        // Our caller is the sole consumer; it aborts the generation on EIO.
        __atomic_store_n(&at<guestsem::Sem>(ackOffset)->count,0U,__ATOMIC_RELEASE);
    }
    const auto s=snapshot();
    mutexUnlock(&gate);
    // Never enter stdio or the host allocator while this collector has parked
    // a worker. The watchdog can read the atomics independently at any point.
    if (!s.active && (rc || (!stopping && (s.starts<=4 || (s.starts&(s.starts-1))==0))))
        compatLogFmt("GC epoch=%llu stage=%s parks=%llu resumes=%llu target=%p pc=%p sp=%p stack=%p..%p scan_end=%p kernel=%08x error=%d",
            (unsigned long long)epoch,s.phase,(unsigned long long)s.parks,(unsigned long long)s.starts,
            (void*)s.target,(void*)s.pc,(void*)s.sp,(void*)s.low,(void*)s.high,(void*)s.scanHigh,s.kernel,rc);
    return rc;
}
bool beginWatchdogSample(Thread* thread) {
    if (!mutexTryLock(&gate)) return false;
    auto* member=memberFor(thread);
    if (member && member->paused) { mutexUnlock(&gate); return false; }
    return true;
}
void endWatchdogSample() { mutexUnlock(&gate); }
Snapshot snapshot() {
    return {stats.phase.load(),stats.epoch.load(),stats.parks.load(),stats.starts.load(),stats.active.load(),
        stats.target.load(),stats.pc.load(),stats.sp.load(),stats.low.load(),stats.high.load(),stats.scanHigh.load(),stats.kernel.load(),
        stats.startTick.load(),stats.endTick.load(),stats.peakTicks.load(),stats.retries.load(),stats.overdue.load()};
}
}
