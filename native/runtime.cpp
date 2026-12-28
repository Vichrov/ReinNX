#include "platform.hpp"
#include "ram_files.hpp"
#include "timing.hpp"
#include "frame_cost.hpp"
#include "octo_jobs.hpp"
#include "unity_scheduling.hpp"
#include "jni_text.hpp"
#include "android_uri.hpp"
#include "journal_queue.hpp"
#include "nx_preferences.hpp"
#include "nx_ui_text.hpp"
#include "bunker_profile.hpp"
#include "apk_assets.hpp"
#include "process_stat.hpp"
#include "guest_keys.hpp"
#include "gc_threads.hpp"
#include "liveness_storage.hpp"
#include "diagnostics.hpp"
#include "sparse_vm.hpp"
#include "input_bridge.hpp"
#include "nx_pad.hpp"
#include <cmath>
#include "image.hpp"
#include "compat/loader.h"
#include "compat/jni.h"
#include "compat/apkcache.h"
#include "compat/orientation.h"
#include "unity/unity_runtime.h"
#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <malloc.h>
#include <map>
#include <set>
#include <algorithm>
#include <fstream>
#include <vector>

extern "C" const char _start[] __attribute__((visibility("hidden")));
static const char* content="sdmc:/rein-nx/content";
static const char* pkg="com.square_enix.android_googleplay.nierspww";
static char path[192];
static FILE* journal=nullptr;
static JournalQueue<1024> pendingJournal;
static Thread journalWriter;
static std::atomic<bool> journalActive{}, journalStop{}, journalSync{};
static uint64_t startTick, lastJournalSync;
extern void compatLogFmt(const char*,...);
// Watchdog fallback: no stdio, allocation or blocking on the reporter thread.
void journalWatchdog(const char* data,size_t n){
    if(!journalActive.load(std::memory_order_acquire))return;
    if(n && data[n-1]=='\n')--n;
    while(n){
        const auto count=std::min(n,size_t(1000));
        pendingJournal.push(armGetSystemTick()-startTick,data,count);
        data+=count;n-=count;
    }
    journalSync.store(true,std::memory_order_release);
}
static double elapsedMs(uint64_t t){return armTicksToNs(armGetSystemTick()-t)*1e-6;}
static void stageEnd(const char* label,uint64_t& start){
    compatLogFmt("STAGE %s ms=%.2f",label,elapsedMs(start));start=armGetSystemTick();
}
static void reportTiming(){
    const auto gc=gcthreads::snapshot();
    if(gc.startTick){
        compatLogFmt("GC_WINDOW epoch=%llu begin_tick=%llu end_tick=%llu max_us=%llu paused=%llu retries=%llu retry_limit=%llu live_pool=%zu live_heap=%zu live_peak=%zu live_oom=%zu",
            (unsigned long long)gc.epoch,(unsigned long long)gc.startTick,(unsigned long long)gc.endTick,
            (unsigned long long)(armTicksToNs(gc.peakTicks)/1000),(unsigned long long)gc.active,
            (unsigned long long)gc.retries,(unsigned long long)gc.overdue,nxlive::stats.pooled.load(),
            nxlive::stats.overflow.load(),nxlive::stats.peakUsed.load(),nxlive::stats.failures.load());
    }
    using namespace timing;
    auto ms=[](Metric& m){return double(m.ns.load())*1e-6;};
    compatLogFmt("TOTAL verifyRead=%.1fms/%lluMiB SHA256=%.1fms assets=%u/%.1fms zipRead=%.1fms RAM=%lluKiB glCompile=%u/%.1fms glLink=%u/%.1fms invokeSamples=%u/%.1fms connect=%u/%.1fms sent=%llu recv=%llu pathStat=%u/%.1fms",
        ms(sd),(unsigned long long)(sd.bytes.load()>>20),ms(hash),assets.calls.load(),ms(assets),ms(zip),
        (unsigned long long)(assets.bytes.load()>>10),compile.calls.load(),ms(compile),timing::link.calls.load(),ms(timing::link),
        managed.calls.load(),ms(managed),net.calls.load(),ms(net),
        (unsigned long long)sent.bytes.load(),(unsigned long long)received.bytes.load(),pathStat.calls.load(),ms(pathStat));
}
static void writeJournal(void*) {
    bool dirty=false;
    uint64_t priorFlush=armGetSystemTick(),prefSync=priorFlush;
    unsigned prefLog=0;
    for (;;) {
        const bool finishing=journalStop.load();
        JournalLine line{};
        unsigned batch=0;
        while (batch<1024 && pendingJournal.pop(line)) {
            fprintf(journal,"%9llu ms  %s\n",(unsigned long long)(armTicksToNs(line.tick)/1000000),line.text);
            ++batch;
        }
        auto lost=pendingJournal.dropped.exchange(0);
        if (lost) fprintf(journal,"JOURNAL dropped=%u\n",lost);
        dirty|=batch || lost;
        auto now=armGetSystemTick();
        if(nxprefs::store.pending() && (finishing||armTicksToNs(now-prefSync)>=500000000)){
            bool ok=nxprefs::store.flush();
            if(prefLog<6||finishing){fprintf(journal,"PREFS async flush=%s\n",ok?"ok":"failed");++prefLog;dirty=true;}
            prefSync=now;
        }
        bool force=finishing || journalSync.exchange(false);
        auto action=nxperf::JournalPolicy::action(dirty,force,armTicksToNs(now-lastJournalSync),
            armTicksToNs(now-priorFlush),nxperf::comparison);
        if(action==2){
            fflush(journal);fsync(fileno(journal));
            dirty=false;lastJournalSync=priorFlush=now;
        }else if(action==1){
            fflush(journal);priorFlush=now;
        }
        if (finishing && batch<1024) break;
        if (batch<1024) svcSleepThread(nxperf::comparison?8000000:40000000);
    }
}

static CompatLayer layer{};
static nxelf::Group* current=nullptr;
static std::map<std::string,LoadedSo> handles;
static unsigned limit=30,width=1280,height=720;
static uint64_t frameStart=0,frameMax=0;
static unsigned frames=0;
static bool gameAttempt=false;
static const std::vector<std::string> bootModules={"libmain.so","libunity.so","libil2cpp.so"};
static const std::set<std::string> platformModules={"libc.so","libm.so","libdl.so","liblog.so","libandroid.so",
    "libstdc++.so","libEGL.so","libGLESv2.so","libGLESv3.so","libOpenSLES.so","libz.so"};
