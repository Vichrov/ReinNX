// ELF64 dynamic linker for prepared AArch64 game libraries. File-backed reads
// use program headers only. Map every module before resolving cross-library imports.
#include "image.hpp"
#include "liveness_storage.hpp"
#include "nx_material.hpp"
#ifdef __SWITCH__
#include "nx_ui_dispatch.hpp"
#endif
#include <elf.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

#if defined(__aarch64__)
// AArch64 TLSDESC resolver ABI preserves all registers except x0 (result).
extern "C" uintptr_t nx_tlsdesc_static(void);
asm(".text\n.align 2\n.global nx_tlsdesc_static\n.type nx_tlsdesc_static,%function\nnx_tlsdesc_static:\nldr x0,[x0,#8]\nret\n");
#else
extern "C" uintptr_t nx_tlsdesc_static(void){return 0;} // host link-only adapter
#endif
#if defined(__aarch64__)
// Host musl also uses TPIDR_EL0. Keep the TLS switch and guest call in one
// assembly routine and restore musl's TP before returning to C/C++.
extern "C" int nxCallGuestTls(void* block, void* entry);
asm(".text\n.align 2\n.global nxCallGuestTls\nnxCallGuestTls:\n"
    "stp x19,x30,[sp,#-16]!\nmrs x19,tpidr_el0\nmsr tpidr_el0,x0\nblr x1\n"
    "msr tpidr_el0,x19\nldp x19,x30,[sp],#16\nret\n");
