#pragma once
#include <stdint.h>
#include <string.h>
#include <stddef.h>
namespace nxui {
struct Site {uint32_t rva;uint64_t signature;};
// Global 3.7.1: TMP_Text.SetText(String, Boolean), TMP_Text.set_text,
// UI.Text.set_text. First 16 bytes at each are register/stack operations
// with no branch, literal or PC-relative addressing. Verify 64 bytes.
constexpr Site sites[]={{0x31b2a88,0xe045ff4f475f50f0ull},
                        {0x31ad148,0xc931bd26f5233e9bull},
                        {0x450a030,0x8bdafccb056924fcull}};
// title_trace.cpp and movie_wait.inc need ALL remaining bytes of the
// last code page. Use the first unoccupied page of the alignment gap
// inside the existing reservation. The loader checks every PT_LOAD.
constexpr size_t rx=0x6ad79ec,tail=0x6ad8000,limit=tail+4096;
static_assert(tail>=rx && (tail&4095)==0);
inline bool available(uint64_t at,uint64_t size){
    return !size || at>=limit || (at<=tail && size<=tail-at);
}
inline bool check(const uint8_t* mem,size_t size,size_t mapped){
    if(!mem||size!=rx||mapped<limit)return false;
    for(auto site:sites){
        uint64_t v=14695981039346656037ull;
        for(unsigned j=0;j<64;j++)v=(v^mem[site.rva+j])*1099511628211ull;
        if(v!=site.signature)return false;
    }
    for(size_t j=tail;j<limit;++j)if(mem[j])return false;
    return true;
}
inline void branch(uint8_t* dest,uintptr_t target){
    uint32_t insn[]={0x58000050,0xd61f0200,uint32_t(target),uint32_t(target>>32)};
    memcpy(dest,insn,16);
}
// Only called for the unpublished, writable alias. All sites pass or none change.
inline bool route(uint8_t* mem,uintptr_t run,size_t size,size_t mapped,
                  const uintptr_t (&targets)[3],uintptr_t (&original)[3]){
    if(!run||!check(mem,size,mapped))return false;
    for(auto t:targets)if(!t)return false;
    for(unsigned i=0;i<3;i++){
        auto stub=tail+32*i,entry=size_t(sites[i].rva);
        memcpy(mem+stub,mem+entry,16);
        branch(mem+stub+16,run+entry+16);
        original[i]=run+stub;
        branch(mem+entry,targets[i]);
    }
    return true;
}
}
