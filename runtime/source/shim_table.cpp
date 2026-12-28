#include <map>
#include "image.hpp"
#include "timing.hpp"
#include "frame_cost.hpp"
#include "process_stat.hpp"
#include "net_abi.hpp"
#include "loopback.hpp"
#include "bunker_profile.hpp"
#include "apk_assets.hpp"
#include "file_abi.hpp"
#include "compat/jni.h"
#include "diagnostics.hpp"
#include "futex.hpp"
#include "guest_sem.hpp"
#include "gc_threads.hpp"
#include "guest_keys.hpp"
#include "thread_once.hpp"
extern void* nxOpenSlSymbol(const char*);
#include "vm_abi.hpp"
#include <algorithm>
#include <pthread.h>
#include <atomic>
#include "compat/loader.h"
#include "compat/orientation.h"
#include "compat/android.h"
#include "compat/sensors.h"
#include "compat/obb.h"
#include "compat/games.h"
#include "compat/apkcache.h"
#include <switch.h>
#include <GLES2/gl2.h>
#include <GLES3/gl32.h>
#include <EGL/egl.h>
#include <sys/statvfs.h>
#include <cinttypes>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cerrno>
#include <ctime>
#include <cctype>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <malloc.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>
#include <locale.h>
#include <setjmp.h>
#include <semaphore.h>
#include <zlib.h>
#include <fnmatch.h>
#include <getopt.h>
#include <libgen.h>
#include <sys/lock.h>
#include <climits>
#include <fenv.h>
#include <poll.h>
#include <sys/socket.h>
#include <utime.h>

// Newlib stubs for POSIX functions that may be missing
static size_t stub_strnlen(const char* s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) i++;
    return i;
}
static char* stub_strtok_r(char* s, const char* d, char** save) {
    (void)save;
    return strtok(s, d);
}
static long stub_ftello(FILE* f) { return ftell(f); }
static int  sh_fseek(FILE* f, long o, int w);
static int  stub_fseeko(FILE* f, long o, int w) { return sh_fseek(f, o, w); }
static int  stub_setenv(const char*, const char*, int) { return 0; }
static int  stub_unsetenv(const char*)               { return 0; }
static int  stub_posix_memalign(void** p, size_t a, size_t s) {
    *p = memalign(a, s);
    return *p ? 0 : 12; // ENOMEM
}

// ─── New stubs for batch 3 (all symbols unresolved in the latest run) ─────────

static int stub_dladdr(const void* pc,void* info){return processstat::address(pc,info);}
// sigaltstack: crash reporters use this to set up signal alt-stack → no-op
static int stub_sigaltstack(const void*, void*) { return 0; }
// signal: forward to newlib (returns SIG_DFL on failure)
// strsignal: return a static string
static char g_signame_buf[32];
static char* stub_strsignal(int sig) {
    snprintf(g_signame_buf, sizeof(g_signame_buf), "Signal %d", sig);
    return g_signame_buf;
}
// sys_signame: Android/BSD symbol — pointer to array of signal name strings
static const char* g_sys_signames[32] = {
    "", "HUP","INT","QUIT","ILL","TRAP","ABRT","BUS",
    "FPE","KILL","USR1","SEGV","USR2","PIPE","ALRM","TERM",
    "STKFLT","CHLD","CONT","STOP","TSTP","TTIN","TTOU","URG",
    "XCPU","XFSZ","VTALRM","PROF","WINCH","IO","PWR","SYS"
};
// environ: standard POSIX pointer to environment strings — expose newlib's
extern char** environ;
// gmtime_r / localtime_r — forward to newlib (may already exist, but explicit shim)
static struct tm* stub_gmtime_r(const time_t* t, struct tm* tm_) {
    struct tm* r = gmtime(t);
    if (r && tm_) { *tm_ = *r; return tm_; }
    return nullptr;
}
static struct tm* stub_localtime_r(const time_t* t, struct tm* tm_) {
    struct tm* r = localtime(t);
    if (r && tm_) { *tm_ = *r; return tm_; }
    return nullptr;
}
// __memset_chk / __strchr_chk — Bionic security wrappers
static void* stub_memset_chk(void* d, int c, size_t n, size_t /*dstlen*/) {
    return memset(d, c, n);
}
static char* stub_strchr_chk(const char* s, int c, size_t /*slen*/) {
    return (char*)strchr(s, c);
}
static int stub___FD_SET_chk(int fd, void* set, size_t /*setsize*/) {
    if (set && fd >= 0 && fd < 1024) { ((uint32_t*)set)[fd/32] |= (1u << (fd%32)); }
    return 0;
}
static int stub___FD_ISSET_chk(int fd, const void* set, size_t /*setsize*/) {
    if (!set || fd < 0 || fd >= 1024) return 0;
    return (((const uint32_t*)set)[fd/32] >> (fd%32)) & 1;
}
// Process stubs — Switch has no fork/exec/wait
static int stub_fork()                              { return -1; }
static int stub_execve(const char*, char* const*, char* const*) { errno = ENOSYS; return -1; }
static int stub_waitpid(int, int*, int)             { errno = ECHILD; return -1; }
// Filesystem stubs missing from existing table
static int stub_symlink(const char*, const char*)   { errno = ENOSYS; return -1; }
static int stub_utimes(const char*, const void*)    { return 0; }
static char* stub_realpath(const char* p, char* out) {
    if (!out) {
        out = (char*)malloc(PATH_MAX);
        if (!out) return nullptr;
    }
    strncpy(out, p, PATH_MAX - 1); out[PATH_MAX-1] = '\0';
    return out;
}
static int stub_readlink(const char*, char* buf, size_t sz) {
    if (sz > 0 && buf) buf[0] = '\0';
    errno = EINVAL; return -1;
}
static int stub_chdir(const char* path) { return chdir(path); }
static int stub_isatty(int)             { return 0; }
// Network stubs
static int stub_setsockopt(int, int, int, const void*, unsigned) { errno = ENOTSUP; return -1; }
static int stub_accept(int, void*, void*)  { errno = ENOTSUP; return -1; }
static int stub_poll(void*, unsigned, int) { return 0; }
// User/group stubs
static int stub_setuid(unsigned) { return 0; }
static int stub_setgid(unsigned) { return 0; }
// popen/pclose stubs
static FILE* stub_popen(const char*, const char*) { return nullptr; }
static int   stub_pclose(FILE*)                   { return -1; }
// Terminal stubs
static int stub_tcgetattr(int, void*)         { errno = ENOTTY; return -1; }
static int stub_tcsetattr(int, int, const void*) { errno = ENOTTY; return -1; }
// malloc_usable_size — dlmalloc/newlib provides this
static size_t stub_malloc_usable_size(void* p) { return p ? malloc_usable_size(p) : 0; }
// Locale-variant char/string functions — ignore locale, call base version
static int stub_isdigit_l(int c, void*)   { return isdigit(c); }
static int stub_islower_l(int c, void*)   { return islower(c); }
static int stub_isupper_l(int c, void*)   { return isupper(c); }
static int stub_isxdigit_l(int c, void*)  { return isxdigit(c); }
static int stub_tolower_l(int c, void*)   { return tolower(c); }
static int stub_toupper_l(int c, void*)   { return toupper(c); }
static int stub_iswalpha_l(wint_t c, void*)   { return iswalpha(c); }
static int stub_iswblank_l(wint_t c, void*)   { return iswblank(c); }
static int stub_iswcntrl_l(wint_t c, void*)   { return iswcntrl(c); }
static int stub_iswdigit_l(wint_t c, void*)   { return iswdigit(c); }
static int stub_iswlower_l(wint_t c, void*)   { return iswlower(c); }
static int stub_iswprint_l(wint_t c, void*)   { return iswprint(c); }
static int stub_iswpunct_l(wint_t c, void*)   { return iswpunct(c); }
static int stub_iswspace_l(wint_t c, void*)   { return iswspace(c); }
static int stub_iswupper_l(wint_t c, void*)   { return iswupper(c); }
static int stub_iswxdigit_l(wint_t c, void*)  { return iswxdigit(c); }
static wint_t stub_towlower_l(wint_t c, void*) { return towlower(c); }
static wint_t stub_towupper_l(wint_t c, void*) { return towupper(c); }
static int stub_strcoll_l(const char* a, const char* b, void*) { return strcoll(a, b); }
static size_t stub_strxfrm_l(char* d, const char* s, size_t n, void*) { return strxfrm(d, s, n); }
static size_t stub_strftime_l(char* s, size_t m, const char* f, const struct tm* t, void*) {
    return strftime(s, m, f, t);
}
static int stub_wcscoll_l(const wchar_t* a, const wchar_t* b, void*) { return wcscoll(a, b); }
static size_t stub_wcsxfrm_l(wchar_t* d, const wchar_t* s, size_t n, void*) {
    return wcsxfrm(d, s, n);
}
// Math: forward to newlib (these exist but may be missing from our list)
static double stub_acosh(double x)  { return acosh(x); }
static double stub_asinh(double x)  { return asinh(x); }
static double stub_atanh(double x)  { return atanh(x); }
static double stub_log1p(double x)  { return log1p(x); }
static double stub_expm1(double x)  { return expm1(x); }
static double stub_difftime(time_t a, time_t b) { return difftime(a, b); }
// fesetround — forward to newlib
static int stub_fesetround(int r) { return fesetround(r); }
// strptime — newlib stub (may not exist in devkitA64 newlib)
static char* stub_strptime(const char*, const char*, struct tm*) { return nullptr; }
// clearerr / fileno / fdopen
static void  stub_clearerr(FILE* f)              { clearerr(f); }
static int   stub_fileno(FILE* f)                { return (f) ? (int)(size_t)f : -1; }
static FILE* stub_fdopen(int fd, const char* m)  { (void)fd; (void)m; return nullptr; }
// tmpfile — forward to newlib
static FILE* stub_tmpfile()                      { return tmpfile(); }

extern void compatLog(const char* msg);
extern void compatLogFmt(const char* fmt, ...);
extern void compatLogFlush();
extern void elfDescribePc(uint64_t pc, char* buf, size_t sz);

// Game-initiated termination is otherwise invisible (process just returns to
// the Home menu with nothing in the log) — record it, plus the caller's
// return address so the log names the code path that pulled the trigger.
static void logTermCaller(const char* what, void* ret_addr) {
    char where[256];
    elfDescribePc((uint64_t)ret_addr, where, sizeof(where));
    compatLogFmt("%s from %s", what, where);
    compatLogFlush();
}

// Walk the AArch64 frame-pointer chain ([x29] = caller fp, [x29+8] = lr) and
// symbolize every return address. NDK arm64 builds keep frame pointers, so
// this names the whole game call path that led to abort/exit. Each line is
// flushed as it's written — if the walk hits a bogus fp and faults, everything
// up to that frame is already on disk (and we were dying anyway).
static void logBacktrace(void* fp) {
    struct Frame { Frame* fp; void* lr; };
    Frame* f = (Frame*)fp;
    for (int i = 0; i < 24 && f; i++) {
        if (((uintptr_t)f & 0xF) != 0) { compatLogFmt("  bt[%d]: fp misaligned — stop", i); break; }
        void* lr = f->lr;
        if (!lr) break;
        char where[256];
        elfDescribePc((uint64_t)lr, where, sizeof(where));
        compatLogFmt("  bt[%d]: %s", i, where);
        compatLogFlush();
        Frame* next = f->fp;
        if (next <= f) break;   // frames must strictly ascend the stack
        f = next;
    }
    compatLogFlush();
}
static void sh_exit(int code) {
    compatLogFmt("game called exit(%d)", code);
    logTermCaller("exit called", __builtin_return_address(0));
    logBacktrace(__builtin_frame_address(0));
    exit(code);
}
static void sh_abort() {
    startupdiag::recordGuestAbort(__builtin_return_address(0));
    compatLog("game called abort()");
    logTermCaller("abort called", __builtin_return_address(0));
    logBacktrace(__builtin_frame_address(0));
    abort();
}
static void sh_exit_raw(int code) {
    compatLogFmt("game called _exit(%d)", code);
    logTermCaller("_exit called", __builtin_return_address(0));
    exit(code);
}

// ─── Guarded free/realloc ─────────────────────────────────────────────────────
// Build 60 forensics: the game free()d a pointer into our NRO's RX segment
// (a JNI string constant), and newlib's _free_r faulted writing a free-list
// link into read-only memory. Android's allocator tolerates some of this and
// ART hands out heap copies, so be equally forgiving: only pass real heap
// pointers to the allocator, and log (symbolized, rate-limited) who tried.
// The heap is one contiguous region that only ever grows, so its extent is
// worth caching: the validation below needs half a dozen range checks per
// free, and an svcQueryMemory apiece would put a syscall storm in the
// allocator's hot path.
static uintptr_t g_heap_lo = 0, g_heap_hi = 0;

static bool memIsHeap(const void* p) {
    uintptr_t a = (uintptr_t)p;
    if (a >= g_heap_lo && a < g_heap_hi) return true;
    MemoryInfo mi = {};
    u32 pageinfo = 0;
    if (R_FAILED(svcQueryMemory(&mi, &pageinfo, (u64)p))) return false;
    if (mi.type != MemType_Heap) return false;
    g_heap_lo = (uintptr_t)mi.addr;
    g_heap_hi = (uintptr_t)mi.addr + mi.size;
    return true;
}

// newlib's malloc_chunk on aarch64. The mem pointer callers hold is chunk+16,
// so the size field sits at p-8, and fd/bk — the pointers the consolidation
// code stores *through* — are at chunk+16 and chunk+24.
struct NlChunk {
    size_t  prev_size;
    size_t  size;
    NlChunk* fd;
    NlChunk* bk;
};
static const size_t NL_PREV_INUSE = 1;
static inline size_t nlSize(const NlChunk* c) { return c->size & ~(size_t)7; }

static bool nlChunkSane(const NlChunk* c) {
    if (!c || ((uintptr_t)c & 15) != 0) return false;
    if (!memIsHeap(c) || !memIsHeap((const char*)c + 16)) return false;
    size_t sz = nlSize(c);
    if (sz < 32 || (sz & 15) != 0) return false;             // MINSIZE, 16-aligned
    if (!memIsHeap((const char*)c + sz)) return false;
    return true;
}

// True if handing p to _free_r would make it walk into something that is not a
// chunk. This is the fault Brain It On hits 155 times: free() decides to
// consolidate with a neighbour, reads that neighbour's fd, and stores through
// it — but the neighbour was never a chunk, so fd is zero and the store lands
// on address 0x18. Predicting the consolidation is the only way to catch it,
// because the pointer being freed is itself perfectly valid.
//
// fd/bk are only tested for null, deliberately. The head of a bin lives in
// newlib's static arena rather than the heap, so a legitimate fd can point
// outside it — anything stricter would reject good frees and leak.
extern "C" void* __malloc_av_[];
static bool freeWouldCorrupt(void* p) {
    NlChunk* c = (NlChunk*)((char*)p - 16);
    if (!nlChunkSane(c)) return true;

    // Forward: newlib merges with the next chunk when the chunk after *that*
    // reports its predecessor as free.
    NlChunk* next = (NlChunk*)((char*)c + nlSize(c));
    // newlib merges directly into its wilderness chunk. There is no chunk
    // after it and the wilderness has no bin links.
    if (next != __malloc_av_[2]) {
        if (!nlChunkSane(next)) return true;
        NlChunk* after = (NlChunk*)((char*)next + nlSize(next));
        if (memIsHeap(after) && !(after->size & NL_PREV_INUSE) && (!next->fd || !next->bk)) return true;
    }

    // Backward: the same one chunk earlier, reached through prev_size.
    if (!(c->size & NL_PREV_INUSE)) {
        if (c->prev_size < 32 || (c->prev_size & 15) != 0) return true;
        NlChunk* prev = (NlChunk*)((char*)c - c->prev_size);
        if (!nlChunkSane(prev)) return true;
        if (!prev->fd || !prev->bk) return true;
    }
    return false;
}
// A pointer that is in the heap page range (memIsHeap) can still be something
// newlib never handed out: an interior pointer into a larger chunk, a slice out
// of a memalign'd block, or a sub-allocation from a foreign allocator (il2cpp /
// libgpg define their own operator new). Passing any of those to _free_r walks a
// bogus chunk header and corrupts the free-list, which then faults on a *later*
// free (observed: 155 Unity ctors crashing in _free_r+0x78's list insert on the
// 1.6.234 Brain It On! build). newlib on aarch64 always returns pointers aligned
// to MALLOC_ALIGNMENT (16) with a usable size that fits the heap, so anything
// failing those cheap, zero-false-positive checks is provably not a real chunk —
// leak it rather than corrupt the arena.
static bool looksLikeNewlibChunk(void* p) {
    if (((uintptr_t)p & 0xF) != 0) return false;          // newlib pointers are 16-aligned
    // The top and neighbouring bin links can change on another worker.
    struct ArenaLock { ArenaLock(){__malloc_lock(nullptr);} ~ArenaLock(){__malloc_unlock(nullptr);} } lock;
    size_t us = malloc_usable_size(p);                     // reads header; in-heap so fault-safe
    if (us == 0 || us > (256u * 1024u * 1024u)) return false;
    // usable_size only reads p-8, so a foreign pointer whose preceding bytes
    // happen to look like a plausible size sails through. Walk the chunk graph
    // and check the consolidation newlib would actually perform.
    if (freeWouldCorrupt(p)) return false;
    return true;
}
// Counted so the fault report can say whether the game's frees reach us at
// all. Zero SKIP lines is ambiguous on its own: it means either every pointer
// passed validation, or nothing ever came through here.
volatile unsigned long g_sh_free_calls = 0;
volatile unsigned long g_sh_malloc_calls = 0;
volatile unsigned long g_sh_calloc_calls = 0;
volatile unsigned long g_sh_realloc_calls = 0;
unsigned long shimFreeCallCount(void) { return g_sh_free_calls; }
void shimAllocCounts(unsigned long* m, unsigned long* c, unsigned long* r, unsigned long* f) {
    if (m) *m = g_sh_malloc_calls;
    if (c) *c = g_sh_calloc_calls;
    if (r) *r = g_sh_realloc_calls;
    if (f) *f = g_sh_free_calls;
}

// malloc and calloc were pointing straight at newlib, so nothing counted them.
// Knowing how many allocations the game makes against how many frees reach us
// is the difference between "the game barely allocates through libc" and "it
// allocates through libc and frees through something else entirely" — and only
// the second explains a fault in _free_r with our free shim barely called.
// Check the arena immediately before delegating.
//
// Sampling av->top every 20ms never caught anything, and the reason is
// structural: sysmalloc sets av->top to the NEW top before freeing the old
// one, so by the time anything else can look, the pointer is valid again. The
// bad value is old_top, a local, read from av->top at the instant the game
// called malloc. This is that instant — the last point we control before
// newlib reads it.
static void arenaGate(const char* who) {
    static int reported = 0;
    if (reported >= 3) return;
    char why[400];
    if (shimHeapCheckFast(why, sizeof(why))) return;
    reported++;
    compatLogFmt("ARENA: bad on entry to %s during %s ctor[%d] — %s",
                 who, elfCurrentModule(), elfCurrentCtor(), why);
}

static inline void playerRequest(size_t bytes){
    if(nxperf::player){++nxperf::traffic.allocs;nxperf::traffic.requested+=bytes;}
}
static void* sh_malloc(size_t n) { playerRequest(n);g_sh_malloc_calls++; arenaGate("malloc"); return malloc(n); }
static void* sh_calloc(size_t a, size_t b) { playerRequest(a && b>SIZE_MAX/a?0:a*b);g_sh_calloc_calls++; arenaGate("calloc"); return calloc(a, b); }

// ─── Heap integrity walk ────────────────────────────────────────────────────
// The arena is corrupt before anything faults: _malloc_r calls _free_r
// internally, so the constructors that "fail" are simply the first ones to
// allocate after the damage, and the render thread wedges for the same reason
// when SDL_ttf allocates. Constructor 117 is the first to fault in every run,
// which means something in the 116 before it does the damage — but nothing
// logs, so which one is unknown.
//
// Chunks are contiguous, so walking forward from a block allocated before any
// game code ran covers everything allocated since. This reports where the
// chain first stops making sense, and the caller can run it between
// constructors to name the one that broke it.
extern "C" void* _sbrk_r(struct _reent*, ptrdiff_t);   // current break = arena end

// newlib's malloc arena. It lives in our .bss, not in the heap — which is why
// a dozen clean heap walks meant nothing. av_[2] is the top chunk pointer, and
// sysmalloc frees chunk2mem(top) when it extends the arena; that is precisely
// the call that faults, with top pointing 375MB past the break at memory that
// was never a chunk. Watching this one pointer catches the moment it goes bad.
extern "C" void*  __malloc_av_[];
extern "C" char*  __malloc_sbrk_base;
extern "C" size_t __malloc_max_sbrked_mem;

// The end of what newlib has actually taken from the system.
//
// _sbrk_r(_REENT, 0) is not usable for this: the walk and the extent report
// call it identically and disagree — the walk covered 68000 chunks and claimed
// to reach the break while the report put the break 4KB above the base, and
// 68000 chunks do not fit in 4KB. newlib's own accounting does not have that
// problem, and it is the number the allocator itself works from.
static uintptr_t arenaEnd(void) {
    return (uintptr_t)__malloc_sbrk_base + (uintptr_t)__malloc_max_sbrked_mem;
}

static void*  g_heap_anchor = nullptr;

// One-word description of where an address lives, for fault reports. Naming
// the region turns "x6 is some number" into "free() was called on something
// that was never heap".
const char* shimAddrRegion(uint64_t a) {
    if (!a) return "null";
    MemoryInfo mi = {}; u32 pi = 0;
    if (R_FAILED(svcQueryMemory(&mi, &pi, a))) return "unmapped";
    switch (mi.type) {
        case MemType_Heap:              return "heap";
        case MemType_CodeStatic:
        case MemType_CodeMutable:       return "code";
        // The game's modules are mapped with svcMapProcessCodeMemory, so a
        // chunk pointer landing here means free() was handed something out of
        // the game's own image rather than an allocation.
        case MemType_ModuleCodeStatic:
        case MemType_ModuleCodeMutable: return "game-module";
        case MemType_MappedMemory:
        case MemType_WeirdMappedMem:    return "mapped";
        case MemType_ThreadLocal:       return "tls";
        case MemType_Unmapped:          return "unmapped";
        default:                        return "other";
    }
}

void shimHeapAnchor(void) {
    if (!g_heap_anchor) g_heap_anchor = malloc(64);
}

// Coverage of the last walk. A clean result means nothing unless it is known
// how much ground was covered — twice now I have reported "the heap is clean"
// when the walk had stopped after a few hundred chunks and never looked at the
// rest.
static int         g_walk_steps  = 0;
static const char* g_walk_stop   = "not run";

// Heap extent and how much of it is left. The block _free_r faults on is a
// zero-size chunk at a 256MB-aligned address, which is what the top of the
// arena looks like when the break has run into the end of the region — so
// whether that address IS the end is the difference between "the game
// corrupted the heap" and "the game ran out of it".
void shimHeapExtent(uint64_t* lo, uint64_t* hi, uint64_t* brk) {
    if (!g_heap_lo) { MemoryInfo mi = {}; u32 pi = 0;
                      if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)&g_heap_lo)))
                          { } }
    // Force the cache to populate off a known heap pointer.
    if (!g_heap_lo && g_heap_anchor) memIsHeap(g_heap_anchor);
    if (lo)  *lo  = g_heap_lo;
    if (hi)  *hi  = g_heap_hi;
    if (brk) *brk = (uint64_t)arenaEnd();
}

void shimHeapWalkStats(int* steps, const char** stop) {
    if (steps) *steps = g_walk_steps;
    if (stop)  *stop  = g_walk_stop;
}

// Arena head only — no walking. Cheap enough to run fifty times a second,
// which is what turns "one of these constructors" into "this one".
bool shimHeapCheckFast(char* why, size_t whysz) {
    const uintptr_t base = (uintptr_t)__malloc_sbrk_base;
    if (!base) return true;
    const uintptr_t end = arenaEnd();
    const uintptr_t top = (uintptr_t)__malloc_av_[2];
    if (!top) { snprintf(why, whysz, "av->top is null"); return false; }
    if (top < base || top >= end) {
        snprintf(why, whysz, "av->top=%p outside [%p,%p)",
                 (void*)top, (void*)base, (void*)end);
        return false;
    }
    const size_t tsz = nlSize((const NlChunk*)top);
    if (tsz == 0) {
        snprintf(why, whysz, "av->top=%p has size 0 (points at zeroed memory)",
                 (void*)top);
        return false;
    }
    if (top + tsz > end + 0x1000) {
        snprintf(why, whysz, "av->top=%p size %zu runs past arena end %p",
                 (void*)top, tsz, (void*)end);
        return false;
    }
    return true;
}