const char* gamePath(){return content;}
const char* journalPath(){return path;}
void openJournal(){
    // Freeze both switches before creating any worker thread.
    nxperf::comparison=access("sdmc:/rein-nx/rc4-perf.flag",F_OK)==0;
    nxperf::gpuProbe=access("sdmc:/rein-nx/gpu-time.flag",F_OK)==0;
    mkdir("sdmc:/rein-nx",0777);mkdir("sdmc:/rein-nx/logs",0777);mkdir("sdmc:/rein-nx/save",0777);
    int prefStatus=nxprefs::store.open("sdmc:/rein-nx/save");
    startTick=armGetSystemTick();
    time_t now=time(nullptr);struct tm t{};localtime_r(&now,&t);char stamp[48];strftime(stamp,sizeof(stamp),"%Y%m%d-%H%M%S",&t);
    snprintf(path,sizeof(path),"sdmc:/rein-nx/logs/run-%s-%08x.log",stamp,(unsigned)startTick);
    static char logBuffer[32768];
    journal=fopen(path,"a");if(journal){setvbuf(journal,logBuffer,_IOFBF,sizeof(logBuffer));
        fprintf(journal,"PERF5 mode=%s gpuProbe=%d freq=%llu\n",nxperf::comparison?"control":"fast",
                int(nxperf::gpuProbe),(unsigned long long)armGetSystemTickFreq());
        fprintf(journal,"PREFS open=%s\n",prefStatus<0?"damaged (read-only)":prefStatus?"restored":"new");
        fprintf(journal,"NRO base=%p SVC hints setPermission=%u map=%u unmap=%u processHandle=%08x\n",_start,unsigned(envIsSyscallHinted(0x73)),unsigned(envIsSyscallHinted(0x77)),unsigned(envIsSyscallHinted(0x78)),envGetOwnProcessHandle());fflush(journal);
        auto rc=threadCreate(&journalWriter,writeJournal,nullptr,nullptr,0x10000,0x2d,-2);
        if (R_SUCCEEDED(rc)) {
            rc=threadStart(&journalWriter);
            if (R_FAILED(rc)) threadClose(&journalWriter);
        }
        if (R_SUCCEEDED(rc)) journalActive.store(true);
        else { fprintf(journal,"JOURNAL writer startup failed rc=%08x\n",rc); fclose(journal); journal=nullptr; }
    }
}
void closeJournal() {
    octolocal::worker.stop();
    if (!journalActive.exchange(false)) {if(nxprefs::store.pending())nxprefs::store.flush();return;}
    journalStop.store(true);
    threadWaitForExit(&journalWriter); threadClose(&journalWriter); fclose(journal);
}
void nxLog(const std::string& msg){
    if (msg.compare(0, 5, "CTOR ") == 0)
        startupdiag::progress("constructor", nxelf::Group::activeModule(), nxelf::Group::activeConstructor());
    else if (msg.rfind("AUDIT ",0)==0) startupdiag::progress("static import audit");
    else if (msg.rfind("unity: ",0)==0) {
        const char* stage="Unity JNI";
        for(const char* name : {"NativeLoader.load","initJni","nativeRecreateGfxState","nativeResume","nativeFocusChanged","nativeRender"})
            if(msg.find(name)!=msg.npos){stage=name;break;}
        startupdiag::progress(stage);
    }
    if (journalActive.load()) pendingJournal.push(armGetSystemTick()-startTick,msg.data(),msg.size());
}
void compatLog(const char* msg){nxLog(msg?msg:"");}
void compatLogFlush(){journalSync.store(true);}
void compatLogFmt(const char* fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof(b),fmt,a);va_end(a);nxLog(b);}
void nxMemory(const char* stage){
    u64 total=0,used=0;
    Result a=svcGetInfo(&total,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0);
    Result b=svcGetInfo(&used,InfoType_UsedMemorySize,CUR_PROCESS_HANDLE,0);
    auto heap=mallinfo();
    compatLogFmt("MEM stage=%s used=%llu limit=%llu heap_in_use=%zu heap_free_in_arena=%zu rc=%08x/%08x",
        stage,(unsigned long long)used,(unsigned long long)total,heap.uordblks,heap.fordblks,a,b);
}
CompatLayer* compatGet(){return &layer;}
int nxIterateHeaders(nxelf::PhdrCallback cb,void* context){return current?current->iterateHeaders(cb,context):0;}
void* compatFindGameSym(const char* s){return current?current->global(s):nullptr;}
void elfDescribePc(uint64_t p,char* out,size_t n){snprintf(out,n,"%s",current?current->describe(p).c_str():"host");}
const char* elfCurrentModule(){return nxelf::Group::activeModule();}
int elfCurrentCtor(){return nxelf::Group::activeConstructor();}
LoadedSo* elfDlopen(const char* name){
    if(!name)return nullptr;
    const char* slash=strrchr(name,'/');const char* base=slash?slash+1:name;
    auto it=handles.find(base);
    if(it==handles.end()){compatLogFmt("DLOPEN unavailable %s",base);return nullptr;}
    if(it->second.path=="@platform")return &it->second;
    std::vector<std::string> roots{base};
    if(current && current->initialized(base))return &it->second;
    if(current) {
        compatLogFmt("DLOPEN initialising %s thread=%p",base,(void*)threadGetSelf());
        bool linked=current->link(roots);
        if(linked && !strcmp(base,"libil2cpp.so")){
            current->iterateHeaders([](nxelf::PhdrInfo* info,size_t,void*){
                if(strcmp(info->name,"libil2cpp.so"))return 0;
                auto ph=static_cast<const Elf64_Phdr*>(info->headers);
                for(unsigned i=0;i<info->count;++i){
                    auto& h=ph[i];
                    if(h.p_type==PT_LOAD && (h.p_flags&PF_X) && h.p_vaddr<=0x25b2548 &&
                       h.p_vaddr+h.p_filesz>=0x25b255c){
                        nxConfigureGc(info->base,h.p_vaddr+h.p_filesz);
                        return 1;
                    }
                }
                return 0;
            },nullptr);
        }
        if(linked && current->initialize(roots)) {
            auto vm=sparsevm::stats();
            compatLogFmt("DLOPEN ready %s keys=%u max_vm_request=%zu peak_alias_bytes=%zu",base,guestkeys::used(),vm.largestRequest,vm.peakMapped);
            return &it->second;
        }
    }
    compatLogFmt("DLOPEN failed %s",base);return nullptr;
}
namespace {
using InitDomain=uintptr_t(*)(const char*);
using SetPath=void(*)(const char*);
InitDomain initDomain=nullptr;
uintptr_t pinnedUnity=0;
// Global 3.7.1 caches the device compatibility decision for Android Swappy.
// Select Unity's built-in non-Swappy presentation path before graphics startup.
void selectHorizonPacing(uintptr_t base){
    if (!base) return;
    *reinterpret_cast<uint8_t*>(base+0x12be2f0)=1;
    *reinterpret_cast<uint8_t*>(base+0x12be520)=1;
    compatLog("FRAME PACING Unity device fallback selected (Horizon EGL)");
}
SetPath setData=nullptr,setConfig=nullptr;
using ManagedInvoke=void*(*)(const void*,void*,void**,void**);
static ManagedInvoke managedInvoke=nullptr;
static void traceExceptionDetails(void* error){
    using Field=void*(*)(void*,const char*);
    using Read=void(*)(void*,void*,void*);
    using Class=void*(*)(void*);
    using Name=const char*(*)(void*);
    using Length=int(*)(void*);
    using Chars=const uint16_t*(*)(void*);
    static auto field=(Field)current->symbol("libil2cpp.so","il2cpp_class_get_field_from_name");
    static auto read=(Read)current->symbol("libil2cpp.so","il2cpp_field_get_value");
    static auto klass=(Class)current->symbol("libil2cpp.so","il2cpp_object_get_class");
    static auto name=(Name)current->symbol("libil2cpp.so","il2cpp_class_get_name");
    static auto length=(Length)current->symbol("libil2cpp.so","il2cpp_string_length");
    static auto chars=(Chars)current->symbol("libil2cpp.so","il2cpp_string_chars");
    if(!field || !read || !klass || !name || !length || !chars)return;
    using ArrayLength=uint32_t(*)(void*);
    using ElementSize=int(*)(void*);
    static auto arrayLength=(ArrayLength)current->symbol("libil2cpp.so","il2cpp_array_length");
    static auto elementSize=(ElementSize)current->symbol("libil2cpp.so","il2cpp_array_element_size");
    for(int depth=0;error && depth<6;depth++){
        auto cls=klass(error);
        if(!cls)break;
        compatLogFmt("MANAGED cause[%d] %s",depth,name(cls));
        for(auto key:{"_typeName","_message"}){
            auto f=field(cls,key);void* string=nullptr;
            if(f)read(error,f,&string);
            if(!string)continue;
            auto units=chars(string);
            size_t n=std::clamp(length(string),0,240);
            if(units)compatLogFmt("MANAGED %s %s",key,jnitext::encode(units,n).c_str());
        }
        // Global 3.7.1 native_trace_ips is IntPtr[]. Do not interpret
        // _stackTrace (an implementation-private managed payload) as PCs.
        if(arrayLength && elementSize){
            auto ips=field(cls,"native_trace_ips");void* array=nullptr;
            if(ips)read(error,ips,&array);
            if(array && elementSize(klass(array))==sizeof(uintptr_t)){
                auto items=reinterpret_cast<const uintptr_t*>(static_cast<const char*>(array)+32);
                unsigned count=std::min<unsigned>(arrayLength(array),64u);
                for(unsigned i=0;i<count;i++){
                    char relative[128]{};elfDescribePc(items[i],relative,sizeof(relative));
                    compatLogFmt("MANAGED native[%u] %s pc=%p",i,relative,(void*)items[i]);
                }
            }
        }
        auto inner=field(cls,"_innerException");void* next=nullptr;
        if(inner)read(error,inner,&next);
        if(next==error)break;
        error=next;
    }
}
static std::atomic<bool> domainReady{};
static std::atomic<int> resourceReady{-1};
static std::atomic<unsigned> eventsSeen{};
static void traceStack(void* error){
    using Format=void(*)(void*,char*,int);
    static auto format=(Format)current->symbol("libil2cpp.so","il2cpp_format_stack_trace");
    if(!format || !error)return;
    // Some releases strip managed line tables or omit a captured trace.
    // Log their actual output, not the native stack of this reporting function.
    std::vector<char> trace(16384);
    format(error,trace.data(),int(trace.size()-1));
    size_t len=strnlen(trace.data(),trace.size()-1);
    if(!len){compatLog("MANAGED stack unavailable (empty IL2CPP trace)");return;}
    size_t start=0;
    while(start<len){
        auto n=std::min<size_t>(880,len-start);
        auto end=(char*)memchr(trace.data()+start,'\n',n);
        if(end)n=end-(trace.data()+start);
        if(n)compatLogFmt("MANAGED stack %.*s",int(n),trace.data()+start);
        start+=n+(end?1:0);
    }
    if(len>=trace.size()-2)compatLog("MANAGED stack truncated at 16 KiB");
}
static void* traceManagedInvoke(const void* method,void* object,void** args,void** exception){
    static thread_local bool inReport=false;
    if(inReport || !method || !current)return managedInvoke(method,object,args,exception);
    using Name=const char*(*)(const void*);
    using Class=void*(*)(const void*);
    static auto methodName=(Name)current->symbol("libil2cpp.so","il2cpp_method_get_name");
    static auto declaring=(Class)current->symbol("libil2cpp.so","il2cpp_method_get_class");
    static auto className=(Name)current->symbol("libil2cpp.so","il2cpp_class_get_name");
    static auto ns=(Name)current->symbol("libil2cpp.so","il2cpp_class_get_namespace");
    static auto objectClass=(Class)current->symbol("libil2cpp.so","il2cpp_object_get_class");
    // IL2CPP method metadata is stable for the lifetime of this player.
    // Cache only ordinary methods. Never retain managed objects or exceptions.
    static thread_local playerperf::DisplacedCache ordinary{};
    static thread_local unsigned sample;
    const bool known=ordinary.known(method,nxperf::comparison);
    if(nxperf::player){++nxperf::traffic.invokes;nxperf::traffic.known+=known;}
    const bool measure=known && (++sample&127)==0;
    const bool fast=known && (!measure || !nxperf::comparison);
    void* value=nullptr;
    double sampledMs=0;
    if(fast){
        const auto begin=measure?armGetSystemTick():0;
        value=managedInvoke(method,object,args,exception);
        if(measure){timing::managed.add(begin);sampledMs=elapsedMs(begin);}
        if((!exception || !*exception) && sampledMs<=100)return value;
        // A failed call still gets a full trace. Do not invoke it twice.
    }
    const char* m=methodName?methodName(method):nullptr;
    const bool lifecycle=m && (!strcmp(m,"Start") || !strcmp(m,"Awake") || !strcmp(m,"OnEntrypoint") ||
        !strcmp(m,"OnSceneLoaded") || !strcmp(m,"OnLevelWasLoaded") || !strcmp(m,"Initilize"));
    auto cls=lifecycle && declaring?declaring(method):nullptr;
    const char* c=cls && className?className(cls):nullptr;
    const char* space=cls && ns?ns(cls):nullptr;
    bool resource=c && space && !strcmp(c,"ResourceManager") && !strcmp(space,"Adam.Framework.Resource") && !strcmp(m,"Start");
    bool important=c && (resource || !strcmp(c,"SplashScreen") || !strcmp(c,"TitleScreen") ||
        !strcmp(c,"Generator") || !strcmp(c,"AudioManager") || !strcmp(c,"AnalyticsLifetime") ||
        !strcmp(c,"IronSourceInitilizer") || strstr(c,"SceneManager"));
    if(important && eventsSeen.fetch_add(1)>=96)important=false;
    if(important)compatLogFmt("COMPONENT enter %s.%s.%s thread=%p",space?space:"",c,m,(void*)threadGetSelf());
    const auto t=armGetSystemTick();
    if(!fast){
        if(!lifecycle && m)ordinary.remember(method,nxperf::comparison);
        value=managedInvoke(method,object,args,exception);
        timing::managed.add(t);
    }
    double ms=fast?sampledMs:elapsedMs(t);
    bool failed=exception && *exception;
    if(resource && object){
        using Field=void*(*)(void*,const char*);
        using Read=void(*)(void*,void*,void*);
        using Offset=size_t(*)(void*);
        static auto field=(Field)current->symbol("libil2cpp.so","il2cpp_class_get_field_from_name");
        static auto read=(Read)current->symbol("libil2cpp.so","il2cpp_field_get_value");
        static auto offset=(Offset)current->symbol("libil2cpp.so","il2cpp_field_get_offset");
        // Spelling from the Global metadata. Never keep a managed pointer across frames.
        auto f=field?field(cls,"_isInitialzed"):nullptr;
        if(f && read && offset && offset(f)==0x28){
            uint64_t initialized=0;read(object,f,&initialized);resourceReady.store(int(initialized&1));
        }
        compatLogFmt("RESOURCE Start initialized=%d threw=%d",resourceReady.load(),int(failed));
    }
    static std::atomic<unsigned> slow{};
    if(important || (ms>100 && slow.fetch_add(1)<40)){
        if(!cls && declaring)cls=declaring(method);
        compatLogFmt("COMPONENT leave %s.%s ms=%.2f threw=%d",cls && className?className(cls):"?",m?m:"?",ms,int(failed));
    }
    if(failed){
        static std::atomic<unsigned> count{};
        if(count.fetch_add(1)<32 || important){
            inReport=true;
            auto exc=objectClass?objectClass(*exception):nullptr;
            if(!cls && declaring)cls=declaring(method);
            compatLogFmt("MANAGED exception type=%s returned by %s.%s thread=%p object=%p exception=%p",
                exc && className?className(exc):"?", cls && className?className(cls):"?",m?m:"?",(void*)threadGetSelf(),object,*exception);
            traceStack(*exception);
            traceExceptionDetails(*exception);
            compatLogFlush();inReport=false;
        }
    }
    return value;
}
// Unity and IL2CPP access stays on the attached nativeRender thread. Sample
// transitions separately from the less frequent pacing and telemetry checks.
static void samplePlayer(unsigned idx){
    if(!pinnedUnity || !domainReady.load() || !current || idx<30)return;
    using Resolve=void*(*)(const char*);
    using Attached=void*(*)();
    static auto attached=(Attached)current->symbol("libil2cpp.so","il2cpp_thread_current");
    static auto resolve=(Resolve)current->symbol("libil2cpp.so","il2cpp_resolve_icall");
    if(!resolve || !attached || !attached())return;
    using Clock=float(*)();
    using Count=int(*)();
    using Active=void(*)(int*);
    using Index=int(*)(int);
    using Loaded=bool(*)(int);
    static auto delta=(Clock)resolve("UnityEngine.Time::get_deltaTime");
    static auto unscaled=(Clock)resolve("UnityEngine.Time::get_unscaledDeltaTime");
    static auto scale=(Clock)resolve("UnityEngine.Time::get_timeScale");
    static auto count=(Count)resolve("UnityEngine.SceneManagement.SceneManager::get_sceneCount");
    static auto active=(Active)resolve("UnityEngine.SceneManagement.SceneManager::GetActiveScene_Injected");
    static auto index=(Index)resolve("UnityEngine.SceneManagement.Scene::GetBuildIndexInternal");
    static auto loaded=(Loaded)resolve("UnityEngine.SceneManagement.Scene::GetIsLoadedInternal");
    using SceneAt=void(*)(int,int*);
    static auto at=(SceneAt)resolve("UnityEngine.SceneManagement.SceneManager::GetSceneAt_Injected");
    static auto target=(Count)resolve("UnityEngine.Application::get_targetFrameRate");
    int n=count?count():-1,scene=0;
    if(n>0 && active)active(&scene);
    int build=scene && index?index(scene):-1,ready=scene && loaded?int(loaded(scene)):-1;
    static playerperf::SceneWatch watch;
    if(at && loaded && n>=0 && n<=watch.capacity){
        int handles[watch.capacity]{};
        bool states[watch.capacity]{};
        for(int i=0;i<n;++i){
            at(i,&handles[i]);
            states[i]=handles[i] && loaded(handles[i]);
        }
        watch.observe(handles,states,n,armGetSystemTick(),[idx](const char* event,int handle,uint64_t ticks){
            compatLogFmt("SCENE_LOAD event=%s handle=%d frame=%u observed_ms=%.2f",event,handle,idx,armTicksToNs(ticks)*1e-6);
        });
    }
    static int prior=0,previousN=-1,previousReady=-1;
    const bool changed=prior!=scene || n!=previousN || ready!=previousReady;
    if(changed){++nxperf::sceneSerial;nxpad::sceneChange();}
    if(!changed && idx%60!=59)return;
    auto d=delta?delta():-1.f,u=unscaled?unscaled():-1.f,s=scale?scale():-1.f;
    const int fps=target?target():-1,resources=resourceReady.load();
    static playerperf::RenderInterval pacing;
    static bool attempted=false;
    const bool playing=resources==1 && ready==1 && n>1 && s>0.f;
    if(!attempted && playing){
        attempted=true;
        pacing.disabled=!pacing.bind([](const char* key){return current->symbol("libil2cpp.so",key);});
        if(pacing.disabled)compatLog("PACING metadata unavailable or ABI mismatch; preserving game settings");
    }
    int interval;
    using Action=playerperf::RenderInterval::Action;
    const auto action=pacing.sample(limit,fps,playing,interval);
    static unsigned repairs=0;
    if(action==Action::failed)compatLog("PACING setter failed or readback mismatch; no more adjustments");
    if(action==Action::repaired && ++repairs<=8)
        compatLogFmt("PACING frame=%u target=%d interval=3->1 verified adjustments=%u",idx,fps,repairs);
    static int prevTarget=-1,prevInterval=-1;
    if(idx<180 || idx%300==59 || changed || prevTarget!=fps || prevInterval!=interval){
        compatLogFmt("SCENE frame=%u count=%d handle=%d build=%d loaded=%d resourceStart=%d deltaTime=%.7f unscaled=%.7f timeScale=%.4f targetFPS=%d interval=%d",
                     idx,n,scene,build,ready,resources,double(d),double(u),double(s),fps,interval);
        prevTarget=fps;prevInterval=interval;
        prior=scene;previousN=n;previousReady=ready;
        reportTiming();
    }
}
uintptr_t traceInit(const char* domain){
    startupdiag::progress("il2cpp_init","libil2cpp.so");
    startupdiag::Call trace("il2cpp_init",domain,__builtin_return_address(0));
    compatLogFmt("IL2CPP init enter domain=%s target=%p thread=%p",domain?domain:"(null)",(void*)initDomain,(void*)threadGetSelf());
    auto stamp=armGetSystemTick();
    auto result=initDomain(domain);
    stageEnd("il2cpp_init",stamp);
    if(result){selectHorizonPacing(pinnedUnity);domainReady.store(true);}
    compatLogFmt("IL2CPP init returned 0x%llx",(unsigned long long)result);
    startupdiag::progress("nativeRender");return result;
}
// ── Engine clock ─────────────────────────────────────────────────────────────
// Without the Java Choreographer the Unity-side frame timestamp feeding
// TimeManager::Update never advances (deltaTime collapses to its 1e-5 clamp,
// fades never finish, scene loads starve — the eternal gray screen on working
// ports, fixed there by hooking Update). The loader redirects Update's call
// sites here; we re-enter the original with firstSeen + wallclock so the time
// stays in the engine's own epoch.
static uintptr_t s_timeUpdateTarget=0;
extern "C" void nxSetUnityTimeTarget(uintptr_t target){s_timeUpdateTarget=target;}
extern "C" void nxUnityTimeHook(void* timeManager,double newTime){
    static double firstSeen=0;
    static uint64_t startNs=0;
    if(!s_timeUpdateTarget)return;
    uint64_t now=armGetSystemTick();
    if(firstSeen==0){
        firstSeen=newTime;startNs=now;
        compatLogFmt("TIME HOOK engaged tm=%p frozen newTime=%.6f target=%p",timeManager,newTime,(void*)s_timeUpdateTarget);
    }
    double corrected=firstSeen+armTicksToNs(now-startNs)*1e-9;
    reinterpret_cast<void(*)(void*,double)>(s_timeUpdateTarget)(timeManager,corrected);
}
// Optional per-build override: /rein-nx/unity-time.txt with
//   entry=0xHEXRVA
//   body=0xHEXRVA
// measured for this exact libunity (see README). Both values install the
// classic entry stub; without a file the loader tries the exported symbol.
static void readTimeOverride(uintptr_t& entry,uintptr_t& body){
    std::ifstream f("sdmc:/rein-nx/unity-time.txt");std::string line;
    while(std::getline(f,line)){
        auto eq=line.find('=');
        if(eq==std::string::npos)continue;
        std::string key=line.substr(0,eq),value=line.substr(eq+1);
        uint64_t parsed=strtoull(value.c_str(),nullptr,0);
        if(key=="entry")entry=parsed;
        else if(key=="body")body=parsed;
    }
    if(entry || body)compatLogFmt("TIME HOOK override file: entry=0x%llx body=0x%llx",(unsigned long long)entry,(unsigned long long)body);
}
void traceData(const char* path){compatLogFmt("IL2CPP data_dir %s",path?path:"(null)");setData(path);}
void traceConfig(const char* path){compatLogFmt("IL2CPP config_dir %s",path?path:"(null)");setConfig(path);}
}
void* nxObserveIl2cpp(const char* name,void* fn){
    if(!fn || !name || strncmp(name,"il2cpp_",7))return fn;
    if(!strcmp(name,"il2cpp_runtime_invoke")){managedInvoke=(ManagedInvoke)fn;return (void*)traceManagedInvoke;}
    if(!strcmp(name,"il2cpp_init")){initDomain=(InitDomain)fn;return (void*)traceInit;}
    if(!strcmp(name,"il2cpp_set_data_dir")){setData=(SetPath)fn;return (void*)traceData;}
    if(!strcmp(name,"il2cpp_set_config_dir")){setConfig=(SetPath)fn;return (void*)traceConfig;}
    return fn;
}
void* LoadedSo::findSym(const char* name)const{
    if(path=="@platform"){auto p=shimResolve(name);return p?p:shimResolveFallback(name);}
    return current?current->symbol(path,name):nullptr;
}
void* compatUnityReleaseWindow(){
    auto w=nwindowGetDefault();auto rc=nwindowSetDimensions(w,width,height);
    compatLogFmt("WINDOW requested %ux%u rc=%08x",width,height,rc);return w;}
