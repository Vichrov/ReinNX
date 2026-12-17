// CPU test with the user's Global 3.7.1 libil2cpp.so; no Horizon services needed.
#undef NDEBUG
#include "../native/image.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <pthread.h>

namespace {
nxelf::Group* loaded;
bool enumerate=false;
std::mutex unwindLock;
int testLock(void*) { unwindLock.lock(); return 0; }
int testUnlock(void*) { unwindLock.unlock(); return 0; }
int iterate(nxelf::PhdrCallback callback,void* context) {
    return enumerate ? loaded->iterateHeaders(callback,context) : 0;
}
void unexpected() { std::fputs("Unexpected imported call\n",stderr); std::abort(); }
void* resolve(const std::string& n) {
    if(n=="dl_iterate_phdr") return reinterpret_cast<void*>(iterate);
    if(n=="pthread_mutex_lock") return reinterpret_cast<void*>(testLock);
    if(n=="pthread_mutex_unlock") return reinterpret_cast<void*>(testUnlock);
    if(n=="malloc") return reinterpret_cast<void*>(malloc);
    if(n=="calloc") return reinterpret_cast<void*>(calloc);
    if(n=="free") return reinterpret_cast<void*>(free);
    if(n=="pthread_once") return reinterpret_cast<void*>(pthread_once);
    if(n=="pthread_key_create") return reinterpret_cast<void*>(pthread_key_create);
    if(n=="pthread_getspecific") return reinterpret_cast<void*>(pthread_getspecific);
    if(n=="pthread_setspecific") return reinterpret_cast<void*>(pthread_setspecific);
    if(n=="strlen") return reinterpret_cast<void*>(strlen);
    if(n=="strcmp") return reinterpret_cast<void*>(strcmp);
    if(n=="memcpy") return reinterpret_cast<void*>(memcpy);
    if(n=="memset") return reinterpret_cast<void*>(memset);
    return reinterpret_cast<void*>(unexpected);
}
}
int main(int argc,char** argv){
    if(argc!=3)return 2;
    nxelf::Group group([](const std::string&){},resolve,[](const std::string&){return true;});
    loaded=&group;
    assert(group.add(argv[1]) && group.add(argv[2]) && group.link());
    using Lookup=void*(*)(const void*,void*);
    auto lookup=reinterpret_cast<Lookup>(group.symbol("libil2cpp.so","_Unwind_Find_FDE"));
    auto init=reinterpret_cast<uintptr_t>(group.symbol("libil2cpp.so","il2cpp_init"));
    assert(lookup && init);
    auto base=init-0x254d094;
    uintptr_t bases[3]{};
    for(bool enabled:{false,true}){
        enumerate=enabled;
        for(uintptr_t rva:{0x262641c,0x260d59c,0x257885c,0x3f42a74}){
            void* frame=lookup(reinterpret_cast<void*>(base+rva),bases);
            assert(bool(frame)==enabled);
            if(enabled) assert(bases[2] && bases[2]<=base+rva);
        }
    }
    auto run=reinterpret_cast<int(*)(int)>(group.symbol("throw_probe.so","catchGuestException"));
    assert(run && run(731)==731 && run(914)==914);
    puts("PASS: typed guest exceptions crossed an ARM64 call frame and returned both payloads through the game C++ runtime.");
    puts("PASS: original Global IL2CPP unwinder found no frames with the old iterator and found all four console call sites with the new loader.");
}