bool shimHeapCheck(char* why, size_t whysz) {
    if (!g_heap_anchor) return true;

    // sbrk(0) is the true end of the arena. The previous version stopped at the
    // first zero-size chunk, which it reached after 612 steps every run — so it
    // examined a fraction of the heap and reported the rest clean without ever
    // looking at it. That is why the corruption below went unseen: it sits past
    // that point.
    const uintptr_t arena_end = arenaEnd();
    g_walk_steps = 0;
    g_walk_stop  = "completed";

    // Check the arena before the heap. The top chunk must sit between the
    // base sbrk handed out and the current break; anything else means the
    // allocator's own state has been overwritten, and no amount of walking
    // chunks would ever show it.
    {
        const uintptr_t top  = (uintptr_t)__malloc_av_[2];
        const uintptr_t base = (uintptr_t)__malloc_sbrk_base;
        if (base && top && (top < base || top >= arena_end)) {
            snprintf(why, whysz,
                     "malloc arena top=%p is outside [%p, %p) — newlib's av_ "
                     "has been overwritten (av_ at %p)",
                     (void*)top, (void*)base, (void*)arena_end,
                     (void*)__malloc_av_);
            g_walk_stop = "arena top invalid";
            return false;
        }
        // Being in range is not enough, and that is exactly why this check has
        // never fired. At the fault, top IS in range — 355MB into a 512MB
        // arena — it just points at memory that is entirely zero. sysmalloc
        // then frees chunk2mem(top), reads a null forward pointer out of those
        // zeros, and stores through it.
        //
        // A real top chunk has a size, and that size reaches the end of the
        // arena: it is by definition the last chunk. Checking the size is what
        // catches "top points at nothing", which is the actual failure.
        if (base && top) {
            const NlChunk* tc  = (const NlChunk*)top;
            const size_t   tsz = nlSize(tc);
            if (tsz == 0) {
                snprintf(why, whysz,
                         "malloc arena top=%p has size 0 — it points at zeroed "
                         "memory, so the next allocation will free a chunk that "
                         "is not there (av_ at %p, arena ends %p)",
                         (void*)top, (void*)__malloc_av_, (void*)arena_end);
                g_walk_stop = "arena top has no size";
                return false;
            }
            if (top + tsz > arena_end + 0x1000) {
                snprintf(why, whysz,
                         "malloc arena top=%p size %zu runs past the arena end "
                         "%p (av_ at %p)",
                         (void*)top, tsz, (void*)arena_end, (void*)__malloc_av_);
                g_walk_stop = "arena top oversized";
                return false;
            }
        }
    }
    // A break of 0 or -1 would make every bound below trivially true and turn
    // the whole walk into an immediate "clean" — say so rather than pretend.
    if (arena_end < 0x1000) { g_walk_stop = "no arena accounting"; return true; }

    // Start where newlib actually started: __malloc_sbrk_base is the first
    // address it took from the system, so it is the arena base by definition.
    //
    // The previous version scanned upward from the heap *region* base for
    // something that looked like a chunk, and duly found one — the region base
    // holds libnx's own data, whose first two words are pointers that happened
    // to pass a size check. Everything after that was a misread, which is where
    // the "prev_size 0 != prev size 4096" report came from.
    const NlChunk* c = (const NlChunk*)__malloc_sbrk_base;
    if (!__malloc_sbrk_base) { g_walk_stop = "no arena base"; return true; }

    size_t prev_sz = 0;
    const NlChunk* prev_c = nullptr;
    for (int i = 0; i < 400000; i++) {
        g_walk_steps = i;
        if (!memIsHeap(c)) { g_walk_stop = "left the heap region"; return true; }
        if ((uintptr_t)c + 32 > arena_end) { g_walk_stop = "reached the break"; return true; }
        size_t sz = nlSize(c);

        // The invariant the fault actually violates. When PREV_INUSE is clear
        // the previous chunk is free, and prev_size must equal its size —
        // that pair is the boundary tag. _free_r trusts it to walk backwards,
        // so a mismatch is precisely what sends it into untouched memory with a
        // null forward pointer, which is the fault we keep seeing.
        if (i > 0 && !(c->size & NL_PREV_INUSE) && c->prev_size != prev_sz) {
            // Dump the overrun block's contents. The chain advanced correctly
            // to get here, so this is a real boundary and these bytes are what
            // the writer left behind — a string, a struct, a repeated pattern:
            // whatever it is will identify the owner far faster than tracing
            // allocations backwards would.
            char hex[3 * 48 + 1] = {}, asc[48 + 1] = {};
            const unsigned char* d = (const unsigned char*)prev_c + 16;
            size_t n = prev_sz > 16 ? prev_sz - 16 : 0;
            if (n > 40) n = 40;
            for (size_t j = 0; j < n; j++) {
                snprintf(hex + j * 3, 4, "%02x ", d[j]);
                asc[j] = (d[j] >= 32 && d[j] < 127) ? (char)d[j] : '.';
            }
            snprintf(why, whysz,
                     "chunk %p (step %d): PREV_INUSE clear but prev_size %llu != "
                     "prev size %zu | prev %p data: %s| %s",
                     (const void*)c, i, (unsigned long long)c->prev_size, prev_sz,
                     (const void*)prev_c, hex, asc);
            return false;
        }
        const NlChunk* this_prev_c  = prev_c;
        const size_t   this_prev_sz = prev_sz;
        (void)this_prev_sz;
        prev_c  = c;
        prev_sz = sz;
        // Size zero is the end of the arena, not damage. memIsHeap answers for
        // the whole reserved heap region, but newlib has only sbrk'd part of
        // it — walk past the top chunk and the rest is mapped, readable and
        // entirely zero. Real damage shows up as a garbage non-zero size, so
        // this stops the walk rather than reporting it. (The previous run
        // reported exactly this at the same address and step in two different
        // modules, which is what a fixed arena boundary looks like and what
        // corruption does not.)
        if (sz == 0) {
            snprintf(why, whysz, "chunk %p has size 0 below the break (step %d)",
                     (const void*)c, i);
            return false;
        }
        if (sz < 32 || (sz & 15) != 0) {
            snprintf(why, whysz, "chunk %p has bad size %zu (step %d)", (const void*)c, sz, i);
            return false;
        }
        const NlChunk* next = (const NlChunk*)((const char*)c + sz);
        if (next <= c) {
            snprintf(why, whysz, "chunk %p does not advance (step %d)", (const void*)c, i);
            return false;
        }
        if (!memIsHeap(next)) return true;          // reached the top

        // The size chain being intact is not the same as the heap being
        // healthy, which is what the last run showed: it walked cleanly right
        // up to the constructor that faulted. The value that faults is a bin
        // pointer, and those live in the *body* of a free chunk, not in the
        // chain — so a write into freed memory zeroes them while leaving every
        // size perfectly valid.
        //
        // A chunk is free when the following chunk says its predecessor is not
        // in use. Any such chunk is on a bin, so its fd and bk are non-null by
        // construction; a null one is precisely the state that kills _free_r
        // at the unlink.
        // The top chunk belongs to no bin, so its fd and bk are whatever was
        // last there — reading them as bin pointers is what produced four
        // "corruption" reports in a row, including one at the first constructor
        // of the first module, before any game code had run. av_[2] names it
        // exactly, so skip it by identity rather than by heuristic.
        if (c == (const NlChunk*)__malloc_av_[2]) { c = next; continue; }

        if (!(next->size & NL_PREV_INUSE)) {
            if (!c->fd || !c->bk) {
                // Report the neighbours too. Once one size is misread every
                // later "chunk" is user data reinterpreted as a header, and
                // fd/bk full of small integers is exactly what that looks
                // like — so a plausible predecessor means real corruption and
                // an implausible one means the walk lost sync earlier.
                g_walk_stop = "null bin pointers";
                snprintf(why, whysz,
                         "free chunk %p (size %zu) fd=%p bk=%p at step %d; "
                         "prev %p size %zu",
                         (const void*)c, sz, (const void*)c->fd, (const void*)c->bk,
                         i, (const void*)this_prev_c, this_prev_sz);
                return false;
            }
        }
        c = next;
    }
    g_walk_stop = "hit the step limit";
    return true;
}

static void sh_free(void* p) {
    if (!p) return;
    if(nxperf::player)++nxperf::traffic.frees;
    g_sh_free_calls++;
    arenaGate("free");
    if (!memIsHeap(p)) {
        static int warned = 0;
        if (warned < 20) {
            warned++;
            char where[256];
            elfDescribePc((uint64_t)__builtin_return_address(0), where, sizeof(where));
            compatLogFmt("free: SKIP non-heap ptr %p from %s", p, where);
        }
        return;
    }
    if (!looksLikeNewlibChunk(p)) {
        static int badc = 0;
        if (badc < 40) {
            badc++;
            char where[256];
            elfDescribePc((uint64_t)__builtin_return_address(0), where, sizeof(where));
            const uint64_t* h = (const uint64_t*)p;
            compatLogFmt("free: SKIP bad-chunk ptr %p align=%u usable=%zu hdr[-16]=0x%llx hdr[-8]=0x%llx from %s",
                         p, (unsigned)((uintptr_t)p & 0xF), malloc_usable_size(p),
                         (unsigned long long)h[-2], (unsigned long long)h[-1], where);
        }
        return;  // leak, but do not corrupt the newlib free-list
    }
    free(p);
}
static void* sh_realloc(void* p, size_t n) {
    playerRequest(n);g_sh_realloc_calls++;
    arenaGate("realloc");
    if (p && (!memIsHeap(p) || !looksLikeNewlibChunk(p))) {
        compatLogFmt("realloc rejected unowned ptr %p size=%zu", p, n);
        errno = ENOMEM;
        return nullptr;
    }
    return realloc(p, n);
}

// ─── /dev/urandom virtual fd ─────────────────────────────────────────────────
// libc++'s std::random_device ctor opens /dev/urandom — through bionic's
// fortified __open_2, so no logged shim showed the failure. The path doesn't
// exist on Switch, the ctor got -1, and __throw_system_error → abort() killed
// the game ~170s in (confirmed by backtrace, build 54 log). Serve the open on
// a magic fd backed by the Switch CSRNG instead.
static const int URANDOM_FD = 0x55AA;
static int devUrandomOpen(const char* p) {
    if (p && (strcmp(p, "/dev/urandom") == 0 || strcmp(p, "/dev/random") == 0)) {
        compatLogFmt("open %s → CSRNG virtual fd", p);
        return URANDOM_FD;
    }
    return -1;
}
static ssize_t sh_read(int fd, void* b, size_t n) {
    if (fd == URANDOM_FD) { if (b && n) randomGet(b, n); return (ssize_t)n; }
    return read(fd, b, n);
}
static int sh_close(int fd) {
    if (fd == URANDOM_FD) return 0;
    if(loopback::reserved(fd)){
        compatLogFmt("LOCAL blocked guest close listener fd=%d",fd);
        errno=EBADF;return -1;
    }
    nxForgetFile(fd);return close(fd);
}

// write() routed through the log for stdout/stderr — libc++abi terminate
// messages ("terminating with uncaught exception of type ...") land on fd 2.
static ssize_t sh_write(int fd, const void* buf, size_t n) {
    if ((fd == 1 || fd == 2) && buf && n > 0) {
        char tmp[512];
        size_t c = n < sizeof(tmp) - 1 ? n : sizeof(tmp) - 1;
        memcpy(tmp, buf, c);
        tmp[c] = '\0';
        while (c > 0 && (tmp[c - 1] == '\n' || tmp[c - 1] == '\r')) tmp[--c] = '\0';
        if (c > 0) compatLogFmt("game %s: %s", fd == 2 ? "stderr" : "stdout", tmp);
        return (ssize_t)n;
    }
    return write(fd, buf, n);
}

// ─── Expansion files ─────────────────────────────────────────────────────────
// Where this game's OBBs were installed, and which package they belong to. A
// game that hardcodes /sdcard/Android/obb/<pkg>/main.<ver>.<pkg>.obb — plenty
// do, rather than calling getObbDir() — would otherwise open nothing and
// report its own data as missing.
static std::string g_obb_dir;
static std::string g_obb_pkg;
void compatSetObbDir(const char* dir, const char* pkg) {
    g_obb_dir = dir ? dir : "";
    g_obb_pkg = pkg ? pkg : "";
}
// Returns the rewritten path, or an empty string to leave the call alone.
static std::string obbRemap(const char* path) {
    if (!path || g_obb_dir.empty()) return "";
    return obb::remapPath(path, g_obb_pkg, g_obb_dir);
}

// fopen wrapper — logs failed opens so we can see what paths game code requests
static FILE* stub_fopen(const char* path, const char* mode) {
    // No Linux CPU sysfs on Horizon. Avoid synchronous SD probes per frame.
    if(path && !strncmp(path,"/sys/devices/system/cpu/",24) &&
       strcmp(path+24,"online") && strcmp(path+24,"possible") && strcmp(path+24,"present")){
        errno=ENOENT;return nullptr;
    }
    std::string local=mode && mode[0]=='r' && !strchr(mode,'+') ? guestfs::readPath(path) : guestfs::path(path);
    if(path)path=local.c_str();
    if (std::string mapped = obbRemap(path); !mapped.empty()) {
        FILE* mf = fopen(mapped.c_str(), mode);
        compatLogFmt("obb: fopen %s -> %s (%s)", path, mapped.c_str(),
                     mf ? "ok" : "still not there");
        if (mf) { nxTrackFile(fileno(mf),mapped.c_str());setvbuf(mf, nullptr, _IOFBF, 64 * 1024); return mf; }
        // Fall through: if the remap missed, the original path deserves its own
        // failure line rather than being swallowed by ours.
    }
    FILE* f = fopen(path, mode);
    if(f && mode && (mode[0]!='r' || strchr(mode,'+')))guestfs::invalidateOcto(local);
    if (!f) {
        const int saved=errno;
        static std::atomic<unsigned> probes[2]{};
        int probe=-1;
        if(path && !strcmp(path,"/sys/devices/system/cpu/cpu0/cpu_capacity"))probe=0;
        if(path && !strcmp(path,"/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"))probe=1;
        unsigned count=probe<0 ? 1 : probes[probe].fetch_add(1,std::memory_order_relaxed)+1;
        if(count && !(count&(count-1)))
            compatLogFmt("fopen FAIL: %s (mode=%s errno=%d count=%u)",path?path:"?",mode?mode:"?",saved,count);
        errno=saved;
        return f;
    }
    // Default newlib stdio buffer is small (~1KB), so reading a single
    // texture PNG off the SD card means dozens of small reads — each one a
    // real IPC round-trip to the FS sysmodule, not free like a page-cached
    // read on real Android. A 64KB buffer collapses that into a handful of
    // syscalls for the sequential top-to-bottom access pattern decoders use
    // (libpng, asset parsers, ...). NULL buf: newlib allocates/frees it
    // itself, tied to the FILE*'s own lifetime, so no leak on fclose.
    // The APK is the exception: the game seeks around inside it constantly, and
    // a large stdio buffer makes that worse rather than better — every seek
    // throws away read-ahead that was just paid for, turning a small asset read
    // into hundreds of KB of card traffic. It gets the block cache instead.
    guestfs::traceCacheOpen(path);
    nxTrackFile(fileno(f),path);
    if (apkcache::adopt(f, path)) {
        setvbuf(f, nullptr, _IOFBF, 16 * 1024);
        compatLogFmt("apkcache: caching reads from %s", path);
        return f;
    }
    setvbuf(f, nullptr, _IOFBF, 64 * 1024);
    return f;
}
// ─── Cached APK stream ───────────────────────────────────────────────────────
// cocos2d-x reads the game's assets straight out of the .apk it was handed, and
// minizip's access pattern — thousands of tiny reads plus a fresh walk of the
// zip's central directory for every asset — is the worst case for an SD card,
// where each read is an IPC round trip rather than a page-cache hit. These
// route a cached stream through compat/apkcache.h and leave every other file
// exactly as it was.
static size_t sh_fread(void* p, size_t sz, size_t n, FILE* f) {
    if (apkcache::owns(f)) return apkcache::read(f, p, sz, n);
    return fread(p, sz, n, f);
}
static int sh_fseek(FILE* f, long off, int whence) {
    if (apkcache::owns(f)) return apkcache::seek(f, (int64_t)off, whence);
    return fseek(f, off, whence);
}
static long sh_ftell(FILE* f) {
    if (apkcache::owns(f)) return (long)apkcache::tell(f);
    return ftell(f);
}
static int sh_fgetc(FILE* f) {
    if (apkcache::owns(f)) return apkcache::getc(f);
    return fgetc(f);
}
static int sh_feof(FILE* f) {
    if (apkcache::owns(f)) return apkcache::eof(f);
    return feof(f);
}
static void sh_rewind(FILE* f) {
    if (apkcache::owns(f)) { apkcache::seek(f, 0, SEEK_SET); return; }
    rewind(f);
}
static int sh_fclose(FILE* f) {
    if(f)nxForgetFile(fileno(f));
    apkcache::close(f);   // no-op unless this stream was cached
    return fclose(f);
}

// open() wrapper — logs every call so we can trace early constructor I/O
static int stub_open(const char* path,int flags,...) {
    std::string local=(flags & (3|0x40)) ? guestfs::path(path) : guestfs::readPath(path);
    if(path)path=local.c_str();
    if(!path){errno=22;return -1;}
    int special=devUrandomOpen(path);if(special>=0)return special;
    int host=(flags&3) | (flags&0x40?O_CREAT:0) | (flags&0x80?O_EXCL:0)
        | (flags&0x200?O_TRUNC:0) | (flags&0x400?O_APPEND:0) | (flags&0x800?O_NONBLOCK:0);
    int mode=0666;
    if(flags&0x40){va_list args;va_start(args,flags);mode=va_arg(args,int);va_end(args);}
    auto mapped=obbRemap(path);const char* actual=mapped.empty()?path:mapped.c_str();
    const auto tOpen=nxperf::player?armGetSystemTick():0;
    int fd=open(actual,host,guestfs::creationMode(mode));
    if(tOpen)nxperf::local.opens.add(armGetSystemTick()-tOpen);
    if(fd<0)compatLogFmt("open FAIL %s errno=%d",actual,errno);
    else {
        if(flags & (3|0x40|0x200|0x400))guestfs::invalidateOcto(local);
        guestfs::traceCacheOpen(actual);
        nxTrackFile(fd,actual);
        if(strstr(actual,"global-metadata.dat"))compatLogFmt("IL2CPP metadata open %s flags=%x fd=%d",actual,flags,fd);
    }
    return fd;
}

// ─── __android_log_print (liblog) ────────────────────────────────────────────
// This turned out to be THE dominant stutter source during actual gameplay,
// not anything overlay/rendering related: games call this constantly (touch
// state, pedal values, per-frame telemetry), each call's message differs
// slightly (an embedded changing number), so compatLog's exact-match dedup
// never collapses them — every single call was a distinct message hitting a
// REAL SD-card fflush via the normal compatLog path. That's a steady stream
// of disk writes throughout gameplay. Time-throttle instead of dropping
// entirely: still useful for diagnostics, just capped to 2/sec regardless of
// how often the game actually calls this.
static bool androidLogThrottleOk(const char* tag) {
    static std::atomic<unsigned> bootLines{0};
    if (tag && !strcmp(tag,"Unity") && bootLines.load(std::memory_order_relaxed)<256
        && bootLines.fetch_add(1,std::memory_order_relaxed)<256) return true;
    static std::atomic<uint64_t> s_lastTick{0};
    uint64_t now = armGetSystemTick();
    uint64_t elapsedMs = (now - s_lastTick) * 1000 / armGetSystemTickFreq();
    if (elapsedMs < 500) return false;
    s_lastTick = now;
    return true;
}
static int android_log_print(int priority, const char* tag, const char* fmt, ...) {
    char buf[512];
    va_list va;
    va_start(va, fmt);
    vsnprintf(buf, sizeof(buf), fmt, va);
    va_end(va);
    if (priority>=5 || androidLogThrottleOk(tag)) compatLogFmt("[%s] %s", tag ? tag : "?", buf);
    return (int)strlen(buf);
}
static int android_log_write(int priority, const char* tag, const char* msg) {
    if (priority>=5 || androidLogThrottleOk(tag)) compatLogFmt("[%s] %s", tag ? tag : "?", msg ? msg : "");
    return 0;
}
static int android_log_vprint(int priority, const char* tag, const char* fmt, va_list va) {
    char buf[512];
    vsnprintf(buf, sizeof(buf), fmt, va);
    if (priority>=5 || androidLogThrottleOk(tag)) compatLogFmt("[%s] %s", tag ? tag : "?", buf);
    return (int)strlen(buf);
}
static int android_log_buf_print(int, int, const char* tag, const char* fmt, ...) {
    va_list va; va_start(va, fmt);
    int r = android_log_vprint(0, tag, fmt, va);
    va_end(va); return r;
}