static thread_local bool guestTls=false;
void androidTlsInstallThread(){
    if(guestTls)return;
    // Per-thread Bionic slots for Android code compiled with an inline stack guard.
    // libnx uses TPIDRRO_EL0/soft TLS for its own thread state.
    void* mem=current?current->createTlsBlock():nullptr;
    if(!mem)diagAbortWithResult(MAKERESULT(Module_Libnx,LibnxError_OutOfMemory));
    asm volatile("msr tpidr_el0, %0"::"r"(mem):"memory");guestTls=true;
    gcthreads::attachCurrent();
}
void androidTlsReleaseThread(){
    if(!guestTls)return;
    guestkeys::finishThread();
    gcthreads::detachCurrent();
    guestTls=false;
    uintptr_t block;asm volatile("mrs %0, tpidr_el0":"=r"(block));
    asm volatile("msr tpidr_el0, xzr" :::"memory");free((void*)block);
}
static void* guestTlsAddress(const uintptr_t* index){
    uintptr_t block;asm volatile("mrs %0, tpidr_el0":"=r"(block));
    return current&&index?current->tlsAddress((void*)block,index[0],index[1]):nullptr;
}
bool guestAttempted(){return gameAttempt;}
void setRenderLimit(unsigned n){limit=n;}
void setRenderSize(unsigned w,unsigned h){width=w;height=h;}
#include "lilium_dispatch.hpp"
#include "billing_dispatch.hpp"
static bool keyboardRelease=false;
extern "C" unsigned nxShowKeyboard(const char* initial,unsigned limit,char* result,unsigned capacity){
    startupdiag::progress("swkbd");
    compatLogFmt("KEYBOARD opening limit=%u",limit);
    compatLogFlush();
    SwkbdConfig config{};
    Result rc=swkbdCreate(&config,0);
    if(R_SUCCEEDED(rc)){
        swkbdConfigMakePresetUserName(&config);
        swkbdConfigSetStringLenMin(&config,1);
        swkbdConfigSetStringLenMax(&config,limit);
        swkbdConfigSetHeaderText(&config,"Register Name");
        if(*initial)swkbdConfigSetInitialText(&config,initial);
        rc=swkbdShow(&config,result,capacity);
        swkbdClose(&config);
    }
    startupdiag::progress("nativeRender");
    return rc;
}
#include "file_abi.hpp"
static playerperf::Phase padTime;
void nxUnityFrame(uint64_t begin,unsigned idx){
    if(nxKeyboardFrame()){keyboardRelease=true;begin=armGetSystemTick();frames=0;frameMax=0;padTime={};}
    if(current)if(auto handle=nxPollBilling()){
        auto status=sendBillingFailure(handle,[](const char* symbol){return current->symbol("libil2cpp.so",symbol);});
        compatLogFmt("BILLING %s",status);
        compatLogFlush();
    }
    OfflineReport report;
    if(current && nxPollLilium(&report)){
        const char* status=sendOfflineReport(report,[](const char* symbol){return current->symbol("libil2cpp.so",symbol);});
        compatLogFmt("LILIUM %s",status);
        compatLogFlush();
    }
    startupdiag::progress("nativeRender");
    if(idx%15==14)samplePlayer(idx);
    static u64 prevCpu=0,prevWall=0;
    static nxperf::MainCost worst;
    static unsigned worstIndex=0,worstScene=0;
    static u64 worstBegin=0,worstEnd=0,worstGc=0;
    static playerperf::Phase lockCost,pathCost,openCost,condCost;
    static unsigned quick=0,slow=0,hits=0,stats=0;
    static u64 memoryNs=0;
    // mallinfo walks the allocator while holding its mutex. Keep snapshots
    // but move the normal one inside the frame budget, once per 600 frames.
    if(!nxperf::comparison && (idx==59 || idx%600==599)){
        const auto start=armGetSystemTick();
        nxMemory("nativeRender");
        memoryNs+=armTicksToNs(armGetSystemTick()-start);
    }
    const auto endWork=armGetSystemTick();
    auto& cost=nxperf::local;
    quick+=cost.fast;slow+=cost.locks.count;stats+=cost.stats.count;hits+=cost.hits;
    lockCost.add(armTicksToNs(cost.locks.ticks));pathCost.add(armTicksToNs(cost.stats.ticks));
    openCost.add(armTicksToNs(cost.opens.ticks));condCost.add(armTicksToNs(cost.cond.ticks));
    if(!frames || endWork-begin>worstEnd-worstBegin){
        worst=cost;worstIndex=idx;worstScene=nxperf::sceneSerial;
        worstBegin=begin;worstEnd=endWork;worstGc=0;
        if(armTicksToNs(endWork-begin)>=45000000){
            const auto g=gcthreads::snapshot();
            if(g.endTick>g.startTick && g.endTick>begin && g.startTick<endWork)
                worstGc=std::min<u64>(endWork,g.endTick)-std::max<u64>(begin,g.startTick);
        }
    }
    static uint64_t capNs=0;
    uint64_t elapsed=armTicksToNs(armGetSystemTick()-begin);
    if(!frames)capNs=0;
    const auto wait=playerperf::frameWaitNs(limit,elapsed);
    if(wait){capNs+=wait;svcSleepThread(wait);}
    auto now=armGetSystemTick();if(!frames)frameStart=begin;
    if(!idx)compatLogFmt("STAGE first nativeRender ms=%.2f",elapsedMs(begin));
    ++frames;frameMax=std::max(frameMax,uint64_t(armTicksToNs(now-begin)));
    if(frames>=60){double sec=armTicksToNs(now-frameStart)*1e-9;
        compatLogFmt("UNITY nativeRender calls=%u FPS=%.2f mean_ms=%.2f max_ms=%.2f last=%u",frames,frames/sec,sec*1000/frames,frameMax*1e-6,idx);
        u64 cpu=0;
        const Result rc=svcGetInfo(&cpu,InfoType_ThreadTickCount,CUR_THREAD_HANDLE,TickCountInfo_Total);
        if(R_SUCCEEDED(rc)){
            if(prevWall && now>prevWall && cpu>=prevCpu)
                compatLogFmt("PERF main_cpu_pct=%.1f main_cpu_ms=%.2f cap_target_sleep_ms=%.2f",
                    100.0*(cpu-prevCpu)/(now-prevWall),armTicksToNs(cpu-prevCpu)/(1e6*frames),capNs/(1e6*frames));
            prevWall=now;prevCpu=cpu;
        }else if(!prevWall){compatLogFmt("PERF thread tick unavailable rc=%08x",rc);prevWall=now;}
        unsigned probes=0,hits=0;
        bunker_pad_counts(&probes,&hits);
        static unsigned lastReport=0;
        unsigned reads=nxprefs::reads.load(),edits=nxprefs::edits.load();
        if((!lastReport && reads) || reads+edits>=lastReport+128){
            compatLogFmt("PREFS reads=%u hits=%u edits=%u submitted=%u uriEncode=%u uriDecode=%u",
                reads,nxprefs::found.load(),edits,nxprefs::submitted.load(),
                nxuri::encodes.load(std::memory_order_relaxed),nxuri::decodes.load(std::memory_order_relaxed));
            lastReport=reads+edits;
        }
        static unsigned prevText=0;
        unsigned translated=nxui::hits.load(std::memory_order_relaxed);
        if(translated!=prevText){
            compatLogFmt("UI-TEXT total=%u rich=%u",translated,nxui::tagged.load());
            prevText=translated;
        }
        static unsigned prevProbes=0,prevHits=0;
        static uint64_t compilePrev=0,linkPrev=0;
        auto compile=timing::compile.ns.load(std::memory_order_relaxed);
        auto linkTime=timing::link.ns.load(std::memory_order_relaxed);
        compatLogFmt("FRAME_COST n=%u pad_mean_ms=%.3f pad_peak_ms=%.3f scans=%u reused=%u gl_compile_ms=%.2f gl_link_ms=%.2f",
            frames,padTime.meanMs(frames),padTime.maxMs(),probes-prevProbes,hits-prevHits,
            (compile-compilePrev)*1e-6,(linkTime-linkPrev)*1e-6);
        prevProbes=probes;prevHits=hits;compilePrev=compile;linkPrev=linkTime;
        padTime={};
        auto us=[](u64 ticks){return (unsigned long long)(armTicksToNs(ticks)/1000);};
        compatLogFmt("COST5 worst=%u scene=%u work_us=%llu pad_us=%llu lock_us=%llu cond_us=%llu stat_us=%llu open_us=%llu last_gc_overlap_us=%llu "
            "quick=%u blocking=%u stat_calls=%u stat_hits=%u total_lock_us=%llu total_cond_us=%llu total_stat_us=%llu total_open_us=%llu mem_probe_us=%llu",
            worstIndex,worstScene,us(worstEnd-worstBegin),(unsigned long long)(worst.padNs/1000),
            us(worst.locks.ticks),us(worst.cond.ticks),us(worst.stats.ticks),us(worst.opens.ticks),us(worstGc),
            quick,slow,stats,hits,(unsigned long long)(lockCost.sum/1000),(unsigned long long)(condCost.sum/1000),
            (unsigned long long)(pathCost.sum/1000),(unsigned long long)(openCost.sum/1000),(unsigned long long)(memoryNs/1000));
        quick=slow=hits=stats=0;lockCost={};pathCost={};openCost={};condCost={};memoryNs=0;
        auto& traffic=nxperf::traffic;
        compatLogFmt("MAIN5 invokes=%u known=%u allocs=%u frees=%u requested_bytes=%llu",
            traffic.invokes,traffic.known,traffic.allocs,traffic.frees,(unsigned long long)traffic.requested);
        traffic={};
        if(nxperf::comparison)nxMemory("nativeRender");
        frames=0;frameMax=0;}
}
static void* padSymbol(const char* name){return current->symbol("libil2cpp.so",name);}
bool nxContinueUnity(){
    nxperf::player=true;
    nxperf::local={};
    static PadState pad;
    static AppletHookCookie cookie{};
    static std::atomic<bool> focusTransition{};
    static bool init=false;
    static unsigned samples=0;
    if(!init){
        padInitializeAny(&pad);
        bunker_pad_cache(access("sdmc:/rein-nx/pad-cache.off",F_OK)!=0);
        appletHook(&cookie,[](AppletHookType event,void*){
            if(event==AppletHookType_OnFocusState)focusTransition.store(true);
        },nullptr);
        init=true;
    }
    const bool running=appletMainLoop();
    padUpdate(&pad);
    const auto held=padGetButtons(&pad);
    nxpad::Sample s;
    s.ms=armTicksToNs(armGetSystemTick())/1000000;
    s.connected=padIsConnected(&pad);
    s.focused=running && !focusTransition.exchange(false) && appletGetFocusState()==AppletFocusState_InFocus;
    s.typing=keyboardRelease || nxKeyboardPending();
    const bool leave=s.focused && !s.typing && (padGetButtonsDown(&pad)&HidNpadButton_Plus);
    if(leave){nxLog("INPUT + exit requested");s.focused=false;}
    if(keyboardRelease)keyboardRelease=(held&HidNpadButton_Plus)!=0;
    HidTouchScreenState state{};
    s.touch=hidGetTouchScreenStates(&state,1)>0 && state.count;
    if(s.touch){
        s.x=state.touches[0].x;s.y=state.touches[0].y;s.finger=state.touches[0].finger_id;
    }
    const auto l=padGetStickPos(&pad,0),r=padGetStickPos(&pad,1);
    s.left=nxpad::stick(l.x,l.y);s.right=nxpad::stick(r.x,r.y,.20f);
    static constexpr struct {u64 mask;unsigned bit;} map[]={
        {HidNpadButton_A,nxpad::A},{HidNpadButton_B,nxpad::B},
        {HidNpadButton_X,nxpad::X},{HidNpadButton_Y,nxpad::Y},
        {HidNpadButton_L,nxpad::LB},{HidNpadButton_R,nxpad::RB},
        {HidNpadButton_ZL,nxpad::ZL},{HidNpadButton_ZR,nxpad::ZR},
        {HidNpadButton_StickL,nxpad::L3},{HidNpadButton_StickR,nxpad::R3},
        {HidNpadButton_Minus,nxpad::Back},{HidNpadButton_Up,nxpad::Up},
        {HidNpadButton_Down,nxpad::Down},{HidNpadButton_Left,nxpad::Left},
        {HidNpadButton_Right,nxpad::Right}
    };
    for(auto button:map)if(held&button.mask)s.buttons|=button.bit;
    bool attached=false;
    if(++samples>30 && pinnedUnity && domainReady.load() && current){
        static auto self=(void*(*)())padSymbol("il2cpp_thread_current");
        attached=self && self();
    }
    const auto padBegin=armGetSystemTick();
    nxpad::poll(s,attached?padSymbol:nullptr,layer.window.width,layer.window.height);
    nxperf::local.padNs=armTicksToNs(armGetSystemTick()-padBegin);
    padTime.add(nxperf::local.padNs);
    return running && !leave;
}
static void* resolve(const std::string& n){if(n=="__tls_get_addr")return (void*)&guestTlsAddress;void* p=shimResolve(n.c_str());return p?p:shimResolveFallback(n.c_str());}
static std::vector<std::string> modules(){
    std::vector<std::string> v;std::string prefix=std::string(content)+"/lib/";
    if(DIR* d=opendir(prefix.c_str())){while(dirent* ent=readdir(d)){
        std::string n=ent->d_name;
        if(n.size()>3 && n.substr(n.size()-3)==".so")v.push_back(n);
    }closedir(d);}std::sort(v.begin(),v.end());return v;
}
static const char* cacheFile=nullptr;
static const char* cacheStage=nullptr;
static u64 lastCacheTick=0;
static void cacheProgress(const char* file,const char* stage,unsigned long long bytes){
    bool changed=cacheFile!=file || cacheStage!=stage;
    cacheFile=file; cacheStage=stage;
    startupdiag::progress("Bunker cache",file);
    auto now=armGetSystemTick();
    if(!changed && armTicksToNs(now-lastCacheTick)<1000000000)return;
    lastCacheTick=now;
    const char* operation=!strcmp(stage,"copy")?"Writing":!strcmp(stage,"profile")?"Profile":!strcmp(stage,"reserve")?"Allocating space":"Checking";
    char line[256];
    snprintf(line,sizeof(line),"Bunker · %s · %s · %llu MiB",operation,file,bytes>>20);
    nxLog(line);
}
static bool hashFile(const std::string& file,std::string& hex){
    FILE* f=fopen(file.c_str(),"rb");if(!f)return false;Sha256Context ctx;sha256ContextCreate(&ctx);
    std::vector<uint8_t> buf(512*1024);size_t n; uint64_t bytes=0;
    for(;;){
        auto t=armGetSystemTick();n=fread(buf.data(),1,buf.size(),f);
        timing::sd.add(t,n);
        if(!n)break;
        t=armGetSystemTick();sha256ContextUpdate(&ctx,buf.data(),n);timing::hash.add(t,n);
        if(cacheFile){bytes+=n;cacheProgress(cacheFile,cacheStage,bytes);}
        else startupdiag::progress("file verification");
    }
    bool ok=!ferror(f);fclose(f);if(!ok)return false;
    uint8_t hash[32];sha256ContextGetHash(&ctx,hash);char b[65];for(unsigned i=0;i<32;i++)snprintf(b+2*i,3,"%02x",hash[i]);hex=b;return true;
}
static bool verifyFiles(std::string& verdict,std::map<std::string,std::string>* hashes){
    std::ifstream manifest(std::string(content)+"/verify.tsv");std::string line;
    if(!std::getline(manifest,line)||line!="REIN-NX-1"){verdict="Prepare the game with ReinNX Setup and copy /rein-nx to the microSD root.";return false;}
    std::set<std::string> seen;
    std::map<std::string,std::string> expected;
    while(std::getline(manifest,line)){
        auto tab=line.find('\t');if(tab!=64 || line.find('\t',tab+1)!=line.npos){verdict="Invalid verify.tsv format.";return false;}
        std::string rel=line.substr(tab+1),digest;
        if(rel.empty() || rel[0]=='/' || rel.find("..")!=rel.npos || rel.find_first_of("\\:\r")!=rel.npos || !seen.insert(rel).second){verdict="Invalid path.";return false;}
        expected[rel]=line.substr(0,tab);
    }
    if(manifest.bad()){verdict="Cannot read verify.tsv.";return false;}
    const char* required[]={"base.apk","lib/libmain.so","lib/libunity.so","lib/libil2cpp.so","assets/bin/Data/Managed/Metadata/global-metadata.dat"};
    for(auto r:required)if(!seen.count(r)){verdict="Required files are missing.";return false;}
    for(auto& n:modules())if(!seen.count("lib/"+n)){verdict="Unexpected library in the lib directory.";return false;}
    auto t=armGetSystemTick();
    if(hashes){
        nxLog("BUNKER checking profile /rein-nx/bunker.rnp");
        bool ok=bunker::open("sdmc:/rein-nx",hashFile,cacheProgress,verdict,&expected);
        cacheFile=nullptr;cacheStage=nullptr;
        if(!ok){nxLog("BUNKER "+verdict);return false;}
        nxLog(bunker::active() ? "PROFILE Bunker Global RNXBPR01" : "PROFILE stock Global");
        stageEnd("Bunker verify + patch",t);
    }
    for(const auto& [rel,want]:expected){
        std::string original=std::string(content)+"/"+rel,digest;
        if(hashes && bunker::active() && (rel=="base.apk" || original!=bunker::path(original.c_str()))){
            nxLog("HASH verified Bunker member "+rel);
        }else{
            if(!hashFile(original,digest) || digest!=want){
                nxLog("HASH MISMATCH "+rel);verdict="Missing or damaged file. See HASH MISMATCH in the log.";return false;
            }
            nxLog("HASH OK "+rel+" "+digest);
        }
        if(hashes)(*hashes)[rel]=want;
    }
    stageEnd("content SHA256",t);reportTiming();
    verdict="File hashes verified.";return true;
}
bool verifyGame(std::string& verdict){return verifyFiles(verdict,nullptr);}
bool runFixture(std::string& verdict){
    nxelf::Group g(nxLog,resolve);
    bool ok=g.add("romfs:/probe/libprobe_plugin.so") && g.add("romfs:/probe/libprobe_base.so") && g.link() && g.initialize();
    auto fn=ok?(int(*)())g.global("rein_probe"):nullptr;int value=fn?fn():-1;
    compatLogFmt("ARM64 fixture result=%d expected=42",value);
    if(value!=42){verdict="ELF test failed. Check the log.";return false;}
    nxelf::Group tls(nxLog,resolve);
    if(!tls.add("romfs:/probe/libprobe_tls.so")||!tls.link()||!tls.initialize()){verdict="TLS linking failed.";return false;}
    auto entry=tls.global("tls_probe");void* a=tls.createTlsBlock();void* b=tls.createTlsBlock();
    int first=-1,second=-1,third=-1;
    if(entry&&a&&b){first=nxCallGuestTls(a,entry);second=nxCallGuestTls(a,entry);third=nxCallGuestTls(b,entry);}
    free(a);free(b);bool pass=first==6&&second==7&&third==6;
    compatLogFmt("ARM64 TLS isolation %d %d %d expected 6 7 6",first,second,third);
    verdict=pass?"ARM64 returned 42 with isolated TLS.":"TLS test failed. Check the log.";return pass;
}
bool runModules(bool execute,std::string& verdict){
    if(gameAttempt){verdict="Relaunch the NRO to try again.";return false;}
    struct EndWatch { bool active; ~EndWatch(){ if (active) startupdiag::endAttempt(); } } endWatch{execute};
    if (execute) { startupdiag::beginAttempt(); startupdiag::progress("file verification"); }
    std::map<std::string,std::string> hashes;
    if(!verifyFiles(verdict,&hashes))return false;
    if(execute){
        const auto& lib=hashes["lib/libil2cpp.so"]; const auto& meta=hashes["assets/bin/Data/Managed/Metadata/global-metadata.dat"];
        if(lib!="ff5c66ad2fdaa957fa005f1957988b3277331abefcdedcdb0c82e59ba2e80522" ||
           meta!="7ae75b594082b3a603a82f68d497d6c3aea30881b94496b2c11d8de71f8321d2"){
            verdict="The original Global 3.7.1 client is required.";return false;
        }
    }
    auto stamp=armGetSystemTick();
    auto group=std::make_unique<nxelf::Group>(nxLog,resolve,[](const std::string& n){return platformModules.count(n)!=0;});
    const auto files=modules();
    for(auto& n:files){
        startupdiag::progress("ELF mapping");
        std::string original=std::string(content)+"/lib/"+n;
        const char* selected=bunker::path(original.c_str());
        if(!group->add(selected))nxLog("ELF unavailable "+n);
        else if(execute)nxRegisterNativeLibrary(n.c_str(),selected);
        nxMemory(n.c_str());
    }
    stageEnd("ELF mapping",stamp);
    const bool globalUnity=hashes["lib/libunity.so"]=="3bc0bb2434171854839f9e4da00504f4ff413e0237ecea80b8a1cbbf6c8d3c9f";
    if(execute && globalUnity){
        if(!group->useHorizonFrameClock()){verdict="Unity frame clock / object sweep signature mismatch.";return false;}
        nxLog("FRAME CLOCK Horizon nativeRender timer and EGL; Android Handler start/stop omitted");
        if(access("sdmc:/rein-nx/material-search.off",F_OK)==0)
            nxLog("MATERIAL original (opt-out)");
        else nxLog(group->installMaterialSearch()?"MATERIAL NEON active sites=2":"MATERIAL original (layout mismatch)");
    }
    startupdiag::progress("static import audit");
    group->audit(bootModules);
    stageEnd("import audit",stamp);
    startupdiag::progress("ELF relocation");
    nxLog("BOOT LINK libmain.so libunity.so libil2cpp.so and DT_NEEDED dependencies");
    if(!group->link(bootModules)){verdict="Unity linking failed. Check the log.";return false;}
    stageEnd("ELF relocation",stamp);
    if(execute){
        // Engine clock: without the Java Choreographer Unity's timestamp is
        // frozen. Redirect TimeManager::Update callers to our wall-clock hook
        // before any guest code runs. A miss is logged, not fatal.
        uintptr_t timeEntry=0,timeBody=0;
        readTimeOverride(timeEntry,timeBody);
        int hooked=group->hookUnityTime(timeEntry,timeBody);
        if(hooked)nxLog("ENGINE CLOCK TimeManager::Update engaged (sites="+std::to_string(hooked)+")");
        else nxLog("ENGINE CLOCK hook not installed; watch for frozen fades (unity-time.txt can override)");
    }
    if(!execute){verdict="Startup libraries linked.";return true;}
    const auto init=reinterpret_cast<uintptr_t>(group->symbol("libil2cpp.so","il2cpp_init"));
    if(!init){verdict="libil2cpp.so does not export il2cpp_init.";return false;}
    if(globalUnity){
        auto anchor=reinterpret_cast<uintptr_t>(group->symbol("libunity.so","UnitySwappy_version"));
        if(anchor){
            pinnedUnity=anchor-0x4130f8;
            // Global 2019.4.29f1 only. Static allocator lock in the mapped RW segment.
            startupdiag::watchAllocator(pinnedUnity+0x126e0b4);
        }
    }
    gcthreads::configure(init);
    gameAttempt=true; current=group.release(); // guest threads may outlive unityRun; keep modules until process exit.
    for(auto& n:files)if(current->contains(n))handles[n].path=n;
    for(auto& name:platformModules)
        if(!handles.count(name))handles[name].path="@platform";
    startupdiag::progress("guest setup");
    jniSetup(&layer);layer.window={nwindowGetDefault(),int32_t(width),int32_t(height),1};
    auto& a=layer.activity;a.callbacks=&layer.callbacks;a.vm=(JavaVM*)layer.vm_outer;a.env=(JNIEnv*)layer.env_outer;
    a.clazz=nxActivityObject();a.internalDataPath=guestfs::androidData;a.externalDataPath=a.internalDataPath;
    compatLogFmt("CACHE guest=%s host=sdmc:/rein-nx/save",a.internalDataPath);
    a.obbPath=nullptr; // Global 3.7.1 is prepared from APK assets. No OBB volume is installed.
    a.assetManager=&layer.asset_mgr;a.sdkVersion=26;a.window=&layer.window;
    snprintf(layer.asset_mgr.base_path,sizeof(layer.asset_mgr.base_path),"%s/assets",content);
    const char* apk=bunker::path("sdmc:/rein-nx/content/base.apk");
    extern void nxSetGameMainThread();
    nxSetGameMainThread();
    nxLog(ramfiles::mount()?"APK RAM mount enabled (12 MiB limit)":"APK RAM mount unavailable, SD fallback");
    processstat::prepare();
    apkassets::configure(apk,"sdmc:/rein-nx/apk-cache");
    startupdiag::progress("APK Managed assets");
    if(!apkassets::restoreManaged(layer.asset_mgr.base_path)){
        verdict="Cannot prepare Managed assets. Check the log.";nxLog("APK Managed restore failed");return false;
    }
    stageEnd("prepare + Managed assets",stamp);
    jniSetUnityMode(true);androidTlsInstallThread();
    nxLog("GAME libmain initialization; Unity and IL2CPP constructors run on guest dlopen");if(!current->initialize({"libmain.so"})){verdict="Constructor failed.";return false;}
    stageEnd("libmain constructors",stamp);
    startupdiag::progress("Unity JNI");
    nxLog("GAME Unity JNI begin");auto result=unityRun(std::string(content)+"/lib",bunker::path("sdmc:/rein-nx/content/base.apk"),content,pkg);
    verdict=result.errorStage?result.errorStage:"Unity loop ended.";nxLog("GAME "+verdict+" "+result.errorDetail);
    return result.ok;
}

extern "C" void nxPrepareAudioCallback(){
    if(!current || guestTls)return;
    struct AudioThreadGuest {AudioThreadGuest(){androidTlsInstallThread();}~AudioThreadGuest(){androidTlsReleaseThread();}};
    static thread_local AudioThreadGuest onThisThread;
}
extern "C" void nxOpenSlLog(const char* fmt,...){
    char b[384];va_list ap;va_start(ap,fmt);vsnprintf(b,sizeof(b),fmt,ap);va_end(ap);nxLog(std::string("OpenSL ")+b);
}
