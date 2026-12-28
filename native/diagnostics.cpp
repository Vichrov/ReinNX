#include "nx_exit.hpp"
#include "diagnostics.hpp"
#include "guest_keys.hpp"
#include "gc_threads.hpp"
#include "liveness_storage.hpp"
#include "sparse_vm.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>

extern void journalWatchdog(const char*,size_t);
namespace {
std::atomic<uintptr_t> allocatorAddress{0};
bool mirrorStall=false;
// One gRPC event loop writes the method and result. The crash writer never
// acquires its locks, loops on a stopped writer, or copies request payloads.
std::atomic<unsigned> rpcSerial{0};
std::atomic<char> rpcMethod[112]{};
std::atomic<int> rpcStatus{-1};
std::atomic<u64> rpcTick{};
// This file has one writer after startup. The faulting thread never takes the
// normal journal's lock or calls the C runtime to format a crash report.
FsFile report;
FsFileSystem* fs = nullptr;
char reportPath[256];
s64 fileOffset;
Thread writer;
Thread* mainThread;
std::atomic<bool> running{false}, stopping{false}, watching{false};
std::atomic<u64> lastTick{0};
std::atomic<const char*> stage{"menu"}, module{""};
std::atomic<int> ctor{-1};
bool hasIncident = false;
// A slot lives only while an intercepted call is active. The watchdog never
// dereferences an object belonging to a guest thread.
struct alignas(64) ActiveCall {
    std::atomic<uintptr_t> thread{0}, object{0}, caller{0};
    std::atomic<const char*> operation{nullptr};
    std::atomic<u64> since{0};
};
ActiveCall calls[64];
thread_local int mySlot = -1;
thread_local int lastSlot = -1;
ThreadExceptionDump fault;
std::atomic<uintptr_t> abortCaller{0}, abortThread{0};
enum FaultState : unsigned { idle, copying, pending, written };
std::atomic<unsigned> faultState{idle}, abortState{idle};
static_assert(std::atomic<unsigned>::is_always_lock_free);

struct Line {
    char text[1800];
    size_t size = 0;
    void put(char ch) { if (size < sizeof(text)) text[size++] = ch; }
    void add(const char* str) { while (*str && size < sizeof(text)) put(*str++); }
    void integer(u64 value, unsigned radix = 10) {
        char digits[24]; unsigned n = 0;
        do { digits[n++] = "0123456789abcdef"[value % radix]; value /= radix; } while (value);
        while (n) put(digits[--n]);
    }
    void hex(const char* name, u64 value) { add(name); add("0x"); integer(value, 16); }
    void location() {
        add(" stage="); add(stage.load()); const char* name = module.load();
        if (*name) { add(" module="); add(name); }
        int index = ctor.load(); if (index >= 0) { add(" ctor="); integer(index); }
        add(" keys="); integer(guestkeys::used()); auto vm = sparsevm::stats();
        add(" max_vm_request="); integer(vm.largestRequest); add(" peak_alias_bytes="); integer(vm.peakMapped);
        if (vm.kernelError) { add(" vm_operation="); add(vm.failedOperation); hex(" rc=", vm.kernelError); }
        const auto gc=gcthreads::snapshot();
        if (gc.target) {
            add(" gc_phase="); add(gc.phase); add(" epoch="); integer(gc.epoch);
            add(" parks="); integer(gc.parks); add(" resumes="); integer(gc.starts);
            add(" paused="); integer(gc.active); hex(" target=",gc.target);
            hex(" worker_pc=",gc.pc); hex(" worker_sp=",gc.sp);
            hex(" stack_lo=",gc.low); hex(" stack_hi=",gc.high); hex(" scan_end=",gc.scanHigh);
            hex(" gc_rc=",gc.kernel);
            add(" gc_begin_tick=");integer(gc.startTick);add(" gc_end_tick=");integer(gc.endTick);
            add(" gc_max_us=");integer(armTicksToNs(gc.peakTicks)/1000);
            add(" gc_retries=");integer(gc.retries);add(" gc_retry_limit=");integer(gc.overdue);
        }
        add(" live_pool=");integer(nxlive::stats.pooled.load());
        add(" live_req=");integer(nxlive::stats.requested.load());
        add(" live_peak=");integer(nxlive::stats.peakUsed.load());
        add(" live_heap=");integer(nxlive::stats.overflow.load());
        add(" live_oom=");integer(nxlive::stats.failures.load());
        const auto serial=rpcSerial.load();
        if(serial && !(serial&1)){
            const auto prior=size;
            add(" rpc=");
            for(auto& c:rpcMethod){char x=c.load();if(!x)break;put(x);}
            const auto status=rpcStatus.load();
            if(status<0)add(" pending");else{add(" status=");integer(status);}
            add(" rpc_age_ms=");integer(armTicksToNs(armGetSystemTick()-rpcTick.load())/1000000);
            if(rpcSerial.load()!=serial)size=prior;
        }
        put('\n');
    }
};
Result append(const Line& line) {
    if(mirrorStall)journalWatchdog(line.text,line.size);
    Result rc = fsFileWrite(&report, fileOffset, line.text, line.size, FsWriteOption_Flush);
    if (R_SUCCEEDED(rc)) fileOffset += line.size;
    return rc;
}
void reportCalls() {
    for (auto& c : calls) {
        auto id = c.thread.load(std::memory_order_acquire);
        auto op = c.operation.load(std::memory_order_acquire);
        if (!id || !op) continue;
        Line l; l.hex("THREAD id=", id); l.add(" call="); l.add(op);
        auto since=c.since.load();
        if(since){l.add(" wait_ms=");l.integer(armTicksToNs(armGetSystemTick()-since)/1000000);}
        l.hex(" object=", c.object.load()); l.hex(" guest_lr=", c.caller.load()); l.put('\n');
        if (c.thread.load() == id && c.operation.load() == op) append(l);
    }
}
void exceptionReport() {
    Line line;
    line.add("EXCEPTION"); line.location();
    line.hex("desc=", fault.error_desc); line.hex(" pc=", fault.pc.x); line.hex(" lr=", fault.lr.x);
    line.hex(" sp=", fault.sp.x); line.hex(" fp=", fault.fp.x); line.hex(" far=", fault.far.x);
    line.hex(" esr=", fault.esr); line.put('\n');
    for (unsigned i = 0; i < 29; ++i) {
        line.put('x'); line.integer(i); line.hex("=", fault.cpu_gprs[i].x); line.put('\n');
    }
    if (R_SUCCEEDED(append(line))) { reportCalls(); faultState.store(written, std::memory_order_release); }
}
// Unity sometimes omits frame pointers. These are possible return addresses
// in the calling guest's executable mapping, not a second unwound backtrace.
struct StackSample {
    uintptr_t words[256], caller=0;
    size_t count=0;
    void capture(Thread* thread, uintptr_t sp) {
        const uintptr_t lo=reinterpret_cast<uintptr_t>(thread->stack_mirror);
        if (!lo || sp<lo || sp-lo>=thread->stack_sz || (sp&7)) return;
        for (auto& call:calls) {
            if (call.thread.load()==reinterpret_cast<uintptr_t>(thread) && call.operation.load()) {
                caller=call.caller.load();
                break;
            }
        }
        if (!caller) return;
        const size_t available=(thread->stack_sz-(sp-lo))/sizeof(uintptr_t);
        count=available<256 ? available : 256;
        std::memcpy(words,reinterpret_cast<const void*>(sp),count*sizeof(uintptr_t));
    }
    void describe(Line& line) const {
        MemoryInfo region{}; u32 page=0;
        if (!count || caller<4 || R_FAILED(svcQueryMemory(&region,&page,caller-4)) ||
            (region.perm&Perm_Rx)!=Perm_Rx) return;
        uintptr_t seen[16]; size_t written=0;
        for (size_t i=0;i<count && written<16;++i) {
            const uintptr_t value=words[i];
            if (value<4 || (value&3) || value-4<region.addr || value-region.addr>region.size) continue;
            uint32_t previous;
            std::memcpy(&previous,reinterpret_cast<const void*>(value-4),sizeof(previous));
            if ((previous>>26)!=0x25 && (previous&0xfffffc1f)!=0xd63f0000) continue;
            size_t j=0; while(j<written && seen[j]!=value) ++j;
            if (j==written) {seen[written++]=value;line.hex(" candidate_lr=",value);}
        }
    }
};
void sample(u64 elapsed, bool canSample) {
    mirrorStall=true;
    Line line; line.add("STALL idle_ms="); line.integer(elapsed / 1000000); line.location();
    append(line); hasIncident = true; line.size = 0;
    const auto addr=allocatorAddress.load(std::memory_order_acquire);
    if(addr){
        // Read only this known, process-lifetime mapping, never a guest stack mutex.
        auto* p=reinterpret_cast<const uint32_t*>(addr);
        uint32_t tag=__atomic_load_n(p,__ATOMIC_ACQUIRE);
        uint32_t depth=__atomic_load_n(p+1,__ATOMIC_RELAXED);
        line.hex("ALLOC mutex=",addr);line.hex(" owner_handle=",tag&~0x40000000u);
        line.add(" waiters=");line.integer((tag>>30)&1);
        line.add(" depth=");line.integer(depth);
        line.hex(" main_handle=",mainThread->handle);
        line.add(" stable=");line.integer(tag==__atomic_load_n(p,__ATOMIC_ACQUIRE));
        line.put('\n');append(line);line.size=0;
    }
    // Release the main thread before formatting registers or using filesystem services.
    StackSample stack;
    if (canSample && gcthreads::beginWatchdogSample(mainThread)) {
        ThreadContext ctx{};
        Result pause = threadPause(mainThread);
        if (R_SUCCEEDED(pause)) {
            Result dump = threadDumpContext(&ctx, mainThread);
            uintptr_t frames[16]{};
            unsigned depth=0;
            if(R_SUCCEEDED(dump)){
                stack.capture(mainThread,ctx.sp);
                uintptr_t fp=ctx.fp, low=(uintptr_t)mainThread->stack_mirror;
                size_t size=mainThread->stack_sz;
                while(low && size>=16 && fp>=ctx.sp && fp>=low && fp-low<=size-16 &&
                      !(fp&15) && depth<16){
                    const auto* record=reinterpret_cast<const uintptr_t*>(fp);
                    frames[depth++]=record[1];
                    if(record[0]<=fp)break;
                    fp=record[0];
                }
            }
            Result resume = threadResume(mainThread);
            line.hex("dump_rc=", dump); line.hex(" resume_rc=", resume);
            if (R_SUCCEEDED(dump)) {
                line.hex(" pc=", ctx.pc.x); line.hex(" lr=", ctx.lr);
                line.hex(" sp=", ctx.sp); line.hex(" fp=", ctx.fp);
                for(unsigned i=0;i<depth;++i)line.hex(" frame_lr=",frames[i]);
            }
        } else line.hex("pause_rc=", pause);
        gcthreads::endWatchdogSample();
    } else line.add(canSample ? "sampling deferred during GC" : "thread sampling unavailable");
    stack.describe(line);
    line.put('\n'); append(line); reportCalls();
    mirrorStall=false;
}
void monitor(void*) {
    constexpr u64 second = 1000000000;
    const bool canSample = envIsSyscallHinted(0x32) && envIsSyscallHinted(0x33);
    u64 sampledTick = 0, plusSince = 0; unsigned samples = 0;
    PadState pad{}; bool padReady = false;
    while (!stopping.load(std::memory_order_acquire)) {
        if (faultState.load(std::memory_order_acquire) == pending) {
            hasIncident = true;
            exceptionReport();
        } else if (abortState.load(std::memory_order_acquire)==pending) {
            Line line; line.add("GUEST ABORT"); line.hex(" guest_lr=",abortCaller.load()); line.hex(" thread=",abortThread.load());
            line.location();
            if (R_SUCCEEDED(append(line))) {
                hasIncident=true; reportCalls(); abortState.store(written,std::memory_order_release);
            }
        } else if (watching.load(std::memory_order_acquire)) {
            const u64 tick = lastTick.load(std::memory_order_acquire), now = armGetSystemTick();
            if (tick != sampledTick) { sampledTick = tick; samples = 0; plusSince = 0; }
            const u64 elapsed = armTicksToNs(now - tick);
            if (samples < 2 && elapsed >= (samples + 1) * 8 * second) {
                sample(elapsed, canSample); ++samples;
            }
            if (elapsed >= 8 * second) {
                if (!padReady) { padInitializeAny(&pad); padReady = true; }
                padUpdate(&pad);
                if (!(padGetButtons(&pad) & HidNpadButton_Plus)) plusSince = 0;
                else if (!plusSince) plusSince = now;
                else if (armTicksToNs(now - plusSince) >= 2 * second && lastTick.load() == tick && watching.load()) {
                    Line line; line.add("EXIT requested with + during stall\n"); append(line); nxexit::finish();
                }
            }
        }
        svcSleepThread(100000000);
    }
}
}