// ─── pthreads — REAL implementation over libnx/newlib primitives ─────────────
// The game's asset-loader thread is a persistent worker loop; running it
// synchronously (the old approach) froze the game on the HCR loading screen.
// Now pthread_create makes a real libnx thread, and the sync primitives are
// backed by newlib's recursive locks / condvars *embedded inside the game's
// own (larger) Bionic structs*:
//   Bionic pthread_mutex_t = 40 B  ⊇ _LOCK_RECURSIVE_T (8 B, zero-init valid)
//   Bionic pthread_cond_t  = 48 B  ⊇ _COND_T           (4 B, zero-init valid)
//   Bionic pthread_rwlock_t= 56 B  ⊇ _LOCK_RECURSIVE_T (writer-lock semantics)
// Recursive semantics everywhere: cocos2d-x uses std::recursive_mutex, and
// plain mutexes tolerate it.
// Bionic's PTHREAD_RECURSIVE/ERRORCHECK_MUTEX_INITIALIZER put the mutex type
// in bits 14-15 of the first word (0x8000 / 0x4000). To a libnx Mutex that
// looks like "locked by owner tag 0x8000" — sanitize before first use.
static _LOCK_RECURSIVE_T* bnxMutex(void* m) {
    _LOCK_RECURSIVE_T* rl = (_LOCK_RECURSIVE_T*)m;
    uint32_t v=__atomic_load_n(&rl->lock,__ATOMIC_ACQUIRE);
    // Competing first users must not clear a newly acquired Horizon lock.
    if ((v == 0x4000 || v == 0x8000 || v == 0xC000) &&
        __atomic_load_n(&rl->counter,__ATOMIC_RELAXED)==0)
        __atomic_compare_exchange_n(&rl->lock,&v,0,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    return rl;
}
// Condattr clock tag. Bionic pthread_condattr_t is an int; bit 31 records
// CLOCK_MONOTONIC for our cond emulation (Bionic's own encoding never sets it).
constexpr uint32_t kCondMonotonic = 1u << 31;
static inline int nxGuestAcquire(void* p,const char* operation,void* caller){
    auto* lock=bnxMutex(p);
    nxperf::acquire(!nxperf::comparison,
        [&]{return __libc_lock_try_acquire_recursive(lock);},
        [&]{
            startupdiag::Call waiting(operation,p,caller);
            const auto start=nxperf::player?armGetSystemTick():0;
            __libc_lock_acquire_recursive(lock);
            if(start)nxperf::local.locks.add(armGetSystemTick()-start);
        });
    return 0;
}
static int pt_mutex_init(void* m, const void*)  { memset(m, 0, 40); return 0; }
static int pt_mutex_lock(void* m)                {
    return nxGuestAcquire(m,"pthread_mutex_lock",__builtin_return_address(0)); }
static int pt_mutex_unlock(void* m)              { __libc_lock_release_recursive((_LOCK_RECURSIVE_T*)m); return 0; }
static int pt_mutex_trylock(void* m)             { return __libc_lock_try_acquire_recursive(bnxMutex(m)) ? 16 /*EBUSY*/ : 0; }
static int pt_mutex_destroy(void*)               { return 0; }

static int pt_cond_init(void* c, const void* attr)    {
    memset(c, 0, 48);
    // Mirror the condattr clock into spare bytes of the 48-byte Bionic cond
    // (newlib's _COND_T only occupies the first 4) so timedwait honors the
    // clock the guest asked for instead of always reading CLOCK_REALTIME.
    if (attr && (*(const uint32_t*)attr & kCondMonotonic))
        ((uint32_t*)c)[10] = kCondMonotonic;
    return 0;
}
static int pt_cond_signal(void* c)               { __libc_cond_signal((_COND_T*)c); return 0; }
static int pt_cond_broadcast(void* c)            { __libc_cond_broadcast((_COND_T*)c); return 0; }
static int pt_cond_wait(void* c, void* m) {
    startupdiag::Call tracing("pthread_cond_wait", c, __builtin_return_address(0));
    const auto startWait=nxperf::player?armGetSystemTick():0;
    const int rc=__libc_cond_wait_recursive((_COND_T*)c, bnxMutex(m), UINT64_MAX);
    if(startWait)nxperf::local.cond.add(armGetSystemTick()-startWait);
    return !rc ? 0 : rc==EBADF ? 22 : 5;
}
// Bionic timespec is ABSOLUTE; honor the clock recorded from the condattr
// (CLOCK_MONOTONIC by request, CLOCK_REALTIME otherwise).
static int pt_cond_timedwait(void* c, void* m, const struct timespec* abs) {
    startupdiag::Call tracing("pthread_cond_timedwait", c, __builtin_return_address(0));
    if(!abs || abs->tv_nsec<0 || abs->tv_nsec>=1000000000)return 22;
    timespec now{};
    if(guestfutex::readClock((((const uint32_t*)c)[10]&kCondMonotonic)?1:0,&now))return 5;
    const __int128 dt=(__int128(abs->tv_sec)-now.tv_sec)*1000000000 + abs->tv_nsec-now.tv_nsec;
    uint64_t delta_ns=dt<=0 ? 0 : dt>INT64_MAX ? INT64_MAX : uint64_t(dt);
    const auto startWait=nxperf::player?armGetSystemTick():0;
    int r=__libc_cond_wait_recursive((_COND_T*)c,bnxMutex(m),delta_ns);
    if(startWait)nxperf::local.cond.add(armGetSystemTick()-startWait);
    return !r ? 0 : r==ETIMEDOUT ? 110 : r==EBADF ? 22 : 5;
}
static int pt_cond_destroy(void*)                { return 0; }

static int pt_rwlock_init(void* l, const void*)  { memset(l, 0, 56); return 0; }
static int pt_rwlock_rdlock(void* l)             {
    return nxGuestAcquire(l,"pthread_rwlock_rdlock",__builtin_return_address(0)); }
static int pt_rwlock_wrlock(void* l)             {
    return nxGuestAcquire(l,"pthread_rwlock_wrlock",__builtin_return_address(0)); }
static int pt_rwlock_unlock(void* l)             { __libc_lock_release_recursive((_LOCK_RECURSIVE_T*)l); return 0; }
static int pt_rwlock_destroy(void*)              { return 0; }

// Real threads. pthread_t is the address of the embedded libnx Thread, which
// equals threadGetSelf() inside that thread — so pthread_self()/pthread_equal
// stay consistent between creator and thread. Worker threads are pinned to
// cores 1/2 (main renders on core 0): a spinning worker at equal priority on
// the same core would never yield to the game loop on HOS.
extern void androidTlsReleaseThread();
extern void androidTlsInstallThread();  // loader.cpp — per-thread fake Bionic TLS
// Bionic LP64 pthread_attr_t stores the guest-visible stack range at +8/+16.
struct GuestAttr {
    uint32_t flags,pad;void* base;size_t bytes,guard;
    int32_t policy,priority;unsigned char reserved[16];
};
static_assert(sizeof(GuestAttr)==56 && offsetof(GuestAttr,bytes)==16);
struct GameThread {
    Thread t{};
    void* (*fn)(void*)=nullptr;
    void* arg=nullptr;
    void* ret=nullptr;
    bool detached=false,joining=false;
};
static thread_local GameThread* ownGameThread=nullptr;
static Mutex workersLock;
static std::map<void*,GameThread*> workers;
static Thread* mainGuestThread=nullptr;
void nxSetGameMainThread(){mainGuestThread=threadGetSelf();}
void nxReapGameThreads(){
    mutexLock(&workersLock);
    for(auto it=workers.begin();it!=workers.end();){
        auto* worker=it->second;
        if(!worker->detached || R_FAILED(svcWaitSynchronizationSingle(worker->t.handle,0))){++it;continue;}
        threadClose(&worker->t);it=workers.erase(it);delete worker;
    }
    mutexUnlock(&workersLock);
}
static void gameThreadTrampoline(void* p){
    auto* gt=(GameThread*)p;ownGameThread=gt;
    androidTlsInstallThread();
    compatLogFmt("THREAD entry=%p self=%p handle=%#x stack=%p+%zu",(void*)gt->fn,(void*)&gt->t,threadGetCurHandle(),gt->t.stack_mirror,gt->t.stack_sz);
    gt->ret=gt->fn(gt->arg);androidTlsReleaseThread();
    compatLogFmt("THREAD exited entry=%p self=%p",(void*)gt->fn,(void*)&gt->t);
}
static int pt_create(void** t,const GuestAttr* attr,void* (*fn)(void*),void* arg){
    startupdiag::Call tracing("pthread_create",(const void*)fn,__builtin_return_address(0));
    if(!t || !fn)return EINVAL;
    if(attr && (attr->base || attr->policy || attr->priority))return 95; // Bionic ENOTSUP
    size_t bytes=attr && attr->bytes?attr->bytes:1024*1024;
    if(bytes<16384 || bytes>SIZE_MAX-4095)return EINVAL;
    bytes=(bytes+4095)&~size_t(4095);
    nxReapGameThreads();
    static std::atomic<unsigned> next{0};
    auto* gt=new(std::nothrow) GameThread();
    if(!gt)return 11;
    gt->fn=fn;gt->arg=arg;gt->detached=attr && (attr->flags&1);
    // Select a permitted application core. Prefer cores other than the player thread's core.
    u64 mask=0;int core=-2;
    if(R_SUCCEEDED(svcGetInfo(&mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0)) && mask){
        if(mask&~1ULL)mask&=~1ULL;
        unsigned index=next++%__builtin_popcountll(mask);
        while(index--)mask&=mask-1;
        core=__builtin_ctzll(mask);
    }
    compatLogFmt("THREAD create entry=%p bytes=%zu core=%d detached=%d",(void*)fn,bytes,core,(int)gt->detached);
    // Hold the registry lock through publishing the handle. A worker can start immediately.
    mutexLock(&workersLock);
    Result rc=threadCreate(&gt->t,gameThreadTrampoline,gt,nullptr,bytes,0x2c,core);
    if(R_SUCCEEDED(rc)){
        workers.emplace(&gt->t,gt);rc=threadStart(&gt->t);
        if(R_FAILED(rc)){workers.erase(&gt->t);threadClose(&gt->t);}
    }
    if(R_SUCCEEDED(rc))*t=&gt->t;
    mutexUnlock(&workersLock);
    if(R_FAILED(rc)){compatLogFmt("THREAD create failed rc=%08x",rc);delete gt;return 11;}
    return 0;
}
static int pt_join(void* th,void** ret){
    startupdiag::Call tracing("pthread_join",th,__builtin_return_address(0));
    if(th==threadGetSelf())return 35;
    mutexLock(&workersLock);
    auto it=workers.find(th);
    if(it==workers.end()){mutexUnlock(&workersLock);return 3;}
    auto* gt=it->second;
    if(gt->detached || gt->joining){mutexUnlock(&workersLock);return EINVAL;}
    gt->joining=true;mutexUnlock(&workersLock);
    auto rc=threadWaitForExit(&gt->t);
    mutexLock(&workersLock);
    if(R_FAILED(rc)){gt->joining=false;mutexUnlock(&workersLock);return EINVAL;}
    if(ret)*ret=gt->ret;
    workers.erase(th);threadClose(&gt->t);mutexUnlock(&workersLock);delete gt;return 0;
}
static int pt_detach(void* th){
    mutexLock(&workersLock);
    auto it=workers.find(th);
    int rc=0;
    if(it==workers.end())rc=3;
    else if(it->second->joining || it->second->detached)rc=EINVAL;
    else it->second->detached=true;
    mutexUnlock(&workersLock);
    if(!rc)nxReapGameThreads();
    return rc;
}
static int pt_getattr(void* th,GuestAttr* out){
    if(!th || !out)return EINVAL;
    mutexLock(&workersLock);
    auto it=workers.find(th);
    if(th!=mainGuestThread && th!=threadGetSelf() && it==workers.end()){mutexUnlock(&workersLock);return 3;}
    auto* native=(Thread*)th;
    *out={};out->base=native->stack_mirror;out->bytes=native->stack_sz;
    out->flags=it!=workers.end() && it->second->detached;
    mutexUnlock(&workersLock);
    return out->base && out->bytes ? 0 : 95;
}
static void* pt_self(void)             { return threadGetSelf(); }
static int pt_equal(void* a, void* b)  { return a == b ? 1 : 0; }

static int pt_attr_init(GuestAttr* a){if(!a)return EINVAL;*a={};a->bytes=1024*1024;return 0;}
static int pt_attr_destroy(void* a){return a?0:EINVAL;}
static int pt_attr_setdetachstate(GuestAttr* a,int state){
    if(!a || (state!=0 && state!=1))return EINVAL;
    a->flags=(a->flags&~1u)|unsigned(state);return 0;
}
static int pt_attr_setstacksize(GuestAttr* a,size_t n){
    if(!a || n<16384 || n>SIZE_MAX-4095)return EINVAL;
    a->bytes=n;return 0;
}
static int pt_attr_getstacksize(const GuestAttr* a,size_t* n){if(!a || !n)return EINVAL;*n=a->bytes;return 0;}


// ─── errno access (Bionic uses __errno() function) ───────────────────────────
static int* bionic_errno(void) { return &errno; }

// ─── dlopen / dlsym ──────────────────────────────────────────────────────────
// Real, ELF-loader-backed (see elfDlopen). A dlopen handle IS the LoadedSo*, so
// dlsym(handle, name) resolves against that specific library — which is what
// Unity's NativeLoader.load → dlopen("libunity.so") + dlsym(...) chain needs.
// A null/RTLD_DEFAULT handle falls back to the global shim + cross-library
// resolver, preserving the old behavior for games that dlsym without a handle.
static thread_local char dlErrorMessage[240];
static thread_local bool dlErrorPending;
static void recordDlError(const char* op,const char* name) {
    snprintf(dlErrorMessage,sizeof(dlErrorMessage),"%s: %s",op,name?name:"(null)");
    dlErrorPending=true;
    compatLog(dlErrorMessage);
}
static void* fake_dlopen(const char* path, int) {
    startupdiag::Call tracing("dlopen", path, __builtin_return_address(0));
    if (!path) {recordDlError("dlopen unavailable",path);return nullptr;}
    LoadedSo* so = elfDlopen(path);
    if (so) return (void*)so;
    recordDlError("dlopen unavailable",path);
    return nullptr;
}
extern void* nxObserveIl2cpp(const char*,void*);
static void* fake_dlsym(void* handle, const char* sym) {
    if (!sym) {recordDlError("dlsym unresolved",sym);return nullptr;}
    void* p = handle && handle != (void*)-1 ? ((LoadedSo*)handle)->findSym(sym) : compatFindGameSym(sym);
    if (!p) p=shimResolve(sym);
    if (!p) p=shimResolveFallback(sym);
    if (!p) recordDlError("dlsym unresolved",sym);
    return nxObserveIl2cpp(sym,p);
}
static int fake_dlclose(void*) { return 0; }
static const char* fake_dlerror(void) {
    if(!dlErrorPending)return nullptr;
    dlErrorPending=false;
    return dlErrorMessage;
}

// ─── EGL graphics-init logging wrappers ───────────────────────────────────────
// The EGL entries otherwise map straight to the real Switch EGL. Unity sets up
// its own EGL surface + context in nativeRecreateGfxState, and when that path
// fails there's nothing in the log to say where. These thin wrappers log the
// key graphics-init calls (and their results) once, then forward to real EGL —
// so a Unity bringup shows exactly how its context creation went. cocos2d-x is
// unaffected (it renders through the Core's own EGL setup, made before any game
// code runs, and doesn't call these).
static thread_local EGLint lastEglError=EGL_SUCCESS;
static EGLint recordEglFailure(){lastEglError=eglGetError();return lastEglError;}
static EGLint w_eglGetError(){auto now=eglGetError();if(now==EGL_SUCCESS)now=lastEglError;lastEglError=EGL_SUCCESS;return now;}
// Unity queries the window before allocating camera render targets. Mesa can
// report a successful zero extent even after presentation on this window.
static std::atomic<EGLSurface> primarySurface{EGL_NO_SURFACE};
static std::atomic<unsigned> guestSizeFixes{0};
static EGLBoolean queryWindow(EGLDisplay d,EGLSurface s,EGLint attr,EGLint* out,bool guest){
    auto ok=eglQuerySurface(d,s,attr,out);
    if(!ok || !out || *out!=0 || (attr!=EGL_WIDTH && attr!=EGL_HEIGHT) ||
       s==EGL_NO_SURFACE || primarySurface.load()!=s)return ok;
    auto* window=compatGet()->window.nwin;
    u32 width=0,height=0;
    if(window && R_SUCCEEDED(nwindowGetDimensions(window,&width,&height)) &&
       width && height && width<=INT32_MAX && height<=INT32_MAX){
        *out=attr==EGL_WIDTH ? width : height;
        if(guest && guestSizeFixes.fetch_add(1)<4)
            compatLogFmt("EGL Unity queried zero %s; Horizon window=%ux%u",attr==EGL_WIDTH?"width":"height",width,height);
    }
    return ok;
}
static EGLBoolean w_eglQuerySurface(EGLDisplay d,EGLSurface s,EGLint attr,EGLint* out){
    return queryWindow(d,s,attr,out,true);
}
static EGLBoolean w_eglDestroySurface(EGLDisplay d,EGLSurface s){
    auto ok=eglDestroySurface(d,s);
    if(ok)primarySurface.compare_exchange_strong(s,EGL_NO_SURFACE);
    return ok;
}
static EGLSurface w_eglCreateWindowSurface(EGLDisplay d,EGLConfig c,EGLNativeWindowType w,const EGLint* a){
    auto native=w==(EGLNativeWindowType)&compatGet()->window?(EGLNativeWindowType)compatGet()->window.nwin:w;
    auto s=eglCreateWindowSurface(d,c,native,a);
    if(s!=EGL_NO_SURFACE && native==(EGLNativeWindowType)compatGet()->window.nwin){
        primarySurface.store(s);
        // switch-mesa builds its swapchain inside eglCreateWindowSurface and may
        // leave the NWindow geometry different from what the player reported to
        // Unity (sonicdash_nx re-applies geometry for the same reason). Re-assert
        // the requested size so the compositor and the GL surface agree.
        u32 gw=0,gh=0;
        if(R_SUCCEEDED(nwindowGetDimensions(compatGet()->window.nwin,&gw,&gh)) &&
           ((gw!=unsigned(compatGet()->window.width)) || (gh!=unsigned(compatGet()->window.height)))){
            compatLogFmt("EGL swapchain reset window to %ux%u; re-asserting %dx%d",
                gw,gh,compatGet()->window.width,compatGet()->window.height);
            nwindowSetDimensions(compatGet()->window.nwin,compatGet()->window.width,compatGet()->window.height);
        }
    }
    compatLogFmt("EGL window=%p surface=%p err=%04x",(void*)native,(void*)s,s==EGL_NO_SURFACE?recordEglFailure():EGL_SUCCESS);return s;
}
static EGLContext w_eglCreateContext(EGLDisplay d,EGLConfig c,EGLContext share,const EGLint* a){
    auto ctx=eglCreateContext(d,c,share,a);
    compatLogFmt("EGL context=%p err=%04x",(void*)ctx,ctx==EGL_NO_CONTEXT?recordEglFailure():EGL_SUCCESS);return ctx;
}
static EGLBoolean w_eglMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext ctx){
    auto ok=eglMakeCurrent(d,draw,read,ctx);
    compatLogFmt("EGL makeCurrent draw=%p ctx=%p ok=%d err=%04x",(void*)draw,(void*)ctx,ok,ok?EGL_SUCCESS:recordEglFailure());return ok;
}
#include "gpu_span.hpp"
static void gldiagSummary(unsigned frames);
static void flushDrawCounts();
extern uint64_t nxPadMarker();
// Swap thread only. No Unity calls, program/texture changes or readbacks.
// Clear a hollow square in the back buffer after the game's final blit.
static void drawPadMarker(EGLDisplay d,EGLSurface s){
    auto m=nxPadMarker();
    if(!m || s==EGL_NO_SURFACE || s!=primarySurface.load() || eglGetCurrentSurface(EGL_DRAW)!=s)return;
    EGLint width=0,height=0;
    if(!queryWindow(d,s,EGL_WIDTH,&width,false) || !queryWindow(d,s,EGL_HEIGHT,&height,false) ||
       width<32 || height<32)return;
    GLint fb=0,box[4];
    GLfloat color[4];
    GLboolean mask[4];
    GLboolean enabled=glIsEnabled(GL_SCISSOR_TEST);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fb);
    glGetIntegerv(GL_SCISSOR_BOX,box);
    glGetFloatv(GL_COLOR_CLEAR_VALUE,color);
    glGetBooleanv(GL_COLOR_WRITEMASK,mask);
    if(fb)glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    if(!enabled)glEnable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    int x=int((m&65535)*(width-1)/65535),y=int(((m>>16)&65535)*(height-1)/65535);
    auto bar=[](int x,int y,int w,int h){
        glScissor(x,y,w,h);glClear(GL_COLOR_BUFFER_BIT);
    };
    auto frame=[&](int r,int t){
        bar(x-r,y-r,2*r+1,t);bar(x-r,y+r+1-t,2*r+1,t);
        bar(x-r,y-r+t,t,2*r+1-2*t);bar(x+r+1-t,y-r+t,t,2*r+1-2*t);
    };
    unsigned style=unsigned(m>>32)-1;
    int radius=style&2?8:11;
    glClearColor(.03f,.03f,.03f,1);frame(radius+1,4);
    if(style&1)glClearColor(.25f,.95f,1,1);
    else glClearColor(1,.83f,.25f,1);
    frame(radius,2);
    if(style&1)bar(x-1,y-1,3,3);
    glClearColor(color[0],color[1],color[2],color[3]);
    glColorMask(mask[0],mask[1],mask[2],mask[3]);
    glScissor(box[0],box[1],box[2],box[3]);
    if(!enabled)glDisable(GL_SCISSOR_TEST);
    if(fb)glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fb);
}
// Attribute GL work to the exact FT5 interval on the presenting thread.
// No glFinish, driver query, per-draw instrumentation or per-call logging.
static thread_local struct ShaderTimes7 {
    uint64_t compile,link;
    unsigned shaders,programs;
} shaderTimes7{};
static EGLBoolean w_eglSwapBuffers(EGLDisplay d,EGLSurface s){
    if(nxperf::gpuProbe)nxgpu::span.present();
    drawPadMarker(d,s);
    const auto swapStart=armGetSystemTick();
    auto ok=eglSwapBuffers(d,s);
    const auto swapTicks=armGetSystemTick()-swapStart;
    if(!ok){compatLogFmt("EGL swap FAILED surface=%p err=%04x",(void*)s,recordEglFailure());return ok;}
    static thread_local struct Window {EGLSurface surface;uint64_t prev;uint64_t dt[60],swapTicks;unsigned n;} win{};
    auto now=armGetSystemTick();
    bool first=win.surface!=s || !win.prev;
    if(first){
        win={};win.surface=s;win.prev=now;compatLogFmt("EGL first successful swap surface=%p",(void*)s);
    }
    static thread_local unsigned geometrySamples=0;
    if(win.n==0 && geometrySamples<4){
        EGLint width=0,height=0;
        GLint viewport[4]{},framebuffer=0;
        auto widthOK=queryWindow(d,s,EGL_WIDTH,&width,false);
        auto heightOK=queryWindow(d,s,EGL_HEIGHT,&height,false);
        glGetIntegerv(GL_VIEWPORT,viewport); glGetIntegerv(GL_FRAMEBUFFER_BINDING,&framebuffer);
        compatLogFmt("DISPLAY surface=%dx%d viewport=%d,%d %dx%d framebuffer=%d window=%dx%d query_ok=%u/%u",
            width,height,viewport[0],viewport[1],viewport[2],viewport[3],framebuffer,
            compatGet()->window.width,compatGet()->window.height,widthOK,heightOK);
        ++geometrySamples;
    }
    static thread_local unsigned sequence=0;
    const auto glCost=shaderTimes7;
    shaderTimes7={};
    if(first)return ok;
    if(armTicksToNs(now-win.prev)>=100000000ULL){
        compatLogFmt("HITCH7 seq=%u slot=%u interval_us=%llu compile_us=%llu link_us=%llu shaders=%u programs=%u swap_us=%llu",
            sequence+1,win.n,(unsigned long long)(armTicksToNs(now-win.prev)/1000),
            (unsigned long long)(armTicksToNs(glCost.compile)/1000),
            (unsigned long long)(armTicksToNs(glCost.link)/1000),glCost.shaders,glCost.programs,
            (unsigned long long)(armTicksToNs(swapTicks)/1000));
    }
    win.swapTicks+=swapTicks;
    win.dt[win.n++]=now-win.prev;win.prev=now;
    if(win.n==60){
        flushDrawCounts();
        // Preserve the actual presentation intervals, before sorting. The
        // text uses system ticks in hex and one sequence number per window.
        char line[1024];++sequence;
        if(nxperf::series(line,sizeof line,win.dt,60))
            compatLogFmt("FT5 seq=%u ticks=%s",sequence,line);
        uint64_t sum=0;for(auto& v:win.dt){v=armTicksToNs(v);sum+=v;}
        std::sort(win.dt,win.dt+60);
        if(sum)compatLogFmt("EGL PRESENT swaps=60 FPS=%.2f mean_ms=%.2f p50_ms=%.2f p95_ms=%.2f max_ms=%.2f swap_mean_ms=%.2f",60e9/sum,sum/60e6,win.dt[29]*1e-6,win.dt[56]*1e-6,win.dt[59]*1e-6,armTicksToNs(win.swapTicks)/60e6);
        win.swapTicks=0;
        win.n=0;
    }
    static std::atomic<unsigned> swaps{0};
    auto swapCount=swaps.fetch_add(1)+1;
    if(swapCount%300==0)gldiagSummary(swapCount);
    return ok;
}
#include "nx_program_gl.hpp"
static void w_glLinkProgram(GLuint program);
static void w_glCompileShader(GLuint shader);
static __eglMustCastToProperFunctionPointerType w_eglGetProcAddress(const char* name){
    if(!name)return nullptr;
    if(!strcmp(name,"glLinkProgram"))return (__eglMustCastToProperFunctionPointerType)w_glLinkProgram;
    if(!strcmp(name,"glCompileShader"))return (__eglMustCastToProperFunctionPointerType)w_glCompileShader;
    if(!strcmp(name,"glCreateProgram"))return (__eglMustCastToProperFunctionPointerType)nxprogram::create;
    if(!strcmp(name,"glBindAttribLocation"))return (__eglMustCastToProperFunctionPointerType)nxprogram::binding;
    if(!strcmp(name,"glProgramParameteri"))return (__eglMustCastToProperFunctionPointerType)nxprogram::param;
    if(!strcmp(name,"glTransformFeedbackVaryings"))return (__eglMustCastToProperFunctionPointerType)nxprogram::feedback;
    if(!strcmp(name,"eglQuerySurface"))return (__eglMustCastToProperFunctionPointerType)w_eglQuerySurface;
    if(!strcmp(name,"eglDestroySurface"))return (__eglMustCastToProperFunctionPointerType)w_eglDestroySurface;
    if(!strcmp(name,"eglSwapBuffers"))return (__eglMustCastToProperFunctionPointerType)w_eglSwapBuffers;
    if(!strcmp(name,"eglGetError"))return (__eglMustCastToProperFunctionPointerType)w_eglGetError;
    if(!strcmp(name,"eglCreateWindowSurface"))return (__eglMustCastToProperFunctionPointerType)w_eglCreateWindowSurface;
    if(!strcmp(name,"eglCreateContext"))return (__eglMustCastToProperFunctionPointerType)w_eglCreateContext;
    if(!strcmp(name,"eglMakeCurrent"))return (__eglMustCastToProperFunctionPointerType)w_eglMakeCurrent;
    return eglGetProcAddress(name);
}

// AAssetManager
static bool asset_path(AAssetManager* mgr, const char* rel, char* out, size_t capacity) {
    if (!mgr || !rel || *rel=='/' || strchr(rel, ':') || strchr(rel, '\\')) return false;
    for (const char* start=rel; *start;) {
        const char* slash=strchr(start,'/');
        size_t n=slash ? size_t(slash-start) : strlen(start);
        if (n==2 && !memcmp(start,"..",2)) return false;
        if (!slash) break;
        start=slash+1;
    }
    int n=snprintf(out,capacity,"%s/%s",mgr->base_path,rel);
    if(n<0 || size_t(n)>=capacity)return false;
    const char* overridePath=bunker::path(out);
    if(overridePath!=out){n=snprintf(out,capacity,"%s",overridePath); if(n<0 || size_t(n)>=capacity)return false;}
    return true;
}
static AAsset* asset_open(AAssetManager* mgr, const char* name, int) {
    startupdiag::Call tracing("AAssetManager_open", name, __builtin_return_address(0));
    AAsset* a=(AAsset*)calloc(1,sizeof(AAsset));
    if (!a) return nullptr;
    std::string path;
    if (!mgr || !(a->fp=apkassets::open(mgr->base_path,name,path))) {free(a);return nullptr;}
    if(path.size()>=sizeof(a->path)){fclose(a->fp);free(a);errno=ENAMETOOLONG;return nullptr;}
    memcpy(a->path,path.c_str(),path.size()+1);
    setvbuf(a->fp,nullptr,_IOFBF,64*1024);
    if(fseeko(a->fp,0,SEEK_END) || (a->size=ftello(a->fp))<0 || fseeko(a->fp,0,SEEK_SET)){
        fclose(a->fp);free(a);return nullptr;
    }
    return a;
}
static void asset_close(AAsset* a) { if(a){fclose(a->fp);free(a->cached);free(a);} }
static int asset_read(AAsset* a, void* buf, size_t n) {
    if (!a || (!buf && n)) return -1;
    size_t read=fread(buf,1,std::min(n,size_t(INT_MAX)),a->fp);
    return !read && ferror(a->fp) ? -1 : int(read);
}
static int64_t asset_seek(AAsset* a,int64_t off,int whence) {return a && !fseeko(a->fp,off,whence)?ftello(a->fp):-1;}
static int64_t asset_seek64(AAsset* a,int64_t off,int whence) {return asset_seek(a,off,whence);}
static int64_t asset_length(AAsset* a) {return a?a->size:0;}
static int64_t asset_remain(AAsset* a) {return a ? std::max<int64_t>(0,a->size-ftello(a->fp)) : 0;}
static const void* asset_buffer(AAsset* a) {
    if(!a || a->size>64*1024*1024) return nullptr;
    if(a->cached) return a->cached;
    off_t pos=ftello(a->fp);
    if(pos<0 || fseeko(a->fp,0,SEEK_SET))return nullptr;
    void* buf=malloc(std::max<size_t>(1,a->size));
    bool ok=buf && fread(buf,1,a->size,a->fp)==size_t(a->size);
    if(fseeko(a->fp,pos,SEEK_SET) || !ok){free(buf);return nullptr;}
    a->cached=buf;return buf;
}
static int asset_isAllocated(AAsset* a) {return a && a->cached;}
static AAssetManager* assetMgr_fromJava(void*,void*) {return &compatGet()->asset_mgr;}
static AAssetDir* asset_openDir(AAssetManager* mgr,const char* rel) {
    char path[768];
    if(!asset_path(mgr,rel,path,sizeof(path)))return nullptr;
    DIR* dir=opendir(path);if(!dir)return nullptr;
    auto d=(AAssetDir*)malloc(sizeof(AAssetDir));if(!d){closedir(dir);return nullptr;}
    d->handle=dir;return d;
}
static const char* asset_dirNext(AAssetDir* d) {
    if(!d)return nullptr;
    while(dirent* ent=readdir((DIR*)d->handle)){
        if(ent->d_type!=DT_DIR && strcmp(ent->d_name,".") && strcmp(ent->d_name,".."))return ent->d_name;
    }return nullptr;
}
static void asset_dirRewind(AAssetDir* d){if(d)rewinddir((DIR*)d->handle);}
static void asset_dirClose(AAssetDir* d){if(d){closedir((DIR*)d->handle);free(d);}}
static int asset_fd(AAsset* a,int64_t* start,int64_t* length){
    if(!a || !start || !length)return -1;
    int fd=open(a->path,O_RDONLY);if(fd>=0){nxTrackFile(fd,a->path);*start=0;*length=a->size;}return fd;
}

