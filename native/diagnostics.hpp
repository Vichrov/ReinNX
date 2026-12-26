#pragma once
#include <switch.h>

namespace startupdiag {
Result open(const char* journalPath);
void beginAttempt();
void watchAllocator(uintptr_t address);
void rpc(const char* path,int status);
void progress(const char* stage, const char* module = "", int ctor = -1);
// Captures the guest return address at an ABI boundary, without any I/O or locks.
class Call {
    int slot = -1;
    const char* previous = nullptr;
    uintptr_t previousObject = 0, previousCaller = 0;
    u64 previousTick = 0;
public:
    Call(const char* operation, const void* object, const void* caller);
    ~Call();
    Call(const Call&) = delete;
};
void recordGuestAbort(const void* caller);
void endAttempt();
void close();
}
