#pragma once
// Global 3.7.1. Based on veritr1x's MIT-licensed material lookup in
// re[in]comp 49448d2d, switch/source/engine/rd_material_lookup.c.
// Adapted for ReinNX's pre-publication ELF mapping and AArch64 AAPCS64.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nxmaterial {
using Byte=unsigned char;
struct Result {const Byte *data; uint32_t offset,count,source;};
static_assert(sizeof(Result)==24 && offsetof(Result,source)==16);
using Lookup=Result(*)(const void*,const void*,uint32_t);
constexpr uint32_t function[2]={0x35c9d0,0x35cbac};
constexpr uint32_t call[2]={0x5f44f4,0x5f4608};
constexpr uint32_t expected[2]={0xdceeff96,0x123aa44b};
constexpr uint32_t rxEnd=0x11e7c94, stub=0x11e7cc0, end=0x11e8000;
constexpr uint32_t missingPtr=0x123db30, zeroData=0xecbdb0;
static_assert(rxEnd<=stub && stub+32<=end && (stub&15)==0);
struct Targets {Lookup original[2]; const Byte *base;};
inline Targets targets{};
template<typename T> inline T read(const void* ptr,size_t offset){
    T v; memcpy(&v,static_cast<const Byte*>(ptr)+offset,sizeof v); return v;
}
// Keep the first matching key even if a material contains repeated properties.
// Never read the next range or round the last load up to a vector boundary.
inline int find(const uint32_t *keys,int pos,int limit,uint32_t id){
#if defined(__aarch64__)
    const uint32x4_t needle=vdupq_n_u32(id);
    for(;limit-pos>=16;pos+=16){
        const auto *q=keys+pos;
        const auto a=vceqq_u32(vld1q_u32(q),needle),b=vceqq_u32(vld1q_u32(q+4),needle);
        const auto c=vceqq_u32(vld1q_u32(q+8),needle),d=vceqq_u32(vld1q_u32(q+12),needle);
        const auto hit=vreinterpretq_u64_u32(vorrq_u32(vorrq_u32(a,b),vorrq_u32(c,d)));
        if(vgetq_lane_u64(hit,0)|vgetq_lane_u64(hit,1)){
            limit=pos+16; break;
        }
    }
#endif
    for(;pos<limit;++pos)if(keys[pos]==id)return pos;
    return -1;
}
template<unsigned Kind> inline Result query(const void* a,const void* b,uint32_t id){
    static_assert(Kind<2);
    // Special IDs (-1, packed built-ins, matrices and arrays) require the
    // original player's global state. Its entry points remain intact.
    if(id>>30)return targets.original[Kind](a,b,id);
    for(unsigned from=0;from!=2;++from){
        const void* p=from?b:a;
        if(!read<uint64_t>(p,64))continue;
        int pos=read<int32_t>(p,16+4*Kind),limit=read<int32_t>(p,20+4*Kind);
        if(limit<=pos)continue;
        if(pos<0)return targets.original[Kind](a,b,id);
        int i=find(read<const uint32_t*>(p,48),pos,limit,id);
        if(i<0)continue;
        uint32_t e=read<const uint32_t*>(p,80)[i],off=e&0xfffff;
        return {read<const Byte*>(p,112)+off,off,(e>>20)&1023,from};
    }
    const Byte *v=Kind?read<const Byte*>(targets.base,missingPtr):targets.base+zeroData;
    return {v,0xffffffffu,1,4};
}
inline uint32_t fingerprint(const Byte *b){
    uint32_t value=2166136261u;
    for(unsigned i=0;i<476;++i)value=(value^b[i])*16777619u;
    return value;
}
constexpr uint32_t branch(uint32_t src,uint32_t dst){
    return 0x94000000u|(((dst-src)>>2)&0x03ffffffu);
}
// Only after the outer full-file SHA-256 pin. Validate both sites, both bodies,
// the miss constant and all padding before the first write. The stubs land in
// the unused tail of the same RX page, never in the next segment or on disk.
inline bool install(Byte *write,const Byte *run,size_t mapped,size_t rx){
    if(!write||!run||rx!=rxEnd||mapped<missingPtr+sizeof(void*) ||
       read<uint64_t>(write,0xeb4f10)!=0x1ffffffffull)return false;
    for(unsigned j=0;j<32;++j)if(write[stub+j])return false;
    for(unsigned k=0;k<2;++k)
        if(fingerprint(write+function[k])!=expected[k]||
           read<uint32_t>(write,call[k])!=branch(call[k],function[k]))return false;
    targets={{reinterpret_cast<Lookup>(const_cast<Byte*>(run)+function[0]),
              reinterpret_cast<Lookup>(const_cast<Byte*>(run)+function[1])},run};
    for(unsigned k=0;k<2;++k){
        // ldr x16, +8 / br x16. Preserve x8 (indirect return) and x30.
        const uint32_t thunk[2]={0x58000050,0xd61f0200};
        const uintptr_t entry=reinterpret_cast<uintptr_t>(k?query<1>:query<0>);
        Byte *at=write+stub+k*16;
        memcpy(at,thunk,sizeof thunk); memcpy(at+8,&entry,sizeof entry);
        const auto redirected=branch(call[k],stub+k*16);
        memcpy(write+call[k],&redirected,4);
    }
    return true;
}
}