namespace startupdiag {
Call::Call(const char* operation, const void* object, const void* caller) {
    if (!watching.load(std::memory_order_relaxed)) return;
    slot = mySlot;
    if (slot < 0) {
        auto id = reinterpret_cast<uintptr_t>(threadGetSelf());
        if (!id) return;
        // Keep the previous index as a hint only. Threads still relinquish
        // their slots so short-lived loader threads cannot exhaust the table.
        int hint=lastSlot<0?int((id>>7)&63):lastSlot;
        for(int n=0;n<64;++n){
            int i=(hint+n)&63;
            if(calls[i].thread.load(std::memory_order_relaxed))continue;
            uintptr_t empty=0;
            if(calls[i].thread.compare_exchange_strong(empty,id,std::memory_order_acq_rel)){
                lastSlot=mySlot=slot=i;break;
            }
        }
        if (slot < 0) return;
    }
    auto& c = calls[slot];
    // Only the owning thread writes this slot. A nested call restores
    // its parent's data. An outer call has no old data to save.
    previous=c.operation.load(std::memory_order_relaxed);
    if(previous){
        c.operation.store(nullptr,std::memory_order_release);
        previousTick=c.since.load(std::memory_order_relaxed);
        previousObject=c.object.load(std::memory_order_relaxed);
        previousCaller=c.caller.load(std::memory_order_relaxed);
    }
    c.since.store(armGetSystemTick(),std::memory_order_relaxed);
    c.object.store(reinterpret_cast<uintptr_t>(object),std::memory_order_relaxed);
    c.caller.store(reinterpret_cast<uintptr_t>(caller),std::memory_order_relaxed);
    c.operation.store(operation, std::memory_order_release);
}
Call::~Call() {
    if (slot < 0) return;
    auto& c = calls[slot];
    c.operation.store(nullptr,std::memory_order_release);
    if (previous) {
        c.since.store(previousTick); c.object.store(previousObject); c.caller.store(previousCaller);
        c.operation.store(previous, std::memory_order_release);
    } else { mySlot = -1; c.thread.store(0, std::memory_order_release); }
}
Result open(const char* journalPath) {
    constexpr const char* prefix = "sdmc:";
    if (std::strncmp(journalPath, prefix, 5) != 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    fs = fsdevGetDeviceFileSystem("sdmc");
    if (!fs) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    int n = std::snprintf(reportPath, sizeof(reportPath), "%s.crash", journalPath + 5);
    if (n < 0 || size_t(n) >= sizeof(reportPath)) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Result rc = fsFsCreateFile(fs, reportPath, 0, 0);
    if (R_FAILED(rc)) return rc;
    rc = fsFsOpenFile(fs, reportPath, FsOpenMode_Write | FsOpenMode_Append, &report);
    if (R_FAILED(rc)) { fsFsDeleteFile(fs, reportPath); return rc; }
    Line line; line.add("REIN-NX DIAGNOSTICS 1\nOPEN (waiting for an exception or a startup stall)\n");
    rc = append(line);
    if (R_SUCCEEDED(rc)) {
        mainThread = threadGetSelf();
        rc = threadCreate(&writer, monitor, nullptr, nullptr, 0x8000, 0x2a, -2);
        if (R_SUCCEEDED(rc)) {
            rc = threadStart(&writer);
            if (R_FAILED(rc)) threadClose(&writer);
        }
    }
    if (R_FAILED(rc)) { fsFileClose(&report); fsFsDeleteFile(fs, reportPath); }
    else running.store(true, std::memory_order_release);
    return rc;
}
void watchAllocator(uintptr_t address){
    MemoryInfo region{};u32 page=0;
    if(!(address&3) && R_SUCCEEDED(svcQueryMemory(&region,&page,address)) &&
       (region.perm&Perm_Rw)==Perm_Rw && region.size>=8 && address>=region.addr &&
       address-region.addr<=region.size-8)
    {
        allocatorAddress.store(address,std::memory_order_release);
        gcthreads::watchAllocator(address);
    }
}
void rpc(const char* path,int status){
    ++rpcSerial;
    unsigned i=0;
    for(;i+1<sizeof(rpcMethod)/sizeof(*rpcMethod) && path[i];++i){
        auto x=path[i];
        if(x<' ' || x>'~' || x=='?')break;
        rpcMethod[i].store(x,std::memory_order_relaxed);
    }
    rpcMethod[i].store(0);
    rpcStatus.store(status);
    rpcTick.store(armGetSystemTick());
    ++rpcSerial;
}
void beginAttempt() {
    if (!running.load(std::memory_order_acquire)) return;
    stage.store("guest setup"); module.store(""); ctor.store(-1);
    lastTick.store(armGetSystemTick(), std::memory_order_release);
    watching.store(true, std::memory_order_release);
}
void progress(const char* step, const char* name, int index) {
    if (!watching.load(std::memory_order_acquire) || threadGetSelf() != mainThread) return;
    stage.store(step); module.store(name); ctor.store(index);
    lastTick.store(armGetSystemTick(), std::memory_order_release);
}
void recordGuestAbort(const void* caller) {
    if (!running.load(std::memory_order_acquire)) return;
    unsigned expect=idle;
    if (abortState.compare_exchange_strong(expect,copying)) {
        abortThread.store(reinterpret_cast<uintptr_t>(threadGetSelf()));
        abortCaller.store(reinterpret_cast<uintptr_t>(caller));
        abortState.store(pending,std::memory_order_release);
    }
    // Give the independent SD writer a bounded window even if normal stdio is locked.
    for (unsigned i=0; i<75 && abortState.load(std::memory_order_acquire)!=written; ++i) svcSleepThread(10000000);
}
void endAttempt() { watching.store(false, std::memory_order_release); }
void close() {
    if (!running.exchange(false)) return;
    stopping.store(true, std::memory_order_release);
    threadWaitForExit(&writer); threadClose(&writer); fsFileClose(&report);
    if (!hasIncident) fsFsDeleteFile(fs, reportPath);
}
}

extern "C" { alignas(16) char __nx_exception_stack[0x8000]; u64 __nx_exception_stack_size = sizeof(__nx_exception_stack); }
extern "C" void __libnx_exception_handler(ThreadExceptionDump* dump) {
    if (running.load(std::memory_order_acquire)) {
        unsigned expect = idle;
        if (faultState.compare_exchange_strong(expect, copying)) {
            fault = *dump;
            faultState.store(pending, std::memory_order_release);
        }
        // Bounded wait. Even if the SD service itself is blocked, the OPEN
        // record was flushed before any game code could run.
        for (int i = 0; i < 350 && faultState.load(std::memory_order_acquire) != written; ++i)
            svcSleepThread(10000000);
    }
    svcExitProcess();
}