// ANativeWindow
static int32_t nwin_getWidth(ANativeWindow* w)  { return w ? w->width  : 1280; }
static int32_t nwin_getHeight(ANativeWindow* w) { return w ? w->height : 720;  }
static int32_t nwin_getFormat(ANativeWindow* w) { return w ? w->format : 1; }
static int32_t nwin_setBuffersGeometry(ANativeWindow* w, int32_t wd, int32_t ht, int32_t fmt) {
    if (!w || !w->nwin || wd<0 || ht<0 || (wd==0)!=(ht==0))return -1;
    if(wd && ht){
        if(R_FAILED(nwindowSetDimensions((NWindow*)w->nwin,wd,ht)))return -1;
        w->width=wd;w->height=ht;
    }
    if(fmt)w->format=fmt;
    return 0;
}
static void nwin_acquire(ANativeWindow*) {}
static void nwin_release(ANativeWindow*) {}
static int  nwin_lock(ANativeWindow*, void* buf, const void* dirtyBounds) {
    (void)buf; (void)dirtyBounds; return -1;
}
static int  nwin_unlockAndPost(ANativeWindow*) { return -1; }

// ALooper
static ALooper* looper_forThread(void) { return &compatGet()->looper; }
static ALooper* looper_prepare(int)    { return &compatGet()->looper; }
static void     looper_acquire(ALooper*) {}
static void     looper_release(ALooper*) {}
static int looper_pollOnce(int timeout, int* fd, int* events, void** data) {
    (void)timeout; (void)fd; (void)events; (void)data;
    return ALOOPER_POLL_TIMEOUT;
}
static int looper_pollAll(int timeout, int* fd, int* events, void** data) {
    return looper_pollOnce(timeout, fd, events, data);
}
static void looper_wake(ALooper*) {}
static int  looper_addFd(ALooper*, int, int, int, void*, void*) { return 1; }
static int  looper_removeFd(ALooper*, int) { return 1; }

// AInputEvent
static int32_t  ev_getType(const AInputEvent* e) { return e ? e->type   : 0; }
static int32_t  ev_getAction(const AInputEvent* e){ return e ? e->action : 0; }
static float    ev_getX(const AInputEvent* e, size_t) { return e ? e->x  : 0; }
static float    ev_getY(const AInputEvent* e, size_t) { return e ? e->y  : 0; }
static int32_t  ev_getKeyCode(const AInputEvent*)  { return 0; }
static int32_t  ev_getMetaState(const AInputEvent*){ return 0; }
static int32_t  ev_getSource(const AInputEvent*)   { return 0; }
static size_t   ev_getPointerCount(const AInputEvent*){ return 1; }
static float    ev_getPressure(const AInputEvent*, size_t) { return 1.0f; }
static float    ev_getSize(const AInputEvent*, size_t) { return 0.0f; }
static int32_t  ev_getPointerId(const AInputEvent*, size_t idx) { return (int32_t)idx; }
static void     ev_setAction(AInputEvent*, int)    {}

static int iq_getEvent(AInputQueue*, AInputEvent** e) { (void)e; return -1; }
static int iq_hasEvents(AInputQueue*) { return 0; }
static void iq_finishEvent(AInputQueue*, AInputEvent*, int) {}

// Configuration (AConfiguration — minimal stubs)
static void* acfg_new(void)    { return calloc(1, 256); }
static void  acfg_delete(void* c) { free(c); }
static void  acfg_fromAssetManager(void*, AAssetManager*) {}
static int32_t acfg_getDensity(void*) { return 320; } // xhdpi (Switch screen)
static int32_t acfg_getOrientation(void*) { return 2; } // landscape
static int32_t acfg_getScreenSize(void*) { return 3; } // large
static int32_t acfg_getSdkVersion(void*) { return 26; }

// ─── sincosf ─────────────────────────────────────────────────────────────────
static void stub_sincosf(float x, float* s, float* c) { *s = sinf(x); *c = cosf(x); }

// ─── stpcpy (POSIX — may not be exposed by newlib header) ────────────────────
static char* stub_stpcpy(char* dst, const char* src) {
    size_t n = strlen(src);
    memcpy(dst, src, n + 1);
    return dst + n;
}

// ─── vasprintf (GNU extension) ────────────────────────────────────────────────
static int stub_vasprintf(char** out, const char* fmt, va_list va) {
    va_list va2; va_copy(va2, va);
    int n = vsnprintf(nullptr, 0, fmt, va2); va_end(va2);
    if (n < 0) { *out = nullptr; return -1; }
    *out = (char*)malloc((size_t)n + 1);
    if (!*out) return -1;
    vsprintf(*out, fmt, va);
    return n;
}

// ─── POSIX semaphores — real, blocking (game threads are real now) ───────────
static int stub_sem_destroy(guestsem::Sem*) { return 0; }
static int stub_sem_wait(guestsem::Sem* s) {
    startupdiag::Call trace("sem_wait",s,__builtin_return_address(0));
    return guestsem::wait(s,nullptr);
}
static int stub_sem_trywait(guestsem::Sem* s) {
    return guestsem::take(s) ? 0 : guestsem::error(11);
}
static int stub_sem_timedwait(guestsem::Sem* s,const timespec* deadline) {
    startupdiag::Call trace("sem_timedwait",s,__builtin_return_address(0));
    if(!deadline)return guestsem::error(22);
    return guestsem::wait(s,deadline);
}

// ─── Network stubs (no BSD socket service configured) ────────────────────────
// Network probes are logged, not just refused.
//
// The console these run on is offline, and games gate content on that — Hill
// Climb Racing stops at the end of its tutorial. Failing fast is right, and
// these already do (no timeouts, nothing hangs), but a silent refusal leaves
// "it needs internet" as the whole diagnosis. Naming the host the game asked
// for turns that into something specific: a sign-in endpoint, an ads network
// and a save-sync service are three different problems, and only one of them
// is worth patching around.
//
// Rate-limited, because a game that has decided it wants the network will ask
// repeatedly and there is no value in a thousand identical lines.
static void logNetProbe(const char* what, const char* detail) {
    static int n = 0;
    if (n >= 24) return;
    n++;
    compatLogFmt("net: %s(%s) → offline%s", what, detail ? detail : "",
                 n == 24 ? "  [further network calls not logged]" : "");
}

static int stub_socket(int, int, int)               { errno = ENOTSUP; return -1; }
static int stub_bind(int, const void*, unsigned)    { errno = ENOTSUP; return -1; }
static int stub_connect(int, const void*, unsigned) { errno = ECONNREFUSED; return -1; }
static int stub_listen(int, int)                    { errno = ENOTSUP; return -1; }
static int stub_select(int, void*, void*, void*, void*) { errno = ENOTSUP; return -1; }
static ssize_t stub_recv(int, void*, size_t, int)   { errno = ENOTSUP; return -1; }
static ssize_t stub_send(int, const void*, size_t, int) { errno = ENOTSUP; return -1; }
static int stub_getsockname(int, void*, unsigned*)  { errno = ENOTSUP; return -1; }
static int stub_getsockopt(int, int, int, void*, unsigned*) { errno = ENOTSUP; return -1; }
static void* stub_gethostbyname(const char* h)      { logNetProbe("gethostbyname", h); return nullptr; }
static int stub_fcntl_sock(int, int, ...)           { return 0; }
static int* stub_get_h_errno(void)                  { static int h = 0; return &h; }

// ─── Scheduling ──────────────────────────────────────────────────────────────
static int stub_sched_yield(void) { svcSleepThread(0); return 0; }

// ─── System ──────────────────────────────────────────────────────────────────
static long stub_sysconf(int n) {
    // Values here are Bionic selectors, not newlib or glibc's enumeration.
    switch(n){
        case 0x27: case 0x28: return 0x1000;
        case 0x60: case 0x61: {
            u64 mask=0;
            if(R_SUCCEEDED(svcGetInfo(&mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0)) && mask)
                return __builtin_popcountll(mask);
            errno=EIO;return -1;
        }
        case 0x62: case 0x63: {
            u64 total=0,used=0;
            if(R_FAILED(svcGetInfo(&total,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0)) ||
               (n==0x63 && R_FAILED(svcGetInfo(&used,InfoType_UsedMemorySize,CUR_PROCESS_HANDLE,0)))){
                errno=EIO;return -1;
            }
            return total>=used ? (long)((total-used)/0x1000) : 0;
        }
        default:errno=EINVAL;compatLogFmt("sysconf unsupported Android selector %d",n);return -1;
    }
}
static char* stub_getcwd(char* buf, size_t sz) {
    if (!buf || sz < 2) return nullptr;
    buf[0] = '/'; buf[1] = '\0'; return buf;
}
// getrandom(2) works (libnx CSRNG) — libc++'s std::random_device may use it.
// Other syscall numbers are logged so the compat log shows what the game wanted.
// Defined further down, next to their named-symbol siblings.
static pid_t stub_getpid(void);
static uid_t stub_getuid(void);
static gid_t stub_getgid(void);
static pid_t stub_gettid(void);

static long stub_syscall(long n, ...) {
    va_list va; va_start(va, n);
    long r;
    switch (n) {
        // Numbers are the arm64 (asm-generic) ABI. A game reaching libc through
        // raw syscall() rather than the named entry point got ENOSYS even where
        // we already had a perfectly good shim for it — Brain It On asks for
        // 178 (gettid) during its constructors and was told the kernel has no
        // such call. Route the ones we can answer to the same implementations
        // the named symbols use, so it doesn't matter which door the game came
        // through. Anything genuinely unsupported still logs and fails.
        case 278: {  // getrandom
            void*  buf = va_arg(va, void*);
            size_t len = va_arg(va, size_t);
            if (buf && len) randomGet(buf, len);
            r = (long)len;
            break;
        }
        case 98: { // Linux arm64 futex
            auto* address = va_arg(va, uint32_t*);
            int operation = va_arg(va, int);
            uint32_t value = va_arg(va, unsigned);
            int cmd = operation & ~(128 | 256);
            const timespec* timeout = nullptr;
            uint32_t mask = UINT32_MAX;
            uint32_t* requeueTarget = nullptr;
            uint32_t requeueCount = 0;
            if (cmd == 0 || cmd == 9 || cmd == 10)
                timeout = va_arg(va, const timespec*);
            if (cmd == 9 || cmd == 10) {
                (void)va_arg(va, void*);
                mask = va_arg(va, unsigned);
            }
            if (cmd == 3 || cmd == 4) {  // REQUEUE / CMP_REQUEUE: (uaddr2, val2)
                requeueTarget = va_arg(va, uint32_t*);
                requeueCount = va_arg(va, unsigned);
            }
            const void* caller = __builtin_return_address(0);
            startupdiag::Call tracing(cmd == 0 || cmd == 9 ? "futex_wait" : "futex_wake_or_other", address, caller);
            static std::atomic<unsigned> observed[32]{};
            unsigned index = unsigned(cmd) < 31 ? unsigned(cmd) : 31;
            if (!observed[index].exchange(1, std::memory_order_relaxed))
                compatLogFmt("FUTEX op=%d address=%p value=%u mask=%x guest_lr=%p", operation, (void*)address, value, mask, caller);
            if (cmd == 3 || cmd == 4)
                r = guestfutex::requeue(address, operation, value, requeueTarget, value, requeueCount);
            else
                r = guestfutex::invoke(address, operation, value, timeout, mask);
            if (r < 0) { errno = int(-r); r = -1; }
            break;
        }
        case 101: {  // nanosleep
            const struct timespec* req = va_arg(va, const struct timespec*);
            if (req) svcSleepThread((u64)req->tv_sec * 1000000000ULL + (u64)req->tv_nsec);
            r = 0;
            break;
        }
        case 113: {  // clock_gettime
            int              cid = va_arg(va, int);
            struct timespec* ts  = va_arg(va, struct timespec*);
            r = guestfutex::readClock(cid, ts);
            break;
        }
        case 169: {  // gettimeofday
            struct timeval* tv = va_arg(va, struct timeval*);
            void*           tz = va_arg(va, void*);
            (void)tz;
            r = tv ? gettimeofday(tv, nullptr) : -1;
            break;
        }
        case 124: r = stub_sched_yield();      break;
        case 172: r = stub_getpid();           break;  // getpid
        case 173: r = stub_getpid();           break;  // getppid — no parent here
        case 174: r = stub_getuid();           break;  // getuid
        case 175: r = stub_getuid();           break;  // geteuid
        case 176: r = stub_getgid();           break;  // getgid
        case 177: r = stub_getgid();           break;  // getegid
        case 178: r = stub_gettid();           break;  // gettid
        default:
            va_end(va);
            compatLogFmt("syscall(%ld) → ENOSYS", n);
            errno = ENOSYS;
            return -1;
    }
    va_end(va);
    return r;
}
// Bionic API-28 entropy entry points (in case the game links them directly)
static int stub_getentropy(void* buf, size_t len) {
    if (buf && len) randomGet(buf, len);
    return 0;
}
static ssize_t stub_getrandom(void* buf, size_t len, unsigned) {
    if (buf && len) randomGet(buf, len);
    return (ssize_t)len;
}
extern int nxIterateHeaders(nxelf::PhdrCallback,void*);

// ─── Letterboxing a portrait game onto a landscape panel ────────────────────
// The game sets its own viewport and scissor from the window size we reported,
// so it draws a correctly-shaped picture — in the bottom-left corner. These
// three shims shift its rendering into the content rect and keep it there.
//
// glClear is the one that matters most: a clear ignores the viewport entirely
// and would wipe the black bars with the game's background colour, which is
// how a "letterboxed" game ends up with coloured bars that flicker. Scissoring
// the clear to the content rect is what actually keeps the bars black.
static void w_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    const Presentation& p = orientGet();
    glViewport(x + p.content_x, y + p.content_y, w, h);
}

static void w_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    const Presentation& p = orientGet();
    glScissor(x + p.content_x, y + p.content_y, w, h);
}

static void w_glClear(GLbitfield mask) {
    const Presentation& p = orientGet();
    if (!p.pillarboxed) { glClear(mask); return; }

    // Confine the clear, then put the scissor box back exactly as the game left
    // it — it may be mid-frame and relying on it.
    GLboolean had = glIsEnabled(GL_SCISSOR_TEST);
    GLint     box[4];
    glGetIntegerv(GL_SCISSOR_BOX, box);

    glEnable(GL_SCISSOR_TEST);
    glScissor(p.content_x, p.content_y, p.content_w, p.content_h);
    glClear(mask);

    glScissor(box[0], box[1], box[2], box[3]);
    if (!had) glDisable(GL_SCISSOR_TEST);
}

// ─── GLDIAG — attribute "surface swaps but nothing is drawn" ─────────────────
// A successful eglSwapBuffers says nothing about what was inside the buffer.
// These wrappers keep counters around the calls that decide whether game
// pixels can exist at all: draw volume, shader link failures, incomplete
// framebuffers and the clear color. Summary is logged from w_eglSwapBuffers
// every 300 presented frames; failures log immediately, throttled.
namespace gldiag {
struct Stats {
    std::atomic<unsigned long> drawArrays{0}, drawElements{0}, drawInstanced{0};
    std::atomic<unsigned long> programs{0}, linkFail{0}, fboBad{0};
    std::atomic<bool> clearColorSeen{false};
};
Stats stats;
static void logFailure(const char* what, unsigned long value) {
    static std::atomic<unsigned> reported{0};
    if (reported.fetch_add(1) < 8) compatLogFmt("GLDIAG %s (total=%lu)", what, value);
}
}
// Render workers update private counters. Publish only at full swap windows.
// Do not merge unrelated contexts' in-flight draw counts on a per-draw lock.
static thread_local struct DrawCount {unsigned long arrays,elements,instanced;} draws{};
static void flushDrawCounts(){
    auto& s=gldiag::stats;
    s.drawArrays.fetch_add(draws.arrays,std::memory_order_relaxed);
    s.drawElements.fetch_add(draws.elements,std::memory_order_relaxed);
    s.drawInstanced.fetch_add(draws.instanced,std::memory_order_relaxed);
    draws={};
}
static void w_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    bool first = !gldiag::stats.clearColorSeen.exchange(true);
    if (first) compatLogFmt("GLDIAG clearColor %.3f %.3f %.3f %.3f (gray≈0.5 shows as flat color if nothing draws)", r, g, b, a);
    glClearColor(r, g, b, a);
}
static void w_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    if(nxperf::gpuProbe)nxgpu::span.draw();
    if(nxperf::comparison)gldiag::stats.drawArrays.fetch_add(1, std::memory_order_relaxed);else ++draws.arrays;
    glDrawArrays(mode, first, count);
}
static void w_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
    if(nxperf::gpuProbe)nxgpu::span.draw();
    if(nxperf::comparison)gldiag::stats.drawElements.fetch_add(1, std::memory_order_relaxed);else ++draws.elements;
    glDrawElements(mode, count, type, indices);
}
static void w_glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei inst) {
    if(nxperf::gpuProbe)nxgpu::span.draw();
    if(nxperf::comparison)gldiag::stats.drawInstanced.fetch_add(1, std::memory_order_relaxed);else ++draws.instanced;
    glDrawArraysInstanced(mode, first, count, inst);
}
static void w_glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void* indices, GLsizei inst) {
    if(nxperf::gpuProbe)nxgpu::span.draw();
    if(nxperf::comparison)gldiag::stats.drawInstanced.fetch_add(1, std::memory_order_relaxed);else ++draws.instanced;
    glDrawElementsInstanced(mode, count, type, indices, inst);
}
static void w_glCompileShader(GLuint shader){
    timing::Scope sample{timing::compile};
    glCompileShader(shader);
    shaderTimes7.compile+=armGetSystemTick()-sample.start;
    ++shaderTimes7.shaders;
}
static void w_glLinkProgram(GLuint program) {
    auto begin=armGetSystemTick();
    nxprogram::link(program);
    shaderTimes7.link+=armGetSystemTick()-begin;
    ++shaderTimes7.programs;
    timing::link.add(begin);
    gldiag::stats.programs.fetch_add(1, std::memory_order_relaxed);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE) {
        auto value = gldiag::stats.linkFail.fetch_add(1) + 1;
        gldiag::logFailure("shader LINK FAILED program=%u", (unsigned long)((value << 8) | (program & 0xFF)));
    }
}
static GLenum w_glCheckFramebufferStatus(GLenum target) {
    auto status = glCheckFramebufferStatus(target);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        auto value = gldiag::stats.fboBad.fetch_add(1) + 1;
        gldiag::logFailure("framebuffer INCOMPLETE status=%04x", (unsigned long)((value << 8) | (status & 0xFF)));
    }
    return status;
}
static void gldiagSummary(unsigned frames) {
    nxprogram::summary();
    auto& s = gldiag::stats;
    compatLogFmt("GLDIAG frames=%u drawArrays=%lu drawElements=%lu instanced=%lu programs=%lu linkFail=%lu fboBad=%lu",
        frames, s.drawArrays.load(), s.drawElements.load(), s.drawInstanced.load(),
        s.programs.load(), s.linkFail.load(), s.fboBad.load());
}


// ─── ARM32 (AArch32) EABI helpers ───────────────────────────────────────────
// armeabi-v7a compilers emit these instead of plain memcpy/memset for aggregate
// copies and initialisers, so a 32-bit game reaches them constantly even though
// its source never mentions them. They do not exist on arm64 at all, which is
// why nothing needed them until now.
//
// The argument order is the trap: __aeabi_memset takes (dest, n, c) — length
// before the fill byte — which is the reverse of memset. Wiring it straight
// through would fill with the length and set the count from the colour value,
// and the corruption would look nothing like a missing symbol.
extern "C" {
static void* ae_memcpy (void* d, const void* s, size_t n) { return memcpy(d, s, n); }
static void* ae_memmove(void* d, const void* s, size_t n) { return memmove(d, s, n); }
static void  ae_memset (void* d, size_t n, int c)         { memset(d, c, n); }
static void  ae_memclr (void* d, size_t n)                { memset(d, 0, n); }
}

// ─── OpenSL ES ──────────────────────────────────────────────────────────────
// cocos2d-x asks for OpenSL when it is present and falls back to its Java audio
// path when the engine cannot be created. Returning failure from slCreateEngine
// is therefore not a stub that breaks sound — it is the documented way to tell
// the game to use the path we already implement, which is the one HCR's audio
// runs through today. The SL_IID_* symbols are data, and cocos2d-x takes their
// addresses before it ever checks whether the engine exists, so they have to
// resolve to something readable.
static const uint32_t kSlIidStorage[16] = {0};
static int32_t sl_createEngine(void*, uint32_t, const void*, uint32_t,
                               const void*, const void*) {
    compatLog("OpenSL: slCreateEngine → not supported, game will use its Java audio path");
    return 0x0000000C;   // SL_RESULT_FEATURE_UNSUPPORTED
}

// ─── Assorted libc the 32-bit build reaches for ─────────────────────────────
static long   stub_lround (double x)      { return (long)(x < 0 ? x - 0.5 : x + 0.5); }
static long   stub_lroundf(float  x)      { return (long)(x < 0 ? x - 0.5f : x + 0.5f); }
static long long stub_llround(double x)   { return (long long)(x < 0 ? x - 0.5 : x + 0.5); }
static float  stub_remainderf(float a, float b) { return remainderf(a, b); }
static float  stub_erff (float x)         { return erff(x); }
static float  stub_erfcf(float x)         { return erfcf(x); }

static void*  stub_memmem(const void* h, size_t hl, const void* n, size_t nl) {
    if (!nl || hl < nl) return nullptr;
    const unsigned char* hp = (const unsigned char*)h;
    for (size_t i = 0; i + nl <= hl; i++)
        if (memcmp(hp + i, n, nl) == 0) return (void*)(hp + i);
    return nullptr;
}

static char* stub_inet_ntoa(uint32_t addr) {
    static char buf[16];
    unsigned char* b = (unsigned char*)&addr;
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return buf;
}
static const char* stub_gai_strerror(int) { return "name resolution unavailable"; }
static void* stub_getprotobyname(const char*) { return nullptr; }
static int   stub_mlock(const void*, size_t) { return 0; }   // nothing is paged out here
static long  stub_pathconf(const char*, int) { return -1; }

// The *at() family, resolved against the process CWD — Switch has no directory
// file descriptors, and every caller here passes AT_FDCWD anyway.
static int stub_openat(int dir,const char* path,int flags, ...) {
    if(!path || (dir!=-100 && *path!='/' && !strchr(path,':'))){errno=95;return -1;}
    if(!(flags&0x40))return stub_open(path,flags);
    va_list va;va_start(va,flags);int mode=va_arg(va,int);va_end(va);
    return stub_open(path,flags,mode);
}
static int stub_unlinkat(int dir,const char* path,int flags){return guestfs::unlinkAt(dir,path,flags);}
static int stub_utimensat(int, const char*, const void*, int) { return 0; }
static int stub_fchmodat(int, const char*, mode_t, int) { return 0; }

static void stub_assert2(const char* f, int l, const char* fn, const char* m) {
    compatLogFmt("game assert: %s:%d %s: %s", f ? f : "?", l, fn ? fn : "?", m ? m : "?");
    abort();
}
static void stub_android_log_assert(const char* cond, const char* tag, const char* fmt, ...) {
    char b[512]; va_list va; va_start(va, fmt);
    vsnprintf(b, sizeof(b), fmt ? fmt : "", va); va_end(va);
    compatLogFmt("android_log_assert [%s] %s: %s", tag ? tag : "?", cond ? cond : "?", b);
    abort();
}
static void stub_FD_CLR_chk(int, void*, size_t) {}

// newlib has no fdopendir — its DIR is not built from a descriptor. Every
// caller in this game reaches it through the *at() family it also cannot use,
// so failing cleanly with EBADF is both honest and what those callers already
// handle.
static void* stub_fdopendir(int) { errno = EBADF; return nullptr; }

// newlib has no sigsetjmp/siglongjmp — it has no signal masks to save. The
// plain pair is behaviourally identical here, and the saved-mask argument is
// simply ignored rather than pretending a mask was restored.
static int  stub_sigsetjmp(jmp_buf env, int) { return setjmp(env); }
static void stub_siglongjmp(jmp_buf env, int v) { longjmp(env, v); }

