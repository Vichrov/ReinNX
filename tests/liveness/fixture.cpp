#include "liveness_storage.hpp"
#include <new>
extern "C" bool apply(uint8_t* image) {
    new (&nxlive::storage) nxlive::Storage<1048576,262144>;
    return nxlive::install(image,0x6ad79ec);
}
// Test-only OOM injection. A successful traversal must fit in the two pools.
extern "C" void* malloc(size_t) { return nullptr; }
extern "C" void free(void*) { __builtin_trap(); }
extern "C" void* memcpy(void* dst,const void* src,size_t n) {
    for(size_t i=0;i<n;++i)((char*)dst)[i]=((const char*)src)[i];
    return dst;
}