#endif
#if defined(__SWITCH__)
#include <switch.h>
#else
#include <sys/mman.h>
#endif
// NRO-side hook (runtime.cpp). Weak so host builds of this loader link without it.
extern "C" void nxUnityTimeHook(void* timeManager, double newTime) __attribute__((weak));
extern "C" void nxSetUnityTimeTarget(uintptr_t target);
#ifdef __SWITCH__
extern "C" unsigned nxTraceTitle(uint8_t*,uintptr_t,size_t);
#endif
namespace nxelf {
namespace {
thread_local const char* ctorModule = "";
thread_local int ctorIndex = -1;
constexpr uint64_t Page = 4096, Limit = 1024ull << 20;
constexpr int64_t RelrSz=35, Relr=36, RelrEnt=37, AndroidRelr=0x6fffe000,
    AndroidRelrSz=0x6fffe001, AndroidRelrEnt=0x6fffe003, AndroidRela=0x60000011,
    AndroidRelaSz=0x60000012, AndroidRel=0x6000000f;
void need(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
uint64_t endof(uint64_t a,uint64_t n) {
    need(n<=UINT64_MAX-a,"address overflow"); return a+n;
}
bool inside(uint64_t a,uint64_t n,uint64_t b,uint64_t z) {
    return a>=b && n<=z && a-b<=z-n;
}
std::string basename(const std::string& s) { return s.substr(s.find_last_of('/')+1); }
struct Reader {
    FILE* f;
    uint64_t length;
    explicit Reader(const std::string& path):f(fopen(path.c_str(),"rb")),length(0) {
        need(f!=nullptr,"open failed");
        if(fseeko(f,0,SEEK_END)!=0 || ftello(f)<0) { fclose(f); throw std::runtime_error("file size"); }
        length=static_cast<uint64_t>(ftello(f));
    }
    ~Reader(){fclose(f);}
    void read(uint64_t off,void *dst,size_t n) {
        need(inside(off,n,0,length) && fseeko(f,off,SEEK_SET)==0 && fread(dst,1,n,f)==n,"truncated file");
    }
};
}
struct Image {
    std::string name;
    Mapping memory;
    uint64_t low=0;
    std::vector<Elf64_Phdr> headers;
    std::vector<Segment> pages;
    std::map<int64_t,uint64_t> tags;
    size_t tlsAlign=1,tlsBytes=0,tlsBase=0,tlsId=0,tlsSkew=0;
    std::vector<uint8_t> tlsTemplate;
    std::map<std::string,size_t> tlsExports;
    std::vector<uint64_t> needed;
    std::vector<std::string> deps;
    std::unordered_map<std::string,uintptr_t> exports;
    uint64_t symcnt=0, init=0, initarr=0, initsz=0;
    std::atomic<bool> linked{false}, initialized{false};
    bool unusable=false, initializing=false, ctorFailed=false;
    ~Image(){release(memory);}
    uint64_t tag(int64_t t,uint64_t def=0) const {
        auto i=tags.find(t); return i==tags.end()?def:i->second;
    }
    uint8_t* addr(uint64_t a,uint64_t n,bool writing=false) const {
        for(const auto& h:headers)
            if(h.p_type==PT_LOAD && inside(a,n,h.p_vaddr,h.p_memsz) && (!writing || (h.p_flags&PF_W)))
                return (memory.published?memory.run:memory.write)+(a-low);
        throw std::runtime_error(writing?"relocation outside writable PT_LOAD":"address outside PT_LOAD");
    }
    template<class T> T get(uint64_t a) const { T v; memcpy(&v,addr(a,sizeof(v)),sizeof(v)); return v; }
    uintptr_t base() const { return reinterpret_cast<uintptr_t>(memory.run)-low; }
    std::string str(uint64_t offset) const {
        uint64_t sz=tag(DT_STRSZ);
        need(offset<sz,"bad string offset");
        const char* s=reinterpret_cast<char*>(addr(endof(tag(DT_STRTAB),offset),sz-offset));
        const void* e=memchr(s,0,sz-offset); need(e!=nullptr,"unterminated string");
        return {s,size_t(static_cast<const char*>(e)-s)};
    }
    Elf64_Sym symbol(uint64_t i) const {
        need(i<symcnt,"symbol index out of bounds");
        return get<Elf64_Sym>(tag(DT_SYMTAB)+i*sizeof(Elf64_Sym));
    }
    uint64_t countSymbols() const {
        if(auto h=tag(DT_HASH)) return get<uint32_t>(endof(h,4));
        auto h=tag(0x6ffffef5); need(h!=0,"neither SysV nor GNU hash");
        uint32_t nb=get<uint32_t>(h),off=get<uint32_t>(h+4),bs=get<uint32_t>(h+8);
        need(nb && nb<4000000 && bs && bs<4000000,"invalid GNU hash");
        uint64_t buckets=endof(h,16+uint64_t(bs)*8);
        addr(buckets,uint64_t(nb)*4);
        uint32_t high=0;
        for(uint32_t i=0;i<nb;i++) high=std::max(high,get<uint32_t>(buckets+uint64_t(i)*4));
        if(!high)return off;
        need(high>=off && high<4000000,"invalid GNU hash bucket");
        uint64_t chain=buckets+uint64_t(nb)*4+uint64_t(high-off)*4;
        for(;high<4000000;high++,chain+=4) if(get<uint32_t>(chain)&1)return uint64_t(high)+1;
        throw std::runtime_error("unterminated GNU hash chain");
    }
    void read(const std::string& path,const Logger& log) {
        name=basename(path); Reader file(path); Elf64_Ehdr e; file.read(0,&e,sizeof(e));
        need(!memcmp(e.e_ident,"\177ELF\2\1\1",7) && e.e_type==ET_DYN && e.e_machine==EM_AARCH64 &&
             e.e_ehsize==sizeof(e) && e.e_phentsize==sizeof(Elf64_Phdr) && e.e_phnum>0 && e.e_phnum<=256,"expected little-endian AArch64 ET_DYN");
        headers.resize(e.e_phnum); file.read(e.e_phoff,headers.data(),headers.size()*sizeof(Elf64_Phdr));
        low=UINT64_MAX; uint64_t high=0; const Elf64_Phdr* dynamic=nullptr;
        for(const auto& h:headers) {
            if(h.p_type==PT_DYNAMIC){need(!dynamic,"duplicate PT_DYNAMIC"); dynamic=&h;}
            if(h.p_type==PT_TLS && h.p_memsz) {
                log(name+" PT_TLS bytes="+std::to_string(h.p_memsz));
                need(!tlsBytes && h.p_memsz<=(4u<<20) && h.p_filesz<=h.p_memsz,"unsupported TLS size");
                tlsBytes=h.p_memsz;tlsAlign=std::max<uint64_t>(1,h.p_align);
                need(tlsAlign<=(1u<<20) && !(tlsAlign&(tlsAlign-1)),"invalid TLS alignment");
                tlsSkew=h.p_vaddr%tlsAlign;tlsTemplate.resize(h.p_filesz);
                if(!tlsTemplate.empty())file.read(h.p_offset,tlsTemplate.data(),tlsTemplate.size());
            }
            if(h.p_type!=PT_LOAD || !h.p_memsz)continue;
            need(h.p_filesz<=h.p_memsz && inside(h.p_offset,h.p_filesz,0,file.length) &&
                 (h.p_align<=1 || (!(h.p_align&(h.p_align-1)) && h.p_vaddr%h.p_align==h.p_offset%h.p_align)),"invalid load segment");
            low=std::min(low,h.p_vaddr&~(Page-1)); high=std::max(high,endof(h.p_vaddr,h.p_memsz));
        }
        need(dynamic && low<high && endof(high,Page-1)-low<Limit,"invalid module size");
        uint64_t size=((high+Page-1)&~(Page-1))-low; std::string why;
        if(!reserve(memory,size,why))throw std::runtime_error(why);
        memset(memory.write,0,size);
        for(const auto& h:headers)if(h.p_type==PT_LOAD && h.p_memsz) {
            pages.push_back({h.p_vaddr-low,h.p_memsz,h.p_flags});
            file.read(h.p_offset,memory.write+h.p_vaddr-low,h.p_filesz);
        }
        bool done=false;
        for(uint64_t o=0;o+sizeof(Elf64_Dyn)<=dynamic->p_filesz;o+=sizeof(Elf64_Dyn)) {
            auto d=get<Elf64_Dyn>(endof(dynamic->p_vaddr,o));
            if(d.d_tag==DT_NULL){done=true;break;}
            if(d.d_tag==DT_NEEDED)needed.push_back(d.d_un.d_val); else tags[d.d_tag]=d.d_un.d_val;
        }
        need(done && tag(DT_SYMENT)==sizeof(Elf64_Sym) && tag(DT_STRTAB) && tag(DT_SYMTAB),"invalid dynamic symbols");
        need(!tag(DT_REL) && !tag(AndroidRel) && !tags.count(DT_TEXTREL) && !(tag(DT_FLAGS)&DF_TEXTREL),"REL/text relocations unsupported");
        symcnt=countSymbols(); need(symcnt>0 && symcnt<=4000000,"invalid dynamic symbol count");
        addr(tag(DT_SYMTAB),symcnt*sizeof(Elf64_Sym)); addr(tag(DT_STRTAB),tag(DT_STRSZ));
        for(auto o:needed)deps.push_back(str(o));
        for(uint64_t i=1;i<symcnt;i++) {
            auto s=symbol(i); auto b=ELF64_ST_BIND(s.st_info); auto v=ELF64_ST_VISIBILITY(s.st_other);
            if(!s.st_shndx || (b!=STB_GLOBAL && b!=STB_WEAK) || v==STV_HIDDEN || v==STV_INTERNAL)continue;
            if(ELF64_ST_TYPE(s.st_info)==STT_TLS){need(s.st_value<=tlsBytes,"TLS symbol out of range");tlsExports.emplace(str(s.st_name),s.st_value);continue;}
            if(ELF64_ST_TYPE(s.st_info)==10)continue;
            // Some toolchain scripts export linker markers (e.g. _stack) that
            // live outside every PT_LOAD. They can never be called through our
            // mapping, so skip them instead of failing the whole module.
            bool insideAny=false;
            for(const auto& h:headers)
                if(h.p_type==PT_LOAD && h.p_memsz && s.st_shndx!=SHN_ABS &&
                   inside(s.st_value,0,h.p_vaddr,h.p_memsz))insideAny=true;
            if(s.st_shndx!=SHN_ABS && !insideAny){log(name+" skipping export outside PT_LOAD: "+str(s.st_name));continue;}
            exports.emplace(str(s.st_name),s.st_shndx==SHN_ABS?s.st_value:base()+s.st_value);
        }
        init=tag(DT_INIT);initarr=tag(DT_INIT_ARRAY);initsz=tag(DT_INIT_ARRAYSZ);
        need(initsz%8==0 && (!initsz || initarr),"bad init array");
        if(initsz)addr(initarr,initsz);
        if(init)addr(init,4);
        log(name+" mapped VA="+std::to_string(base())+" bytes="+std::to_string(size)+" dynsym="+std::to_string(symcnt));
        for(const auto& dep:deps)log(name+" DT_NEEDED "+dep);
    }
    template<class F> void relas(uint64_t at,uint64_t bytes,F&& f) {
        if(!bytes)return;
        need(at && bytes%sizeof(Elf64_Rela)==0,"invalid RELA table");
        addr(at,bytes);
        for(uint64_t n=0;n<bytes;n+=sizeof(Elf64_Rela))f(get<Elf64_Rela>(at+n));
    }
    void put(uint64_t at,uint64_t value) {memcpy(addr(at,8,true),&value,8);}
    // Android RELA groups, signed LEB128. Flag definitions follow Bionic's
    // linker_reloc_iterators.h. Addends accumulate across groups with addends.
    template<class F> void packed(F&& f) {
        size_t n=tag(AndroidRelaSz); if(!n)return;
        auto p=addr(tag(AndroidRela),n);auto last=p+n;
        need(n>=4 && !memcmp(p,"APS2",4),"invalid APS2 magic");p+=4;
        auto sleb=[&]()->int64_t{
            uint64_t v=0;
            for(unsigned shift=0;shift<64;shift+=7) {
                need(p!=last,"truncated APS2");
                uint8_t b=*p++;need(shift!=63 || b==0 || b==127,"APS2 integer overflow");
                v|=uint64_t(b&127)<<shift;
                if(!(b&128)) {if((b&64)&&shift<57)v|=~uint64_t(0)<<(shift+7);return int64_t(v);}
            }
            throw std::runtime_error("APS2 integer too long");
        };
        auto left=sleb();uint64_t offset=sleb(),addend=0;
        need(left>=0 && left<=16000000,"invalid APS2 count");
        while(left>0) {
            auto count=sleb(),flags=sleb();need(count>0 && count<=left && flags>=0 && flags<=15 && (!(flags&4)||(flags&8)),"bad APS2 group");
            uint64_t delta=(flags&2)?sleb():0,info=(flags&1)?sleb():0,inc=(flags&4)?sleb():0;
            for(int64_t i=0;i<count;i++) {
                offset+=(flags&2)?delta:uint64_t(sleb());
                if(!(flags&1))info=sleb();
                if(flags&8)addend+=(flags&4)?inc:uint64_t(sleb());else addend=0;
                f(Elf64_Rela{offset,info,int64_t(addend)});
            }
            left-=count;
        }
        need(p==last,"trailing APS2 bytes");
    }
    void relr(bool commit) {
        auto at=tag(Relr,tag(AndroidRelr)),n=tag(RelrSz,tag(AndroidRelrSz));
        if(!n)return;
        need(at && n%8==0 && tag(RelrEnt,tag(AndroidRelrEnt,8))==8,"invalid RELR table");
        addr(at,n);uint64_t cursor=0;bool have=false;
        auto apply=[&](uint64_t dst){
            addr(dst,8,true);
            if(commit)put(dst,base()+get<uint64_t>(dst));
        };
        for(uint64_t i=0;i<n;i+=8){
            uint64_t w=get<uint64_t>(at+i);
            if(!(w&1)){need(w%8==0,"unaligned RELR");apply(w);cursor=endof(w,8);have=true;}
            else {need(have,"RELR bitmap without base");for(unsigned b=1;b<64;b++)if(w&(uint64_t(1)<<b))apply(endof(cursor,(b-1)*8));cursor=endof(cursor,504);}
        }
    }
};
Group::Group(Logger l,Resolver r,PlatformLibrary p):log(std::move(l)),shim(std::move(r)),platform(std::move(p)) {}
Group::~Group()=default;
const char* Group::activeModule(){return ctorModule;}
int Group::activeConstructor(){return ctorIndex;}
Image* Group::find(const std::string& name)const {
    for(auto& image:images)if(image->name==name)return image.get();
    return nullptr;
}
bool Group::contains(const std::string& name)const {
    return find(name)!=nullptr;
}
bool Group::initialized(const std::string& name)const {
    auto* m=find(name);
    return m && m->initialized;
}
bool Group::add(const std::string& path) {
    try {
        need(!sealed && !contains(basename(path)),"duplicate or late module");
        auto m=std::make_unique<Image>();m->read(path,log);images.push_back(std::move(m));return true;
    } catch(const std::exception& e){log("ELF ERROR "+path+" "+e.what());return false;}
}
void* Group::symbol(const std::string& name,const char* s)const {
    auto* m=find(name);
    if(m && m->linked){auto i=m->exports.find(s);if(i!=m->exports.end())return reinterpret_cast<void*>(i->second);}
    return nullptr;
}
int Group::iterateHeaders(PhdrCallback callback,void* context) const {
    // All images and header vectors are immutable before the first guest call.
    // linked is published after relocations and final mapping permissions.
    if (!callback) return 0;
    for (const auto& image:images) {
        if (!image->linked.load(std::memory_order_acquire)) continue;
        PhdrInfo info{image->base(),image->name.c_str(),image->headers.data(),
                      static_cast<uint16_t>(image->headers.size())};
        int result=callback(&info,sizeof(info),context);
        if (result) return result;
    }
    return 0;
}
void* Group::global(const char* s)const {
    for(auto& m:images)if(m->linked){auto i=m->exports.find(s);if(i!=m->exports.end())return reinterpret_cast<void*>(i->second);}
    return nullptr;
}
std::string Group::describe(uintptr_t p)const {
    for(auto& m:images)if(inside(p,1,(uintptr_t)m->memory.run,m->memory.size)) {
        char b[40];snprintf(b,sizeof(b),"+0x%llx",(unsigned long long)(p-m->base()));return m->name+b;
    }return "outside guest";
}
std::vector<std::string> Group::names()const {
    std::vector<std::string> result;
    for(auto& m:images)result.push_back(m->name);
    return result;
}
// Read-only audit over the exact DT_NEEDED closure used by each boot/dlopen
// request. Resolve imports against the candidate scope without publishing pages
// or calling guest code. Report whole modules in one flush to the SD journal.
void Group::audit(const std::vector<std::string>& boot) const {
    auto closure = [&](const std::vector<std::string>& requests, std::vector<Image*>& out) {
        std::vector<std::string> queue = requests;
        for (size_t i = 0; i < queue.size(); ++i) {
            Image* m = find(queue[i]);
            if (!m || std::find(out.begin(),out.end(),m) != out.end()) continue;
            out.push_back(m); queue.insert(queue.end(),m->deps.begin(),m->deps.end());
        }
    };
    std::vector<Image*> startup; closure(boot,startup);
    for (auto& owner : images) {
        auto& m = *owner;
        try {
            auto scope = startup; closure({m.name},scope);
            bool required = std::find(startup.begin(),startup.end(),&m) != startup.end();
            std::string report = "AUDIT " + m.name + (required ? " boot" : " optional");
            report += " ctors=" + std::to_string(m.initsz/8) + " tls_bytes=" + std::to_string(m.tlsBytes);
            for (const auto& dep : m.deps) report += "\n  NEED " + dep + (find(dep) ? " ELF" : platform && platform(dep) ? " platform" : " MISSING");
            std::map<unsigned,size_t> kinds;
            std::set<size_t> referenced;
            auto visit = [&](const Elf64_Rela& r) {
                ++kinds[ELF64_R_TYPE(r.r_info)];
                if (ELF64_R_SYM(r.r_info)) referenced.insert(ELF64_R_SYM(r.r_info));
            };
            m.relas(m.tag(DT_RELA),m.tag(DT_RELASZ),visit); m.relas(m.tag(DT_JMPREL),m.tag(DT_PLTRELSZ),visit); m.packed(visit);
            for (auto [type,n] : kinds) report += "\n  RELOC " + std::to_string(type) + " x" + std::to_string(n);
            std::map<std::string,std::vector<std::string>> bindings;
            unsigned missing = 0, imports = 0;
            for (size_t i = 1; i < m.symcnt; ++i) {
                auto s = m.symbol(i); if (s.st_shndx != SHN_UNDEF || !s.st_name) continue;
                ++imports;
                auto name = m.str(s.st_name); bool tls = ELF64_ST_TYPE(s.st_info) == STT_TLS;
                std::string provider;
                for (auto* candidate : scope) {
                    if (tls ? candidate->tlsExports.count(name) : candidate->exports.count(name)) {
                        provider = candidate->name; break;
                    }
                }
                if (!referenced.count(i)) provider = "unreferenced";
                if (provider.empty() && !tls && shim(name)) provider = "Horizon binding";
                if (provider.empty()) {
                    if (ELF64_ST_BIND(s.st_info) == STB_WEAK) provider = "weak-null";
                    else { provider = "MISSING"; ++missing; }
                }
                bindings[provider].push_back(name);
            }
            for (auto& [provider, symbols] : bindings) {
                std::sort(symbols.begin(),symbols.end()); report += "\n  " + provider + ":";
                for (auto& n : symbols) report += " " + n;
            }
            log(report + "\n  imports=" + std::to_string(imports) + " unresolved=" + std::to_string(missing));
        } catch (const std::exception& e) { log("AUDIT ERROR " + m.name + " " + e.what()); }
    }
}
void Group::planTls() {
    if(tlsReady)return;
    sealed=true;
    size_t size=1024,align=16;
    for(size_t i=0;i<images.size();i++){
        auto& m=*images[i];m.tlsId=i+1;if(!m.tlsBytes)continue;
        align=std::max(align,m.tlsAlign);
        m.tlsBase=size+((m.tlsSkew-size)&(m.tlsAlign-1));
        size=m.tlsBase+m.tlsBytes;need(size<=8u<<20,"per-thread TLS exceeds 8 MiB");
    }
    tlsAlignment=align;tlsSize=size;tlsReady=true;
}
bool Group::installMaterialSearch(){
#if defined(__SWITCH__) && defined(__aarch64__)
    auto* m=find("libunity.so");
    if(!m || sealed || m->low || m->memory.published)return false;
    bool code=false,data=false;
    for(auto &seg:m->pages){
        if(!seg.address && seg.flags==(PF_R|PF_X) && seg.size==nxmaterial::rxEnd)code=true;
        else if(seg.address<nxmaterial::end)return false;
        if((seg.flags&PF_R) && seg.address<=nxmaterial::missingPtr &&
           seg.size>=nxmaterial::missingPtr+sizeof(void*)-seg.address)data=true;
    }
    return code && data && nxmaterial::install(m->memory.write,m->memory.run,m->memory.size,nxmaterial::rxEnd);
#else
    return false;
#endif
}
// Both lifecycle transitions notify the Java Choreographer unconditionally.
// On Horizon nativeRender is driven by nxUnityFrame and presented by EGL.
bool Group::useHorizonFrameClock() {
    auto* unity=find("libunity.so");
    if (!unity || sealed || unity->memory.published) return false;
    struct Site {uint32_t rva, instruction;};
    constexpr Site sites[]={{0x425cb8,0x94004041},{0x425d60,0x94003feb}};
    try {
        for(auto site:sites) if(unity->get<uint32_t>(site.rva)!=site.instruction) return false;
        // Global 3.7.1, object sweep in libunity+0x318898. At 0x318a10
        // Unity wrote record x9=0x1aa62 into an x20=0x1aa4d allocation
        // before following a non-canonical pointer. Bound both cursors.
        // Keep the original emit code, type lookup and both slot sentinels.
        // At end of input publish the actual count instead of an unfilled tail.
        constexpr size_t begin=0x3189b8, end=0x318ad4;
        auto code=unity->addr(begin,end-begin);
        uint32_t fingerprint=2166136261u;
        for(size_t i=0;i<end-begin;i++)fingerprint=(fingerprint^code[i])*16777619u;
        if(fingerprint!=0xad55251eu)return false;
        constexpr uint32_t guard[]={
            0xeb14013fu,0x540008c2u,0xeb0801bfu,0x540001e2u,
            0xb94001acu,0x3100099fu,0x54000142u,0xb94009acu,
            0x3100099fu,0x540000e2u,0xf94009acu,0xd367fd8eu,
            0xb500008eu,0xf140059fu,0x54000043u,0x14000005u,
            0x910061adu,0x17fffff1u,0xf9007fe9u,0x14000034u
        };
        static_assert(sizeof(guard)==0x318a08-begin);
        std::memcpy(code,guard,sizeof(guard));
        // Recheck the end cursor after Unity's fast skip loop even on equality.
        constexpr uint32_t again=0x17ffffb9u; // b 0x3189b4 from 0x318ad0
        std::memcpy(code+0x318ad0-begin,&again,sizeof(again));
        log("UNITY Global object sweep bounds active");
        constexpr uint32_t nop=0xd503201f;
        for(auto site:sites) std::memcpy(unity->addr(site.rva,sizeof(nop)),&nop,sizeof(nop));
        return true;
    } catch(const std::exception&){return false;}
}
// Flush a patched range of the executable view so the CPU fetches new words.
static void flushPatchedCode(void* runAddr,size_t bytes) {
#if defined(__SWITCH__)
    armDCacheFlush(runAddr,bytes);
    armICacheInvalidate(runAddr,bytes);
#else
    __builtin___clear_cache((char*)runAddr,(char*)runAddr+bytes);
#endif
}
// Write instruction words into a published image. Horizon keeps a writable
// alias of every page (memory.write); the host test adapter shares one mapping,
// so flip the containing page writable around the write there.
static void patchCodeWords(Image& m,uint64_t rva,const uint32_t* words,size_t count) {
#if defined(__SWITCH__)
    std::memcpy(m.memory.write+rva,words,count*4);
#else
    uintptr_t page=reinterpret_cast<uintptr_t>(m.memory.run+rva)&~uintptr_t(4095);
    uint64_t span=((rva%4096)+count*4+4095)&~uintptr_t(4095);
    size_t bytes=std::min<uint64_t>(span,4096)-(rva%4096);
    mprotect(reinterpret_cast<void*>(page),4096,PROT_READ|PROT_WRITE|PROT_EXEC);
    std::memcpy(m.memory.run+rva,words,count*4);
    mprotect(reinterpret_cast<void*>(page),4096,PROT_READ|PROT_EXEC);
    __builtin___clear_cache(reinterpret_cast<char*>(m.memory.run+rva),
                            reinterpret_cast<char*>(m.memory.run+rva)+bytes);
#endif
}
static void writeVeneerSlot(uint8_t* slot,void* target) {
    constexpr uint32_t code[2]={0x58000050,0xd61f0200}; // ldr x16,[pc,#8]; br x16
    std::memcpy(slot,code,sizeof code);
    uintptr_t t=reinterpret_cast<uintptr_t>(target);
    std::memcpy(slot+8,&t,8);
}
int Group::hookUnityTime(uintptr_t overrideEntryRva, uintptr_t overrideBodyRva) {
    auto* unity=find("libunity.so");
    if(!unity){log("TIME HOOK libunity absent");return 0;}
    if(!&nxUnityTimeHook){log("TIME HOOK host build without runtime hook");return 0;}
    // Override path: unity-time.txt gives entry+body RVAs measured on this
    // libunity build. The 16-byte entry stub mirrors the proven vln/zookeeper
    // scheme; the hook re-enters the frameless body with a wall-clock newTime.
    if(overrideEntryRva && overrideBodyRva) {
        try { unity->addr(overrideEntryRva,16); unity->addr(overrideBodyRva,4); }
        catch(const std::exception&){log("TIME HOOK override RVAs outside libunity");return 0;}
        nxSetUnityTimeTarget(unity->base()+overrideBodyRva);
        uint32_t stub[4];
        {
            uint8_t scratch[16];
            writeVeneerSlot(scratch,(void*)&nxUnityTimeHook);
            std::memcpy(stub,scratch,16);
        }
        patchCodeWords(*unity,overrideEntryRva,stub,4);
        flushPatchedCode(unity->memory.run+overrideEntryRva,16);
        log("TIME HOOK override entry=+0x"+std::to_string(overrideEntryRva)+" body=+0x"+std::to_string(overrideBodyRva));
        return 1;
    }
    // Symbol path: find TimeManager::Update among libunity exports.
    const char* exact[]={"_ZN12TimeManager6UpdateEd"};
    uintptr_t entry=0; const char* via=nullptr;
    for(auto* name:exact){
        auto it=unity->exports.find(name);
        if(it!=unity->exports.end()){entry=it->second;via=name;break;}
    }
    if(!entry)for(const auto& [name,value]:unity->exports)
        if(name.find("TimeManager")!=std::string::npos && name.find("Update")!=std::string::npos){
            entry=value;via=name.c_str();break;
        }
    if(!entry){log("TIME HOOK TimeManager::Update not exported; supply unity-time.txt with entry+body");return 0;}
    nxSetUnityTimeTarget(entry); // hook re-enters the original entry itself
    // Redirect every path that reaches Update: direct `bl` sites, GOT slots
    // (JUMP_SLOT/GLOB_DAT — the `adrp+ldr+blr` shape Unity builds with) and
    // RELATIVE-relocated pointer tables (vtables, function-pointer arrays).
    // Entry stays intact, so the hook calls it with the corrected timestamp.
    constexpr intptr_t BlReach=(1<<27)-16;
    unsigned patched=0, outOfReach=0, slots=0;
    uintptr_t hook=reinterpret_cast<uintptr_t>(&nxUnityTimeHook);
    for(auto& seg:unity->pages) {
        if(!(seg.flags&PF_X))continue;
        for(uint64_t off=0;off+4<=seg.size;off+=4) {
            uint32_t w;
            std::memcpy(&w,unity->memory.write+seg.address+off,4);
            if((w&0xFC000000u)!=0x94000000u)continue;
            uint32_t imm=w&0x3FFFFFFu;
            intptr_t skip=(intptr_t)((imm^0x2000000u)-0x2000000u)<<2;
            uintptr_t site=unity->base()+seg.address+off;
            if(unity->base()+seg.address+off+skip!=entry)continue;
            intptr_t delta=(intptr_t)hook-(intptr_t)site;
            if(delta>-BlReach && delta<BlReach) {
                uint32_t bl=0x94000000u|uint32_t((delta>>2)&0x3FFFFFFu);
                // Decode the word back before committing: an encoding mistake
                // must never send guest code somewhere unexpected.
                // (bl<<6)>>4 sign-extends imm26<<2 from the 32-bit word.
                bool roundTrip=(uintptr_t)site+(uintptr_t)(intptr_t)((int32_t)((bl<<6))>>4)==(uintptr_t)hook;
                if(roundTrip) {
                    patchCodeWords(*unity,seg.address+off,&bl,1);
#if defined(__SWITCH__)
                    flushPatchedCode((void*)site,4);
#endif
                    ++patched;
                } else ++outOfReach;
            } else ++outOfReach;
        }
    }
    // Pointer slots: any relocation whose resolved value is the Update address.
    auto slotVisitor=[&](const Elf64_Rela& r) {
        auto k=uint32_t(ELF64_R_TYPE(r.r_info));
        bool match=false;uint64_t at=0;
        if(k==1025||k==1026){ // GLOB_DAT / JUMP_SLOT
            auto s=unity->symbol(ELF64_R_SYM(r.r_info));
            if(s.st_shndx && unity->str(s.st_name)==via){match=true;at=r.r_offset;}
        } else if(k==1027){ // RELATIVE — vtable and pointer-table entries
            if(unity->base()+uint64_t(r.r_addend)==entry){match=true;at=r.r_offset;}
        }
        if(!match)return;
        try { unity->addr(at,8,true); } catch(const std::exception&){return;}
        std::memcpy(unity->memory.write+at,&hook,8);
        ++slots;
    };
    try {
        unity->relas(unity->tag(DT_RELA),unity->tag(DT_RELASZ),slotVisitor);
        unity->relas(unity->tag(DT_JMPREL),unity->tag(DT_PLTRELSZ),slotVisitor);
        unity->packed(slotVisitor);
    } catch(const std::exception&){log("TIME HOOK slot scan aborted early");}
    if(patched || slots)log("TIME HOOK redirected "+std::to_string(patched)+" call site(s), "+
                           std::to_string(slots)+" pointer slot(s) of "+via+
                           (outOfReach?"; "+std::to_string(outOfReach)+" out of bl reach":""));
    else log("TIME HOOK no reachable sites of "+std::string(via)+"; use unity-time.txt override");
    return patched+slots;
}
bool Group::link(){return link(names());}
bool Group::link(const std::vector<std::string>& roots) {
    std::lock_guard<std::recursive_mutex> lock(operations);
    std::vector<Image*> pending;
    bool writing=false;
    try {
        need(!roots.empty(),"empty module set");
        planTls();
        bool valid=true;
        std::vector<Image*> scope;
        for(auto& m:images)if(m->linked)scope.push_back(m.get());
        std::vector<std::string> queue(roots);
        std::set<std::string> seen;
        for(size_t i=0;i<queue.size();++i){
            const auto name=queue[i];
            if(!seen.insert(name).second)continue;
            auto* m=find(name);
            if(!m){
                if(i<roots.size() || !platform || !platform(name)){
                    log("ELF dependency unavailable: "+name);valid=false;
                }
                continue;
            }
            if(m->unusable){log("ELF unavailable after publish error: "+name);return false;}
            if(m->linked)continue;
            pending.push_back(m);scope.push_back(m);
            queue.insert(queue.end(),m->deps.begin(),m->deps.end());
        }
        if(pending.empty())return valid;
        auto relocate=[&](Image* m,bool commit){
            std::set<std::string> missing;std::map<uint32_t,size_t> counts;
            auto put=[&](uint64_t at,uint64_t value){
                if(commit)m->put(at,value);else m->addr(at,8,true);
            };
            auto apply=[&](const Elf64_Rela& r) {
                auto k=uint32_t(ELF64_R_TYPE(r.r_info));if(!commit)counts[k]++;
                if(k==0)return;
                if(k==1027){put(r.r_offset,m->base()+r.r_addend);return;}
                if(k>=1028 && k<=1031){
                    uint64_t sym=ELF64_R_SYM(r.r_info);Image* owner=m;uint64_t offset=0;
                    if(sym){auto obj=m->symbol(sym);auto name=m->str(obj.st_name);
                        if(obj.st_shndx && ELF64_ST_TYPE(obj.st_info)==STT_TLS)offset=obj.st_value;
                        else {owner=nullptr;for(auto* candidate:scope){auto it=candidate->tlsExports.find(name);
                            if(it!=candidate->tlsExports.end()){owner=candidate;offset=it->second;break;}}}
                        if(!owner){missing.insert("UNRESOLVED TLS "+name);return;}
                    }
                    need(owner->tlsBytes>0,"TLS relocation to module without PT_TLS");
                    uint64_t local=offset+uint64_t(r.r_addend);
                    if(k==1028)put(r.r_offset,owner->tlsId);
                    else if(k==1029)put(r.r_offset,local);
                    else if(k==1030)put(r.r_offset,owner->tlsBase+local);
                    else{m->addr(r.r_offset,16,true);put(r.r_offset,(uintptr_t)&nx_tlsdesc_static);put(r.r_offset+8,owner->tlsBase+local);}
                    return;
                }
                if(k!=257 && k!=1025 && k!=1026){missing.insert("unsupported relocation "+std::to_string(k));return;}
                auto s=m->symbol(ELF64_R_SYM(r.r_info));auto name=m->str(s.st_name);uintptr_t value=0;
                if(ELF64_ST_TYPE(s.st_info)==10 || ELF64_ST_TYPE(s.st_info)==STT_TLS){missing.insert("unsupported IFUNC/TLS "+name);return;}
                if(s.st_shndx) {if(s.st_shndx!=SHN_ABS)m->addr(s.st_value,0); value=s.st_shndx==SHN_ABS?s.st_value:m->base()+s.st_value;}
                else {for(auto* candidate:scope){auto it=candidate->exports.find(name);
                        if(it!=candidate->exports.end()){value=it->second;break;}}
                    if(!value)value=(uintptr_t)shim(name);
                    if(!value && ELF64_ST_BIND(s.st_info)!=STB_WEAK){missing.insert("UNRESOLVED "+name);return;}}
                put(r.r_offset,value+r.r_addend);
            };
            need(m->tag(DT_RELAENT,sizeof(Elf64_Rela))==sizeof(Elf64_Rela) &&
                (!m->tag(DT_PLTRELSZ)||m->tag(DT_PLTREL)==DT_RELA),"unsupported relocation table");
            m->relas(m->tag(DT_RELA),m->tag(DT_RELASZ),apply);
            m->relas(m->tag(DT_JMPREL),m->tag(DT_PLTRELSZ),apply);
            m->packed(apply);m->relr(commit);
            for(auto& item:counts)log(m->name+" reloc "+std::to_string(item.first)+" count="+std::to_string(item.second));
            for(auto& item:missing)log(m->name+" "+item);
            return missing.empty();
        };
        for(auto* m:pending)if(!relocate(m,false))valid=false;
        if(!valid){log("Link incomplete. Guest constructors withheld.");return false;}
        writing=true;
        for(auto* m:pending)need(relocate(m,true),"import changed during relocation");
#ifdef __SWITCH__
        for(auto* m:pending)if(m->name=="libil2cpp.so" && !m->low && m->memory.size>=0x6ad8000){
            for(auto& h:m->headers)if(h.p_type==PT_LOAD && !h.p_vaddr && (h.p_flags&PF_X) && h.p_filesz==h.p_memsz){
                log(nxlive::install(m->memory.write,h.p_memsz) ? "LIVENESS storage enabled (8+2 MiB)" : "LIVENESS original (layout mismatch)");
                unsigned n=nxTraceTitle(m->memory.write,m->base(),h.p_memsz);
                log("TITLE trace sites="+std::to_string(n));
                bool gap=true;
                for(const auto& part:m->pages)
                    if(!nxui::available(part.address,part.size))gap=false;
                int labels=!gap?-1:nxui::install(m->memory.write,m->base(),h.p_memsz,m->memory.size,[&](const char* key){
                    auto it=m->exports.find(key);
                    return it==m->exports.end()?uintptr_t(0):it->second;
                });
                if(labels>0)m->pages.push_back({nxui::tail,nxui::limit-nxui::tail,PF_R|PF_X});
                log(labels>0?"UI-TEXT active sites=3 entries="+std::to_string(labels):
                    labels?"UI-TEXT skipped (layout or ABI mismatch)":"UI-TEXT off (no compatible overlay)");
            }
        }
#endif
        for(auto* m:pending){std::string why;if(!publish(m->memory,m->pages,why))throw std::runtime_error(m->name+" "+why);}
        for(auto* m:pending)m->linked=true;
        anyLinked=true;
        log("Linked modules: "+std::to_string(pending.size())+"; first root "+roots.front());return true;
    } catch(const std::exception& e){
        if(writing)for(auto* m:pending)m->unusable=true;
        log(std::string("LINK ERROR ")+e.what());return false;
    }
}
void* Group::createTlsBlock()const {
    if(!anyLinked)return nullptr;
    size_t rounded=(tlsSize+tlsAlignment-1)&~(tlsAlignment-1);
    void* raw=aligned_alloc(tlsAlignment,rounded);if(!raw)return nullptr;
    auto b=static_cast<uint8_t*>(raw);memset(b,0,rounded);
    auto slots=(uintptr_t*)raw;slots[0]=(uintptr_t)raw;slots[5]=0x6ab7eb13a327c400ull;
    for(auto& m:images)if(!m->tlsTemplate.empty())memcpy(b+m->tlsBase,m->tlsTemplate.data(),m->tlsTemplate.size());
    return raw;
}
void* Group::tlsAddress(void* block,uint64_t id,uint64_t offset)const {
    if(!block||!id||id>images.size())return nullptr;
    auto& m=*images[id-1];if(offset>=m.tlsBytes)return nullptr;
    return (uint8_t*)block+m.tlsBase+offset;
}
bool Group::initialize(){return initialize(names());}
bool Group::initialize(const std::vector<std::string>& roots) {
    std::lock_guard<std::recursive_mutex> lock(operations);
    if(roots.empty())return false;
    const char* previousModule=ctorModule;
    int previousIndex=ctorIndex;
    try{
        std::function<void(Image&)> visit=[&](Image& m) {
            need(m.linked && !m.ctorFailed,"module unavailable for initialization");
            if(m.initialized || m.initializing)return;
            m.initializing=true;
            try{
                for(auto& d:m.deps)for(auto& i:images)if(i->name==d)visit(*i);
                auto call=[&](uintptr_t addr,int index){
                    if(!addr || addr==UINTPTR_MAX)return;
                    bool exec=false;
                    for(auto& i:images)if(i->linked)for(auto& s:i->pages)
                        if((s.flags&PF_X) && inside(addr,4,(uintptr_t)i->memory.run+s.address,s.size))exec=true;
                    need(exec && !(addr&3),"invalid constructor address");
                    ctorModule=m.name.c_str();ctorIndex=index;
                    log("CTOR "+m.name+" "+std::to_string(index)+" "+describe(addr));
                    reinterpret_cast<void(*)()>(addr)();
                };
                if(m.init)call(m.base()+m.init,-1);
                for(uint64_t o=0;o<m.initsz;o+=8)call(m.get<uint64_t>(m.initarr+o),int(o/8));
                m.initialized=true;m.initializing=false;
            }catch(...){m.ctorFailed=true;m.initializing=false;throw;}
        };
        for(auto& name:roots){auto* m=find(name);need(m!=nullptr,"unknown constructor root");visit(*m);}
        ctorModule=previousModule;ctorIndex=previousIndex;return true;
    }catch(const std::exception& e){
        ctorModule=previousModule;ctorIndex=previousIndex;
        log(std::string("CTOR ERROR ")+e.what());return false;
    }
}
}
