#pragma once
#include <switch.h>
#include <cstdint>

namespace gcthreads {
// Called only for the two SHA-256 verified Global 3.7.1 profiles.
void configure(uintptr_t il2cppInit);
void watchAllocator(uintptr_t address);
void attachCurrent();
void detachCurrent();
// Negative means this is an unrelated pthread_kill caller.
int signal(Thread* target, int number, uintptr_t caller);
bool beginWatchdogSample(Thread* thread);
void endWatchdogSample();
struct Snapshot {
    const char* phase;
    uint64_t epoch, parks, starts, active;
    uintptr_t target, pc, sp, low, high, scanHigh;
    Result kernel;
    uint64_t startTick, endTick, peakTicks, retries, overdue;
};
Snapshot snapshot();
}
