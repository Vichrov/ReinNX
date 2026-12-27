#include "nx_program_cache.hpp"
#include <cassert>
#include <cstdlib>
#include <unistd.h>
using namespace nxprogram;
int main(){
    char path[]="/tmp/nx-program-XXXXXX";
    assert(mkdtemp(path)&&!chdir(path));
    Store store;
    Byte raw[]={1,2,3},out[4]{};
    Key key{{9}},wrong{{11}};
    assert(store.open("index","data")&&store.entries()==0);
    assert(!store.add(key,raw,maxBlock+1,19)&&!store.add(key,raw,0,19));
    assert(store.add(key,raw,3,19)&&!store.add(key,raw,3,19));
    assert(store.find(wrong)==-1&&store.find(key)==0);
    uint32_t size=0,fmt=0;
    assert(store.read(0,out,size,fmt)&&size==3&&fmt==19&&!memcmp(out,raw,3));
    store.close();
    assert(store.open("index","data")&&store.read(0,out,size,fmt));
    store.close();
    auto f=fopen("data","r+b");assert(f);fputc(5,f);fclose(f);
    assert(store.open("index","data")&&!store.read(0,out,size,fmt));
    store.reject(0);
    assert(store.add(key,raw,3,19)&&store.find(key)==1);
    store.close();
    f=fopen("index","ab");assert(f);fputc(99,f);fclose(f);
    assert(store.open("index","data")&&!store.room()&&store.read(1,out,size,fmt));
    store.close();
    assert(!truncate("data",5)&&store.open("index","data")&&!store.read(1,out,size,fmt));
    store.close();
    assert(!truncate("data",maxBytes+1)&&!store.open("index","data"));
    store.close();
    assert(!remove("index")&&!remove("data"));
    assert(store.open("index","data") && store.find(key)<0);
    // Eight collisions per bucket. Validate every lookup and the two
    // versions of a replaced row across a real close/reopen cycle.
    auto makeKey=[](unsigned i){Key k{};k.bytes[0]=i&255;k.bytes[31]=i>>8;return k;};
    for(unsigned i=0;i<maxPrograms-1;++i)assert(store.add(makeKey(i),raw,3,21));
    store.reject(100);
    assert(store.find(makeKey(100))<0 && store.find(makeKey(356))==356);
    assert(store.add(makeKey(100),raw,3,17) && !store.room());
    store.close();
    assert(store.open("index","data") && !store.room());
    for(unsigned i=0;i<maxPrograms-1;++i){
        int id=store.find(makeKey(i));
        assert(id==int(i==100?maxPrograms-1:i));
        assert(store.read(id,out,size,fmt) && size==3 && fmt==(i==100?17:21));
    }
    assert(store.find(makeKey(maxPrograms+3))==-1);
    store.close();
    assert(!remove("index")&&!remove("data")&&!chdir("/")&&!rmdir(path));
    puts("PASS GLES v1: 2048 entries, collisions, replacement, truncation and checksums");
}
