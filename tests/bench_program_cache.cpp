// Run identically against the old and new header. Measures CPU index lookups
// only, excludes disk, program binaries and the GLES driver.
#include "nx_program_cache.hpp"
#include <cassert>
#include <chrono>
#include <unistd.h>
#include <cstdlib>
using namespace nxprogram;
static Store store;
static Key keys[maxPrograms];
int main(){
    char path[]="/tmp/nx-idx-XXXXXX";
    assert(mkdtemp(path)&&!chdir(path));
    uint32_t seed=231;
    assert(store.open("index","data"));
    for(auto &k:keys){
        for(auto &v:k.bytes){seed=seed*1664525u+1013904223;v=seed>>24;}
        assert(store.add(k,k.bytes,1,1));
    }
    unsigned matches=0;
    auto t=std::chrono::steady_clock::now();
    for(unsigned i=0;i<100000;++i){
        seed=seed*1664525u+1013904223;
        int n=(seed>>15)%maxPrograms;Key k=keys[n];
        if(i&1)k.bytes[31]^=1;
        int id=store.find(k);
        assert(id==((i&1)?-1:n));
        matches+=id>=0;
    }
    const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
    printf("GLES CPU index: 100000 lookups hits=%u time_ms=%.3f storage=%zu bytes\n",matches,ms,sizeof(store));
    store.close();
    assert(!remove("index")&&!remove("data")&&!chdir("/")&&!rmdir(path));
}
