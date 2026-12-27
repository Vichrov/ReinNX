#include "octo_stat.hpp"
#include <cassert>
#include <cstdio>
static guestfs::OctoStat cache;
int main(){
    std::string dir="sdmc:/rein-nx/save/octo/v1/301/8/41767A64496838";
    auto file=dir+"/7629c0825371e779f3de1c92fbb6fca4";
    int calls=0;
    bool exists=false,hit=false;
    struct stat st{};
    auto read=[&](const std::string& p,struct stat& s){
        ++calls;
        if(!exists)return -1;
        s.st_mode=p==dir?S_IFDIR:S_IFREG;
        s.st_size=calls;
        return 0;
    };
    assert(cache.lookup(file,st,hit,read)==-1 && !hit);
    exists=true;
    for(int i=0;i<10000;i++)
        assert(!cache.lookup(file,st,hit,read) && hit==(i!=0) && st.st_size==2);
    assert(calls==2);
    cache.invalidate(dir,true);
    assert(!cache.lookup(file,st,hit,read) && !hit);
    auto meta=dir+"/.meta";
    assert(!cache.lookup(meta,st,hit,read) && !hit);
    assert(!cache.lookup(meta,st,hit,read) && hit);
    cache.invalidate(meta);
    for(int i=0;i<2;i++)assert(!cache.lookup(meta,st,hit,read) && !hit);
    assert(!guestfs::OctoStat::accepts(dir+"/../.meta"));
    assert(!guestfs::OctoStat::accepts(dir+"/.meta.tmp"));
    cache.invalidate(file);
    cache.lookup(file,st,hit,[&](auto& p,auto& s){cache.invalidate(file);return read(p,s);});
    assert(!cache.lookup(file,st,hit,read) && !hit);
    assert(!cache.lookup(dir,st,hit,read) && !hit);
    assert(!cache.lookup(dir,st,hit,read) && hit);
    cache.invalidate(dir+"/",true);
    assert(!cache.lookup(dir,st,hit,read) && !hit);
    exists=false;
    assert(cache.lookup(file,st,hit,read)==-1);
    puts("Octo stat cache passed");
}
