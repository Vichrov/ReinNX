#include "octo_stat.hpp"
#include <cassert>
#include <cstdio>
#include <vector>
// Synthetic resource paths at a working set smaller than the cache. Staged
// writes can collide with unrelated read-only metadata in the same bucket.
static guestfs::OctoStat cache;
int main(){
    struct stat value{};
    bool hit=false;
    uint32_t io=0;
    auto read=[&](const std::string&,struct stat& s){
        ++io;s.st_mode=S_IFREG|0444;s.st_size=io;return 0;
    };
    std::vector<std::string> paths;
    for(unsigned i=0;i<6000;i++){
        char folder[120],payload[48];
        snprintf(folder,sizeof(folder),"sdmc:/rein-nx/save/octo/v1/301/%X/41%012X/",i%16,i*2654435761u);
        snprintf(payload,sizeof(payload),"%032x", i*2246822519u);
        paths.emplace_back(std::string(folder)+".meta");
        paths.emplace_back(std::string(folder)+payload);
    }
    for(unsigned i=0;i<1600;i++)cache.invalidate(paths[i*2]);
    for(unsigned pass=0;pass<6;pass++){
        for(unsigned j=0;j<paths.size();j++){
            assert(!cache.lookup(paths[j],value,hit,read));
            if(j<3200 && j%2==0)assert(!hit && value.st_size==io);
        }
    }
    unsigned measured=io;
    for(unsigned j=0;j<paths.size();j++){
        cache.invalidate(paths[j],true);
        assert(!cache.lookup(paths[j],value,hit,read)&&!hit);
    }
    printf("Octo synthetic: 72000 lookups, %u filesystem calls, cache=%zu bytes\n",measured,sizeof(cache));
#ifdef CHECK_RC3
    assert(measured<24000);
#endif
}