// GL_OES_mapbuffer. Desktop-style glMapBuffer exists in our GLES headers under
// the core name; the OES entry points are the same call under the extension's
// spelling, which is what a 2012-era cocos2d-x build asks for.
static void* stub_glMapBufferOES(unsigned target, unsigned access) {
    return glMapBufferRange(target, 0, 0, access);
}
static unsigned char stub_glUnmapBufferOES(unsigned target) {
    return (unsigned char)glUnmapBuffer(target);
}

// ARM exception-index lookup. Only reached when C++ unwinds through 32-bit
// frames; returning null means "no unwind data here", which turns an unwind
// into a terminate rather than a jump through a wild pointer.
static const void* stub_dl_unwind_find_exidx(const void*, int* count) {
    if (count) *count = 0;
    return nullptr;
}


// ─── Remaining 32-bit imports ───────────────────────────────────────────────
// Bionic's _FORTIFY_SOURCE variants. The extra argument is the compiler's idea
// of the destination size; honouring it is the whole point, so these bound the
// copy rather than forwarding and ignoring it.
static char* stub_fgets_chk(char* d, int n, FILE* f, size_t dsz) {
    if ((size_t)n > dsz) n = (int)dsz;
    return fgets(d, n, f);
}
static char* stub_strncpy_chk(char* d, const char* s, size_t n, size_t dsz) {
    if (n > dsz) n = dsz;
    return strncpy(d, s, n);
}
static char* stub_strrchr_chk(const char* s, int c, size_t) { return (char*)strrchr(s, c); }

static const char* g_progname = "viridite";
static const char* stub_getprogname(void) { return g_progname; }

static void     stub_arc4random_buf(void* b, size_t n) { if (b && n) randomGet(b, n); }
static uint32_t stub_arc4random_uniform(uint32_t upper) {
    if (upper < 2) return 0;
    uint32_t r = 0; randomGet(&r, sizeof(r));
    return r % upper;
}

static int stub_asprintf(char** out, const char* fmt, ...) {
    if (!out) return -1;
    va_list a, b; va_start(a, fmt); va_copy(b, a);
    int n = vsnprintf(nullptr, 0, fmt, a); va_end(a);
    if (n < 0) { va_end(b); return -1; }
    *out = (char*)malloc((size_t)n + 1);
    if (!*out) { va_end(b); return -1; }
    vsnprintf(*out, (size_t)n + 1, fmt, b); va_end(b);
    return n;
}
static void stub_vsyslog(int, const char* fmt, va_list a) {
    char b[512]; vsnprintf(b, sizeof(b), fmt ? fmt : "", a); compatLog(b);
}
static char* stub_strndup(const char* s, size_t n) {
    if (!s) return nullptr;
    size_t l = 0; while (l < n && s[l]) l++;
    char* r = (char*)malloc(l + 1);
    if (r) { memcpy(r, s, l); r[l] = 0; }
    return r;
}
static void stub_setbuf(FILE* f, char* b) { setvbuf(f, b, b ? _IOFBF : _IONBF, BUFSIZ); }
static int  stub_pause(void) { errno = EINTR; return -1; }   // no signals to wait for

// ARM32 cache maintenance. The interpreter fetches through the same memory it
// writes, so there is no instruction cache to keep coherent — but a game that
// self-modifies expects the call to exist and to succeed.
static int stub_cacheflush(long, long, long) { return 0; }

// epoll. Nothing here polls descriptors that would ever become ready, so these
// fail rather than pretending to watch something.
static int stub_epoll_create(int)            { errno = ENOSYS; return -1; }
static int stub_epoll_ctl(int,int,int,void*) { errno = ENOSYS; return -1; }
static int stub_epoll_wait(int,void*,int,int){ errno = ENOSYS; return -1; }
// Horizon does not expose Linux file notifications. Firebase's optional
// messaging worker checks for -1 before entering its notification loop.
static int nxInotifyInit(){errno=38;return -1;} // Android ENOSYS
static int nxInotifyAddWatch(int,const char*,uint32_t){errno=38;return -1;}
static int stub_inotify_rm_watch(int,int)    { errno = ENOSYS; return -1; }
static int stub_tgkill(int,int,int)          { errno = ENOSYS; return -1; }

// Process creation. There is one process here and no way to make another, so
// these fail rather than appearing to fork — the crash-reporter libraries that
// call them handle the failure by not reporting, which is the outcome we want
// anyway.
static int   stub_execv (const char*, char* const[])             { errno = ENOSYS; return -1; }
static int   stub_execvpe(const char*, char* const[], char* const[]) { errno = ENOSYS; return -1; }
static pid_t stub_getppid(void)                                   { return 1; }
static pid_t stub_wait4(pid_t, int* st, int, void*) { if (st) *st = 0; errno = ECHILD; return -1; }
static long  stub_lrint(double x) { return (long)(x < 0 ? x - 0.5 : x + 0.5); }

static time_t stub_timegm(struct tm* t) {
    // mktime applies the local timezone; UTC here means undoing that, and the
    // Switch runs UTC anyway, so the correction is normally zero.
    if (!t) return (time_t)-1;
    time_t local = mktime(t);
    if (local == (time_t)-1) return local;
    struct tm probe = {};
    time_t zero = 0;
    gmtime_r(&zero, &probe);
    return local - mktime(&probe);
}

static intmax_t  stub_strtoimax (const char* s, char** e, int b) { return strtoll(s, e, b); }
static uintmax_t stub_strtoumax (const char* s, char** e, int b) { return strtoull(s, e, b); }

// ─── Android-specific ────────────────────────────────────────────────────────
static void stub_android_abort_msg(const char* msg) {
    compatLogFmt("android_abort_message: %s", msg ? msg : "");
}

// ─── syslog ──────────────────────────────────────────────────────────────────
static void stub_openlog(const char* id, int, int) {
    compatLogFmt("openlog: %s", id ? id : "");
}
static void stub_closelog(void) {}
static void stub_syslog(int, const char* fmt, ...) {
    char buf[512]; va_list va; va_start(va, fmt);
    vsnprintf(buf, sizeof(buf), fmt, va); va_end(va);
    compatLog(buf);
}

// ─── Locale POSIX extensions (stub — newlib may lack these) ──────────────────
typedef void* bnx_locale_t;
static bnx_locale_t stub_newlocale(int, const char*, bnx_locale_t) { return (bnx_locale_t)1; }
static void stub_freelocale(bnx_locale_t) {}
static bnx_locale_t stub_uselocale(bnx_locale_t) { return (bnx_locale_t)1; }
static int stub_mb_cur_max(void) { return 1; }

// ─── strtod/strtoll locale variants ─────────────────────────────────────────
static long long        stub_strtoll_l(const char* s, char** e, int b, void*) { return strtoll(s, e, b); }
static unsigned long long stub_strtoull_l(const char* s, char** e, int b, void*) { return strtoull(s, e, b); }
static long double      stub_strtold_l(const char* s, char** e, void*)        { return strtold(s, e); }

// ─── Bionic fortified wrappers ────────────────────────────────────────────────
static char* chk_strncat(char* dst,const char* src,size_t len,size_t capacity) {
    size_t used=strnlen(dst,capacity);
    if (used==capacity || strnlen(src,len)>=capacity-used) abort();
    return strncat(dst,src,len);
}
static int logBufferWrite(int, int priority,const char* tag,const char* message) {
    const char* text=message ? message : "";
    compatLogFmt("Android[%d] %s: %s",priority,tag?tag:"",text);
    return int(strlen(text));
}
static size_t  chk_strlen(const char* s, size_t)               { return strlen(s); }
static void*   chk_memcpy(void* d, const void* s, size_t n, size_t)   { return memcpy(d,s,n); }
static void*   chk_memmove(void* d, const void* s, size_t n, size_t)  { return memmove(d,s,n); }
static char*   chk_strcat(char* d, const char* s, size_t)     { return strcat(d,s); }
static char*   chk_strcpy(char* d, const char* s, size_t)     { return strcpy(d,s); }
static char*   chk_strncpy(char* d, const char* s, size_t n, size_t, size_t) { return strncpy(d,s,n); }
static int     chk_vsprintf(char* d, int, size_t, const char* f, va_list v)  { return vsprintf(d,f,v); }
static int     chk_vsnprintf(char* d, size_t n, int, size_t, const char* f, va_list v) { return vsnprintf(d,n,f,v); }
static ssize_t chk_read(int fd, void* b, size_t n, size_t)    { return sh_read(fd,b,n); }
static int chk_open2(const char* p,int flags){if(flags&0x40){errno=22;return -1;}return stub_open(p,flags);}

// ─── pthread_mutexattr extras ─────────────────────────────────────────────────
static int pt_mattr_init(void* a)       { if (a) memset(a, 0, 4); return 0; }
static int pt_mattr_destroy(void*)      { return 0; }
static int pt_mattr_settype(void*, int) { return 0; }

// ─── prctl (Linux process/thread control — crash reporters use PR_SET_NAME) ───
static int stub_prctl(int, unsigned long, unsigned long, unsigned long, unsigned long) {
    return 0;
}

// ─── gettid (Linux syscall — thread ID, not in newlib) ──────────────────────
// This returned a constant 1, which made every thread in the process look like
// the same thread to anything that keys on the tid — and il2cpp registers its
// threads that way, so its per-thread bookkeeping all collided on one slot.
// Worse, `gettid() == getpid()` is the standard "am I the main thread?" test,
// and with both pinned to 1 every thread answered yes.
//
// The main thread still returns 1 so that test stays true where it should be;
// every other thread gets a stable id folded out of its TLS block address,
// which is unique per thread, needs no allocation and no lock.
static pid_t stub_gettid(void) {
    if (threadGetCurHandle() == envGetMainThreadHandle()) return 1;
    uintptr_t t = (uintptr_t)armGetTls();
    return (pid_t)(((t >> 8) & 0x3FFFFF) + 1000);
}

// ─── getpid / getuid / getgid ────────────────────────────────────────────────
// newlib has getpid() but shimming it makes it available to the game's .so
static pid_t stub_getpid(void)  { return 1; }
static uid_t stub_getuid(void)  { return 0; }
static gid_t stub_getgid(void)  { return 0; }

// ─── Signal stubs (crash reporters install SIGSEGV/SIGBUS handlers) ─────────
// Return success without actually doing anything — Switch uses its own fault handler
struct BnxSigaction { void* handler; unsigned long flags; void* restorer; uint64_t mask; };
static int stub_sigaction(int, const BnxSigaction*, BnxSigaction*) { return 0; }
static int stub_sigemptyset(uint64_t* s) { if (s) *s = 0; return 0; }
static int stub_sigfillset(uint64_t* s)  { if (s) *s = ~(uint64_t)0; return 0; }
static int stub_sigaddset(uint64_t* s, int sig) {
    if (s && sig > 0 && sig < 64) *s |= (1ULL << (sig - 1));
    return 0;
}
static int stub_sigdelset(uint64_t* s, int sig) {
    if (s && sig > 0 && sig < 64) *s &= ~(1ULL << (sig - 1));
    return 0;
}
static int stub_sigismember(const uint64_t* s, int sig) {
    if (!s || sig <= 0 || sig >= 64) return 0;
    return (*s >> (sig - 1)) & 1;
}
static int stub_kill(pid_t, int)    { return 0; }
static int stub_raise(int)          { return 0; }  // prevent crash reporter self-test
static int stub_pthread_kill(void* target,int sig) {
    if(sig<0 || sig>64)return 22;
    const auto lr=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    const int gc=gcthreads::signal(static_cast<Thread*>(target),sig,lr);
    if(gc>=0)return gc;
    mutexLock(&workersLock);
    bool exists=target && (target==mainGuestThread || target==threadGetSelf() || workers.count(target));
    mutexUnlock(&workersLock);
    if(!exists)return 3;
    if(!sig)return 0;
    compatLogFmt("SIGNAL pthread_kill target=%p signal=%d guest_lr=%p delivery unavailable",
                 target,sig,__builtin_return_address(0));
    return 95; // Bionic ENOTSUP; never acknowledge a signal we did not deliver.
}
static int stub_sigprocmask(int, const uint64_t*, uint64_t*) { return 0; }
static int stub_pthread_sigmask(int, const uint64_t*, uint64_t*) { return 0; }

// ─── mprotect stub (crash reporters may set guard-page permissions) ──────────
static int stub_mprotect(void*, size_t, int) { return 0; }

// ─── pipe / dup / dup2 (crash reporter IPC) ─────────────────────────────────
static int stub_pipe(int fd[2])          { (void)fd; errno = ENOTSUP; return -1; }
static int stub_dup2(int, int)           { errno = ENOTSUP; return -1; }

// ─── ioctl stub ──────────────────────────────────────────────────────────────
static int stub_ioctl(int, unsigned long, void*) { errno = ENOTSUP; return -1; }

// ─── access stub (file existence check) ──────────────────────────────────────


// ─── chmod / fchmod / lstat ──────────────────────────────────────────────────
static int stub_chmod(const char*, mode_t)   { return 0; }
static int stub_fchmod(int, mode_t)          { return 0; }


// ─── pthread_setname_np / pthread_getname_np (thread naming, GNU ext) ────────
static int stub_pthread_setname_np(void*, const char*) { return 0; }
static int stub_pthread_getname_np(void*, char* buf, size_t sz) {
    if (buf && sz > 0) buf[0] = '\0'; return 0;
}
static int stub_pthread_attr_setstack(GuestAttr* a,void* base,size_t bytes){
    if(!a || !base || bytes<16384)return EINVAL;
    return 95; // libnx remaps the stack, so it cannot honour an exact caller-owned address.
}
static int stub_pthread_attr_getstack(const GuestAttr* a,void** base,size_t* bytes){
    if(!a || !base || !bytes)return EINVAL;*base=a->base;*bytes=a->bytes;return 0;
}
static int stub_pthread_attr_setschedpolicy(GuestAttr* a,int policy){
    if(!a)return EINVAL;if(policy!=0)return 95;a->policy=0;return 0;
}
static int stub_pthread_attr_setschedparam(GuestAttr* a,const int* priority){
    if(!a || !priority)return EINVAL;if(*priority!=0)return 95;a->priority=0;return 0;
}
static int stub_pthread_attr_getschedparam(const GuestAttr* a,int* priority){
    if(!a || !priority)return EINVAL;*priority=a->priority;return 0;
}
static int stub_pthread_barrier_init(void*, const void*, unsigned) { return 0; }
static int stub_pthread_barrier_wait(void*) { return 0; }
static int stub_pthread_barrier_destroy(void*) { return 0; }

// ─── getauxval (Android uses AT_HWCAP for NEON detection) ───────────────────
static unsigned long stub_getauxval(unsigned long type) {
    switch (type) {
        case 16: return 0x1001;   // AT_HWCAP: NEON (bit 12) + basic ARM64
        case 26: return 0;        // AT_HWCAP2
        default: return 0;
    }
}

// ─── sleep / usleep (common in init code) ────────────────────────────────────
static unsigned int stub_sleep(unsigned int sec) {
    svcSleepThread((uint64_t)sec * 1000000000ULL); return 0;
}
static int stub_usleep(unsigned int usec) {
    svcSleepThread((uint64_t)usec * 1000ULL); return 0;
}

// ─── clock_nanosleep ──────────────────────────────────────────────────────────
static int stub_clock_nanosleep(int, int, const struct timespec* req, struct timespec*) {
    if (req) svcSleepThread(req->tv_sec * 1000000000LL + req->tv_nsec);
    return 0;
}

// ─── strtod_l / strtof_l locale variants ────────────────────────────────────
static double      stub_strtod_l(const char* s, char** e, void*) { return strtod(s, e); }
static float       stub_strtof_l(const char* s, char** e, void*) { return strtof(s, e); }

// ─── mmap / munmap (crash reporters may use anon mmap for stack unwinding) ───
// Map via memalign as a best-effort fallback; executable mapping not supported.
static void* stub_mmap(void*, size_t len, int, int, int, long) {
    void* p = memalign(0x1000, len);
    if (!p) { errno = ENOMEM; return (void*)(uintptr_t)-1; }
    memset(p, 0, len);
    return p;
}
static int stub_munmap(void* p, size_t) { free(p); return 0; }

// ─── __register_atfork (pthread fork support — no-op on Switch) ─────────────
static int stub_register_atfork(void*, void*, void*, void*) { return 0; }

// ─── wcsnrtombs / mbsnrtowcs (GNU ext — stub in case newlib lacks them) ──────
static size_t stub_wcsnrtombs(char* d, const wchar_t** src, size_t nwc, size_t len, void*) {
    if (!src || !*src || !len) return 0;
    size_t w = 0;
    while (nwc-- && **src) {
        char mb[MB_LEN_MAX];
        int n = wctomb(mb, *(*src)++);
        if (n <= 0 || w + (size_t)n >= len) break;
        if (d) memcpy(d + w, mb, n);
        w += n;
    }
    if (d && w < len) d[w] = '\0';
    return w;
}
static size_t stub_mbsnrtowcs(wchar_t* d, const char** src, size_t nmc, size_t len, void*) {
    if (!src || !*src) return 0;
    size_t count = 0;
    while (nmc > 0 && **src && count < len) {
        wchar_t wc;
        int n = mbtowc(&wc, *src, nmc);
        if (n <= 0) break;
        if (d) d[count] = wc;
        count++; *src += n; nmc -= (size_t)n;
    }
    return count;
}

// ─── __sF (Bionic stdio backing array for stdin/stdout/stderr) ───────────────
// Bionic defines FILE __sF[3]; our games may reference &__sF[N] as a FILE*.
// Provide a zero-filled placeholder so GOT entries are non-null.
static uint8_t g_fake_sF[3 * 256] = {};

// Anything the game prints to its stdout/stderr (&__sF[1]/&__sF[2]) would hit
// the zeroed fake FILE and vanish — libc++abi's terminate/verbose-abort
// messages included. Detect fake-__sF FILE* and divert the text to the log.
static bool isFakeStdio(FILE* f) {
    uint8_t* p = (uint8_t*)f;
    return p >= g_fake_sF && p < g_fake_sF + sizeof(g_fake_sF);
}
static int sh_vfprintf(FILE* f, const char* fmt, va_list va) {
    if (isFakeStdio(f)) {
        char buf[512];
        vsnprintf(buf, sizeof(buf), fmt ? fmt : "", va);
        // tid tags which thread produced this — e.g. lets us tell whether a
        // libpng decode warning fired on the main/render thread (a real
        // stutter suspect) or a background asset-loader thread (harmless).
        compatLogFmt("game stdio[tid=%p]: %s", (void*)threadGetSelf(), buf);
        return (int)strlen(buf);
    }
    return vfprintf(f, fmt, va);
}
static int sh_fprintf(FILE* f, const char* fmt, ...) {
    va_list va; va_start(va, fmt);
    int r = sh_vfprintf(f, fmt, va);
    va_end(va);
    return r;
}
static int sh_fputs(const char* s, FILE* f) {
    if (isFakeStdio(f)) { compatLogFmt("game stdio[tid=%p]: %s", (void*)threadGetSelf(), s ? s : ""); return 0; }
    return fputs(s, f);
}
static size_t sh_fwrite(const void* p, size_t sz, size_t n, FILE* f) {
    if (isFakeStdio(f)) {
        char buf[512];
        size_t c = sz * n < sizeof(buf) - 1 ? sz * n : sizeof(buf) - 1;
        memcpy(buf, p, c); buf[c] = '\0';
        compatLogFmt("game stdio[tid=%p]: %s", (void*)threadGetSelf(), buf);
        return n;
    }
    return fwrite(p, sz, n, f);
}
static int sh_fputc(int c, FILE* f)  { if (isFakeStdio(f)) return c; return fputc(c, f); }
static int sh_fflush(FILE* f)        { if (isFakeStdio(f)) return 0; return fflush(f); }

// ─── Stack protection (Bionic provides these; stub for newlib) ────────────────
extern "C" { uintptr_t nx_guest__stack_chk_guard = 0xDEAD0BEEF; }
extern "C" void nx_guest__stack_chk_fail(void) {
    compatLog("FATAL: stack smash detected");
    abort();
}
extern "C" void nx_guest__cxa_pure_virtual(void) {
    compatLog("game called nx_guest__cxa_pure_virtual (pure virtual method call)");
    logTermCaller("pure virtual call", __builtin_return_address(0));
    abort();
}
static int nx_guest__cxa_atexit(void*, void*, void*) { return 0; }

// ─── Unwind stubs ────────────────────────────────────────────────────────────
// _Unwind_* are already in libgcc; just declare externs so we can take their address.
// __gnu_unwind_frame is ARM-specific; define a stub only if libgcc doesn't have it.
extern "C" {
    void _Unwind_Resume(void*);
    void* _Unwind_GetLanguageSpecificData(void*);
    uintptr_t _Unwind_GetIP(void*);
    void _Unwind_SetIP(void*, uintptr_t);
    uintptr_t _Unwind_GetRegionStart(void*);
}
static void stub_gnu_unwind_frame(void*, void*) {}

// ─── Unity / IL2CPP unresolved-symbol gap fillers ─────────────────────────────
// libunity.so + libil2cpp.so import a batch of Bionic libc / Android symbols
// that our shim table didn't list, so the ELF loader poisoned them with
// 0xBAD0BAD0BAD00000 — and the first libunity static constructor to touch one
// (ctor 32, which indexed the poisoned `_ctype_` table) hard-faulted to the
// Atmosphère screen. These provide safe implementations/stubs so those symbols
// resolve instead of poisoning. Network/process ops are deliberately failed
// (there is no networking or multi-process on this target, same posture as the
// existing socket stubs); filesystem ops fail gracefully; profiling markers are
// no-ops. Signatures are approximate C-ABI — extra register args are harmless.

// _ctype_: Bionic's ctype classification table, referenced directly by inlined
// isX()/toX() macros in Unity/IL2CPP. It's indexed `_ctype_[c+1]` for a byte c,
// so the symbol address must point at the "EOF slot", one before the byte-0
// entry. We over-allocate 128 bytes of zeros on each side so a stray signed-
// char index (the exact thing that faulted at poison-4) lands in mapped,
// zeroed memory instead of crashing.
static unsigned char g_ctype_storage[128 + 1 + 256 + 128];
static const unsigned char* g_ctype_base = nullptr;  // points at the [c+1]=EOF slot
struct CtypeInit {
    CtypeInit() {
        // Bit flags match Bionic/BSD <ctype.h>: _U _L _N _S _P _C _X _B.
        enum { _CU=0x01,_CL=0x02,_CN=0x04,_CS=0x08,_CP=0x10,_CC=0x20,_CX=0x40,_CB=0x80 };
        unsigned char* t = g_ctype_storage + 128;  // t[0] = EOF slot, t[c+1] = byte c
        for (int c = 0; c < 256; c++) {
            unsigned char f = 0;
            if (c >= 'A' && c <= 'Z') f |= _CU;
            if (c >= 'a' && c <= 'z') f |= _CL;
            if (c >= '0' && c <= '9') f |= _CN;
            if (c == ' ' || (c >= '\t' && c <= '\r')) f |= _CS;
            if (c == ' ') f |= _CB;
            if ((c>='!'&&c<='/')||(c>=':'&&c<='@')||(c>='['&&c<='`')||(c>='{'&&c<='~')) f |= _CP;
            if (c < 0x20 || c == 0x7f) f |= _CC;
            if ((c>='0'&&c<='9')||(c>='A'&&c<='F')||(c>='a'&&c<='f')) f |= _CX;
            t[c + 1] = f;
        }
        g_ctype_base = t;  // _ctype_ symbol resolves here
    }
};
static CtypeInit g_ctype_init;
// Resolved lazily in shimResolve so the static-init ordering can't hand back a
// null base (see the _ctype_ special-case there).

