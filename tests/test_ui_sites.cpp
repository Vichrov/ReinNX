// Optional ABI preflight with the user's own client. No game assets shipped.
// The host only verifies the layout. Under AArch64 Linux the test replays
// each actual 16-byte prologue, then returns through a synthetic epilogue.
#include "../native/nx_ui_sites.hpp"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <elf.h>
#if defined(RNX_COMBINED_UI)
#include <stdarg.h>
static bool movie_ok=false;
void compatLogFmt(const char* fmt,...){
    if(strstr(fmt,"MOVIE failed-open guard")){
        va_list args;va_start(args,fmt);movie_ok=va_arg(args,int)==1;va_end(args);
    }
}
extern "C" unsigned nxTraceTitle(uint8_t*,uintptr_t,size_t);
#endif
static void* before=(void*)0x1100;
static void* after=(void*)0x2200;
static uintptr_t original[3];
static void* newText=(void*)0x3300;
static int visits=0;
using Func=void*(*)(void*,void*,bool,void*);
template<int I> static void* observe(void* self,void* arg,bool flag,void* info){
    assert(self==before && arg==after && flag && info==after);
    ++visits;
    return reinterpret_cast<Func>(original[I])(self,newText,flag,info);
}
int main(int argc,char** argv){
    using namespace nxui;
    assert(argc==2);
    FILE* f=fopen(argv[1],"rb");assert(f);
    auto mem=(uint8_t*)mmap(nullptr,limit,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(mem!=MAP_FAILED);
    Elf64_Ehdr eh;
    assert(fread(&eh,1,sizeof eh,f)==sizeof eh && eh.e_machine==EM_AARCH64 && eh.e_phentsize==sizeof(Elf64_Phdr));
    assert(!fseek(f,eh.e_phoff,SEEK_SET));
    unsigned loads=0;
    for(unsigned j=0;j<eh.e_phnum;++j){
        Elf64_Phdr ph;assert(fread(&ph,1,sizeof ph,f)==sizeof ph);
        if(ph.p_type!=PT_LOAD)continue;
        ++loads;
        assert(available(ph.p_vaddr,ph.p_memsz));
        if(!ph.p_vaddr)assert(ph.p_filesz==rx && ph.p_memsz==rx && ph.p_offset==0 && ph.p_flags==(PF_R|PF_X));
    }
    assert(loads==2 && !available(tail-1,2) && !available(limit-1,1) && available(limit,1));
    rewind(f);
    assert(fread(mem,1,rx,f)==rx);
    fclose(f);
#if defined(RNX_COMBINED_UI)
    assert(nxTraceTitle(mem,(uintptr_t)mem,rx)==48&&movie_ok);
    puts("PASS all 48 existing probes and movie guard installed before UI hooks");
#else
    memset(mem+rx,0x55,tail-rx);
#endif
    uint8_t prior[tail-rx];memcpy(prior,mem+rx,sizeof prior);
    uintptr_t entry[]={(uintptr_t)&observe<0>,(uintptr_t)&observe<1>,(uintptr_t)&observe<2>};
    assert(check(mem,rx,limit)&&!check(mem,rx,limit-1)&&!check(mem,rx+1,limit));
    mem[tail]=1;assert(!check(mem,rx,limit));mem[tail]=0;
    mem[sites[2].rva]^=1;
    assert(!route(mem,uintptr_t(mem),rx,limit,entry,original)&&original[0]==0);
    mem[sites[2].rva]^=1;
    assert(route(mem,uintptr_t(mem),rx,limit,entry,original));
    assert(!route(mem,uintptr_t(mem),rx,limit,entry,original));
    assert(!memcmp(prior,mem+rx,sizeof prior));
#ifdef __aarch64__
    // TMP_Text.set_text loads a byte at self+200 in the prologue.
    alignas(16) char obj[256]{};before=obj;
    for(unsigned i=0;i<3;i++){
        uint32_t small[]={0xaa0103e0,0xa9417bfd,0xa8c24ff4,0xd65f03c0};
        uint32_t large[]={0xaa0103e0,0xa9427bfd,0xa9414ff4,0xf84307f5,0xd65f03c0};
        if(i==2)memcpy(mem+sites[i].rva+16,large,sizeof large);
        else memcpy(mem+sites[i].rva+16,small,sizeof small);
    }
    assert(mprotect(mem,limit,PROT_READ|PROT_EXEC)==0);
    __builtin___clear_cache((char*)mem,(char*)mem+limit);
    for(auto site:sites)assert(reinterpret_cast<Func>(mem+site.rva)(before,after,true,after)==newText);
    assert(visits==3);
    puts("PASS AArch64 UI bridge, three prologues with synthetic continuation");
#endif
    munmap(mem,limit);puts("PASS UI preflight, three signatures, page limit, occupied tail and atomic rejection");
}