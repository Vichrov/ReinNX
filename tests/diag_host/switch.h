#pragma once
#include <cstddef>
#include <cstdint>
#include <thread>
#include <mutex>
using u32=uint32_t; using u64=uint64_t; using s64=int64_t; using Result=uint32_t;
constexpr auto Module_Libnx=1, LibnxError_BadInput=2, LibnxError_NotInitialized=3;
constexpr auto FsOpenMode_Write=2, FsOpenMode_Append=4, FsWriteOption_Flush=1, HidNpadButton_Plus=1;
constexpr Result MAKERESULT(unsigned m, unsigned e){return m|(e<<9);}
constexpr bool R_FAILED(Result r){return r!=0;} constexpr bool R_SUCCEEDED(Result r){return r==0;}
using Mutex = std::mutex;
inline void mutexLock(Mutex* m){m->lock();}
inline void mutexUnlock(Mutex* m){m->unlock();}
inline bool mutexTryLock(Mutex* m){return m->try_lock();}
struct MemoryInfo {u64 addr,size; u32 perm;}; constexpr u32 Perm_Rx=5;
Result svcQueryMemory(MemoryInfo*,u32*,u64);
struct FsFile { int fd; }; struct FsFileSystem{}; struct Thread { std::thread handle; void* stack_mirror{}; size_t stack_sz{}; }; struct PadState{};
struct Reg{u64 x;}; struct ThreadContext { Reg pc;u64 lr,sp,fp; };
struct ThreadExceptionDump { unsigned error_desc,esr;Reg pc,lr,sp,fp,far,cpu_gprs[29]; };
Result fsFsCreateFile(FsFileSystem*,const char*,s64,int); Result fsFsOpenFile(FsFileSystem*,const char*,int,FsFile*);
Result fsFsDeleteFile(FsFileSystem*,const char*); void fsFileClose(FsFile*);
Result fsFileWrite(FsFile*,s64,const void*,size_t,int); FsFileSystem* fsdevGetDeviceFileSystem(const char*);
bool envIsSyscallHinted(int); u64 armGetSystemTick(); inline u64 armTicksToNs(u64 tick){return tick;}
void svcSleepThread(s64); [[noreturn]] void svcExitProcess(); Thread* threadGetSelf();
Result threadCreate(Thread*,void(*)(void*),void*,void*,size_t,int,int); Result threadStart(Thread*);
void threadWaitForExit(Thread*); void threadClose(Thread*); Result threadPause(Thread*); Result threadResume(Thread*);
Result threadDumpContext(ThreadContext*,Thread*); void padInitializeAny(PadState*); void padUpdate(PadState*); u64 padGetButtons(PadState*);