// ── string / memory ──
static char* stub_strdup(const char* s) {
    if (!s) return nullptr;
    size_t n = strlen(s) + 1;
    char* p = (char*)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
static char* stub_strsep(char** stringp, const char* delim) {
    char* s = stringp ? *stringp : nullptr;
    if (!s) return nullptr;
    char* p = s + strcspn(s, delim);
    if (*p) { *p = '\0'; *stringp = p + 1; } else { *stringp = nullptr; }
    return s;
}
static size_t stub_strlcpy(char* dst, const char* src, size_t size) {
    size_t sl = strlen(src);
    if (size) { size_t n = (sl >= size) ? size - 1 : sl; memcpy(dst, src, n); dst[n] = '\0'; }
    return sl;
}

// ── math ──
static float  stub_isnanf(float x)  { return x != x; }
static double stub_remainder(double x, double y) { return remainder(x, y); }
typedef struct { int quot; int rem; } stub_div_t;
static stub_div_t stub_div(int n, int d) { stub_div_t r; r.quot = d ? n/d : 0; r.rem = d ? n%d : 0; return r; }

// ── filesystem (fail gracefully; nothing here needs them to succeed) ──
static int  stub_unlink(const char*)             { errno = EROFS; return -1; }
static int  stub_rmdir(const char*)              { errno = EROFS; return -1; }
static int  stub_truncate(const char*, long)     { errno = EROFS; return -1; }
static int  stub_ftruncate(int, long)            { errno = EROFS; return -1; }
static long stub_lseek64(int fd, long off, int w){ return lseek(fd, off, w); }
static int  stub_flock(int, int)                 { return 0; }
static int  stub_utime(const char*, const void*) { return 0; }

static int  stub_fscanf(FILE*, const char*, ...) { return -1; /* EOF */ }
static int  stub_tcflush(int, int)               { return 0; }

// ── process / scheduling / signals (single-process, no ptrace) ──
static int    stub_getpriority(int, int)         { return 0; }
static int    stub_setpriority(int, int, int)    { return 0; }
static long   stub_ptrace(int, ...)              { errno = EPERM; return -1; }
static int    stub_getpagesize(void)             { return 0x1000; }
static void*  stub_getpwuid(unsigned)            { return nullptr; }
static int    stub_sigsuspend(const void*)       { errno = EINTR; return -1; }
static int    stub_clock_getres(int, struct timespec* ts) { if (ts) { ts->tv_sec = 0; ts->tv_nsec = 1; } return 0; }
static int    stub_uname(void* buf)              { if (buf) memset(buf, 0, 6 * 65); return 0; }

// ── pthread extras ──
[[noreturn]] static void pt_exit(void* result) {
    if (ownGameThread) ownGameThread->ret = result;
    androidTlsReleaseThread();
    threadExit();
}
static int    stub_pthread_atfork(void*, void*, void*) { return 0; }

static int    stub_pthread_condattr_init(void* a)      { if (a) *(uint32_t*)a = 0; return 0; }
static int    stub_pthread_condattr_destroy(void*)     { return 0; }
// Bionic encodes the clock inside the condattr. Record MONOTONIC as our bit-31
// tag; pt_cond_init copies it into the cond so timedwait reads the right clock.
static int    stub_pthread_condattr_setclock(void* a, int clock) {
    if (!a) return 22;
    if (clock == 1 /* CLOCK_MONOTONIC */)      *(uint32_t*)a |= kCondMonotonic;
    else if (clock == 0 /* CLOCK_REALTIME */)  *(uint32_t*)a &= ~kCondMonotonic;
    else return 22;
    return 0;
}
static int    stub_pthread_condattr_getclock(const void* a, int* out) {
    if (!a || !out) return 22;
    *out = (*(const uint32_t*)a & kCondMonotonic) ? 1 : 0;
    return 0;
}


// ── networking (no network on this target — fail like the existing socket stubs) ──
static unsigned long stub_inet_addr(const char*)                 { return 0xFFFFFFFFUL; }
static const char*   stub_inet_ntop(int, const void*, char* dst, unsigned) { if (dst) dst[0] = '\0'; return dst; }
static int           stub_inet_pton(int, const char*, void*)     { return 0; }
static int           stub_getaddrinfo(const char* host, const char* svc, const void*, void** res) {
    char d[192];
    snprintf(d, sizeof(d), "%s%s%s", host ? host : "?", svc ? ":" : "", svc ? svc : "");
    logNetProbe("getaddrinfo", d);
    if (res) *res = nullptr;
    return -2;  // EAI_NONAME
}
static void          stub_freeaddrinfo(void*)                    {}
static int           stub_getnameinfo(const void*, unsigned, char*, unsigned, char*, unsigned, int) { return -2; }
static int           stub_gethostname(char* n, size_t l)         { if (n && l) { strncpy(n, "switch", l - 1); n[l-1] = '\0'; } return 0; }
static void*         stub_gethostbyaddr(const void*, int, int)   { return nullptr; }
static long          stub_recvfrom(int, void*, size_t, int, void*, void*) { errno = ENOTCONN; return -1; }
static long          stub_recvmsg(int, void*, int)               { errno = ENOTCONN; return -1; }
static long          stub_sendmsg(int, const void*, int)         { errno = ENOTCONN; return -1; }
static int           stub_shutdown(int, int)                     { return 0; }

// ── Android platform ──
static int   stub_system_property_get(const char*, char* value) { if (value) value[0] = '\0'; return 0; }
// VNX-Unity-Runtime rule: our JNI answers for any non-null surface jobject (the
// sentinel, a holder's getSurface result, a Unity-created Surface). Returning
// nullptr for "unrecognized" objects handed Unity's own chain a zero window —
// exactly the shape that ended up in the 0x0 camera-target reports.
static void* stub_ANativeWindow_fromSurface(void*, void* surface){
    if (!surface) return nullptr;
    if (surface != nxSurfaceObject()) {
        static std::atomic<unsigned> logged{0};
        if (logged.fetch_add(1) < 4)
            compatLogFmt("ANativeWindow_fromSurface non-sentinel object %p → default window", surface);
    }
    return &compatGet()->window;
}
static int   stub_ASensorEventQueue_hasEvents(void*)            { return 0; }
static void  stub_google_region(void)                           {}  // profiling markers — no-op

// ── wide char extras ──
static unsigned stub_wctype(const char*)             { return 0; }
static int      stub_iswctype(unsigned, unsigned)    { return 0; }
static size_t   stub_wcsftime(wchar_t* s, size_t m, const wchar_t*, const void*) { if (m) s[0] = 0; return 0; }

// I/O vector write — implement over the existing fd write path.
static long stub_writev(int fd, const void* iov_in, int cnt) {
    struct IoVec { void* base; size_t len; };
    const IoVec* iov = (const IoVec*)iov_in;
    long total = 0;
    for (int i = 0; i < cnt; i++) {
        long n = write(fd, iov[i].base, iov[i].len);
        if (n < 0) return total ? total : -1;
        total += n;
        if ((size_t)n < iov[i].len) break;
    }
    return total;
}

// ─── Shim table ──────────────────────────────────────────────────────────────

// ─── Coverage gaps found by auditing a real session's unresolved list ────────
// Every symbol an .so imports and we don't provide is a landmine: it's poisoned
// and the game only dies if it ever reaches it, which is what makes these show
// up as unrelated game-specific bugs much later. These came from Brain It On's
// 30 unresolved imports, but nothing here is game-specific — they're ordinary
// libc/zlib/Android surface that any NDK title can reference.

// zlib. The Core already links -lz, so these are straight passthroughs; games
// use them to decompress their own assets, and an unresolved inflate is a
// silent asset-loading failure rather than an obvious crash.
// (declarations come from <zlib.h>, included above)

// Android's system-property store. There is no property service here, so the
// honest answer is "no such property" — 0 length, empty value. Games use it for
// device fingerprinting and feature checks and cope with absence.
static const void* stub_system_property_find(const char*) { return nullptr; }
static int stub_system_property_read(const void*, char* name, char* value) {
    if (name)  name[0]  = '\0';
    if (value) value[0] = '\0';
    return 0;
}

// The remainder of the audited gap. Each is either a real implementation the
// toolchain lacks, or a stub whose failure mode is the one the caller already
// has to handle.
static void* stub_memrchr(const void* sv, int c, size_t n) {
    const unsigned char* p = (const unsigned char*)sv;
    while (n--) if (p[n] == (unsigned char)c) return (void*)(p + n);
    return nullptr;
}
// sincos is a GNU convenience wrapper; computing both is exactly its contract.
static void stub_sincos(double x, double* s, double* c) {
    if (s) *s = sin(x);
    if (c) *c = cos(x);
}
// Socket calls that can't work without a Berkeley socket a game actually owns.
// Returning an error is honest; pretending success would corrupt its state.
static int stub_getpeername(int, void*, unsigned*) { errno = ENOTCONN; return -1; }
static long stub_sendto(int, const void*, size_t, int, const void*, unsigned) {
    errno = ENOTSOCK; return -1;
}
static long stub_sendfile(int, int, void*, size_t) { errno = ENOSYS; return -1; }

// basename. <libgen.h> declares it but this libc doesn't implement it, so the
// table entry linked against nothing. POSIX semantics: last path component,
// "." for an empty or null path, and trailing slashes ignored.
static char* stub_basename(char* path) {
    static char dot[] = ".";
    if (!path || !*path) return dot;
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') path[--n] = '\0';   // strip trailing /
    char* slash = strrchr(path, '/');
    if (!slash) return path;
    if (slash[1]) return slash + 1;
    return slash == path ? path : dot;                       // "/" -> "/"
}

// drand48 family. Not exposed by this toolchain's headers, and games use it
// for ordinary pseudo-randomness rather than anything reproducible across
// platforms, so the standard 48-bit LCG is implemented directly.
static unsigned long long g_rand48 = 0x1234ABCD330EULL;
static void stub_srand48(long seed) {
    g_rand48 = ((unsigned long long)(unsigned long)seed << 16) | 0x330EULL;
}
static long stub_lrand48(void) {
    g_rand48 = (0x5DEECE66DULL * g_rand48 + 0xB) & 0xFFFFFFFFFFFFULL;
    return (long)(g_rand48 >> 17);          // top 31 bits, as specified
}
static long stub_mrand48(void) {
    g_rand48 = (0x5DEECE66DULL * g_rand48 + 0xB) & 0xFFFFFFFFFFFFULL;
    return (long)(int)(g_rand48 >> 16);     // signed 32-bit
}
static double stub_drand48(void) {
    g_rand48 = (0x5DEECE66DULL * g_rand48 + 0xB) & 0xFFFFFFFFFFFFULL;
    return (double)g_rand48 / 281474976710656.0;   // / 2^48
}

// Process identity. Horizon has no users or groups; report root consistently
// rather than inventing an id that some check might treat as unprivileged.
static unsigned stub_getegid(void) { return 0; }
static unsigned stub_geteuid(void) { return 0; }
static int stub_getpwuid_r(unsigned, void*, char*, size_t, void** result) {
    if (result) *result = nullptr;
    return 0;                       // "no such user" — not an error
}

// Android sees the application's allowed CPUs. Physical host workers
// remain pinned separately by pt_create.
static int stub_sched_getaffinity(int, size_t len, void* mask) {
    if(!mask){errno=EFAULT;return -1;}
    u64 allowed=0;
    if(R_FAILED(svcGetInfo(&allowed,InfoType_CoreMask,CUR_PROCESS_HANDLE,0)) || !allowed){
        errno=EIO;return -1;
    }
    if(len<sizeof(allowed)){errno=EINVAL;return -1;}
    memset(mask,0,len);
    memcpy(mask,&allowed,sizeof(allowed));
    return 0;
}
static int stub_sched_setaffinity(int, size_t, const void*) { return 0; }

// Sockets a game may reference but can't meaningfully use here.
static int stub_socketpair(int, int, int, int sv[2]) {
    if (sv) { sv[0] = -1; sv[1] = -1; }
    errno = EAFNOSUPPORT;
    return -1;
}
static unsigned stub_if_nametoindex(const char*) { return 0; }

// Filesystem calls newlib doesn't carry. Failing loudly here is better than a
// silent no-op: a game that relies on a hard link and gets a lie will corrupt
// its own state later, whereas EPERM is a case it already has to handle.
static int stub_link(const char*, const char*)      { errno = EPERM;  return -1; }
static int stub_futimens(int, const void*)          { return 0; }   // timestamps are cosmetic

struct ShimEntry { const char* name; void* ptr; };

static const ShimEntry g_shims[] = {
    // ── zlib (linked; games decompress their own assets with it) ───────────
    {"zlibVersion",     (void*)&zlibVersion}, {"zError",(void*)&zError},
    {"inflate",         (void*)inflate},
    {"inflateEnd",      (void*)inflateEnd},
    {"inflateInit_",    (void*)inflateInit_},
    {"inflateInit2_",   (void*)inflateInit2_},
    {"inflateReset",    (void*)inflateReset},
    {"deflate",         (void*)deflate},
    {"deflateEnd",      (void*)deflateEnd},
    {"deflateInit_",    (void*)deflateInit_},
    {"deflateInit2_",   (void*)deflateInit2_},
    {"crc32",           (void*)crc32},
    {"adler32",         (void*)adler32},
    {"uncompress",      (void*)uncompress},
    {"compress",        (void*)compress},

    // ── libc the toolchain already provides ────────────────────────────────
    {"isgraph",         (void*)&::isgraph},
    {"nearbyintf",      (void*)&::nearbyintf},
    {"perror",          (void*)&::perror},
    {"strcspn",         (void*)strcspn},
    {"memrchr",         (void*)stub_memrchr},
    {"sincos",          (void*)stub_sincos},
    {"setvbuf",         (void*)setvbuf},
    {"basename",        (void*)stub_basename},
    {"lldiv",           (void*)lldiv},
    {"logb",            (void*)logb},
    {"scalbn",          (void*)scalbn},
    {"srand48",         (void*)stub_srand48},
    {"lrand48",         (void*)stub_lrand48},
    {"mrand48",         (void*)stub_mrand48},
    {"drand48",         (void*)stub_drand48},
    {"fnmatch",         (void*)fnmatch},

    // ── Android / POSIX surface with no Horizon equivalent ─────────────────
    {"__system_property_find", (void*)stub_system_property_find},
    {"__system_property_read", (void*)stub_system_property_read},
    {"getegid",         (void*)stub_getegid},
    {"geteuid",         (void*)stub_geteuid},
    {"getpwuid_r",      (void*)stub_getpwuid_r},
    {"sched_getaffinity", (void*)stub_sched_getaffinity},
    {"sched_setaffinity", (void*)stub_sched_setaffinity},
    {"socketpair",      (void*)stub_socketpair},
    {"getpeername",     (void*)stub_getpeername},
    {"sendto",          (void*)stub_sendto},
    {"sendfile",        (void*)stub_sendfile},
    {"sem_timedwait",   (void*)stub_sem_timedwait},
    {"if_nametoindex",  (void*)stub_if_nametoindex},
    {"link",            (void*)stub_link},
    {"futimens",        (void*)stub_futimens},

    // ── liblog ──────────────────────────────────────────────────────────────
    {"__android_log_print",     (void*)android_log_print},
    {"__android_log_write",     (void*)android_log_write},
    {"__android_log_vprint",    (void*)android_log_vprint},
    {"__android_log_buf_print", (void*)android_log_buf_print},

    // ── libc / newlib passthrough ────────────────────────────────────────────
    {"malloc",      (void*)sh_malloc},
    {"free",        (void*)sh_free},
    {"calloc",      (void*)sh_calloc},
    {"realloc",     (void*)sh_realloc},
    {"memalign",    (void*)memalign},
    {"posix_memalign",(void*)stub_posix_memalign},
    {"memcpy",      (void*)memcpy},
    {"memmove",     (void*)memmove},
    {"memset",      (void*)memset},
    {"memcmp",      (void*)memcmp},
    {"memchr",      (void*)memchr},
    {"strlen",      (void*)strlen},
    {"strnlen",     (void*)stub_strnlen},
    {"strcmp",      (void*)strcmp},
    {"strncmp",     (void*)strncmp},
    {"strcasecmp",  (void*)strcasecmp},
    {"strncasecmp", (void*)strncasecmp},
    {"strcpy",      (void*)strcpy},
    {"strncpy",     (void*)strncpy},
    {"strcat",      (void*)strcat},
    {"strncat",     (void*)strncat},
    {"strchr",      (void*)strchr},
    {"strrchr",     (void*)strrchr},
    {"strstr",      (void*)strstr},
    {"strtok",      (void*)strtok},
    {"strtok_r",    (void*)stub_strtok_r},
    {"strtol",      (void*)strtol},
    {"strtoul",     (void*)strtoul},
    {"strtoll",     (void*)strtoll},
    {"strtoull",    (void*)strtoull},
    {"strtof",      (void*)strtof},
    {"strtod",      (void*)strtod},
    {"atoi",        (void*)atoi},
    {"atol",        (void*)atol},
    {"atoll",       (void*)atoll},
    {"atof",        (void*)atof},
    {"sprintf",     (void*)sprintf},
    {"snprintf",    (void*)snprintf},
    {"sscanf",      (void*)sscanf},
    {"printf",      (void*)printf},
    {"fprintf",     (void*)sh_fprintf},
    {"vprintf",     (void*)vprintf},
    {"vfprintf",    (void*)sh_vfprintf},
    {"vsprintf",    (void*)vsprintf},
    {"vsnprintf",   (void*)vsnprintf},
    {"fopen",       (void*)stub_fopen},
    {"fclose",      (void*)sh_fclose},
    {"fread",       (void*)sh_fread},
    {"fwrite",      (void*)sh_fwrite},
    {"fseek",       (void*)sh_fseek},
    {"ftell",       (void*)sh_ftell},
    {"fseeko",      (void*)stub_fseeko},
    {"ftello",      (void*)stub_ftello},
    {"rewind",      (void*)sh_rewind},
    {"fflush",      (void*)sh_fflush},
    {"feof",        (void*)sh_feof},
    {"ferror",      (void*)ferror},
    {"fgets",       (void*)fgets},
    {"fputs",       (void*)sh_fputs},
    {"fgetc",       (void*)sh_fgetc},
    {"fputc",       (void*)sh_fputc},
    {"getc",        (void*)sh_fgetc},
    {"putc",        (void*)putc},
    {"ungetc",      (void*)ungetc},
    {"open",        (void*)stub_open},
    {"open64",      (void*)stub_open},
    {"close",       (void*)sh_close},
    {"read",        (void*)sh_read},
    {"write",       (void*)sh_write},
    {"lseek",       (void*)lseek},
    {"abort",       (void*)sh_abort},
    {"exit",        (void*)sh_exit},
    {"qsort",       (void*)qsort},
    {"bsearch",     (void*)bsearch},
    {"rand",        (void*)rand},
    {"srand",       (void*)srand},
    {"time",        (void*)time},
    {"clock",       (void*)clock},
    {"getenv",      (void*)getenv},
    {"setenv",      (void*)stub_setenv},
    {"unsetenv",    (void*)stub_unsetenv},
    {"__errno",     (void*)bionic_errno},
    {"__stack_chk_fail",   (void*)nx_guest__stack_chk_fail},
    {"__cxa_atexit",       (void*)nx_guest__cxa_atexit},
    {"__cxa_pure_virtual", (void*)nx_guest__cxa_pure_virtual},

    // ── libm passthrough ─────────────────────────────────────────────────────
    {"sin",   (void*)sin},   {"sinf",  (void*)sinf},
    {"cos",   (void*)cos},   {"cosf",  (void*)cosf},
    {"tan",   (void*)tan},   {"tanf",  (void*)tanf},
    {"asin",  (void*)asin},  {"asinf", (void*)asinf},
    {"acos",  (void*)acos},  {"acosf", (void*)acosf},
    {"atan",  (void*)atan},  {"atanf", (void*)atanf},
    {"atan2", (void*)atan2}, {"atan2f",(void*)atan2f},
    {"sqrt",  (void*)sqrt},  {"sqrtf", (void*)sqrtf},
    {"pow",   (void*)pow},   {"powf",  (void*)powf},
    {"exp",   (void*)exp},   {"expf",  (void*)expf},
    {"exp2",  (void*)exp2},  {"exp2f", (void*)exp2f},
    {"log",   (void*)log},   {"logf",  (void*)logf},
    {"log2",  (void*)log2},  {"log2f", (void*)log2f},
    {"log10", (void*)log10}, {"log10f",(void*)log10f},
    {"floor", (void*)floor}, {"floorf",(void*)floorf},
    {"ceil",  (void*)ceil},  {"ceilf", (void*)ceilf},
    {"round", (void*)round}, {"roundf",(void*)roundf},
    {"fabs",  (void*)fabs},  {"fabsf", (void*)fabsf},
    {"fmod",  (void*)fmod},  {"fmodf", (void*)fmodf},
    {"fmin",  (void*)fmin},  {"fminf", (void*)fminf},
    {"fmax",  (void*)fmax},  {"fmaxf", (void*)fmaxf},
    {"hypot", (void*)hypot}, {"hypotf",(void*)hypotf},
    {"ldexp", (void*)ldexp}, {"ldexpf",(void*)ldexpf},
    {"frexp", (void*)frexp}, {"frexpf",(void*)frexpf},
    {"modf",  (void*)modf},  {"modff", (void*)modff},
    {"trunc", (void*)trunc}, {"truncf",(void*)truncf},
    {"copysign",(void*)copysign}, {"copysignf",(void*)copysignf},
    {"cbrt",  (void*)cbrt},  {"cbrtf", (void*)cbrtf},
    {"sinh",  (void*)sinh},  {"sinhf", (void*)sinhf},
    {"cosh",  (void*)cosh},  {"coshf", (void*)coshf},
    {"tanh",  (void*)tanh},  {"tanhf", (void*)tanhf},
    // isinf/isnan are macros in C99; provide lambda-wrapped stubs
    {"isinf", (void*)+[](double x) -> int { return std::isinf(x); }},
    {"isnan", (void*)+[](double x) -> int { return std::isnan(x); }},

    // ── pthread stubs ────────────────────────────────────────────────────────
    {"pthread_mutex_init",     (void*)pt_mutex_init},
    {"pthread_mutex_lock",     (void*)pt_mutex_lock},
    {"pthread_mutex_unlock",   (void*)pt_mutex_unlock},
    {"pthread_mutex_trylock",  (void*)pt_mutex_trylock},
    {"pthread_mutex_destroy",  (void*)pt_mutex_destroy},
    {"pthread_cond_init",      (void*)pt_cond_init},
    {"pthread_cond_signal",    (void*)pt_cond_signal},
    {"pthread_cond_broadcast", (void*)pt_cond_broadcast},
    {"pthread_cond_wait",      (void*)pt_cond_wait},
    {"pthread_cond_timedwait", (void*)pt_cond_timedwait},
    {"pthread_cond_destroy",   (void*)pt_cond_destroy},
    {"pthread_rwlock_init",    (void*)pt_rwlock_init},
    {"pthread_rwlock_rdlock",  (void*)pt_rwlock_rdlock},
    {"pthread_rwlock_wrlock",  (void*)pt_rwlock_wrlock},
    {"pthread_rwlock_unlock",  (void*)pt_rwlock_unlock},
    {"pthread_rwlock_destroy", (void*)pt_rwlock_destroy},
    {"pthread_create",         (void*)pt_create},
    {"pthread_join",           (void*)pt_join},
    {"pthread_detach",         (void*)pt_detach},
    {"pthread_self",           (void*)pt_self},
    {"pthread_equal",          (void*)pt_equal},
    {"pthread_key_create",     (void*)guestkeys::create},
    {"pthread_key_delete",     (void*)guestkeys::remove},
    {"pthread_getspecific",    (void*)guestkeys::get},
    {"pthread_setspecific",    (void*)guestkeys::set},
    {"pthread_once",           (void*)nxGuestOnce},
    {"pthread_attr_init",       (void*)pt_attr_init},
    {"pthread_attr_destroy",    (void*)pt_attr_destroy},
    {"pthread_attr_setdetachstate",(void*)pt_attr_setdetachstate},
    {"pthread_attr_setstacksize", (void*)pt_attr_setstacksize},
    {"pthread_attr_getstacksize", (void*)pt_attr_getstacksize},

    // ── libdl ────────────────────────────────────────────────────────────────
    {"dlopen",  (void*)fake_dlopen},
    {"dlsym",   (void*)fake_dlsym},
    {"dlclose", (void*)fake_dlclose},
    {"dlerror", (void*)fake_dlerror},

    // ── libandroid ───────────────────────────────────────────────────────────
    {"AAssetManager_fromJava",      (void*)assetMgr_fromJava},
    {"AAssetManager_open",          (void*)asset_open},
    {"AAssetManager_openDir",       (void*)asset_openDir},
    {"AAssetDir_getNextFileName",   (void*)asset_dirNext},
    {"AAssetDir_rewind",            (void*)asset_dirRewind},
    {"AAssetDir_close",             (void*)asset_dirClose},
    {"AAsset_close",                (void*)asset_close},
    {"AAsset_read",                 (void*)asset_read},
    {"AAsset_seek",                 (void*)asset_seek},
    {"AAsset_seek64",               (void*)asset_seek64},
    {"AAsset_getLength",            (void*)asset_length},
    {"AAsset_getLength64",          (void*)asset_length},
    {"AAsset_getRemainingLength",   (void*)asset_remain},
    {"AAsset_getRemainingLength64", (void*)asset_remain},
    {"AAsset_getBuffer",            (void*)asset_buffer},
    {"AAsset_isAllocated",          (void*)asset_isAllocated},
    {"ANativeWindow_getWidth",      (void*)nwin_getWidth},
    {"ANativeWindow_getHeight",     (void*)nwin_getHeight},
    {"ANativeWindow_getFormat",     (void*)nwin_getFormat},
    {"ANativeWindow_setBuffersGeometry", (void*)nwin_setBuffersGeometry},
    {"ANativeWindow_acquire",       (void*)nwin_acquire},
    {"ANativeWindow_release",       (void*)nwin_release},
    {"ANativeWindow_lock",          (void*)nwin_lock},
    {"ANativeWindow_unlockAndPost", (void*)nwin_unlockAndPost},
    {"ALooper_forThread",           (void*)looper_forThread},
    {"ALooper_prepare",             (void*)looper_prepare},
    {"ALooper_acquire",             (void*)looper_acquire},
    {"ALooper_release",             (void*)looper_release},
    {"ALooper_pollOnce",            (void*)looper_pollOnce},
    {"ALooper_pollAll",             (void*)looper_pollAll},
    {"ALooper_wake",                (void*)looper_wake},
    {"ALooper_addFd",               (void*)looper_addFd},
    {"ALooper_removeFd",            (void*)looper_removeFd},
    {"AInputQueue_getEvent",        (void*)iq_getEvent},
    {"AInputQueue_hasEvents",       (void*)iq_hasEvents},
    {"AInputQueue_finishEvent",     (void*)iq_finishEvent},
    {"AInputEvent_getType",         (void*)ev_getType},
    {"AInputEvent_getSource",       (void*)ev_getSource},
    {"AMotionEvent_getAction",      (void*)ev_getAction},
    {"AMotionEvent_getX",           (void*)ev_getX},
    {"AMotionEvent_getY",           (void*)ev_getY},
    {"AMotionEvent_getPointerCount",(void*)ev_getPointerCount},
    {"AMotionEvent_getPointerId",   (void*)ev_getPointerId},
    {"AMotionEvent_getPressure",    (void*)ev_getPressure},
    {"AMotionEvent_getSize",        (void*)ev_getSize},
    {"AKeyEvent_getKeyCode",        (void*)ev_getKeyCode},
    {"AKeyEvent_getMetaState",      (void*)ev_getMetaState},
    {"AKeyEvent_getAction",         (void*)ev_getAction},
    {"AConfiguration_new",          (void*)acfg_new},
    {"AConfiguration_delete",       (void*)acfg_delete},
    {"AConfiguration_fromAssetManager", (void*)acfg_fromAssetManager},
    {"AConfiguration_getDensity",   (void*)acfg_getDensity},
    {"AConfiguration_getOrientation",(void*)acfg_getOrientation},
    {"AConfiguration_getScreenSize",(void*)acfg_getScreenSize},
    {"AConfiguration_getSdkVersion",(void*)acfg_getSdkVersion},

    // ── unwinding / misc runtime ──────────────────────────────────────────────
    {"_Unwind_Resume",                     (void*)_Unwind_Resume},
    {"_Unwind_GetLanguageSpecificData",    (void*)_Unwind_GetLanguageSpecificData},
    {"_Unwind_GetIP",                      (void*)_Unwind_GetIP},
    {"_Unwind_SetIP",                      (void*)_Unwind_SetIP},
    {"_Unwind_GetRegionStart",             (void*)_Unwind_GetRegionStart},
    {"__gnu_unwind_frame",                 (void*)stub_gnu_unwind_frame},

    // ── EGL passthrough (switch-mesa) ─────────────────────────────────────────
    {"eglGetDisplay",       (void*)eglGetDisplay},
    {"eglInitialize",       (void*)eglInitialize},
    {"eglTerminate",        (void*)eglTerminate},
    {"eglBindAPI",          (void*)eglBindAPI},
    {"eglChooseConfig",     (void*)eglChooseConfig},
    {"eglGetConfigs",       (void*)eglGetConfigs},
    {"eglGetConfigAttrib",  (void*)eglGetConfigAttrib},
    {"eglCreateContext",    (void*)w_eglCreateContext},
    {"eglDestroyContext",   (void*)eglDestroyContext},
    {"eglCreateWindowSurface", (void*)w_eglCreateWindowSurface},
    {"eglCreatePbufferSurface",(void*)eglCreatePbufferSurface},
    {"eglDestroySurface",   (void*)w_eglDestroySurface},
    {"eglMakeCurrent",      (void*)w_eglMakeCurrent},
    {"eglSurfaceAttrib", (void*)eglSurfaceAttrib},
    {"eglSwapBuffers",      (void*)w_eglSwapBuffers},
    {"eglSwapInterval",     (void*)eglSwapInterval},

    // ── Android NDK Sensor API (source/compat/sensors.cpp) — real accelerometer ──
    {"ASensorManager_getInstance",           (void*)ASensorManager_getInstance},
    {"ASensorManager_getInstanceForPackage", (void*)ASensorManager_getInstanceForPackage},
    {"ASensorManager_getSensorList",         (void*)ASensorManager_getSensorList},
    {"ASensorManager_getDefaultSensor",      (void*)ASensorManager_getDefaultSensor},
    {"ASensorManager_createEventQueue",      (void*)ASensorManager_createEventQueue},
    {"ASensorManager_destroyEventQueue",     (void*)ASensorManager_destroyEventQueue},
    {"ASensorEventQueue_enableSensor",       (void*)ASensorEventQueue_enableSensor},
    {"ASensorEventQueue_disableSensor",      (void*)ASensorEventQueue_disableSensor},
    {"ASensorEventQueue_setEventRate",       (void*)ASensorEventQueue_setEventRate},
    {"ASensorEventQueue_getEvents",          (void*)ASensorEventQueue_getEvents},
    {"ASensor_getType",                      (void*)ASensor_getType},
    {"ASensor_getName",                      (void*)ASensor_getName},
    {"ASensor_getVendor",                    (void*)ASensor_getVendor},
    {"ASensor_getResolution",                (void*)ASensor_getResolution},
    {"ASensor_getMinDelay",                  (void*)ASensor_getMinDelay},
    {"eglGetCurrentContext",(void*)eglGetCurrentContext},
    {"eglGetCurrentSurface",(void*)eglGetCurrentSurface},
    {"eglGetCurrentDisplay",(void*)eglGetCurrentDisplay},
    {"eglQueryString",      (void*)eglQueryString},
    {"eglQuerySurface",     (void*)w_eglQuerySurface},
    {"eglQueryContext",     (void*)eglQueryContext},
    {"eglGetError",         (void*)w_eglGetError},
    {"eglGetProcAddress",   (void*)w_eglGetProcAddress},
    {"eglReleaseThread",    (void*)eglReleaseThread},
    {"eglWaitGL",           (void*)eglWaitGL},
    {"eglWaitClient",       (void*)eglWaitClient},
    {"eglWaitNative",       (void*)eglWaitNative},
    {"eglCopyBuffers",      (void*)eglCopyBuffers},
    {"eglBindTexImage",     (void*)eglBindTexImage},
    {"eglReleaseTexImage",  (void*)eglReleaseTexImage},

    // ── GLES 2 passthrough ────────────────────────────────────────────────────
    {"glActiveTexture",     (void*)glActiveTexture},
    {"glAttachShader",      (void*)glAttachShader},
    {"glBindAttribLocation",(void*)nxprogram::binding},
    {"glBindBuffer",        (void*)glBindBuffer},
    {"glBindFramebuffer",   (void*)glBindFramebuffer},
    {"glBindRenderbuffer",  (void*)glBindRenderbuffer},
    {"glBindTexture",       (void*)glBindTexture},
    {"glBlendColor",        (void*)glBlendColor},
    {"glBlendEquation",     (void*)glBlendEquation},
    {"glBlendEquationSeparate",(void*)glBlendEquationSeparate},
    {"glBlendFunc",         (void*)glBlendFunc},
    {"glBlendFuncSeparate", (void*)glBlendFuncSeparate},
    {"glBufferData",        (void*)glBufferData},
    {"glBufferSubData",     (void*)glBufferSubData},
    {"glCheckFramebufferStatus",(void*)w_glCheckFramebufferStatus},
    {"glClear",             (void*)w_glClear},
    {"glClearColor",        (void*)w_glClearColor},
    {"glClearDepthf",       (void*)glClearDepthf},
    {"glClearStencil",      (void*)glClearStencil},
    {"glColorMask",         (void*)glColorMask},
    {"glCompileShader",     (void*)w_glCompileShader},
    {"glCompressedTexImage2D",  (void*)glCompressedTexImage2D},
    {"glCompressedTexSubImage2D",(void*)glCompressedTexSubImage2D},
    {"glCopyTexImage2D",    (void*)glCopyTexImage2D},
    {"glCopyTexSubImage2D", (void*)glCopyTexSubImage2D},
    {"glCreateProgram",     (void*)nxprogram::create},
    {"glCreateShader",      (void*)glCreateShader},
    {"glCullFace",          (void*)glCullFace},
    {"glDeleteBuffers",     (void*)glDeleteBuffers},
    {"glDeleteFramebuffers",(void*)glDeleteFramebuffers},
    {"glDeleteProgram",     (void*)glDeleteProgram},
    {"glDeleteRenderbuffers",(void*)glDeleteRenderbuffers},
    {"glDeleteShader",      (void*)glDeleteShader},
    {"glDeleteTextures",    (void*)glDeleteTextures},
    {"glDepthFunc",         (void*)glDepthFunc},
    {"glDepthMask",         (void*)glDepthMask},
    {"glDepthRangef",       (void*)glDepthRangef},
    {"glDetachShader",      (void*)glDetachShader},
    {"glDisable",           (void*)glDisable},
    {"glDisableVertexAttribArray",(void*)glDisableVertexAttribArray},
    {"glDrawArrays",        (void*)w_glDrawArrays},
    {"glDrawElements",      (void*)w_glDrawElements},
    {"glEnable",            (void*)glEnable},
    {"glEnableVertexAttribArray",(void*)glEnableVertexAttribArray},
    {"glFinish",            (void*)glFinish},
    {"glFlush",             (void*)glFlush},
    {"glFramebufferRenderbuffer",(void*)glFramebufferRenderbuffer},
    {"glFramebufferTexture2D",  (void*)glFramebufferTexture2D},
    {"glFrontFace",         (void*)glFrontFace},
    {"glGenBuffers",        (void*)glGenBuffers},
    {"glGenerateMipmap",    (void*)glGenerateMipmap},
    {"glGenFramebuffers",   (void*)glGenFramebuffers},
    {"glGenRenderbuffers",  (void*)glGenRenderbuffers},
    {"glGenTextures",       (void*)glGenTextures},
    {"glGetActiveAttrib",   (void*)glGetActiveAttrib},
    {"glGetActiveUniform",  (void*)glGetActiveUniform},
    {"glGetAttachedShaders",(void*)glGetAttachedShaders},
    {"glGetAttribLocation", (void*)glGetAttribLocation},
    {"glGetBooleanv",       (void*)glGetBooleanv},
    {"glGetBufferParameteriv",(void*)glGetBufferParameteriv},
    {"glGetError",          (void*)glGetError},
    {"glGetFloatv",         (void*)glGetFloatv},
    {"glGetFramebufferAttachmentParameteriv",(void*)glGetFramebufferAttachmentParameteriv},
    {"glGetIntegerv",       (void*)glGetIntegerv},
    {"glGetProgramiv",      (void*)glGetProgramiv},
    {"glGetProgramInfoLog", (void*)glGetProgramInfoLog},
    {"glGetRenderbufferParameteriv",(void*)glGetRenderbufferParameteriv},
    {"glGetShaderiv",       (void*)glGetShaderiv},
    {"glGetShaderInfoLog",  (void*)glGetShaderInfoLog},
    {"glGetShaderPrecisionFormat",(void*)glGetShaderPrecisionFormat},
    {"glGetShaderSource",   (void*)glGetShaderSource},
    {"glGetString",         (void*)glGetString},
    {"glGetTexParameterfv", (void*)glGetTexParameterfv},
    {"glGetTexParameteriv", (void*)glGetTexParameteriv},
    {"glGetUniformfv",      (void*)glGetUniformfv},
    {"glGetUniformiv",      (void*)glGetUniformiv},
    {"glGetUniformLocation",(void*)glGetUniformLocation},
    {"glGetVertexAttribfv", (void*)glGetVertexAttribfv},
    {"glGetVertexAttribiv", (void*)glGetVertexAttribiv},
    {"glGetVertexAttribPointerv",(void*)glGetVertexAttribPointerv},
    {"glHint",              (void*)glHint},
    {"glIsBuffer",          (void*)glIsBuffer},
    {"glIsEnabled",         (void*)glIsEnabled},
    {"glIsFramebuffer",     (void*)glIsFramebuffer},
    {"glIsProgram",         (void*)glIsProgram},
    {"glIsRenderbuffer",    (void*)glIsRenderbuffer},
    {"glIsShader",          (void*)glIsShader},
    {"glIsTexture",         (void*)glIsTexture},
    {"glLineWidth",         (void*)glLineWidth},
    {"glLinkProgram",       (void*)w_glLinkProgram},
    {"glPixelStorei",       (void*)glPixelStorei},
    {"glPolygonOffset",     (void*)glPolygonOffset},
    {"glReadPixels",        (void*)glReadPixels},
    {"glReleaseShaderCompiler",(void*)glReleaseShaderCompiler},
    {"glRenderbufferStorage",(void*)glRenderbufferStorage},
    {"glSampleCoverage",    (void*)glSampleCoverage},
    {"glScissor",           (void*)w_glScissor},
    {"glShaderBinary",      (void*)glShaderBinary},
    {"glShaderSource",      (void*)glShaderSource},
    {"glStencilFunc",       (void*)glStencilFunc},
    {"glStencilFuncSeparate",(void*)glStencilFuncSeparate},
    {"glStencilMask",       (void*)glStencilMask},
    {"glStencilMaskSeparate",(void*)glStencilMaskSeparate},
    {"glStencilOp",         (void*)glStencilOp},
    {"glStencilOpSeparate", (void*)glStencilOpSeparate},
    {"glTexImage2D",        (void*)glTexImage2D},
    {"glTexParameterf",     (void*)glTexParameterf},
    {"glTexParameterfv",    (void*)glTexParameterfv},
    {"glTexParameteri",     (void*)glTexParameteri},
    {"glTexParameteriv",    (void*)glTexParameteriv},
    {"glTexSubImage2D",     (void*)glTexSubImage2D},
    {"glUniform1f",         (void*)glUniform1f},
    {"glUniform1fv",        (void*)glUniform1fv},
    {"glUniform1i",         (void*)glUniform1i},
    {"glUniform1iv",        (void*)glUniform1iv},
    {"glUniform2f",         (void*)glUniform2f},
    {"glUniform2fv",        (void*)glUniform2fv},
    {"glUniform2i",         (void*)glUniform2i},
    {"glUniform2iv",        (void*)glUniform2iv},
    {"glUniform3f",         (void*)glUniform3f},
    {"glUniform3fv",        (void*)glUniform3fv},
    {"glUniform3i",         (void*)glUniform3i},
    {"glUniform3iv",        (void*)glUniform3iv},
    {"glUniform4f",         (void*)glUniform4f},
    {"glUniform4fv",        (void*)glUniform4fv},
    {"glUniform4i",         (void*)glUniform4i},
    {"glUniform4iv",        (void*)glUniform4iv},
    {"glUniformMatrix2fv",  (void*)glUniformMatrix2fv},
    {"glUniformMatrix3fv",  (void*)glUniformMatrix3fv},
    {"glUniformMatrix4fv",  (void*)glUniformMatrix4fv},
    {"glUseProgram",        (void*)glUseProgram},
    {"glValidateProgram",   (void*)glValidateProgram},
    {"glVertexAttrib1f",    (void*)glVertexAttrib1f},
    {"glVertexAttrib2f",    (void*)glVertexAttrib2f},
    {"glVertexAttrib3f",    (void*)glVertexAttrib3f},
    {"glVertexAttrib4f",    (void*)glVertexAttrib4f},
    {"glVertexAttrib1fv",   (void*)glVertexAttrib1fv},
    {"glVertexAttrib2fv",   (void*)glVertexAttrib2fv},
    {"glVertexAttrib3fv",   (void*)glVertexAttrib3fv},
    {"glVertexAttrib4fv",   (void*)glVertexAttrib4fv},
    {"glVertexAttribPointer",(void*)glVertexAttribPointer},
    {"glViewport",          (void*)w_glViewport},

    // ── GLES 3 passthrough ────────────────────────────────────────────────────
    {"glBindImageTexture", (void*)glBindImageTexture},
    {"glBlendBarrier", (void*)glBlendBarrier},
    {"glBlendEquationSeparatei", (void*)glBlendEquationSeparatei},
    {"glBlendEquationi", (void*)glBlendEquationi},
    {"glBlendFuncSeparatei", (void*)glBlendFuncSeparatei},
    {"glClearBufferfi", (void*)glClearBufferfi},
    {"glClearBufferfv", (void*)glClearBufferfv},
    {"glClearBufferuiv", (void*)glClearBufferuiv},
    {"glColorMaski", (void*)glColorMaski},
    {"glCompressedTexSubImage3D", (void*)glCompressedTexSubImage3D},
    {"glCopyImageSubData", (void*)glCopyImageSubData},
    {"glDispatchCompute", (void*)glDispatchCompute},
    {"glDispatchComputeIndirect", (void*)glDispatchComputeIndirect},
    {"glDrawArraysIndirect", (void*)glDrawArraysIndirect},
    {"glDrawElementsBaseVertex", (void*)glDrawElementsBaseVertex},
    {"glDrawElementsIndirect", (void*)glDrawElementsIndirect},
    {"glDrawElementsInstancedBaseVertex", (void*)glDrawElementsInstancedBaseVertex},
    {"glFramebufferTexture", (void*)glFramebufferTexture},
    {"glGetProgramInterfaceiv", (void*)glGetProgramInterfaceiv},
    {"glGetProgramResourceName", (void*)glGetProgramResourceName},
    {"glGetProgramResourceiv", (void*)glGetProgramResourceiv},
    {"glGetTexLevelParameterfv", (void*)glGetTexLevelParameterfv},
    {"glGetTexLevelParameteriv", (void*)glGetTexLevelParameteriv},
    {"glGetUniformIndices", (void*)glGetUniformIndices},
    {"glMemoryBarrier", (void*)glMemoryBarrier},
    {"glPatchParameteri", (void*)glPatchParameteri},
    {"glProgramUniform1fv", (void*)glProgramUniform1fv},
    {"glProgramUniform1iv", (void*)glProgramUniform1iv},
    {"glProgramUniform1uiv", (void*)glProgramUniform1uiv},
    {"glProgramUniform2fv", (void*)glProgramUniform2fv},
    {"glProgramUniform2iv", (void*)glProgramUniform2iv},
    {"glProgramUniform2uiv", (void*)glProgramUniform2uiv},
    {"glProgramUniform3fv", (void*)glProgramUniform3fv},
    {"glProgramUniform3iv", (void*)glProgramUniform3iv},
    {"glProgramUniform3uiv", (void*)glProgramUniform3uiv},
    {"glProgramUniform4fv", (void*)glProgramUniform4fv},
    {"glProgramUniform4iv", (void*)glProgramUniform4iv},
    {"glProgramUniform4uiv", (void*)glProgramUniform4uiv},
    {"glProgramUniformMatrix2fv", (void*)glProgramUniformMatrix2fv},
    {"glProgramUniformMatrix2x3fv", (void*)glProgramUniformMatrix2x3fv},
    {"glProgramUniformMatrix2x4fv", (void*)glProgramUniformMatrix2x4fv},
    {"glProgramUniformMatrix3fv", (void*)glProgramUniformMatrix3fv},
    {"glProgramUniformMatrix3x2fv", (void*)glProgramUniformMatrix3x2fv},
    {"glProgramUniformMatrix3x4fv", (void*)glProgramUniformMatrix3x4fv},
    {"glProgramUniformMatrix4fv", (void*)glProgramUniformMatrix4fv},
    {"glProgramUniformMatrix4x2fv", (void*)glProgramUniformMatrix4x2fv},
    {"glProgramUniformMatrix4x3fv", (void*)glProgramUniformMatrix4x3fv},
    {"glTexStorage3DMultisample", (void*)glTexStorage3DMultisample},
    {"glBeginQuery",           (void*)glBeginQuery},
    {"glBeginTransformFeedback",(void*)glBeginTransformFeedback},
    {"glBindBufferBase",       (void*)glBindBufferBase},
    {"glBindBufferRange",      (void*)glBindBufferRange},
    {"glBindSampler",          (void*)glBindSampler},
    {"glBindTransformFeedback",(void*)glBindTransformFeedback},
    {"glBindVertexArray",      (void*)glBindVertexArray},
    {"glBlitFramebuffer",      (void*)glBlitFramebuffer},
    {"glCopyBufferSubData",    (void*)glCopyBufferSubData},
    {"glDeleteQueries",        (void*)glDeleteQueries},
    {"glDeleteSamplers",       (void*)glDeleteSamplers},
    {"glDeleteSync",           (void*)glDeleteSync},
    {"glDeleteTransformFeedbacks",(void*)glDeleteTransformFeedbacks},
    {"glDeleteVertexArrays",   (void*)glDeleteVertexArrays},
    {"glDrawArraysInstanced",  (void*)w_glDrawArraysInstanced},
    {"glDrawBuffers",          (void*)glDrawBuffers},
    {"glDrawElementsInstanced",(void*)w_glDrawElementsInstanced},
    {"glEndQuery",             (void*)glEndQuery},
    {"glEndTransformFeedback", (void*)glEndTransformFeedback},
    {"glFenceSync",            (void*)glFenceSync},
    {"glFlushMappedBufferRange",(void*)glFlushMappedBufferRange},
    {"glFramebufferTextureLayer",(void*)glFramebufferTextureLayer},
    {"glGenQueries",           (void*)glGenQueries},
    {"glGenSamplers",          (void*)glGenSamplers},
    {"glGenTransformFeedbacks",(void*)glGenTransformFeedbacks},
    {"glGenVertexArrays",      (void*)glGenVertexArrays},
    {"glGetActiveUniformBlockiv",(void*)glGetActiveUniformBlockiv},
    {"glGetActiveUniformBlockName",(void*)glGetActiveUniformBlockName},
    {"glGetActiveUniformsiv",  (void*)glGetActiveUniformsiv},
    {"glGetInteger64v",        (void*)glGetInteger64v},
    {"glGetIntegeri_v",        (void*)glGetIntegeri_v},
    {"glGetFragDataLocation",  (void*)glGetFragDataLocation},
    {"glGetInternalformativ",  (void*)glGetInternalformativ},
    {"glGetStringi",           (void*)glGetStringi},
    {"glGetUniformBlockIndex", (void*)glGetUniformBlockIndex},
    {"glGetUniformuiv",        (void*)glGetUniformuiv},
    {"glInvalidateFramebuffer",(void*)glInvalidateFramebuffer},
    {"glIsQuery",              (void*)glIsQuery},
    {"glIsSampler",            (void*)glIsSampler},
    {"glIsSync",               (void*)glIsSync},
    {"glIsTransformFeedback",  (void*)glIsTransformFeedback},
    {"glIsVertexArray",        (void*)glIsVertexArray},
    {"glMapBufferRange",       (void*)glMapBufferRange},
    {"glPauseTransformFeedback",(void*)glPauseTransformFeedback},
    {"glReadBuffer",           (void*)glReadBuffer},
    {"glRenderbufferStorageMultisample",(void*)glRenderbufferStorageMultisample},
    {"glResumeTransformFeedback",(void*)glResumeTransformFeedback},
    {"glSamplerParameterf",    (void*)glSamplerParameterf},
    {"glSamplerParameterfv",   (void*)glSamplerParameterfv},
    {"glSamplerParameteri",    (void*)glSamplerParameteri},
    {"glSamplerParameteriv",   (void*)glSamplerParameteriv},
    {"glTexImage3D",           (void*)glTexImage3D},
    {"glTexStorage2D",         (void*)glTexStorage2D},
    {"glTexStorage3D",         (void*)glTexStorage3D},
    {"glTexSubImage3D",        (void*)glTexSubImage3D},
    {"glTransformFeedbackVaryings",(void*)nxprogram::feedback},
    {"glUniform1ui",           (void*)glUniform1ui},
    {"glUniform1uiv",          (void*)glUniform1uiv},
    {"glUniform2ui",           (void*)glUniform2ui},
    {"glUniform2uiv",          (void*)glUniform2uiv},
    {"glUniform3ui",           (void*)glUniform3ui},
    {"glUniform3uiv",          (void*)glUniform3uiv},
    {"glUniform4ui",           (void*)glUniform4ui},
    {"glUniform4uiv",          (void*)glUniform4uiv},
    {"glUniformBlockBinding",  (void*)glUniformBlockBinding},
    {"glUniformMatrix2x3fv",   (void*)glUniformMatrix2x3fv},
    {"glUniformMatrix2x4fv",   (void*)glUniformMatrix2x4fv},
    {"glUniformMatrix3x2fv",   (void*)glUniformMatrix3x2fv},
    {"glUniformMatrix3x4fv",   (void*)glUniformMatrix3x4fv},
    {"glUniformMatrix4x2fv",   (void*)glUniformMatrix4x2fv},
    {"glUniformMatrix4x3fv",   (void*)glUniformMatrix4x3fv},
    {"glUnmapBuffer",          (void*)glUnmapBuffer},
    {"glVertexAttribDivisor",  (void*)glVertexAttribDivisor},
    {"glVertexAttribI4i",      (void*)glVertexAttribI4i},
    {"glVertexAttribI4iv",     (void*)glVertexAttribI4iv},
    {"glVertexAttribI4ui",     (void*)glVertexAttribI4ui},
    {"glVertexAttribI4uiv",    (void*)glVertexAttribI4uiv},
    {"glVertexAttribIPointer", (void*)glVertexAttribIPointer},
    {"glWaitSync",             (void*)glWaitSync},
    {"glClientWaitSync",       (void*)glClientWaitSync},
    {"glProgramBinary",        (void*)glProgramBinary},
    {"glProgramParameteri",    (void*)nxprogram::param},
    {"glGetProgramBinary",     (void*)glGetProgramBinary},
    {"glGetBufferPointerv",    (void*)glGetBufferPointerv},

    // ── ctype passthrough ────────────────────────────────────────────────────
    {"toupper",  (void*)toupper},
    {"tolower",  (void*)tolower},
    {"isalnum",  (void*)isalnum},
    {"isalpha",  (void*)isalpha},
    {"islower",  (void*)islower},
    {"isupper",  (void*)isupper},
    {"isdigit",  (void*)isdigit},
    {"isspace",  (void*)isspace},
    {"isprint",  (void*)isprint},
    {"iscntrl",  (void*)iscntrl},
    {"ispunct",  (void*)ispunct},
    {"isblank",  (void*)isblank},
    {"isxdigit", (void*)isxdigit},

    // ── stdio extras ─────────────────────────────────────────────────────────
    {"puts",      (void*)puts},
    {"putchar",   (void*)putchar},
    {"vsscanf",   (void*)vsscanf},
    {"vasprintf", (void*)stub_vasprintf},

    // ── string extras ────────────────────────────────────────────────────────
    {"stpcpy",    (void*)stub_stpcpy},
    {"strpbrk",   (void*)strpbrk},
    {"strcoll",   (void*)strcoll},
    {"strxfrm",   (void*)strxfrm},
    {"strerror",  (void*)strerror},
    {"strerror_r",(void*)_strerror_r},
    {"strtold",   (void*)strtold},

    // ── file I/O extras ──────────────────────────────────────────────────────
    {"rename",  (void*)rename},
    {"remove",  (void*)remove},
    {"getcwd",  (void*)stub_getcwd},
    {"fcntl",   (void*)stub_fcntl_sock},

    // ── time ─────────────────────────────────────────────────────────────────
    {"clock_gettime", (void*)guestfutex::readClock},
    {"nanosleep",     (void*)nanosleep},
    {"gettimeofday",  (void*)gettimeofday},
    {"gmtime",        (void*)gmtime},
    {"localtime",     (void*)localtime},
    {"mktime",        (void*)mktime},
    {"strftime",      (void*)strftime},

    // ── POSIX semaphores ─────────────────────────────────────────────────────
    {"sem_init",    (void*)guestsem::init},
    {"sem_destroy", (void*)stub_sem_destroy},
    {"sem_post",    (void*)guestsem::post},
    {"sem_wait",    (void*)stub_sem_wait},
    {"sem_trywait", (void*)stub_sem_trywait},

    // ── pthread_mutexattr ────────────────────────────────────────────────────
    {"pthread_mutexattr_init",    (void*)pt_mattr_init},
    {"pthread_mutexattr_destroy", (void*)pt_mattr_destroy},
    {"pthread_mutexattr_settype", (void*)pt_mattr_settype},

    // ── setjmp / longjmp (ARM64: real functions, not macros) ─────────────────
    {"setjmp",  (void*)setjmp},
    {"longjmp", (void*)longjmp},

    // ── wide char (wchar.h / wctype.h) ───────────────────────────────────────
    {"wcslen",    (void*)wcslen},
    {"wcscpy",    (void*)wcscpy},
    {"wcsncpy",   (void*)wcsncpy},
    {"wcscat",    (void*)wcscat},
    {"wcsncat",   (void*)wcsncat},
    {"wcscmp",    (void*)wcscmp},
    {"wcsncmp",   (void*)wcsncmp},
    {"wcschr",    (void*)wcschr},
    {"wcsrchr",   (void*)wcsrchr},
    {"wcsstr",    (void*)wcsstr},
    {"wcstol",    (void*)wcstol},
    {"wcstoul",   (void*)wcstoul},
    {"wcstoll",   (void*)wcstoll},
    {"wcstoull",  (void*)wcstoull},
    {"wcstod",    (void*)wcstod},
    {"wcstof",    (void*)wcstof},
    {"wcstold",   (void*)wcstold},
    {"wcscoll",   (void*)wcscoll},
    {"wcsxfrm",   (void*)wcsxfrm},
    {"wcsrtombs", (void*)wcsrtombs},
    {"mbsrtowcs", (void*)mbsrtowcs},
    {"wcsnrtombs",(void*)stub_wcsnrtombs},
    {"mbsnrtowcs",(void*)stub_mbsnrtowcs},
    {"wcrtomb",   (void*)wcrtomb},
    {"mbtowc",    (void*)mbtowc},
    {"mbrtowc",   (void*)mbrtowc},
    {"mbrlen",    (void*)mbrlen},
    {"wctob",     (void*)wctob},
    {"btowc",     (void*)btowc},
    {"wmemcpy",   (void*)wmemcpy},
    {"wmemmove",  (void*)wmemmove},
    {"wmemset",   (void*)wmemset},
    {"wmemcmp",   (void*)wmemcmp},
    {"wmemchr",   (void*)wmemchr},
    {"swprintf",  (void*)swprintf},
    {"towupper",  (void*)towupper},
    {"towlower",  (void*)towlower},
    {"iswupper",  (void*)iswupper},
    {"iswlower",  (void*)iswlower},
    {"iswdigit",  (void*)iswdigit},
    {"iswalpha",  (void*)iswalpha},
    {"iswspace",  (void*)iswspace},
    {"iswpunct",  (void*)iswpunct},
    {"iswcntrl",  (void*)iswcntrl},
    {"iswprint",  (void*)iswprint},
    {"iswblank",  (void*)iswblank},
    {"iswxdigit", (void*)iswxdigit},
    {"iswgraph",  (void*)iswgraph},
    {"iswascii",  (void*)+[](wint_t c) -> int { return (unsigned)c <= 127; }},

    // ── locale ───────────────────────────────────────────────────────────────
    {"setlocale",              (void*)setlocale},
    {"localeconv",             (void*)localeconv},
    {"newlocale",              (void*)stub_newlocale},
    {"freelocale",             (void*)stub_freelocale},
    {"uselocale",              (void*)stub_uselocale},
    {"__ctype_get_mb_cur_max", (void*)stub_mb_cur_max},

    // ── strtod locale variants ───────────────────────────────────────────────
    {"strtoll_l",  (void*)stub_strtoll_l},
    {"strtoull_l", (void*)stub_strtoull_l},
    {"strtold_l",  (void*)stub_strtold_l},

    // ── networking (all stubbed — no sockets without bsd service) ────────────
    {"socket",       (void*)stub_socket},
    {"bind",         (void*)stub_bind},
    {"connect",      (void*)stub_connect},
    {"listen",       (void*)stub_listen},
    {"select",       (void*)stub_select},
    {"recv",         (void*)stub_recv},
    {"send",         (void*)stub_send},
    {"getsockname",  (void*)stub_getsockname},
    {"getsockopt",   (void*)stub_getsockopt},
    {"gethostbyname",(void*)stub_gethostbyname},
    {"__get_h_errno",(void*)stub_get_h_errno},

    // ── scheduling / system ──────────────────────────────────────────────────
    {"sched_yield",     (void*)stub_sched_yield},
    {"sysconf",         (void*)stub_sysconf},

    // ── ARM32 EABI helpers (armeabi-v7a only) ────────────────────────────────
    {"__aeabi_memcpy",   (void*)ae_memcpy},  {"__aeabi_memcpy4",  (void*)ae_memcpy},
    {"__aeabi_memcpy8",  (void*)ae_memcpy},  {"__aeabi_memmove",  (void*)ae_memmove},
    {"__aeabi_memmove4", (void*)ae_memmove}, {"__aeabi_memmove8", (void*)ae_memmove},
    {"__aeabi_memset",   (void*)ae_memset},  {"__aeabi_memset4",  (void*)ae_memset},
    {"__aeabi_memset8",  (void*)ae_memset},  {"__aeabi_memclr",   (void*)ae_memclr},
    {"__aeabi_memclr4",  (void*)ae_memclr},  {"__aeabi_memclr8",  (void*)ae_memclr},

    // ── OpenSL ES: fail the engine so cocos2d-x uses its Java audio path ─────
    {"slCreateEngine",                  (void*)sl_createEngine},
    {"SL_IID_NULL",                     (void*)kSlIidStorage},
    {"SL_IID_ENGINE",                   (void*)kSlIidStorage},
    {"SL_IID_PLAY",                     (void*)kSlIidStorage},
    {"SL_IID_SEEK",                     (void*)kSlIidStorage},
    {"SL_IID_VOLUME",                   (void*)kSlIidStorage},
    {"SL_IID_PREFETCHSTATUS",           (void*)kSlIidStorage},
    {"SL_IID_METADATAEXTRACTION",       (void*)kSlIidStorage},
    {"SL_IID_ANDROIDSIMPLEBUFFERQUEUE", (void*)kSlIidStorage},

    // ── assorted libc the 32-bit build reaches for ───────────────────────────
    {"lround",   (void*)stub_lround},   {"lroundf",  (void*)stub_lroundf},
    {"llround",  (void*)stub_llround},  {"remainderf", (void*)stub_remainderf},
    {"erff",     (void*)stub_erff},     {"erfcf",    (void*)stub_erfcf},
    {"memmem",   (void*)stub_memmem},   {"inet_ntoa", (void*)stub_inet_ntoa},
    {"gai_strerror", (void*)stub_gai_strerror},
    {"getprotobyname", (void*)stub_getprotobyname},
    {"mlock",    (void*)stub_mlock},    {"pathconf", (void*)stub_pathconf},
    {"openat",   (void*)stub_openat},   {"unlinkat", (void*)stub_unlinkat},
    {"utimensat",(void*)stub_utimensat},{"fchmodat", (void*)stub_fchmodat},
    {"__assert2",(void*)stub_assert2},
    {"__android_log_assert", (void*)stub_android_log_assert},
    {"__FD_CLR_chk", (void*)stub_FD_CLR_chk},
    {"dl_unwind_find_exidx", (void*)stub_dl_unwind_find_exidx},
    {"freopen",  (void*)freopen},       {"fdopendir", (void*)stub_fdopendir},
    {"fputwc",   (void*)fputwc},        {"getwc",    (void*)getwc},
    {"ungetwc",  (void*)ungetwc},
    {"sigsetjmp",(void*)stub_sigsetjmp}, {"siglongjmp", (void*)stub_siglongjmp},
    {"glMapBufferOES",   (void*)stub_glMapBufferOES},
    {"glUnmapBufferOES", (void*)stub_glUnmapBufferOES},

    // ── remaining armeabi-v7a imports ────────────────────────────────────────
    {"AAsset_openFileDescriptor", (void*)asset_fd},
    {"AAsset_openFileDescriptor64", (void*)asset_fd},
    {"__fgets_chk",   (void*)stub_fgets_chk},   {"__strncpy_chk", (void*)stub_strncpy_chk},
    {"__strrchr_chk", (void*)stub_strrchr_chk},
    {"__progname",    (void*)&g_progname},      {"getprogname",   (void*)stub_getprogname},
    {"arc4random_buf",(void*)stub_arc4random_buf},
    {"arc4random_uniform", (void*)stub_arc4random_uniform},
    {"asprintf",      (void*)stub_asprintf},    {"vsyslog",       (void*)stub_vsyslog},
    {"strndup",       (void*)stub_strndup},     {"setbuf",        (void*)stub_setbuf},
    {"pause",         (void*)stub_pause},       {"cacheflush",    (void*)stub_cacheflush},
    {"epoll_create",  (void*)stub_epoll_create},{"epoll_create1", (void*)stub_epoll_create},
    {"epoll_ctl",     (void*)stub_epoll_ctl},   {"epoll_wait",    (void*)stub_epoll_wait},
    {"__umask_chk", (void*)guestfs::checkedUmask},
    {"inotify_init", (void*)nxInotifyInit},
    {"inotify_add_watch", (void*)nxInotifyAddWatch},
    {"inotify_rm_watch", (void*)stub_inotify_rm_watch},
    {"tgkill",        (void*)stub_tgkill},      {"timegm",        (void*)stub_timegm},
    {"execv",         (void*)stub_execv},       {"execvpe",       (void*)stub_execvpe},
    {"getppid",       (void*)stub_getppid},     {"wait4",         (void*)stub_wait4},
    {"lrint",         (void*)stub_lrint},
    {"strtoimax",     (void*)stub_strtoimax},   {"strtoumax",     (void*)stub_strtoumax},
    {"__gnu_Unwind_Find_exidx", (void*)stub_dl_unwind_find_exidx},
    {"_toupper_tab_", (void*)&_ctype_},
    {"syscall",         (void*)stub_syscall},
    {"getentropy",      (void*)stub_getentropy},
    {"getrandom",       (void*)stub_getrandom},
    {"dl_iterate_phdr", (void*)nxIterateHeaders},
    {"getpid",          (void*)stub_getpid},
    {"getuid",          (void*)stub_getuid},
    {"getgid",          (void*)stub_getgid},
    {"gettid",          (void*)stub_gettid},
    {"prctl",           (void*)stub_prctl},
    {"chmod",           (void*)stub_chmod},
    {"fchmod",          (void*)stub_fchmod},
    {"mprotect",        (void*)nxMprotect},
    {"mmap",            (void*)nxMmap},
    {"mmap64",          (void*)nxMmap},
    {"munmap",          (void*)nxMunmap},
    {"pipe",            (void*)stub_pipe},
    {"dup",             (void*)nxDup},
    {"dup2",            (void*)stub_dup2},
    {"ioctl",           (void*)stub_ioctl},
    {"getauxval",       (void*)stub_getauxval},
    {"sleep",           (void*)stub_sleep},
    {"usleep",          (void*)stub_usleep},
    {"clock_nanosleep", (void*)stub_clock_nanosleep},
    {"strtod_l",        (void*)stub_strtod_l},
    {"strtof_l",        (void*)stub_strtof_l},
    {"__register_atfork",(void*)stub_register_atfork},

    // ── signals (crash reporters install SIGSEGV/SIGBUS handlers) ────────────
    {"sigaction",       (void*)stub_sigaction},
    {"sigemptyset",     (void*)stub_sigemptyset},
    {"sigfillset",      (void*)stub_sigfillset},
    {"sigaddset",       (void*)stub_sigaddset},
    {"sigdelset",       (void*)stub_sigdelset},
    {"sigismember",     (void*)stub_sigismember},
    {"kill",            (void*)stub_kill},
    {"raise",           (void*)stub_raise},
    {"pthread_kill",    (void*)stub_pthread_kill},
    {"sigprocmask",     (void*)stub_sigprocmask},
    {"pthread_sigmask", (void*)stub_pthread_sigmask},

    // ── pthread extras ───────────────────────────────────────────────────────
    {"pthread_setname_np",            (void*)stub_pthread_setname_np},
    {"pthread_getname_np",            (void*)stub_pthread_getname_np},
    {"pthread_attr_setstack",         (void*)stub_pthread_attr_setstack},
    {"pthread_attr_getstack",         (void*)stub_pthread_attr_getstack},
    {"pthread_attr_setschedpolicy",   (void*)stub_pthread_attr_setschedpolicy},
    {"pthread_attr_setschedparam",    (void*)stub_pthread_attr_setschedparam},
    {"pthread_attr_getschedparam",    (void*)stub_pthread_attr_getschedparam},
    {"pthread_barrier_init",          (void*)stub_pthread_barrier_init},
    {"pthread_barrier_wait",          (void*)stub_pthread_barrier_wait},
    {"pthread_barrier_destroy",       (void*)stub_pthread_barrier_destroy},

    // ── syslog ───────────────────────────────────────────────────────────────
    {"openlog",  (void*)stub_openlog},
    {"closelog", (void*)stub_closelog},
    {"syslog",   (void*)stub_syslog},

    // ── Android specifics ────────────────────────────────────────────────────
    {"android_set_abort_message", (void*)stub_android_abort_msg},

    // ── Bionic fortified string/IO wrappers ──────────────────────────────────
    {"__strncat_chk", (void*)chk_strncat}, {"__android_log_buf_write", (void*)logBufferWrite},
    {"perror", (void*)perror}, {"fsync", (void*)fsync}, {"pread64", (void*)nxPread64},
    {"getopt_long", (void*)getopt_long}, {"optarg", (void*)&optarg}, {"optind", (void*)&optind},
    {"daylight", (void*)&_daylight}, {"timezone", (void*)&_timezone}, {"tzname", (void*)_tzname}, {"tzset", (void*)tzset},
    {"__strlen_chk",    (void*)chk_strlen},
    {"__memcpy_chk",    (void*)chk_memcpy},
    {"__memmove_chk",   (void*)chk_memmove},
    {"__strcat_chk",    (void*)chk_strcat},
    {"__strcpy_chk",    (void*)chk_strcpy},
    {"__strncpy_chk2",  (void*)chk_strncpy},
    {"__vsprintf_chk",  (void*)chk_vsprintf},
    {"__vsnprintf_chk", (void*)chk_vsnprintf},
    {"__read_chk",      (void*)chk_read},
    {"__open_2",        (void*)chk_open2},

    // ── sincosf ──────────────────────────────────────────────────────────────
    {"sincosf", (void*)stub_sincosf},

    // ── data symbols (address of variable, not value) ─────────────────────────
    {"__stack_chk_guard", (void*)&nx_guest__stack_chk_guard},
    {"__sF",              (void*)g_fake_sF},

    // ── C++ runtime extras ───────────────────────────────────────────────────
    {"__cxa_finalize", (void*)+[](void*) {}},

    // ── Batch 3 — unresolved from 2026-06-30 run ────────────────────────────
    // crash reporter / signal handling
    {"dladdr",          (void*)stub_dladdr},
    {"sigaltstack",     (void*)stub_sigaltstack},
    {"signal",          (void*)signal},
    {"strsignal",       (void*)stub_strsignal},
    {"sys_signame",     (void*)g_sys_signames},
    // process info / environment
    {"environ",         (void*)&environ},
    {"fork",            (void*)stub_fork},
    {"execve",          (void*)stub_execve},
    {"waitpid",         (void*)stub_waitpid},
    {"_exit",           (void*)sh_exit_raw},
    {"setuid",          (void*)stub_setuid},
    {"setgid",          (void*)stub_setgid},
    // filesystem
    {"chdir",           (void*)stub_chdir},
    {"realpath",        (void*)stub_realpath},
    {"readlink",        (void*)stub_readlink},
    {"symlink",         (void*)stub_symlink},
    {"utimes",          (void*)stub_utimes},
    {"isatty",          (void*)stub_isatty},
    {"tmpfile",         (void*)stub_tmpfile},
    // network / polling
    {"accept",          (void*)stub_accept},
    {"setsockopt",      (void*)stub_setsockopt},
    {"poll",            (void*)stub_poll},
    // stdio extras
    {"clearerr",        (void*)stub_clearerr},
    {"fileno",          (void*)stub_fileno},
    {"fdopen",          (void*)stub_fdopen},
    {"popen",           (void*)stub_popen},
    {"pclose",          (void*)stub_pclose},
    // terminal
    {"tcgetattr",       (void*)stub_tcgetattr},
    {"tcsetattr",       (void*)stub_tcsetattr},
    // time
    {"gmtime_r",        (void*)stub_gmtime_r},
    {"localtime_r",     (void*)stub_localtime_r},
    {"difftime",        (void*)stub_difftime},
    {"strptime",        (void*)stub_strptime},
    {"fesetround",      (void*)stub_fesetround},
    // math
    {"acosh",           (void*)stub_acosh},
    {"asinh",           (void*)stub_asinh},
    {"atanh",           (void*)stub_atanh},
    {"log1p",           (void*)stub_log1p},
    {"expm1",           (void*)stub_expm1},
    // memory
    {"malloc_usable_size", (void*)stub_malloc_usable_size},
    // Bionic fortified wrappers
    {"__memset_chk",    (void*)stub_memset_chk},
    {"__strchr_chk",    (void*)stub_strchr_chk},
    {"__FD_SET_chk",    (void*)stub___FD_SET_chk},
    {"__FD_ISSET_chk",  (void*)stub___FD_ISSET_chk},
    // locale-variant char classification
    {"isdigit_l",       (void*)stub_isdigit_l},
    {"islower_l",       (void*)stub_islower_l},
    {"isupper_l",       (void*)stub_isupper_l},
    {"isxdigit_l",      (void*)stub_isxdigit_l},
    {"tolower_l",       (void*)stub_tolower_l},
    {"toupper_l",       (void*)stub_toupper_l},
    {"iswalpha_l",      (void*)stub_iswalpha_l},
    {"iswblank_l",      (void*)stub_iswblank_l},
    {"iswcntrl_l",      (void*)stub_iswcntrl_l},
    {"iswdigit_l",      (void*)stub_iswdigit_l},
    {"iswlower_l",      (void*)stub_iswlower_l},
    {"iswprint_l",      (void*)stub_iswprint_l},
    {"iswpunct_l",      (void*)stub_iswpunct_l},
    {"iswspace_l",      (void*)stub_iswspace_l},
    {"iswupper_l",      (void*)stub_iswupper_l},
    {"iswxdigit_l",     (void*)stub_iswxdigit_l},
    {"towlower_l",      (void*)stub_towlower_l},
    {"towupper_l",      (void*)stub_towupper_l},
    {"strcoll_l",       (void*)stub_strcoll_l},
    {"strxfrm_l",       (void*)stub_strxfrm_l},
    {"strftime_l",      (void*)stub_strftime_l},
    {"wcscoll_l",       (void*)stub_wcscoll_l},
    {"wcsxfrm_l",       (void*)stub_wcsxfrm_l},
    // string extras that newlib provides but weren't forwarded
    {"strspn",          (void*)strspn},

    // sentinel
    {nullptr, nullptr}
};

// ── Unity / IL2CPP gap fillers — FALLBACK priority ────────────────────────────
// Resolved AFTER the game's own libraries (see resolveSymbol), NOT before like
// g_shims. This matters: a cocos2d-x game like Hill Climb Racing statically
// links its own libc (its own fscanf/_ctype_/div/…) and imports them as
// undefined; putting these in the override table shadowed the game's real libc
// with our stubs and broke it (HCR's driving physics regressed). Unity/IL2CPP
// import the very same names but ship no libc of their own, so for them the
// game-symbol lookup misses and these fill the gap. _ctype_ is special-cased in
// shimResolveFallback (its symbol address IS the classification table).
static const ShimEntry g_unity_fallback_shims[] = {
    {"strdup",          (void*)stub_strdup},
    {"strsep",          (void*)stub_strsep},
    {"strlcpy",         (void*)stub_strlcpy},
    {"__isnanf",        (void*)stub_isnanf},
    {"remainder",       (void*)stub_remainder},
    {"div",             (void*)stub_div},
    {"unlink",          (void*)stub_unlink},
    {"rmdir",           (void*)stub_rmdir},
    {"truncate",        (void*)stub_truncate},
    {"ftruncate",       (void*)stub_ftruncate},
    {"lseek64",         (void*)stub_lseek64},
    {"flock",           (void*)stub_flock},
    {"utime",           (void*)stub_utime},
    {"fscanf",          (void*)stub_fscanf},
    {"tcflush",         (void*)stub_tcflush},
    {"getpriority",     (void*)stub_getpriority},
    {"setpriority",     (void*)stub_setpriority},
    {"ptrace",          (void*)stub_ptrace},
    {"getpagesize",     (void*)stub_getpagesize},
    {"getpwuid",        (void*)stub_getpwuid},
    {"sigsuspend",      (void*)stub_sigsuspend},
    {"clock_getres",    (void*)stub_clock_getres},
    {"uname",           (void*)stub_uname},
    {"madvise",         (void*)nxMadvise},
    {"pthread_exit",            (void*)pt_exit},
    {"pthread_atfork",          (void*)stub_pthread_atfork},
    {"pthread_getattr_np",      (void*)pt_getattr},
    {"pthread_condattr_init",   (void*)stub_pthread_condattr_init},
    {"pthread_condattr_destroy",(void*)stub_pthread_condattr_destroy},
    {"pthread_condattr_setclock",(void*)stub_pthread_condattr_setclock},
    {"pthread_condattr_getclock",(void*)stub_pthread_condattr_getclock},
    {"sem_getvalue",    (void*)guestsem::value},
    {"inet_addr",       (void*)stub_inet_addr},
    {"inet_ntop",       (void*)stub_inet_ntop},
    {"inet_pton",       (void*)stub_inet_pton},
    {"getaddrinfo",     (void*)stub_getaddrinfo},
    {"freeaddrinfo",    (void*)stub_freeaddrinfo},
    {"getnameinfo",     (void*)stub_getnameinfo},
    {"gethostname",     (void*)stub_gethostname},
    {"gethostbyaddr",   (void*)stub_gethostbyaddr},
    {"recvfrom",        (void*)stub_recvfrom},
    {"recvmsg",         (void*)stub_recvmsg},
    {"sendmsg",         (void*)stub_sendmsg},
    {"shutdown",        (void*)stub_shutdown},
    {"__system_property_get",   (void*)stub_system_property_get},
    {"ANativeWindow_fromSurface",(void*)stub_ANativeWindow_fromSurface},
    {"ASensorEventQueue_hasEvents",(void*)stub_ASensorEventQueue_hasEvents},
    {"__google_potentially_blocking_region_begin",(void*)stub_google_region},
    {"__google_potentially_blocking_region_end",  (void*)stub_google_region},
    {"wctype",          (void*)stub_wctype},
    {"iswctype",        (void*)stub_iswctype},
    {"wcsftime",        (void*)stub_wcsftime},
    {"writev",          (void*)stub_writev},
    {nullptr, nullptr}
};

static constexpr size_t NUM_SHIMS = sizeof(g_shims)/sizeof(g_shims[0]) - 1;

// ─── shimResolve — linear scan (fast enough for N < 400) ──────────────────────
void* shimResolve(const char* name) {
    if(void* p=guestfs::resolve(name))return p;
    if (!name) return nullptr;
    if (void* net=nxNetSymbol(name)) return net;
    if (void* audio=nxOpenSlSymbol(name)) return audio;
    for (size_t i = 0; i < NUM_SHIMS; i++) {
        if (strcmp(g_shims[i].name, name) == 0)
            return g_shims[i].ptr;
    }
    return nullptr;
}

// Fallback resolver — checked only AFTER the game's own libraries (see
// resolveSymbol). Holds the Unity/IL2CPP libc gap fillers, which must never
// shadow a game that ships its own copies of these symbols.
void* shimResolveFallback(const char* name) {
    if (!name) return nullptr;
    // _ctype_ is a data symbol whose ADDRESS is the classification table.
    if (strcmp(name, "_ctype_") == 0)
        return (void*)(g_ctype_base ? g_ctype_base : g_ctype_storage + 128);
    for (size_t i = 0; g_unity_fallback_shims[i].name; i++) {
        if (strcmp(g_unity_fallback_shims[i].name, name) == 0)
            return g_unity_fallback_shims[i].ptr;
    }
    return nullptr;
}
