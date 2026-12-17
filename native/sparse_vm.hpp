#pragma once
#include <cstddef>
#include <cstdint>

namespace sparsevm {
// All operations run under the VM registry mutex (vm_abi.cpp).
struct Stats { size_t largestRequest, peakMapped; unsigned kernelError; const char* failedOperation; };
Stats stats();
void* reserve(size_t bytes);
bool owns(uintptr_t address);
int protect(uintptr_t address, size_t bytes, int prot);
int replaceWithNone(uintptr_t address, size_t bytes);
int unmap(uintptr_t address, size_t bytes);
int advise(uintptr_t address, size_t bytes, int advice);
}
#ifdef __SWITCH__
extern "C" bool nxConfigureGc(uintptr_t image,size_t executableEnd);
namespace sparsevm {
bool gcCaller(uintptr_t pc);
void* allocateGc(size_t bytes);
}
#endif
