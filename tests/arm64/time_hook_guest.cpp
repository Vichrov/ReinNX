// Synthetic stand-in for libunity.so: exports TimeManager::Update(double) and
// calls it through a direct `bl` from another function. Compiled AArch64 with
// devkitA64; loaded by tests/time_hook_host.cpp through the real ELF loader.
#include <cstdint>

double g_recordedNewTime = 0.0;
double g_recordedTm = 0.0;

extern "C" __attribute__((visibility("default")))
void _ZN12TimeManager6UpdateEd(void* tm, double newTime) {
    g_recordedTm = (double)(uintptr_t)tm;
    g_recordedNewTime = newTime;
}

// Caller keeps the mangled symbol visible so the compiler must honor the
// external call shape; -Bsymbolic-functions at link time turns it into a
// direct `bl` (the pattern the runtime scanner looks for).
extern "C" __attribute__((visibility("default"), noinline))
void ReinTimeCaller(void* tm, double newTime) {
    _ZN12TimeManager6UpdateEd(tm, newTime);
}

extern "C" __attribute__((visibility("default")))
double ReinRecordedNewTime() { return g_recordedNewTime; }
