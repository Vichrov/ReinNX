#include "../../native/diagnostics.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
using namespace std::chrono;
namespace {
const char* mode;
FsFileSystem fs; Thread mainThread; thread_local Thread* self = &mainThread;
void(*entry)(void*); void* arg; std::atomic<bool> paused{false};
const auto start = steady_clock::now();
}
alignas(16) static u32 guestText[]={0x94000001,0xd63f0060,0xd503201f,0};
Result svcQueryMemory(MemoryInfo* region,u32*,u64 p){
    assert(!paused);auto base=(uintptr_t)guestText;if(p<base || p>=base+sizeof(guestText))return 1;
    *region={base,sizeof(guestText),Perm_Rx};return 0;
}
void compatLogFmt(const char*, ...){}
FsFileSystem* fsdevGetDeviceFileSystem(const char* p){assert(!strcmp(p,"sdmc"));return &fs;}
Result fsFsCreateFile(FsFileSystem*,const char* p,s64,int){int fd=open(p+1,O_CREAT|O_EXCL|O_WRONLY,0600);if(fd<0)return 1;close(fd);return 0;}
Result fsFsOpenFile(FsFileSystem*,const char* p,int,FsFile* f){f->fd=open(p+1,O_WRONLY);return f->fd<0;}
Result fsFsDeleteFile(FsFileSystem*,const char* p){return unlink(p+1)!=0;}
void fsFileClose(FsFile* f){close(f->fd);}
Result fsFileWrite(FsFile* f,s64 off,const void* ptr,size_t n,int flags){
    assert(!paused && flags==FsWriteOption_Flush);
    if(pwrite(f->fd,ptr,n,off)!=ssize_t(n))return 1;
    return fsync(f->fd)!=0;
}
bool envIsSyscallHinted(int n){return (n==0x32||n==0x33)&&strcmp(mode,"unavailable");}
u64 armGetSystemTick(){return duration_cast<nanoseconds>(steady_clock::now()-start).count()*50+1;}
void svcSleepThread(s64 ns){std::this_thread::sleep_for(nanoseconds(ns/50));}
[[noreturn]] void svcExitProcess(){std::_Exit(0);}
Thread* threadGetSelf(){return self;}
Result threadCreate(Thread*,void(*fn)(void*),void* data,void*,size_t,int,int){entry=fn;arg=data;return 0;}
Result threadStart(Thread* th){th->handle=std::thread([th]{self=th;entry(arg);});return 0;}
void threadWaitForExit(Thread* th){th->handle.join();} void threadClose(Thread*){}
Result threadPause(Thread* th){assert(th==&mainThread);paused=true;return 0;}
Result threadResume(Thread*){paused=false;return 0;}
Result threadDumpContext(ThreadContext* ctx,Thread* thread){
    alignas(16) static uintptr_t stack[4];
    stack[0]=(uintptr_t)(stack+2);stack[1]=0x1004;stack[2]=0;stack[3]=0x2008;
    if(!strcmp(mode,"candidates")){
        stack[0]=(uintptr_t)(guestText+1);stack[1]=(uintptr_t)(guestText+3);
        stack[2]=(uintptr_t)(guestText+2);stack[3]=(uintptr_t)(guestText+1);
    }
    thread->stack_mirror=stack;thread->stack_sz=sizeof(stack);
    assert(paused);*ctx={{0xabcdef},0xbaba,(uintptr_t)stack,(uintptr_t)stack};return 0;
}
void padInitializeAny(PadState*){} void padUpdate(PadState*){}
u64 padGetButtons(PadState*){return strcmp(mode,"unavailable")==0 || strcmp(mode,"stall")==0 || strcmp(mode,"candidates")==0 ? HidNpadButton_Plus : 0;}
extern "C" void __libnx_exception_handler(ThreadExceptionDump*);
int main(int argc,char** argv){
    assert(argc==2);mode=argv[1];assert(startupdiag::open("sdmc:/rein-nx/logs/run-test.log")==0);
    startupdiag::beginAttempt();startupdiag::Call lock("pthread_mutex_lock", (void*)0x111, !strcmp(mode,"candidates")?(void*)(guestText+1):(void*)0x222);startupdiag::progress("constructor","lib-test.so",123);
    if(!strcmp(mode,"abort")){startupdiag::recordGuestAbort((void*)0x98700);startupdiag::endAttempt();startupdiag::close();return 0;}
    if(!strcmp(mode,"exception")){
        ThreadExceptionDump d{};d.pc.x=0x456789;d.lr.x=0x5555;d.esr=0x96000004;d.cpu_gprs[28].x=0x9911;
        __libnx_exception_handler(&d);return 2;
    }
    if(!strcmp(mode,"clean")){startupdiag::endAttempt();startupdiag::close();return 0;}
    std::this_thread::sleep_for(seconds(2));return 3;
}
