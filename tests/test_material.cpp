// The same lookup tests run on the host and with the supplied Global player on AArch64.
// No player bytes are included in this repository.
#include "nx_material.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
using namespace nxmaterial;
static unsigned encoded;
static Result special(const void*,const void*,uint32_t id){++encoded;return {nullptr,id,3,2};}
struct Properties {
    int ranges[12]; const uint32_t *keys; uint64_t gap, len, gap2;
    const uint32_t *entries; uint64_t tail[3]; const Byte *blob;
};
static_assert(offsetof(Properties,blob)==112);
static uint32_t seed=19;
static uint32_t next(){seed=seed*1664525u+1013904223;return seed;}
static void equal(Result a,Result b){
    assert(a.data==b.data && a.offset==b.offset && a.source==b.source && a.count==b.count);
}
static Result scalar(const Properties *a,const Properties *b,unsigned id,int which){
    for(int f=0;f<=1;++f){
        auto p=f?b:a;
        if(p->len)for(int j=p->ranges[4+which];j<p->ranges[5+which];++j){
            if(p->keys[j]!=id)continue;
            uint32_t x=p->entries[j];
            return {p->blob+(x&1048575),x&1048575,(x>>20)%1024,(unsigned)f};
        }
    }
    return {which?read<const Byte*>(targets.base,missingPtr):targets.base+zeroData,~0u,1,4};
}
static uint32_t keys[2][260],entries[2][260];
static Byte blob[2][1<<20];
static Byte *image;
int main(int argc,char **argv){
    size_t size=0x1360000;
    image=(Byte*)mmap(nullptr,size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(image!=MAP_FAILED);
    const Byte *ptr=blob[1]+13;
    memcpy(image+missingPtr,&ptr,8);
    targets={{special,special},image};
    assert(!install(image,image,size,rxEnd));
    Lookup via[2]={query<0>,query<1>};
    for(auto fn:via)for(uint32_t hi=1;hi<=3;++hi)
        assert(fn(nullptr,nullptr,hi<<30).offset==hi<<30);
    assert(encoded==6);
    bool actual=false;
#if defined(__aarch64__)
    if(argc==2){
        FILE *input=fopen(argv[1],"rb"); assert(input);
        assert(fread(image,1,rxEnd,input)==rxEnd);fclose(input);
        const uint32_t check[]={call[0],call[1],function[0]+4,function[1]+475,stub+31,0xeb4f10};
        for(auto pos:check){
            image[pos]^=1;assert(!install(image,image,size,rxEnd));image[pos]^=1;
            assert(read<uint32_t>(image,call[0])==branch(call[0],function[0]) && !image[stub]);
        }
        assert(!install(image,image,rxEnd,rxEnd) && !install(image,image,size,rxEnd+1));
        assert(install(image,image,size,rxEnd));
        assert(!install(image,image,size,rxEnd));
        __builtin___clear_cache((char*)image,(char*)image+end);
        assert(!mprotect(image,end,PROT_READ|PROT_EXEC));
        for(unsigned k=0;k<2;k++){
            uint32_t bl=read<uint32_t>(image,call[k]);
            assert((bl>>26)==37 && call[k]+4*(bl&0x3ffffffu)==stub+16*k);
            via[k]=reinterpret_cast<Lookup>(image+stub+16*k);
            equal(via[k](nullptr,nullptr,~0u),targets.original[k](nullptr,nullptr,~0u));
        }
        actual=true;
    }
#endif
    assert(argc==1 || actual);
    // Guard page directly after the last key, all tail lengths and alignments.
    const size_t page=sysconf(_SC_PAGESIZE);
    auto guard=(Byte*)mmap(nullptr,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(guard!=MAP_FAILED && !mprotect(guard+page,page,PROT_NONE));
    auto last=(uint32_t*)(guard+page);
    for(int n=0;n<200;++n){
        assert(find(last-n,0,n,7)==-1);
        for(int p=0;p<n;++p){last[-n+p]=7;assert(find(last-n,0,n,7)==p);last[-n+p]=0;}
    }
    Properties props[2]{};
    for(unsigned n=0;n<4096;++n){
        for(int i=0;i<2;++i){
            Properties &p=props[i];p.keys=keys[i];p.entries=entries[i];p.blob=blob[i];p.len=next()%7?260:0;
            p.ranges[4]=next()%7;p.ranges[5]=p.ranges[4]+next()%125;p.ranges[6]=p.ranges[5]+next()%125;
            for(int j=0;j<260;++j){keys[i][j]=(next()>>8)%63;entries[i][j]=next();}
        }
        for(int k=0;k<2;k++)for(int i=0;i<12;i++){
            uint32_t id=i==0?99u:(next()>>8)%63;
            auto got=via[k](props,props+1,id);
            equal(got,scalar(props,props+1,id,k));
            if(actual)equal(got,targets.original[k](props,props+1,id));
        }
    }
    printf("PASS materials 98304 cases, both ranges and guard pages, original ARM64 comparison=%d\n",actual);
}
