#include "octo_jobs.hpp"
#include "file_abi.hpp"
#include "platform.hpp"
#include "../../native/lilium.hpp"
#include "bunker_profile.hpp"
#include "apk_assets.hpp"
#include "jni_text.hpp"
#include "android_uri.hpp"
#include "input_bridge.hpp"
#include <map>
#include "nx_preferences.hpp"
#include "compat/loader.h"
#include "compat/achievements.h"
#include "compat/jni.h"
#include "compat/games.h"
#include <switch.h>
#include <string.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <vector>
#include <unordered_map>
#include <string>
#include <unordered_set>
#include <atomic>
#include <string_view>
#include <sys/statvfs.h>
#include <cerrno>

extern void compatLog(const char* msg);
extern void compatLogFmt(const char* fmt, ...);

static void* g_jni_funcs[JNI_NUM_SLOTS] = {};
static void* g_vm_funcs[VM_NUM_SLOTS]   = {};
static void* g_jni_inner = nullptr;
static void* g_vm_inner  = nullptr;
static void* g_jni_outer = nullptr;
static void* g_vm_outer  = nullptr;

static std::vector<JNINativeMethod> g_native_methods;
static char motionClass,inputClass,keyClass;
struct EventSlot {NxPointer data{};unsigned refs=0,locals=0;bool recycled=false;};
static EventSlot events[32];
static Mutex eventMutex;
// JNI local references belong to the native invocation. Unity may omit
// DeleteLocalRef for obtain() results. Global queue references outlive it.
static thread_local uint32_t* injectionLocals=nullptr;
static EventSlot* eventSlot(jobject obj){
    uintptr_t at=(uintptr_t)obj,base=(uintptr_t)&events[0];auto span=sizeof(events);
    return at>=base && at-base<span && (at-base)%sizeof(EventSlot)==0 ? (EventSlot*)obj : nullptr;
}
static void referenceEvent(jobject obj,int change,bool local=false){
    auto e=eventSlot(obj);if(!e)return;mutexLock(&eventMutex);
    auto& count=local?e->locals:e->refs;
    if(change>0)++count;else if(count)--count;
    mutexUnlock(&eventMutex);
}
static EventSlot* allocEvent(const NxPointer& state){
    // Called with eventMutex held. A Java copy survives the producer returning
    // while Unity holds a global reference in its input queue.
    for(auto& slot:events)if(!slot.refs && !slot.locals){
        if(injectionLocals)*injectionLocals|=uint32_t(1)<<(&slot-events);
        slot.data=state;slot.locals=1;slot.recycled=false;return &slot;
    }
    return nullptr;
}
static jobject obtainMotion(jobject obj){
    auto src=eventSlot(obj);if(!src)return nullptr;
    mutexLock(&eventMutex);
    auto copy=(!src->recycled && (src->refs || src->locals))?allocEvent(src->data):nullptr;
    mutexUnlock(&eventMutex);
    if(!copy)compatLog("HID MotionEvent.obtain invalid source or pool full");
    return copy;
}
static char unityClass, nativeLoaderClass, activityClass, contextClass, surfaceClass;
static char unityPlayer, hostActivity, hostSurface;
static char displayManagerClass, windowManagerClass, displayClass, metricsClass;
static char displayManager, windowManager, panelDisplay;

jobject nxPlayerObject(){return &unityPlayer;}
jobject nxActivityObject(){return &hostActivity;}
jobject nxSurfaceObject(){return &hostSurface;}
// The app loader sees the same successfully mapped game libraries as dlopen.
static char classClass, loaderClass, applicationLoader, infoClass, appInfoClass;
static char storageMounted[]="mounted";
static char packClass, packManager, scannerClass, environmentClass, versionClass, buildClass;
static std::map<std::string,std::string> libraryPaths;
void nxRegisterNativeLibrary(const char* soname,const char* absolutePath) {
    if(!soname || !absolutePath || !*absolutePath)return;
    std::string name=soname;
    if(name.size()<=6 || name.compare(0,3,"lib") || name.compare(name.size()-3,3,".so") ||
       name.find_first_of("/\\:")!=name.npos)return;
    libraryPaths.emplace(name.substr(3,name.size()-6),absolutePath);
}
using NativeLoaderFn=jboolean(*)(JNIEnv*,jclass,jstring);
static NativeLoaderFn loadPlayer=nullptr;
static std::map<std::pair<std::string,std::string>,void*> unityNatives;

#define DUMMY_CLASS  ((void*)0x1001)
#define DUMMY_METHOD ((void*)0x2001)
#define DUMMY_FIELD  ((void*)0x3001)

// ─── Method registry ─────────────────────────────────────────────────────────
// Each unique (name, sig) pair gets a stable MethodEntry pointer used as jmethodID.
// g_method_pool holds the actual stable storage (jmethodID == &entry, must
// never move/realloc); g_method_index is a name|sig -> pointer hash map purely
// so repeated lookups don't do a linear scan of a pool that can grow past a
// hundred entries in a real game — GetMethodID/GetStaticMethodID resolution
// stays O(1) regardless of how many distinct methods the game has looked up
// so far, instead of degrading as more accumulate.
struct MethodEntry { char name[80]; char sig[256]; jclass owner=nullptr; bool stat=false; };
static Mutex methodLock;
static MethodEntry currentActivityField{"currentActivity","Landroid/app/Activity;"};
static char reflectionHelperClass;
static MethodEntry g_method_pool[4096];
static int g_method_count = 0;
static std::unordered_map<std::string, MethodEntry*> g_method_index;

// The Android Java object model (Unity first-frame reflection) is Unity-only.
// Declared up here so GetFieldID/GetObjectField can consult it; the model
// stays fully dormant for cocos2d-x games, whose JNI path is unchanged. Set by
// jniSetUnityMode().
static bool g_unity_mode = false;

static MethodEntry* lookupOrCreateMethod(const char* n, const char* sg,jclass owner=nullptr,bool stat=false) {
    if(!n || !sg || strlen(n)>=sizeof(MethodEntry::name) || strlen(sg)>=sizeof(MethodEntry::sig))return nullptr;
    std::string key(reinterpret_cast<const char*>(&owner),sizeof owner);
    key.push_back(stat);key+=n;key.push_back(0);key+=sg;
    struct Guard{Guard(){mutexLock(&methodLock);}~Guard(){mutexUnlock(&methodLock);}} guard;
    auto it = g_method_index.find(key);
    if (it != g_method_index.end()) return it->second;
    if (g_method_count < 4096) {
        MethodEntry* e = &g_method_pool[g_method_count++];
        strncpy(e->name, n  ? n  : "", 79);  e->name[79]  = 0;
        strcpy(e->sig,sg);e->owner=owner;e->stat=stat;
        g_method_index.emplace(std::move(key), e);
        return e;
    }
    return nullptr;
}

// ─── UserDefault in-memory store (Cocos2d-x SharedPreferences emulation) ─────
// Game threads are real (see shim_table pt_create) and JNI calls arrive from
// worker threads too — serialize map access.
static std::unordered_map<std::string, int>         g_int_store;
static std::unordered_map<std::string, std::string> g_str_store;
static Mutex g_store_lock;
struct StoreLock {
    StoreLock()  { mutexLock(&g_store_lock); }
    ~StoreLock() { mutexUnlock(&g_store_lock); }
};

// Log-once helper: JNI lookups fire tens of thousands of times during loading
// and every compat log line fsyncs to the SD card — that I/O was the actual
// loading-screen bottleneck (~90 save-keys/second, build 64 log). Log each
// unique message once; repeats are silent.
static bool logOnce(const char* prefix, const char* a, const char* b = nullptr) {
    // unordered_set: this fires for every unique JNI lookup/key during
    // loading (tens of thousands of calls total across a session) — O(1)
    // average lookup instead of std::set's O(log n) tree walk.
    static std::unordered_set<std::string> seen;
    std::string key = std::string(prefix) + "|" + (a ? a : "") + "|" + (b ? b : "");
    StoreLock sl;
    return seen.insert(key).second;
}

static std::unordered_map<std::string, float> g_float_store;
static std::string g_ud_path;
static bool        g_ud_dirty = false;

// ─── UserDefault persistence ─────────────────────────────────────────────────
// The store was RAM-only, so every launch looked like a first run (ToS screen
// again, progress gone). Serialize to <game>/userdefaults.bin on every
// UserDefault.flush and at game exit; load before nativeInit.
// Record: [u8 type I/S/F][u32 klen][key][u32 vlen][value]
// Appends one record to an in-memory buffer. The old version did five separate
// fwrite() calls per key straight to the FILE*; across ~5300 keys that's ~26k
// libc calls per save, a measurable chunk of the ~700-900ms per-save stall on
// SD. Building the whole image in RAM and flushing it in a single fwrite (see
// udWriteSnapshot) turns that into one write.
static void udAppend(std::string& buf, char t, const std::string& k, const void* v, uint32_t vlen) {
    uint32_t klen = (uint32_t)k.size();
    buf.append(1, t);
    buf.append((const char*)&klen, 4);
    buf.append(k.data(), klen);
    buf.append((const char*)&vlen, 4);
    buf.append((const char*)v, vlen);
}

// A snapshot of the store at the moment a save was triggered — cheap map
// copies, taken under g_store_lock. The actual disk write (fopen/fwrite
// loop over potentially thousands of keys/fclose/rename) then happens
// against this private copy on a background thread, with no lock held, so
// concurrent UserDefault.set*() calls from the game are never blocked by it
// either.
struct UdSnapshot {
    std::unordered_map<std::string, int>         ints;
    std::unordered_map<std::string, float>       floats;
    std::unordered_map<std::string, std::string> strs;
    std::string path;
};

static void udWriteSnapshot(const UdSnapshot& snap) {
    // Serialize the whole store into one RAM buffer first, then write it with a
    // single fwrite — one SD transaction instead of ~26k tiny ones. Reserve up
    // front so the append loop never reallocates mid-build.
    std::string buf;
    buf.reserve(snap.ints.size() * 24 + snap.floats.size() * 24 + snap.strs.size() * 48 + 64);
    for (auto& kv : snap.ints)   { int32_t v = kv.second; udAppend(buf, 'I', kv.first, &v, 4); }
    for (auto& kv : snap.floats) { float   v = kv.second; udAppend(buf, 'F', kv.first, &v, 4); }
    for (auto& kv : snap.strs)   udAppend(buf, 'S', kv.first, kv.second.data(), (uint32_t)kv.second.size());

    std::string tmp = snap.path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { compatLogFmt("UserDefaults: save open FAIL %s", tmp.c_str()); return; }
    size_t wrote = fwrite(buf.data(), 1, buf.size(), f);
    fclose(f);
    if (wrote != buf.size()) {
        compatLogFmt("UserDefaults: save write short (%zu/%zu) — keeping old file", wrote, buf.size());
        remove(tmp.c_str());
        return;
    }
    remove(snap.path.c_str());
    rename(tmp.c_str(), snap.path.c_str());
    compatLogFmt("UserDefaults: saved %zu ints, %zu floats, %zu strings (%zu bytes, one write)",
                 snap.ints.size(), snap.floats.size(), snap.strs.size(), buf.size());
}

// A background-thread hand-off for the actual disk write was tried here
// (2026-07-10) to avoid the ~700-900ms-per-save stall quantified on real
// hardware, then reverted the same day: the very next hardware test showed
// total save loss (every relaunch back to a fresh install) with saves
// exiting only through the Shop-screen hard crash (see Current Blockers #9
// in the README) — a crash that skips the synchronous exit-time save
// entirely, since it kills the process before game_loop_done runs. Whether
// the background thread itself was silently failing to complete writes, or
// the loss window it opened up was just enough combined with that crash, a
// stall is recoverable and a wiped save is not — so this stays synchronous
// (durable the instant flush() returns) until there's hardware evidence a
// background write path is actually reliable here. The 2s debounce still
// limits *how often* the slow part happens.
void jniUserDefaultsSave(bool force) {
    (void)force;  // kept for API/call-site clarity (exit-time save vs. a debounced one) — both paths are synchronous now, see comment above
    UdSnapshot snap;
    {
        StoreLock sl;
        if (g_ud_path.empty() || !g_ud_dirty) return;
        // The game calls UserDefault.flush() after each init phase (masteries,
        // event assets, IAP, ...) — on a fresh save that's several flushes
        // within a few seconds. Collapse bursts to one real write every 2s;
        // the exit-time call passes force=true so the final state is never
        // lost.
        static uint64_t s_lastSaveTick = 0;
        if (!force && s_lastSaveTick != 0) {
            uint64_t now = armGetSystemTick();
            uint64_t elapsedMs = (now - s_lastSaveTick) * 1000 / armGetSystemTickFreq();
            if (elapsedMs < 2000) return;  // stays dirty — a later call will flush it
        }
        snap.ints   = g_int_store;
        snap.floats = g_float_store;
        snap.strs   = g_str_store;
        snap.path   = g_ud_path;
        g_ud_dirty  = false;
        s_lastSaveTick = armGetSystemTick();
    }

    udWriteSnapshot(snap);
}
void jniUserDefaultsLoad(const char* path) {
    StoreLock sl;
    g_ud_path = path ? path : "";
    g_ud_dirty = false;
    FILE* f = fopen(g_ud_path.c_str(), "rb");
    if (!f) { compatLogFmt("UserDefaults: no save file (fresh run)"); return; }
    for (;;) {
        char t; uint32_t klen = 0, vlen = 0;
        if (fread(&t, 1, 1, f) != 1) break;
        if (fread(&klen, 4, 1, f) != 1 || klen > 4096) break;
        std::string key(klen, '\0');
        if (fread(&key[0], 1, klen, f) != klen) break;
        if (fread(&vlen, 4, 1, f) != 1 || vlen > 1u << 20) break;
        std::string val(vlen, '\0');
        if (vlen && fread(&val[0], 1, vlen, f) != vlen) break;
        if (t == 'I' && vlen == 4) g_int_store[key]   = *(const int32_t*)val.data();
        else if (t == 'F' && vlen == 4) g_float_store[key] = *(const float*)val.data();
        else if (t == 'S') g_str_store[key] = val;
    }
    fclose(f);
    compatLogFmt("UserDefaults: loaded %zu ints, %zu floats, %zu strings",
                 g_int_store.size(), g_float_store.size(), g_str_store.size());
}

// ─── Network state ────────────────────────────────────────────────────────────
// Report the Switch's REAL connectivity (nifm). Games handle "offline" via
// their normal Android code paths — pretending to be online sends them into
// ad/IAP/network flows that hit stubs.
static bool netAvailable() {
    static int cached = -1;
    if (cached < 0) {
        cached = 0;
        if (R_SUCCEEDED(nifmInitialize(NifmServiceType_User))) {
            NifmInternetConnectionType ct;
            u32 strength = 0;
            NifmInternetConnectionStatus st;
            if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&ct, &strength, &st)) &&
                st == NifmInternetConnectionStatus_Connected)
                cached = 1;
            nifmExit();
        }
        compatLogFmt("net: internet %s (nifm)", cached ? "CONNECTED" : "not connected");
    }
    return cached == 1;
}

// ─── Battery ──────────────────────────────────────────────────────────────────
// Unlike the accelerometer, there's no pure-NDK battery API on real Android —
// apps only get this via JNI (Java's BatteryManager, or a BATTERY_CHANGED
// broadcast receiver), and the exact method name an app/SDK uses for it isn't
// standardized. No current test game calls any of these, so this is
// forward-looking: real Switch battery data wired up under the handful of
// naming patterns actually seen across Android game SDKs, so a future game
// (or a bundled ad/analytics SDK) that happens to match gets real data
// instead of silently getting 0/false from the generic fallback.
static bool batteryPercent(u32* outPct) {
    static bool inited = false, ok = false;
    if (!inited) {
        inited = true;
        ok = R_SUCCEEDED(psmInitialize());
        if (ok) compatLog("battery: psm initialized");
        else    compatLog("battery: psmInitialize FAIL — battery queries will return 100");
    }
    if (ok && R_SUCCEEDED(psmGetBatteryChargePercentage(outPct))) return true;
    *outPct = 100;
    return false;
}
static bool batteryCharging() {
    PsmChargerType t;
    if (R_SUCCEEDED(psmGetChargerType(&t))) return t != PsmChargerType_Unconnected;
    return false;
}

// The guest uses char* handles for strings. Keep newly created strings alive
// across native stack reuse and release them when JNI drops its references.
struct StringRefs { unsigned local=1, global=0; };
static Mutex stringLock;
static std::unordered_map<void*,StringRefs> ownedStrings;
static char* jdup(const char* s) {
    if(!s)return nullptr;
    size_t n=strlen(s)+1;
    auto* out=(char*)malloc(n);
    if(out){memcpy(out,s,n);mutexLock(&stringLock);ownedStrings.emplace(out,StringRefs{});mutexUnlock(&stringLock);}
    return out;
}
static void stringRef(jobject o,bool global,int delta) {
    if(!o)return;
    mutexLock(&stringLock);
    auto it=ownedStrings.find(o);
    if(it!=ownedStrings.end()){
        auto& count=global?it->second.global:it->second.local;
        if(delta>0)++count;else if(count)--count;
        if(!it->second.global && !it->second.local){ownedStrings.erase(it);free(o);}
    }
    mutexUnlock(&stringLock);
}

// ─── All JNI stubs (must be defined before jniSetup uses their addresses) ─────

static jint     s_GetVersion(JNIEnv*)            { return JNI_VERSION_1_6; }
static char javaStringClass, systemClass, localeClass, zoneClass, zoneObject;
static const char* zoneId(){
    static const std::string location=[](){
        TimeLocationName zone{};
        Result rc=timeGetDeviceLocationName(&zone);
        size_t n=strnlen(zone.name,sizeof zone.name);
        std::string id(zone.name,n);
        if(R_FAILED(rc) || !n || n==sizeof zone.name || id.front()=='/' ||
           id.find("..")!=id.npos || id.find_first_not_of(
           "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+-/")!=id.npos)
            id="Etc/UTC";
        compatLogFmt("TIMEZONE getID=%s rc=%x",id.c_str(),rc);
        return id;
    }();
    return location.c_str();
}
struct JavaLocale {
    char language[9]{},country[4]{};
    JavaLocale(){
        u64 code=0;
        if(R_SUCCEEDED(setInitialize())){setGetSystemLanguage(&code);setExit();}
        char tag[9]{};
        memcpy(tag,&code,8);
        if(!tag[0])strcpy(tag,"en");
        char* region=strchr(tag,'-');
        if(region){
            *region++=0;
            if(strlen(region)==2 || (strlen(region)==3 && isdigit((unsigned char)region[0])))
                snprintf(country,sizeof(country),"%s",region);
        }
        snprintf(language,sizeof(language),"%s",tag);
    }
};
static JavaLocale& defaultLocale(){static JavaLocale locale;return locale;}
static char localeObject;
static bool utf8Charset(const char* name){
    return name && (!strcasecmp(name,"UTF-8") || !strcasecmp(name,"UTF8"));
}
// The JNI bridge keeps jstrings in modified UTF-8. Java's UTF-8 byte arrays
// encode U+0000 as a zero byte and supplementary characters as four bytes.
static jbyteArray stringBytes(jobject recv,const char* charset){
    if(!recv || !utf8Charset(charset)){return nullptr;}
    auto units=jnitext::decode(static_cast<const char*>(recv));
    std::string bytes;
    for(size_t i=0;i<units.size();++i){
        unsigned c=units[i];
        if(c>=0xd800 && c<=0xdbff && i+1<units.size() && units[i+1]>=0xdc00 && units[i+1]<=0xdfff)
            c=0x10000+((c-0xd800)<<10)+(units[++i]-0xdc00);
        else if(c>=0xd800 && c<=0xdfff)c='?';
        if(c<128)bytes.push_back(char(c));
        else{
            if(c<2048)bytes.push_back(char(0xc0|(c>>6)));
            else{
                if(c<65536)bytes.push_back(char(0xe0|(c>>12)));
                else{bytes.push_back(char(0xf0|(c>>18)));bytes.push_back(char(0x80|((c>>12)&63)));}
                bytes.push_back(char(0x80|((c>>6)&63)));
            }
            bytes.push_back(char(0x80|(c&63)));
        }
    }
    if(bytes.size()>INT32_MAX)return nullptr;
    auto* out=(jint*)malloc(sizeof(jint)+bytes.size());
    if(out){*out=(jint)bytes.size();memcpy(out+1,bytes.data(),bytes.size());}
    return out;
}
static jstring stringFromBytes(jbyteArray array,const char* charset){
    if(!array || !utf8Charset(charset))return nullptr;
    const auto* count=static_cast<const jint*>(array);
    if(*count<0)return nullptr;
    const auto* raw=(const unsigned char*)(count+1);
    std::string encoded;
    for(int i=0;i<*count;++i){
        if(!raw[i])encoded.append("\xc0\x80",2);
        else encoded.push_back(char(raw[i]));
    }
    auto units=jnitext::decode(encoded.c_str());
    return jdup(jnitext::encode(units.data(),units.size()).c_str());
}
#include "uri.inc"
#include "reflect.inc"
#include "preferences.inc"
static jclass   s_FindClass(JNIEnv*, const char* n) {
    if(g_unity_mode && n){
        for(auto& c:knownClasses)if(!strcmp(n,c.binary))return c.handle;
        if(!strcmp(n,"com/unity3d/player/UnityPlayer"))return &unityClass;
        if(!strcmp(n,"java/util/Scanner"))return &scannerClass;
        if(!strcmp(n,"android/os/Build"))return &buildClass;
        if(!strcmp(n,"android/os/Build$VERSION"))return &versionClass;
        if(!strcmp(n,"android/os/Environment"))return &environmentClass;
        if(!strcmp(n,"com/unity3d/player/AssetPackManagerWrapper"))return &packClass;
        if(!strcmp(n,"com/unity3d/player/ReflectionHelper"))return &reflectionHelperClass;
        if(!strcmp(n,"java/util/TimeZone"))return &zoneClass;
        if(!strcmp(n,"java/util/Locale"))return &localeClass;
        if(!strcmp(n,"java/lang/System"))return &systemClass;
        if(!strcmp(n,"java/lang/String"))return &javaStringClass;
        if(!strcmp(n,"java/lang/Class"))return &classClass;
        if(!strcmp(n,"java/lang/ClassLoader") || !strcmp(n,"dalvik/system/PathClassLoader") || !strcmp(n,"dalvik/system/BaseDexClassLoader"))return &loaderClass;
        if(!strcmp(n,"android/content/pm/PackageInfo"))return &infoClass;
        if(!strcmp(n,"android/content/pm/ApplicationInfo"))return &appInfoClass;
        if(!strcmp(n,"com/unity3d/player/NativeLoader"))return &nativeLoaderClass;
        if(!strcmp(n,"android/app/Activity"))return &activityClass;
        if(!strcmp(n,"android/content/Context"))return &contextClass;
        if(!strcmp(n,"android/hardware/display/DisplayManager"))return &displayManagerClass;
        if(!strcmp(n,"android/view/WindowManager"))return &windowManagerClass;
        if(!strcmp(n,"android/view/Display"))return &displayClass;
        if(!strcmp(n,"android/util/DisplayMetrics"))return &metricsClass;
        if(!strcmp(n,"android/view/Surface"))return &surfaceClass;
        if(!strcmp(n,"android/view/InputEvent"))return &inputClass;
        if(!strcmp(n,"android/view/MotionEvent"))return &motionClass;
        if(!strcmp(n,"android/view/KeyEvent"))return &keyClass;
    }
    if (logOnce("FindClass", n)) compatLogFmt("JNI FindClass: %s", n ? n : "?");
    return DUMMY_CLASS;
}
static jclass   s_GetSuperclass(JNIEnv*, jclass)        { return DUMMY_CLASS; }
static jboolean s_IsAssignableFrom(JNIEnv*, jclass, jclass) { return JNI_TRUE; }
static thread_local jthrowable pendingException=nullptr;
static char throwableMarker;
bool nxJniException(){return pendingException!=nullptr;}
static jint s_Throw(JNIEnv*,jthrowable e){pendingException=e;compatLogFmt("JNI Throw %p",e);return e?0:-1;}
static jint s_ThrowNew(JNIEnv*,jclass,const char* message){pendingException=&throwableMarker;compatLogFmt("JNI ThrowNew: %s",message?message:"");return 0;}
static jthrowable s_ExceptionOccurred(JNIEnv*){return pendingException;}
static void s_ExceptionDescribe(JNIEnv*){if(pendingException)compatLogFmt("JNI pending exception %p",pendingException);}
static void s_ExceptionClear(JNIEnv*){pendingException=nullptr;}
static void     s_FatalError(JNIEnv*, const char* m) {
    compatLogFmt("JNI FatalError: %s", m ? m : "?");
}
static jint     s_PushLocalFrame(JNIEnv*, jint)         { return 0; }
static jobject  s_PopLocalFrame(JNIEnv*, jobject o)     { return o; }
static jobject  s_NewGlobalRef(JNIEnv*, jobject o)      {referenceEvent(o,1);prefsjni::ref(o,true,1);stringRef(o,true,1);return o;}
static void     s_DeleteGlobalRef(JNIEnv*, jobject o)      {referenceEvent(o,-1);prefsjni::ref(o,true,-1);stringRef(o,true,-1);}
static void     s_DeleteLocalRef(JNIEnv*, jobject o) {referenceEvent(o,-1,true);prefsjni::ref(o,false,-1);stringRef(o,false,-1);}
static jboolean s_IsSameObject(JNIEnv*, jobject a, jobject b) {
    return a == b ? JNI_TRUE : JNI_FALSE;
}
static jobject  s_NewLocalRef(JNIEnv*, jobject o) {referenceEvent(o,1,true);prefsjni::ref(o,false,1);stringRef(o,false,1);return o;}
static jint     s_EnsureLocalCapacity(JNIEnv*, jint)    { return 0; }
static jobject  s_AllocObject(JNIEnv*, jclass)          { return nullptr; }
static jclass s_GetObjectClass(JNIEnv*, jobject o){
    if(!o)return nullptr;
    if(g_unity_mode)if(auto c=objectType(o))return c;
    if(o==&localeObject)return &localeClass;
    if(o==&applicationLoader)return &loaderClass;
    if(o==&packManager)return &packClass;
    if(o==&loaderClass || o==&activityClass || o==&unityClass)return &classClass;
    if(o==nxPlayerObject())return &unityClass;
    if(o==nxActivityObject())return &activityClass;
    if(o==&panelDisplay)return &displayClass;
    if(o==&displayManager)return &displayManagerClass;
    if(o==&windowManager)return &windowManagerClass;
    if(o==nxSurfaceObject())return &surfaceClass;
    return eventSlot(o)?&motionClass:DUMMY_CLASS;
}
static jboolean s_IsInstanceOf(JNIEnv*, jobject o, jclass c){
    if(c==&prefsClass||c==&editorClass)return !o||prefsjni::type(o)==c;
    if(c==&loaderClass)return !o || o==&applicationLoader;
    if(c==&unityClass)return !o || o==nxPlayerObject();
    if(c==&activityClass || c==&contextClass)return !o || o==nxActivityObject();
    if(c==&surfaceClass)return !o || o==nxSurfaceObject();
    if(c==&motionClass||c==&inputClass||c==&keyClass)return eventSlot(o) && c!=&keyClass; return JNI_TRUE; }

static jmethodID s_GetMethodID(JNIEnv*, jclass cls, const char* n, const char* sg) {
    if (logOnce("GetMethodID", n, sg))
        compatLogFmt("JNI GetMethodID: %s %s", n ? n : "?", sg ? sg : "?");
    MethodEntry* e = lookupOrCreateMethod(n,sg,cls,false);
    if(!e)pendingException=&throwableMarker;
    return e;
}
static jmethodID s_GetStaticMethodID(JNIEnv*, jclass cls, const char* n, const char* sg) {
    if (logOnce("GetStaticMethodID", n, sg))
        compatLogFmt("JNI GetStaticMethodID: %s %s", n ? n : "?", sg ? sg : "?");
    MethodEntry* e = lookupOrCreateMethod(n,sg,cls,true);
    if(!e)pendingException=&throwableMarker;
    return e;
}
static jfieldID s_GetFieldID(JNIEnv*, jclass, const char* n, const char* sg) {
    if (logOnce("GetFieldID", n, sg))
        compatLogFmt("JNI GetFieldID: %s %s", n ? n : "?", sg ? sg : "?");
    // Unity needs to read named fields (ApplicationInfo.metaData) — return an
    // entry that encodes the name so GetObjectField can dispatch on it. The
    // MethodEntry pool doubles as the field-name store (name+sig is all we
    // need). Cocos2d-x games keep the old opaque DUMMY_FIELD, unchanged.
    if (g_unity_mode) {
        MethodEntry* e = lookupOrCreateMethod(n, sg);
        if (e) return (jfieldID)e;
    }
    return DUMMY_FIELD;
}
static jfieldID s_GetStaticFieldID(JNIEnv*, jclass cls, const char* n, const char* sg) {
    compatLogFmt("JNI GetStaticFieldID: %s %s", n ? n : "?", sg ? sg : "?");
    if(g_unity_mode)if(auto f=reflectField(cls,n,sg,true))return fromReflectedField(nullptr,f);
    if(g_unity_mode && (cls==&contextClass || cls==&activityClass) && n && sg &&
       !strcmp(sg,"Ljava/lang/String;") && (!strcmp(n,"DISPLAY_SERVICE") || !strcmp(n,"WINDOW_SERVICE") || !strcmp(n,"AUDIO_SERVICE")))
        return lookupOrCreateMethod(n,sg);
    if(cls==&audioClass || cls==&environmentClass || cls==&versionClass || cls==&buildClass)return lookupOrCreateMethod(n,sg);
    return DUMMY_FIELD;
}

// Return-type stubs (generic, for slots that don't need per-call logging)
static jobject  s_RetObj(JNIEnv*, ...)   { return nullptr; }
static jobject  s_RetObjV(JNIEnv*, jobject, jmethodID, va_list) { return nullptr; }
static jboolean s_RetBool(JNIEnv*, ...)  { return JNI_FALSE; }
static jboolean s_RetBoolV(JNIEnv*, jobject, jmethodID, va_list) { return JNI_FALSE; }
static jint     s_RetInt(JNIEnv*, ...)   { return 0; }
static jint     s_RetIntV(JNIEnv*, jobject, jmethodID, va_list) { return 0; }
static jlong    s_RetLong(JNIEnv*, ...)  { return 0LL; }
static jlong    s_RetLongV(JNIEnv*, jobject, jmethodID, va_list) { return 0LL; }
static jfloat   s_RetFloat(JNIEnv*, ...) { return 0.0f; }
static jfloat   s_RetFloatV(JNIEnv*, jobject, jmethodID, va_list) { return 0.0f; }
static jdouble  s_RetDouble(JNIEnv*, ...) { return 0.0; }
static jdouble  s_RetDoubleV(JNIEnv*, jobject, jmethodID, va_list) { return 0.0; }
static void     s_RetVoid(JNIEnv*, ...)   {}
static void     s_RetVoidV(JNIEnv*, jobject, jmethodID, va_list) {}

// ─── Static-method dispatching stubs ─────────────────────────────────────────
// Helper: resolve a jmethodID to its MethodEntry (guards against DUMMY_METHOD)
static inline MethodEntry* methodEntry(jmethodID mid) {
    return (mid == (jmethodID)DUMMY_METHOD) ? nullptr : (MethodEntry*)mid;
}

// ─── Android Java object model (Unity/IL2CPP first-frame reflection) ──────────
// Unity's native core + IL2CPP come up without touching Java, but the first
// frame reads config through Android reflection: Activity.getIntent,
// Context.getAssets + AssetManager.open, PackageManager.getApplicationInfo,
// Bundle, java.util.Scanner. The base JNI layer above returns dummy objects,
// which strands those chains. Back the specific objects Unity touches with real
// tagged handles so the calls return usable data — asset bytes from the
// extracted APK, the real package name, filesystem paths. Everything dispatches
// by METHOD NAME, so the cocos2d-x path (which never makes these calls) is
// untouched: unknown method names fall through to the old dummy behavior.
namespace {
enum class JCls : uint8_t {
    Generic, Activity, Intent, Bundle, AssetManager, InputStream,
    PackageManager, AppInfo, PackageInfo, Scanner, File, Metrics, DirectBuffer, StatFs, BillingClient, BillingBuilder, BillingState, BillingUpdates, BillingResult, Lilium, OctoTask, OctoResult, AttestProxy, FocusListener, AdjustConfig, AdjustEvent
};
struct JavaObj {
    JCls                 cls = JCls::Generic;
    std::string          str;    // File path / package name / generic text
    std::vector<uint8_t> data;   // InputStream / Scanner content
    int metricWidth=0,metricHeight=0;
    void*  bufferPtr = nullptr;  // DirectByteBuffer: wrapped native memory
    jlong  bufferCap = 0;       // DirectByteBuffer: capacity in bytes
    bool hasOrder=false,hasCallback=false;
    jlong proxyHandle=0;
    JavaObj* updates=nullptr;
    bool pendingEnabled=false;
    std::atomic<int> connection{0};
    jlong blockBytes=0,availableBlocks=0,totalBlocks=0;
    jobject octoResult=nullptr;
    std::shared_ptr<octolocal::Job> transfer;
    size_t               pos = 0;
};
static std::vector<JavaObj*> g_java_objs;  // few objects, leaked for process life
static Mutex g_java_objs_lock;  // achievement/panel calls arrive on guest threads

static jobject jmake(JCls c, const std::string& s = "") {
    JavaObj* o = new JavaObj();
    o->cls = c; o->str = s;
    mutexLock(&g_java_objs_lock);
    g_java_objs.push_back(o);
    mutexUnlock(&g_java_objs_lock);
    return (jobject)o;
}
static JavaObj* jget(jobject o) {
    mutexLock(&g_java_objs_lock);
    for (JavaObj* j : g_java_objs) if ((jobject)j == o) { mutexUnlock(&g_java_objs_lock); return j; }
    mutexUnlock(&g_java_objs_lock);
    return nullptr;  // not one of ours (a raw char* string, sentinel, or null)
}
static std::string dataDir() {
    const char* base = compatGet()->activity.internalDataPath;
    return base ? base : "";
}
static std::string packageName() {
    return "com.square_enix.android_googleplay.nierspww";
}
// Unity reads boot.config through a Java InputStream and Scanner.
static jobject openAssetStream(const char* rel) {
    std::string path;
    FILE* f=apkassets::open(compatGet()->asset_mgr.base_path,rel,path);
    if(!f){compatLogFmt("JNI missing asset %s",rel?rel:"(null)");return nullptr;}
    auto* stream=new JavaObj();
    stream->cls=JCls::InputStream;
    bool ok=false;
    if(fseeko(f,0,SEEK_END)==0){
        auto size=ftello(f);
        // This eager Java text stream serves Unity configuration only.
        if(size>=0 && size<=16*1024*1024 && fseeko(f,0,SEEK_SET)==0){
            stream->data.resize(size_t(size));
            ok=!size || fread(stream->data.data(),1,size_t(size),f)==size_t(size);
        }
    }
    fclose(f);
    if(!ok){delete stream;compatLogFmt("JNI could not read asset %s",rel);return nullptr;}
    // Limit job contention without changing Android CPU topology or the APK.
    if(rel && !strcmp(rel,"bin/Data/boot.config")){
        std::string cfg(stream->data.begin(),stream->data.end());
        if(cfg.find("job-worker-count=")==std::string::npos){
            if(!cfg.empty() && cfg.back()!='\n')cfg+='\n';
            cfg+="job-worker-count=1\n";
            stream->data.assign(cfg.begin(),cfg.end());
            compatLogFmt("UNITY boot.config requested job-worker-count=1");
        }
    }
    mutexLock(&g_java_objs_lock);
    g_java_objs.push_back(stream);
    mutexUnlock(&g_java_objs_lock);
    compatLogFmt("JNI AssetManager.open(%s) => %zu bytes",rel,stream->data.size());
    return stream;
}

// Object arrays carry their element count at offset zero like the primitive arrays.
struct ObjectArray {jint count;uint32_t padding;jobject items[1];};
static jobjectArray objectArray(jsize n,jobject initial){
    if(n<0 || size_t(n)>(SIZE_MAX-8)/sizeof(jobject))return nullptr;
    auto* a=(ObjectArray*)calloc(1,8+size_t(n)*sizeof(jobject));if(!a)return nullptr;
    a->count=n;
    for(jsize i=0;i<n;++i){a->items[i]=initial;stringRef(initial,true,1);}
    return a;
}
// Object-returning instance method dispatch, by method name. va_list is
// positioned at the first Java argument.
#include "octo_jni.inc"
#include "billing.inc"
static jobject dispatchObjectMethod(jobject recv, MethodEntry* e, va_list args) {
    if(e && e->owner==&billBuilder)return builderCall(recv,e->name,args);
    if(e && e->owner==&billResult && !strcmp(e->name,"getDebugMessage"))
        return jdup("Google Play Billing unavailable on Horizon OS");
    if(e && e->owner==&httpTaskClass && !strcmp(e->name,"getResult")){
        auto t=jget(recv);return t?t->octoResult:nullptr;
    }
    if (!e) return (jobject)"";
    const char* m = e->name;
    if(!strcmp(m,"getName") && binaryName(recv)){
        std::string name=binaryName(recv);
        for(auto& c:name)if(c=='/')c='.';
        return jdup(name.c_str());
    }
    if(auto method=asMember(recv)){
        if(!strcmp(m,"getDeclaringClass"))return method->owner;
        if(!strcmp(m,"getName"))return jdup(method->name);
    }
    if(recv==&audioService && !strcmp(m,"getProperty")){
        auto key=va_arg(args,const char*);
        if(!key)return nullptr;
        if(!strcmp(key,"android.media.property.OUTPUT_SAMPLE_RATE"))return jdup("48000");
        if(!strcmp(key,"android.media.property.OUTPUT_FRAMES_PER_BUFFER"))return jdup("1024");
        return nullptr;
    }
    if(recv==&audioService && !strcmp(m,"getDevices")){
        // No capture device. One logical output routed by Horizon.
        static ObjectArray output{1,0,{&builtinOutput}},empty{0,0,{nullptr}};
        return (va_arg(args,int)&2)?&output:&empty;
    }
    if(!strcmp(m,"getNetworkProxySettings"))return jdup("");
    if(!strcmp(m,"getBytes") && !strcmp(e->sig,"(Ljava/lang/String;)[B"))return stringBytes(recv,va_arg(args,const char*));
    if(auto f=asField(recv);f && !strcmp(m,"getDeclaringClass"))return f->owner;
    if(recv==&zoneObject && !strcmp(m,"getID") && !strcmp(e->sig,"()Ljava/lang/String;"))
        return jdup(zoneId());
    if(recv==&localeObject && !strcmp(e->sig,"()Ljava/lang/String;")){
        if(!strcmp(m,"getLanguage"))return jdup(defaultLocale().language);
        if(!strcmp(m,"getCountry"))return jdup(defaultLocale().country);
    }
    JavaObj* self = jget(recv);

    if(!strcmp(m,"getSystemService") && !strcmp(e->sig,"(Ljava/lang/String;)Ljava/lang/Object;")){
        const char* service=va_arg(args,const char*);
        if(service && !strcmp(service,"display"))return &displayManager;
        if(service && !strcmp(service,"window"))return &windowManager;
        if(service && !strcmp(service,"audio"))return &audioService;
        if(logOnce("service",service))compatLogFmt("JNI unsupported service %s",service?service:"null");
        return nullptr;
    }
    if(!strcmp(m,"getWindowManager"))return &windowManager;
    if(recv==&windowManager && !strcmp(m,"getDefaultDisplay"))return &panelDisplay;
    if(recv==&displayManager && !strcmp(m,"getDisplay"))return va_arg(args,int)==0 ? &panelDisplay : nullptr;
    // Context / Activity graph
    if (!strcmp(m, "getIntent"))           return jmake(JCls::Intent);
    if (!strcmp(m, "getExtras"))           return jmake(JCls::Bundle);
    if (!strcmp(m, "getAssets"))           return jmake(JCls::AssetManager);
    if (!strcmp(m, "getPackageManager"))   return jmake(JCls::PackageManager);
    // Surface.getHolder / SurfaceHolder.getSurface: keep the surface chain
    // closed so ANativeWindow_fromSurface always receives an object we own.
    // Any object works (fromSurface now answers for any non-null jobject),
    // but returning the sentinel keeps Unity's own type checks happy.
    if (!strcmp(m, "getHolder") || !strcmp(m, "getSurface") || !strcmp(m, "getSurfaceControl"))
        return nxSurfaceObject();
    if (!strcmp(m,"getPackageInfo") && !strcmp(e->sig,"(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;")) {
        const char* name=va_arg(args,const char*);
        return self && self->cls==JCls::PackageManager && name && packageName()==name ? jmake(JCls::PackageInfo) : nullptr;
    }
    if (!strcmp(m, "getApplicationInfo"))  return jmake(JCls::AppInfo);
    if (!strcmp(m, "getApplicationContext") || !strcmp(m, "getBaseContext"))
        return nxActivityObject();
    if (!strcmp(m,"getClass") && !strcmp(e->sig,"()Ljava/lang/Class;"))
        return s_GetObjectClass((JNIEnv*)g_jni_outer,recv);
    if (!strcmp(m,"getClassLoader") && !strcmp(e->sig,"()Ljava/lang/ClassLoader;"))return &applicationLoader;
    if (!strcmp(m,"findLibrary") && !strcmp(e->sig,"(Ljava/lang/String;)Ljava/lang/String;")) {
        const auto* name=va_arg(args,const char*);
        if(recv!=&applicationLoader || !name)return nullptr;
        auto found=libraryPaths.find(name);
        const char* path=found==libraryPaths.end()?nullptr:found->second.c_str();
        compatLogFmt("JNI findLibrary(%s) => %s",name,path?path:"(absent)");
        return path ? (jobject)path : nullptr;
    }
    if (!strcmp(m,"getPackageCodePath") || !strcmp(m,"getPackageResourcePath"))return (jobject)jdup(bunker::path("sdmc:/rein-nx/content/base.apk"));
    if (!strcmp(m, "getPackageName"))
        return (jobject)jdup(packageName().c_str());
    // getObbDir is its own answer now that expansion files are actually
    // installed somewhere (see compat/obb.h). It used to fall in with the rest
    // and report the data dir, which was harmless only for as long as no OBB
    // ever arrived — a game that asked would have looked in the one directory
    // its data was guaranteed not to be in.
    if(!strcmp(m,"getObbDirs") && !strcmp(e->sig,"()[Ljava/io/File;")){
        const char* dir=compatGet()->activity.obbPath;
        return dir && *dir ? objectArray(1,jmake(JCls::File,dir)) : objectArray(0,nullptr);
    }
    if (!strcmp(m, "getObbDir")) {
        const char* obbp = compatGet()->activity.obbPath;
        return (obbp && *obbp) ? jmake(JCls::File,obbp) : nullptr;
    }
    if (!strcmp(m, "getFilesDir") || !strcmp(m, "getCacheDir") ||
        !strcmp(m, "getExternalFilesDir") || !strcmp(m, "getExternalCacheDir") ||
        !strcmp(m, "getDataDir"))
    {
        if(logOnce("context",m))compatLogFmt("CONTEXT %s => %s",m,dataDir().c_str());
        return jmake(JCls::File,dataDir());
    }
    if (!strcmp(m, "getAbsolutePath") || !strcmp(m, "getPath") ||
        !strcmp(m, "getCanonicalPath"))
        return self && self->cls==JCls::File ? (jobject)jdup(self->str.c_str()) : nullptr;
    if (!strcmp(m, "toString"))
        return (jobject)jdup(self ? self->str.c_str() : "");

    // AssetManager.open(String) → InputStream
    if (!strcmp(m, "open") || !strcmp(m, "openNonAssetFd") || !strcmp(m, "openFd")) {
        const char* rel = (const char*)va_arg(args, void*);
        return openAssetStream(rel);
    }

    // java.util.Scanner: useDelimiter is chainable; next/nextLine yield content.
    if (!strcmp(m, "useDelimiter") || !strcmp(m, "reset")) return recv;
    if (!strcmp(m, "next") || !strcmp(m, "nextLine")) {
        if (self && self->cls == JCls::Scanner && self->pos < self->data.size()) {
            std::string s((const char*)self->data.data() + self->pos,
                          self->data.size() - self->pos);
            self->pos = self->data.size();
            return (jobject)jdup(s.c_str());
        }
        return (jobject)jdup("");
    }

    // Bundle getters return null (→ Unity falls back to its defaults).
    if (!strcmp(m, "getString") || !strcmp(m, "get") || !strcmp(m, "getCharSequence"))
        return nullptr;

    if(logOnce("unsupported",m,e->sig))
        compatLogFmt("JNI CallObjectMethodV: unhandled %s %s → \"\"", m, e->sig);
    return (jobject)"";
}

// ─── Google Play Games achievements ─────────────────────────────────────────
//
// The game already decides when an achievement is earned; it just has nowhere
// to send that decision on a console with no Play Services. These route it to
// compat/achievements.cpp instead, which records it and puts it on screen.
//
// Matching on the method name alone would be wrong. "unlock" is an ordinary
// word — Hill Climb Racing unlocks vehicles, stages and parts, and hijacking
// its own unlock(String) would record a car as an achievement. So a call is
// only taken as GPGS if its argument *is* a GPGS achievement id: Play issues
// them as base64url starting "Cgk", and nothing in a game's own vocabulary
// looks like that. If it does not match, the call falls through untouched.
static bool looksLikeGpgsId(const char* s) {
    if (!s || strncmp(s, "Cgk", 3) != 0) return false;
    size_t n = 0;
    for (const char* p = s; *p; p++, n++)
        if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') return false;
    return n >= 10 && n <= 64;
}

// Walk a JNI signature to the first String parameter, consuming the arguments
// before it. Returns null unless every skipped parameter is an object — a
// float or a long ahead of the string would need a differently-typed va_arg,
// and guessing there would corrupt the list rather than miss a match.
static const char* gpgsIdArg(const MethodEntry* e, va_list& args) {
    const char* p = strchr(e->sig, '(');
    if (!p) return nullptr;
    for (p++; *p && *p != ')'; ) {
        if (*p == '[') { p++; continue; }
        if (*p == 'L') {
            const char* semi = strchr(p, ';');
            if (!semi) return nullptr;
            const bool isString = strncmp(p, "Ljava/lang/String;", 18) == 0;
            void* v = va_arg(args, void*);
            if (isString) return (const char*)v;
            p = semi + 1;
            continue;
        }
        return nullptr;                       // a primitive before the id
    }
    return nullptr;
}

// True if the call was ours and has been handled.
static bool dispatchAchievement(const MethodEntry* e, va_list& args) {
    if (!e) return false;
    const char* m = e->name;

    const bool isUnlock = !strcmp(m, "unlock")    || !strcmp(m, "unlockImmediate");
    const bool isInc    = !strcmp(m, "increment") || !strcmp(m, "incrementImmediate");
    const bool isSet    = !strcmp(m, "setSteps")  || !strcmp(m, "setStepsImmediate");
    const bool isReveal = !strcmp(m, "reveal")    || !strcmp(m, "revealImmediate");
    if (!isUnlock && !isInc && !isSet && !isReveal) return false;

    // The va_list is copied, because a non-match must leave the caller's own
    // list untouched for whatever handles it next.
    va_list probe;
    va_copy(probe, args);
    const char* id = gpgsIdArg(e, probe);
    if (!looksLikeGpgsId(id)) { va_end(probe); return false; }

    if      (isUnlock) achievements::unlock(id);
    else if (isReveal) achievements::reveal(id);
    else {
        const int steps = va_arg(probe, int);
        if (isInc) achievements::increment(id, steps);
        else       achievements::setSteps(id, steps);
    }
    va_end(probe);
    return true;
}

static jboolean dispatchBoolMethod(jobject recv, MethodEntry* e, va_list args) {
    if (!e) return JNI_FALSE;
    const char* m = e->name;
    JavaObj* self = jget(recv);
    if(recv==&builtinOutput)return !strcmp(m,"isSink")?JNI_TRUE:JNI_FALSE;
    if(recv==(jobject)storageMounted && !strcmp(m,"equals") && !strcmp(e->sig,"(Ljava/lang/Object;)Z")){
        auto other=va_arg(args,jobject);return other==(jobject)storageMounted?JNI_TRUE:JNI_FALSE;
    }
    if(recv==&packManager && !strcmp(m,"playCoreApiMissing") && !strcmp(e->sig,"()Z"))return JNI_TRUE;
    if (!strcmp(m, "hasNext") || !strcmp(m, "hasNextLine"))
        return (self && self->cls == JCls::Scanner && self->pos < self->data.size())
               ? JNI_TRUE : JNI_FALSE;
    // containsKey/getBoolean on our empty Bundles → false (Unity uses defaults).
    return JNI_FALSE;
}
} // namespace
extern "C" uint32_t nxPollBilling(){
    if(!billQueued.load())return 0;
    mutexLock(&billLock);
    uint32_t handle=0;
    if(!billQueue.empty()){
        auto c=billQueue.front();
        billQueue.erase(billQueue.begin());
        c->connection=0;
        handle=(uint32_t)c->proxyHandle;
        c->proxyHandle=0;
    }
    billQueued.store(!billQueue.empty());
    mutexUnlock(&billLock);
    return handle;
}
extern "C" void* nxBillingResult(){
    static auto result=jmake(JCls::BillingResult);
    return result;
}

static jclass objectType(jobject o){
    if(auto c=prefsjni::type(o))return c;
    if(binaryName(o))return &classClass;
    if(asField(o))return &fieldClass;
    if(o==&zoneObject)return &zoneClass;
    if(o==&audioService)return &audioClass;
    if(o==&builtinOutput)return &deviceClass;
    if(auto m=asMember(o))return !strcmp(m->name,"<init>")?&ctorClass:&methodClass;
    if(auto obj=jget(o))switch(obj->cls){
        case JCls::File:return &fileClass;
        case JCls::StatFs:return &statClass;
        case JCls::BillingClient:return &billClient;
        case JCls::BillingBuilder:return &billBuilder;
        case JCls::BillingState:return &billState;
        case JCls::BillingUpdates:return &billUpdates;
        case JCls::BillingResult:return &billResult;
        case JCls::Lilium:return &liliumClass;
        case JCls::OctoTask:return &httpTaskClass;
        case JCls::OctoResult:return &httpResultClass;
        case JCls::AttestProxy:return &attestClass;
        case JCls::FocusListener:return &focusClass;
        case JCls::AdjustConfig:return &configClass;
        case JCls::AdjustEvent:return &adjustEventClass;
        case JCls::PackageManager:return &packageManagerClass;
        case JCls::PackageInfo:return &infoClass;
        case JCls::AppInfo:return &appInfoClass;
        case JCls::AssetManager:return &assetsClass;
        case JCls::Metrics:return &metricsClass;
        default:break;
    }
    mutexLock(&stringLock);
    bool str=ownedStrings.count(o)!=0;
    mutexUnlock(&stringLock);
    return str || o==storageMounted ? &javaStringClass:nullptr;
}

// ─── Instance-method call stubs ───────────────────────────────────────────────
static jobject s_CallObjectMethodV(JNIEnv*, jobject recv, jmethodID mid, va_list args) {
    if(auto pref=prefsjni::lookup(recv,methodEntry(mid)))return prefsjni::variadic(*pref,recv,args).l;

    // The *Immediate achievement calls hand back a Task, so they arrive here
    // rather than as void calls. Checked before the Unity gate because GPGS is
    // just as common in the cocos2d titles.
    if (dispatchAchievement(methodEntry(mid), args)) return jmake(JCls::Generic);

    // Cocos2d-x games get the original dummy behavior, untouched. Only Unity
    // (which needs the real Android object graph for its first frame) routes
    // through the new dispatch.
    if (!g_unity_mode) { compatLog("JNI CallObjectMethodV"); return (jobject)""; }
    return dispatchObjectMethod(recv, methodEntry(mid), args);
}
static jobject s_CallObjectMethod(JNIEnv* env, jobject recv, jmethodID mid, ...) {
    va_list ap; va_start(ap, mid);
    jobject r = s_CallObjectMethodV(env, recv, mid, ap);
    va_end(ap);
    return r;
}
static jobject s_CallObjectMethodA(JNIEnv* env,jobject recv,jmethodID mid,const jvalue* args){
    if(auto pref=prefsjni::lookup(recv,methodEntry(mid)))return prefsjni::call(*pref,recv,args).l;

    if(auto b=methodEntry(mid);b && b->owner==&billBuilder && !strcmp(b->name,"setListener"))
        return args?s_CallObjectMethod(env,recv,mid,args[0].l):nullptr;
    auto e=methodEntry(mid);
    if(g_unity_mode && e && args && (!strcmp(e->name,"getProperty") ||
        !strcmp(e->name,"getSystemService") || !strcmp(e->name,"getBytes") ||
        !strcmp(e->name,"findLibrary") ||
        !strcmp(e->name,"open") || !strcmp(e->name,"openFd") || !strcmp(e->name,"openNonAssetFd")))
        return s_CallObjectMethod(env,recv,mid,args[0].l);
    if(recv==&audioService && e && !strcmp(e->name,"getDevices") && args)
        return s_CallObjectMethod(env,recv,mid,args[0].i);
    if(e && args && !strcmp(e->name,"getPackageInfo") && !strcmp(e->sig,"(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;"))
        return s_CallObjectMethod(env,recv,mid,args[0].l,args[1].i);
    if(recv==&displayManager && e && !strcmp(e->name,"getDisplay") && args)
        return s_CallObjectMethod(env,recv,mid,args[0].i);
    // Never hand the jvalue array itself through a variadic call: the wrapper
    // would read the array address as the first Java argument. Zero-arg methods
    // are safe to relay without extra varargs; arg-taking ones are routed above.
    return s_CallObjectMethod(env,recv,mid);
}
static bool displayMetricsCall(jobject recv,jmethodID mid){
    auto e=methodEntry(mid);
    return recv==&panelDisplay && e && (!strcmp(e->name,"getRealMetrics") || !strcmp(e->name,"getMetrics"));
}
static void fillMetrics(jobject out){
    auto obj=jget(out);
    if(!obj || obj->cls!=JCls::Metrics)return;
    obj->metricWidth=compatGet()->window.width;
    obj->metricHeight=compatGet()->window.height;
    compatLogFmt("JNI DisplayMetrics %dx%d",obj->metricWidth,obj->metricHeight);
}
// Manage only local, non-identifying state. The advertising SDK is offline.
// Count named parameters without retaining their values, order IDs or credentials.
struct OfflineOptions {
    bool background=false,buffer=false,secretProvided=false;
    double delay=0;
    unsigned callbackParams=0,partnerParams=0;
    std::string prefix;
};
static OfflineOptions offlineOptions;
static bool offlineSetter(jobject recv,MethodEntry* e,const jvalue* a){
    if(!e || !a || (e->owner!=&configClass && e->owner!=&adjustEventClass))return false;
    auto obj=jget(recv);
    if(!obj || (obj->cls!=JCls::AdjustConfig && obj->cls!=JCls::AdjustEvent))return false;
    StoreLock lock;
    if(obj->cls==JCls::AdjustConfig){
        if(!strcmp(e->name,"setSdkPrefix"))offlineOptions.prefix=a[0].l?(const char*)a[0].l:"";
        else if(!strcmp(e->name,"setAppSecret"))offlineOptions.secretProvided=(a[0].j|a[1].j|a[2].j|a[3].j|a[4].j)!=0;
        else if(!strcmp(e->name,"setDelayStart"))offlineOptions.delay=a[0].d;
        else if(!strcmp(e->name,"setSendInBackground"))offlineOptions.background=a[0].z;
        else if(!strcmp(e->name,"setEventBufferingEnabled"))offlineOptions.buffer=a[0].z;
        else return false;
    }else{
        if(!strcmp(e->name,"addCallbackParameter"))offlineOptions.callbackParams+=bool(a[0].l && a[1].l);
        else if(!strcmp(e->name,"addPartnerParameter"))offlineOptions.partnerParams+=bool(a[0].l && a[1].l);
        else if(!strcmp(e->name,"setOrderId"))obj->hasOrder=a[0].l!=nullptr;
        else if(!strcmp(e->name,"setCallbackId"))obj->hasCallback=a[0].l!=nullptr;
        else return false;
    }
    return true;
}
#include "lilium.inc"
#include "keyboard.inc"
static void s_CallVoidMethodV(JNIEnv*, jobject recv, jmethodID mid, va_list args) {
    if(auto pref=prefsjni::lookup(recv,methodEntry(mid))){prefsjni::variadic(*pref,recv,args);return;}

    if(isEdit(methodEntry(mid))){syncEdit(va_arg(args,jobject));return;}
    if(otherInput(methodEntry(mid)))return;
    if(isShow(methodEntry(mid))){
        auto initial=va_arg(args,jobject);
        for(int i=0;i<5;++i)(void)va_arg(args,int);
        (void)va_arg(args,jobject);
        int limit=va_arg(args,int);
        (void)va_arg(args,int);
        queueInput(initial,limit);
        return;
    }
    if(auto op=methodEntry(mid);op && op->owner==&billClient){
        bool start=!strcmp(op->name,"startConnection");
        if(start || !strcmp(op->name,"endConnection"))billingConnection(recv,start?va_arg(args,jobject):nullptr,start);
        return;
    }
    if(auto op=methodEntry(mid);op && op->owner==&httpTaskClass && !strcmp(op->name,"abort")){
        octoAbort(recv);return;
    }
    if(isAttest(methodEntry(mid))){
        auto id=va_arg(args,jobject);
        (void)va_arg(args,jobject);(void)va_arg(args,jobject);
        queueAttest(recv,(const char*)id,va_arg(args,jobject));return;
    }
    auto entry=methodEntry(mid);
    if(entry && !strcmp(entry->name,"recycle") && !strcmp(entry->sig,"()V")){
        if(auto event=eventSlot(recv)){
            mutexLock(&eventMutex);event->recycled=true;mutexUnlock(&eventMutex);return;
        }
    }
    if(entry && (entry->owner==&configClass || entry->owner==&adjustEventClass)){
        jvalue a[5]{};
        if(!strcmp(entry->sig,"(JJJJJ)V"))for(auto& x:a)x.j=va_arg(args,jlong);
        else if(!strcmp(entry->sig,"(D)V"))a[0].d=va_arg(args,double);
        else if(!strcmp(entry->sig,"(Z)V"))a[0].z=va_arg(args,int)!=0;
        else if(!strcmp(entry->sig,"(Ljava/lang/String;)V"))a[0].l=va_arg(args,jobject);
        else if(!strcmp(entry->sig,"(Ljava/lang/String;Ljava/lang/String;)V")){
            a[0].l=va_arg(args,jobject);a[1].l=va_arg(args,jobject);
        }else return;
        offlineSetter(recv,entry,a);return;
    }
    if(displayMetricsCall(recv,mid)){fillMetrics(va_arg(args,jobject));return;}
    if (dispatchAchievement(methodEntry(mid), args)) return;
    if(entry && logOnce("void",entry->name,entry->sig))compatLogFmt("JNI unsupported void %s%s",entry->name,entry->sig);
}
static void s_CallVoidMethod(JNIEnv* env, jobject recv, jmethodID mid, ...) {
    va_list ap; va_start(ap, mid);
    s_CallVoidMethodV(env, recv, mid, ap);
    va_end(ap);
}
static void s_CallVoidMethodA(JNIEnv* env,jobject recv,jmethodID mid,const jvalue* args){
    if(auto pref=prefsjni::lookup(recv,methodEntry(mid))){prefsjni::call(*pref,recv,args);return;}

    if(isEdit(methodEntry(mid))){syncEdit(args?args[0].l:nullptr);return;}
    if(otherInput(methodEntry(mid)))return;
    if(isShow(methodEntry(mid))){
        if(args)queueInput(args[0].l,args[7].i);
        return;
    }
    if(auto op=methodEntry(mid);op && op->owner==&billClient){
        bool start=!strcmp(op->name,"startConnection");
        if(start || !strcmp(op->name,"endConnection"))billingConnection(recv,start?(args?args[0].l:nullptr):nullptr,start);
        return;
    }
    if(auto op=methodEntry(mid);op && op->owner==&httpTaskClass && !strcmp(op->name,"abort")){
        octoAbort(recv);return;
    }
    if(isAttest(methodEntry(mid))){
        if(args)queueAttest(recv,(const char*)args[0].l,args[3].l);
        else compatLog("LILIUM missing arguments");
        return;
    }
    if(displayMetricsCall(recv,mid)){if(args)fillMetrics(args[0].l);return;}
    if(auto e=methodEntry(mid);e && (e->owner==&configClass || e->owner==&adjustEventClass)){
        offlineSetter(recv,e,args);return;
    }
    s_CallVoidMethod(env,recv,mid);
}
static jboolean s_CallBoolMethodV(JNIEnv*, jobject recv, jmethodID mid, va_list args) {
    if(auto pref=prefsjni::lookup(recv,methodEntry(mid)))return prefsjni::variadic(*pref,recv,args).z;

    if(auto op=methodEntry(mid);op && op->owner==&billClient && !strcmp(op->name,"isReady"))return false;
    if(auto op=methodEntry(mid);op && op->owner==&httpResultClass && !strcmp(op->name,"isError")){
        auto r=jget(recv);return !r || !r->transfer || r->transfer->read().error!=nullptr;
    }
    if (!g_unity_mode) { compatLog("JNI CallBooleanMethod"); return JNI_FALSE; }
    return dispatchBoolMethod(recv, methodEntry(mid), args);
}
static jboolean s_CallBoolMethod(JNIEnv* env, jobject recv, jmethodID mid, ...) {
    va_list ap; va_start(ap, mid);
    jboolean r = s_CallBoolMethodV(env, recv, mid, ap);
    va_end(ap);
    return r;
}
static jboolean s_CallBoolMethodA(JNIEnv* env, jobject recv, jmethodID mid, const jvalue* args){
    if(auto pref=prefsjni::lookup(recv,methodEntry(mid)))return prefsjni::call(*pref,recv,args).z;

    auto e=methodEntry(mid);
    if(e && args && !strcmp(e->name,"equals") && !strcmp(e->sig,"(Ljava/lang/Object;)Z"))
        return s_CallBoolMethod(env,recv,mid,(const char*)args[0].l);
    return s_CallBoolMethod(env,recv,mid);
}
static const char* eventMethod(jmethodID m){auto e=methodEntry(m);return e?e->name:"";}
// Android StatFs captures one consistent sample at construction. libnx
// reports units of one byte, unlike Android block counts. Retain the full
// 64-bit capacity and report only complete logical blocks to the guest.
static jobject newStatFs(const char* raw){
    std::string local=guestfs::path(raw);
    if(local=="/data" || local=="/data/user" || local=="/data/user/0")
        local=guestfs::path(guestfs::androidData);
    struct statvfs v{};
    auto obj=jmake(JCls::StatFs,local);
    auto info=jget(obj);
    if(local.empty() || statvfs(local.c_str(),&v)){
        compatLogFmt("STORAGE query failed raw=%.180s mapped=%.180s errno=%d",raw,local.c_str(),local.empty()?EINVAL:errno);
        return obj;
    }
    const uint64_t unit=v.f_frsize?v.f_frsize:v.f_bsize;
    if(!unit || v.f_bavail>v.f_blocks || v.f_blocks>INT64_MAX/unit){
        compatLogFmt("STORAGE invalid geometry mapped=%.180s",local.c_str());
        return obj;
    }
    const uint64_t bytes=unit*v.f_bavail;
    info->blockBytes=unit==1?4096:unit;
    info->availableBlocks=bytes/info->blockBytes;
    info->totalBlocks=(unit*v.f_blocks)/info->blockBytes;
    if(logOnce("storage",local.c_str()) || bytes<(1ULL<<30))
        compatLogFmt("STORAGE raw=%.160s mapped=%.160s freeMiB=%llu totalMiB=%llu block=%lld available=%lld",
            raw,local.c_str(),(unsigned long long)(bytes>>20),(unsigned long long)((unit*v.f_blocks)>>20),
            (long long)info->blockBytes,(long long)info->availableBlocks);
    return obj;
}
static jlong storageValue(jobject o,const char* method){
    auto obj=jget(o);
    if(!obj || obj->cls!=JCls::StatFs){compatLog("STORAGE invalid receiver");return 0;}
    jlong value=0;
    if(!strcmp(method,"getAvailableBytes"))value=obj->blockBytes*obj->availableBlocks;
    else if(!strcmp(method,"getTotalBytes"))value=obj->blockBytes*obj->totalBlocks;
    else if(!strncmp(method,"getAvailableBlocks",18))value=obj->availableBlocks;
    else if(!strncmp(method,"getBlockCount",13))value=obj->totalBlocks;
    else if(!strncmp(method,"getBlockSize",12))value=obj->blockBytes;
    if(logOnce("storage-method",method))compatLogFmt("STORAGE %s=%lld",method,(long long)value);
    return value;
}
static jint focusChange(jobject listener,bool request,int stream=0,int gain=0){
    static std::atomic<jobject> owner{};
    if(listener && objectType(listener)!=&focusClass)return 0;
    if(request){
        if(stream<0 || gain<1 || gain>4)return 0;
        owner.store(listener?listener:&audioService);
        return 1;
    }
    jobject expected=listener?listener:&audioService;
    return owner.compare_exchange_strong(expected,nullptr)?1:0;
}
static jint eventIntCore(JNIEnv* env,jobject o,jmethodID m,int axis){
    if(auto op=methodEntry(m);op && op->owner==&billResult && !strcmp(op->name,"getResponseCode"))return 3;
    if(auto op=methodEntry(m);op && op->owner==&billClient && !strcmp(op->name,"getConnectionState")){
        auto client=jget(o);return client?client->connection.load():3;
    }
    if(o==&builtinOutput){
        if(!strcmp(eventMethod(m),"getType"))return 2;
        if(!strcmp(eventMethod(m),"getId"))return 1;
    }
    if(auto e=methodEntry(m);e && e->owner==&statClass)return (jint)storageValue(o,e->name);
    if(o==&panelDisplay){
        const auto n=eventMethod(m);
        if(!strcmp(n,"getWidth"))return compatGet()->window.width;
        if(!strcmp(n,"getHeight"))return compatGet()->window.height;
    }
    auto e=eventSlot(o);if(!e)return 0;auto n=eventMethod(m);
    if(!strcmp(n,"getAction")||!strcmp(n,"getActionMasked"))return e->data.action;
    if(!strcmp(n,"getPointerCount")||!strcmp(n,"getToolType"))return 1;
    if(!strcmp(n,"getSource") || !strcmp(n,"getAction")){
        static std::atomic<unsigned> samples{0};
        if(samples.fetch_add(1)<20)compatLogFmt("HID Unity %s action=%d x=%.1f y=%.1f",n,e->data.action,e->data.x,e->data.y);
        if(!strcmp(n,"getSource"))return 0x1002;
    }
    return 0;
}
static jint eventIntV(JNIEnv* env,jobject o,jmethodID m,va_list ap){
    if(auto pref=prefsjni::lookup(o,methodEntry(m)))return prefsjni::variadic(*pref,o,ap).i;

    if(o==&audioService && !strcmp(eventMethod(m),"requestAudioFocus") && strstr(methodEntry(m)->sig,";II)I")){
        auto listener=va_arg(ap,jobject);int stream=va_arg(ap,int);int gain=va_arg(ap,int);
        return focusChange(listener,true,stream,gain);
    }
    if(o==&audioService && !strcmp(eventMethod(m),"abandonAudioFocus"))return focusChange(va_arg(ap,jobject),false);
    int axis=eventSlot(o)&&!strcmp(eventMethod(m),"getAxisValue")?va_arg(ap,int):0;
    return eventIntCore(env,o,m,axis);
}
static jint eventInt(JNIEnv* env,jobject o,jmethodID m,...){
    va_list ap;va_start(ap,m);
    jint v=eventIntV(env,o,m,ap);
    va_end(ap);return v;
}
static jint eventIntA(JNIEnv* env,jobject o,jmethodID m,const jvalue* a){
    if(auto pref=prefsjni::lookup(o,methodEntry(m)))return prefsjni::call(*pref,o,a).i;

    if(a && o==&audioService && !strcmp(eventMethod(m),"requestAudioFocus") && strstr(methodEntry(m)->sig,";II)I"))
        return focusChange(a[0].l,true,a[1].i,a[2].i);
    if(a && o==&audioService && !strcmp(eventMethod(m),"abandonAudioFocus"))return focusChange(a[0].l,false);
    return eventIntCore(env,o,m,eventSlot(o)&&a&&!strcmp(eventMethod(m),"getAxisValue")?a[0].i:0);
}
static jlong eventLongCore(JNIEnv*,jobject o,jmethodID m){
    if(auto e=methodEntry(m);e && e->owner==&statClass)return storageValue(o,e->name);
    auto e=eventSlot(o);if(!e)return 0;auto n=eventMethod(m);
    if(!strcmp(n,"getEventTime"))return e->data.eventMs;
    if(!strcmp(n,"getDownTime"))return e->data.downMs;
    if(!strcmp(n,"getEventTimeNano")||!strcmp(n,"getEventTimeNanos"))return e->data.eventMs*1000000;
    return 0;
}
static jlong eventLongV(JNIEnv* env,jobject o,jmethodID m,va_list ap){
    if(auto pref=prefsjni::lookup(o,methodEntry(m)))return prefsjni::variadic(*pref,o,ap).j;
(void)ap;return eventLongCore(env,o,m);}
static jlong eventLong(JNIEnv* env,jobject o,jmethodID m,...){
    va_list ap;va_start(ap,m);
    jlong v=eventLongV(env,o,m,ap);
    va_end(ap);return v;
}
static jlong eventLongA(JNIEnv* env,jobject o,jmethodID m,const jvalue* a){
    if(auto pref=prefsjni::lookup(o,methodEntry(m)))return prefsjni::call(*pref,o,a).j;
(void)a;return eventLongCore(env,o,m);}
static jfloat coordinate(jobject o,jmethodID m,int axis){
    if(o==&panelDisplay && !strcmp(eventMethod(m),"getRefreshRate"))return 60.f;
    auto e=eventSlot(o);if(!e)return 0;auto n=eventMethod(m);
    if(!strcmp(n,"getX")||!strcmp(n,"getRawX"))return e->data.x;
    if(!strcmp(n,"getY")||!strcmp(n,"getRawY"))return e->data.y;
    if(!strcmp(n,"getAxisValue"))return axis==0?e->data.x:axis==1?e->data.y:axis==2||axis==3?1:0;
    if(!strcmp(n,"getPressure")||!strcmp(n,"getSize")||!strcmp(n,"getXPrecision")||!strcmp(n,"getYPrecision"))return 1;
    return 0;
}
static jfloat eventFloatV(JNIEnv*,jobject o,jmethodID m,va_list ap){
    if(auto pref=prefsjni::lookup(o,methodEntry(m)))return prefsjni::variadic(*pref,o,ap).f;

    return coordinate(o,m,eventSlot(o)&&!strcmp(eventMethod(m),"getAxisValue")?va_arg(ap,int):0);
}
static jfloat eventFloat(JNIEnv* env,jobject o,jmethodID m,...){va_list ap;va_start(ap,m);float v=eventFloatV(env,o,m,ap);va_end(ap);return v;}
static jfloat eventFloatA(JNIEnv*,jobject o,jmethodID m,const jvalue* a){
    if(auto pref=prefsjni::lookup(o,methodEntry(m)))return prefsjni::call(*pref,o,a).f;
return coordinate(o,m,eventSlot(o)&&a&&!strcmp(eventMethod(m),"getAxisValue")?a[0].i:0);}
// new Scanner(InputStream, charset) wraps the stream's bytes so next() can
// return them; other constructors stay null (unchanged behavior).
static bool isScanner(jclass cls,jmethodID mid){
    MethodEntry* e=methodEntry(mid);
    return g_unity_mode && cls==&scannerClass && e && !strcmp(e->name,"<init>") &&
           (!strcmp(e->sig,"(Ljava/io/InputStream;Ljava/lang/String;)V") || !strcmp(e->sig,"(Ljava/io/InputStream;)V"));
}
static jobject newScanner(jobject source) {
    auto* input=jget(source);
    if(!input || input->cls!=JCls::InputStream)return nullptr;
    auto* sc=static_cast<JavaObj*>(jmake(JCls::Scanner));
    sc->data=input->data;
    compatLogFmt("JNI Scanner input bytes=%zu",sc->data.size());
    return sc;
}
static bool isByteString(jclass cls,jmethodID mid){
    auto e=methodEntry(mid);
    return cls==&javaStringClass && e && !strcmp(e->name,"<init>") && !strcmp(e->sig,"([BLjava/lang/String;)V");
}
static bool textConstructor(jclass cls,jmethodID id){
    auto e=methodEntry(id);
    return (cls==&fileClass || cls==&statClass || cls==&adjustEventClass) && e &&
        !strcmp(e->name,"<init>") && !strcmp(e->sig,"(Ljava/lang/String;)V");
}
static jobject fromText(jclass cls,const char* s){
    if(!s || !*s)return nullptr;
    if(cls==&statClass)return newStatFs(s);
    return jmake(cls==&fileClass?JCls::File:JCls::AdjustEvent,s);
}
static jobject offlineConfig(jobject context,const char* token,const char* environment){
    if(context!=nxActivityObject() || !token || !*token || !environment || !*environment)return nullptr;
    return jmake(JCls::AdjustConfig,environment);
}
static jobject s_NewObjectV(JNIEnv*,jclass cls,jmethodID mid,va_list args){
    if(cls==&liliumClass && !strcmp(eventMethod(mid),"<init>"))return jmake(JCls::Lilium);
    if(textConstructor(cls,mid))return fromText(cls,va_arg(args,const char*));
    if(cls==&configClass && !strcmp(eventMethod(mid),"<init>") && strstr(methodEntry(mid)->sig,";Ljava/lang/String;Ljava/lang/String;")){
        auto c=va_arg(args,jobject);auto key=va_arg(args,const char*);
        return offlineConfig(c,key,va_arg(args,const char*));
    }
    if(isByteString(cls,mid)){auto bytes=va_arg(args,jbyteArray);return stringFromBytes(bytes,va_arg(args,const char*));}
    if(cls==&metricsClass && !strcmp(eventMethod(mid),"<init>"))return jmake(JCls::Metrics);
    return isScanner(cls,mid)?newScanner(va_arg(args,jobject)):nullptr;
}
static jobject s_NewObjectA(JNIEnv*,jclass cls,jmethodID mid,const jvalue* args){
    if(cls==&liliumClass && !strcmp(eventMethod(mid),"<init>"))return jmake(JCls::Lilium);
    if(args && textConstructor(cls,mid))return fromText(cls,(const char*)args[0].l);
    if(args && cls==&configClass && !strcmp(eventMethod(mid),"<init>") && strstr(methodEntry(mid)->sig,";Ljava/lang/String;Ljava/lang/String;"))
        return offlineConfig(args[0].l,(const char*)args[1].l,(const char*)args[2].l);
    if(args && isByteString(cls,mid))return stringFromBytes(args[0].l,(const char*)args[1].l);
    if(cls==&metricsClass && !strcmp(eventMethod(mid),"<init>"))return jmake(JCls::Metrics);
    return args && isScanner(cls,mid)?newScanner(args[0].l):nullptr;
}
static jobject s_NewObject(JNIEnv* env,jclass cls,jmethodID mid,...){
    va_list args;va_start(args,mid);
    auto result=s_NewObjectV(env,cls,mid,args);
    va_end(args);return result;
}

static jint s_CallStaticIntMethodV(JNIEnv*, jclass cls, jmethodID mid, va_list args) {
    if(cls==&integerClass && !strcmp(eventMethod(mid),"parseInt") && !strcmp(methodEntry(mid)->sig,"(Ljava/lang/String;)I")){
        const char* s=va_arg(args,const char*);
        char* end=nullptr;errno=0;
        long v=s?strtol(s,&end,10):0;
        if(!s || s==end || *end || errno || isspace((unsigned char)*s) || v<INT32_MIN || v>INT32_MAX){
            pendingException=&throwableMarker;return 0;
        }
        return jint(v);
    }
    MethodEntry* e = methodEntry(mid);
    if (e && strcmp(e->name, "getIntegerForKey") == 0) {
        const char* key = (const char*)va_arg(args, jstring);
        jint defval    = va_arg(args, jint);
        if (key) {
            // Reads are silent (thousands during loading; each log line fsyncs
            // to SD). A periodic counter shows liveness in the log instead.
            static int reads = 0;
            if (++reads % 2000 == 0)
                compatLogFmt("JNI getIntegerForKey: %d reads", reads);
            StoreLock sl;
            auto it = g_int_store.find(key);
            if (it != g_int_store.end()) return it->second;
        }
        return defval;
    }
    // (key, defaultValue) -> int config lookups with no backend. Same rule as the
    // String forms in s_CallStaticObjectMethodV: hand back the caller's in-app
    // default rather than the generic 0 fall-through, which silently zeroed every
    // remote-config tunable (counts, limits, feature gates).
    if (e && (strcmp(e->name, "getFirebaseRemoteConfigInt") == 0 ||
              strcmp(e->name, "getSettingInt") == 0)) {
        const char* key = (const char*)va_arg(args, jstring);
        jint defval     = va_arg(args, jint);
        if (logOnce("IntVDef", e->name, key ? key : "?"))
            compatLogFmt("JNI %s(%s) → caller default %d", e->name, key ? key : "?", (int)defval);
        return defval;
    }
    if (e && (strcmp(e->name, "getBatteryLevel") == 0 ||
              strcmp(e->name, "getBatteryPercentage") == 0 ||
              strcmp(e->name, "getBatteryPercent") == 0)) {
        u32 pct = 100;
        batteryPercent(&pct);
        compatLogFmt("JNI %s() → %u", e->name, pct);
        return (jint)pct;
    }
    // getMarketVariation() tells the game which store build it's running as. The
    // value that keeps a given title's shop path sane is a per-game decision, so
    // it lives in that game's profile (source/compat/games/) rather than here.
    if (e && strcmp(e->name, "getMarketVariation") == 0) {
        int v = 0;
        if (v < 0) v = 1;   // no profile opinion → claim Google Play
        compatLogFmt("JNI getMarketVariation() → %d", v);
        return v;
    }
    // SimpleAudioEngine: playEffect(path, loop, pitch, pan[, gain]) → effect id
    if (e && strcmp(e->name, "playEffect") == 0) {
        const char* p = (const char*)va_arg(args, jstring);
        int loop      = va_arg(args, int);
        // (Ljava/lang/String;ZFF)I → the trailing floats are pitch and gain;
        // apply gain per channel (pitch shifting is unsupported in SDL_mixer)
        double pitch = 1.0, gain = 1.0;
        if (strstr(e->sig, "ZFF")) { pitch = va_arg(args, double); gain = va_arg(args, double); }
        (void)pitch;
        return compatAudioPlayEffect(p, loop != 0, (float)gain);
    }
    return 0;
}
static jint s_CallStaticIntMethod(JNIEnv* env, jclass cls, jmethodID mid, ...) {
    va_list a; va_start(a, mid);
    jint r = s_CallStaticIntMethodV(env, cls, mid, a);
    va_end(a);
    return r;
}
static jint s_CallStaticIntMethodA(JNIEnv* env, jclass cls, jmethodID mid, const jvalue* args){
    auto e=methodEntry(mid);
    if(e && args){
        if(cls==&integerClass && !strcmp(e->name,"parseInt"))
            return s_CallStaticIntMethod(env,cls,mid,(const char*)args[0].l);
        if(!strcmp(e->name,"getIntegerForKey") || !strcmp(e->name,"getFirebaseRemoteConfigInt") ||
           !strcmp(e->name,"getSettingInt"))
            return s_CallStaticIntMethod(env,cls,mid,(const char*)args[0].l,(jint)args[1].i);
        if(!strcmp(e->name,"playEffect") && strstr(e->sig,"ZFF"))
            return s_CallStaticIntMethod(env,cls,mid,(const char*)args[0].l,
                (jint)(args[1].z!=0),(double)args[2].f,(double)args[3].f);
    }
    return s_CallStaticIntMethod(env,cls,mid);
}

static jfloat s_CallStaticFloatMethodV(JNIEnv*, jclass, jmethodID mid, va_list args) {
    MethodEntry* e = methodEntry(mid);
    if (!e) return 0.0f;
    if (strcmp(e->name, "getFloatForKey") == 0 || strcmp(e->name, "getDoubleForKey") == 0) {
        const char* key = (const char*)va_arg(args, jstring);
        double defval   = va_arg(args, double);
        if (key) {
            StoreLock sl;
            auto it = g_float_store.find(key);
            if (it != g_float_store.end()) return it->second;
        }
        return (jfloat)defval;
    }
    if (strcmp(e->name, "getEffectsVolume") == 0)         return compatAudioGetEffectsVolume();
    if (strcmp(e->name, "getBackgroundMusicVolume") == 0) return compatAudioGetMusicVolume();
    if (logOnce("FloatV", e->name, e->sig))
        compatLogFmt("JNI CallStaticFloatMethodV: %s %s → 0", e->name, e->sig);
    return 0.0f;
}
static jfloat s_CallStaticFloatMethod(JNIEnv* env, jclass c, jmethodID m, ...) {
    va_list a; va_start(a, m);
    jfloat r = s_CallStaticFloatMethodV(env, c, m, a);
    va_end(a);
    return r;
}
static jfloat s_CallStaticFloatMethodA(JNIEnv* env, jclass c, jmethodID m, const jvalue* args){
    auto e=methodEntry(m);
    if(e && args){
        if(!strcmp(e->name,"getFloatForKey"))
            return s_CallStaticFloatMethod(env,c,m,(const char*)args[0].l,(double)args[1].f);
        if(!strcmp(e->name,"getDoubleForKey"))
            return s_CallStaticFloatMethod(env,c,m,(const char*)args[0].l,(double)args[1].d);
    }
    return s_CallStaticFloatMethod(env,c,m);
}
static jdouble s_RetDoubleA(JNIEnv*, ...) { return 0.0; }
static jlong  s_RetLongA(JNIEnv*, ...)   { return 0LL; }

static jboolean s_CallStaticBoolMethodV(JNIEnv*, jclass, jmethodID mid, va_list args) {
    MethodEntry* e = methodEntry(mid);
    if (e) {
        // EULA/consent checks — return true so the game doesn't wait forever
        if (strcmp(e->name, "eulaHasBeenAccepted") == 0 ||
            strcmp(e->name, "hasUserConsented")      == 0) {
            if (logOnce("BoolT", e->name)) compatLogFmt("JNI %s() → true", e->name);
            return JNI_TRUE;
        }
        if (strcmp(e->name, "isNetworkAvailable") == 0)
            return netAvailable() ? JNI_TRUE : JNI_FALSE;
        if (strcmp(e->name, "getBoolForKey") == 0) {
            const char* key = (const char*)va_arg(args, jstring);
            jint defval     = va_arg(args, int);
            if (key) {
                StoreLock sl;
                auto it = g_int_store.find(std::string("b:") + key);
                if (it != g_int_store.end()) return it->second ? JNI_TRUE : JNI_FALSE;
            }
            return defval ? JNI_TRUE : JNI_FALSE;
        }
        if (strcmp(e->name, "isBackgroundMusicPlaying") == 0)
            return compatAudioMusicPlaying() ? JNI_TRUE : JNI_FALSE;
        if (strcmp(e->name, "isCharging") == 0 || strcmp(e->name, "isBatteryCharging") == 0 ||
            strcmp(e->name, "isPlugged") == 0) {
            bool charging = batteryCharging();
            compatLogFmt("JNI %s() → %s", e->name, charging ? "true" : "false");
            return charging ? JNI_TRUE : JNI_FALSE;
        }
        if (logOnce("BoolV", e->name))
            compatLogFmt("JNI CallStaticBooleanMethodV: %s → false", e->name);
    }
    return JNI_FALSE;
}
static jboolean s_CallStaticBoolMethod(JNIEnv* env, jclass cls, jmethodID mid, ...) {
    va_list a; va_start(a, mid);
    jboolean r = s_CallStaticBoolMethodV(env, cls, mid, a);
    va_end(a);
    return r;
}
static jboolean s_CallStaticBoolMethodA(JNIEnv* env, jclass cls, jmethodID mid, const jvalue* args){
    auto e=methodEntry(mid);
    if(e && args && !strcmp(e->name,"getBoolForKey"))
        return s_CallStaticBoolMethod(env,cls,mid,(const char*)args[0].l,(jint)(args[1].z!=0));
    return s_CallStaticBoolMethod(env,cls,mid);
}

static bool javaLoadFirebase(const char* path){
    static constexpr char name[]="FirebaseCppApp-9_6_0";
    auto found=libraryPaths.find(name);
    if(!path || found==libraryPaths.end() || found->second!=path)return false;
    // C++ static initialization serializes competing Java callers. Like ART,
    // a recursive load on the initializing thread can return immediately.
    static thread_local bool inside=false;
    if(inside)return true;
    inside=true;
    static const bool loaded=[&]{
        auto lib=elfDlopen(path);
        if(!lib)return false;
        auto onLoad=(jint(*)(void*,void*))lib->findSym("JNI_OnLoad");
        if(!onLoad)return false;
        compatLog("FIREBASE entering original JNI_OnLoad");
        int version=onLoad(g_vm_outer,nullptr);
        compatLogFmt("FIREBASE JNI_OnLoad version=%x exception=%d",version,pendingException!=nullptr);
        return (version==0x10002 || version==0x10004 || version==0x10006) && !pendingException;
    }();
    inside=false;
    if(!loaded)pendingException=&throwableMarker;
    return true;
}
static void s_CallStaticVoidMethodV(JNIEnv*, jclass cls, jmethodID mid, va_list args) {
    // Advertising is offline. Keep lifecycle and count only, never send a token.
    if(cls==&adjustClass){
        static std::atomic<bool> configured{},resumed{};
        static std::atomic<unsigned> events{};
        auto name=eventMethod(mid);
        if(!strcmp(name,"onCreate"))configured.store(objectType(va_arg(args,jobject))==&configClass);
        else if(!strcmp(name,"onResume"))resumed.store(true);
        else if(!strcmp(name,"onPause"))resumed.store(false);
        else if(!strcmp(name,"trackEvent") && objectType(va_arg(args,jobject))==&adjustEventClass){
            if(events.fetch_add(1)==0){
                StoreLock lock;
                compatLogFmt("ADJUST local-only event configured=%d resumed=%d parameters=%u",
                    int(configured.load()),int(resumed.load()),offlineOptions.callbackParams+offlineOptions.partnerParams);
            }
        }
        return;
    }
    MethodEntry* e = methodEntry(mid);
    if (!e) { compatLog("JNI CallStaticVoidMethodV"); return; }

    if(cls==&systemClass && !strcmp(e->name,"load") && !strcmp(e->sig,"(Ljava/lang/String;)V")){
        if(javaLoadFirebase(va_arg(args,const char*)))return;
    }
    if (strcmp(e->name, "setIntegerForKey") == 0) {
        const char* key = (const char*)va_arg(args, jstring);
        jint val        = va_arg(args, jint);
        if (logOnce("setInt", key ? key : "?"))
            compatLogFmt("JNI setIntegerForKey(%s, %d)", key ? key : "?", val);
        if (key) { StoreLock sl; g_int_store[key] = val; g_ud_dirty = true; }
        return;
    }
    if (strcmp(e->name, "setStringForKey") == 0) {
        const char* key = (const char*)va_arg(args, jstring);
        const char* val = (const char*)va_arg(args, jstring);
        if (logOnce("setStr", key ? key : "?"))
            compatLogFmt("JNI setStringForKey(%s, \"%s\")", key ? key : "?", val ? val : "null");
        if (key) { StoreLock sl; g_str_store[key] = val ? val : ""; g_ud_dirty = true; }
        return;
    }
    if (strcmp(e->name, "setBoolForKey") == 0) {
        const char* key = (const char*)va_arg(args, jstring);
        int val         = va_arg(args, int);
        // Was completely silent — this is likely how a mute/volume-on-off
        // toggle persists. Log every call (not logOnce) since we specifically
        // need to see the value change across calls, not just the first one.
        if (key) compatLogFmt("JNI setBoolForKey(%s, %d)", key, val);
        if (key) { StoreLock sl; g_int_store[std::string("b:") + key] = val ? 1 : 0; g_ud_dirty = true; }
        return;
    }
    if (strcmp(e->name, "setFloatForKey") == 0 || strcmp(e->name, "setDoubleForKey") == 0) {
        const char* key = (const char*)va_arg(args, jstring);
        double val      = va_arg(args, double);
        // Same gap as setBoolForKey above — a volume slider is almost
        // certainly persisted as a float and we couldn't see its value.
        if (key) compatLogFmt("JNI setFloatForKey(%s, %f)", key, val);
        if (key) { StoreLock sl; g_float_store[key] = (float)val; g_ud_dirty = true; }
        return;
    }
    if (strcmp(e->name, "flush") == 0) {
        jniUserDefaultsSave();
        return;
    }
    if (strcmp(e->name, "splashScreenHasCompleted") == 0) {
        compatLog("JNI splashScreenHasCompleted — hiding branding overlay");
        compatLog("JNI splash callback received");
        return;
    }
    if (strcmp(e->name, "debugStringOnAndroid") == 0) {
        const char* msg = (const char*)va_arg(args, jstring);
        // Exact-match dedup (logOnce) doesn't help here: many of these embed
        // a continuously-changing value ("Pedals down = 0.083333", a new
        // number practically every frame during driving), so every call
        // looked "new" and triggered a real SD-card fflush via the normal
        // compatLog path — a steady stream of disk writes throughout actual
        // gameplay, not just loading. That's a much bigger stutter source
        // than anything overlay-related. Time-throttle instead: at most
        // 2/sec regardless of content, which is still plenty to see what
        // the game's doing without flushing every single frame.
        static uint64_t s_lastDebugTick = 0;
        uint64_t nowTick = armGetSystemTick();
        uint64_t elapsedMs = (nowTick - s_lastDebugTick) * 1000 / armGetSystemTickFreq();
        if (elapsedMs >= 500) {
            compatLogFmt("game debug: %s", msg ? msg : "null");
            s_lastDebugTick = nowTick;
        }
        return;
    }
    // trackPage(pageName) fires as the game enters a new screen. An earlier
    // iap-guard here injected synthetic BACK presses on any IAP-looking page
    // name, trying to dodge the Shop crash — removed once the crash was
    // actually root-caused: the Shop screen builder calls trackPage at its
    // top and dereferences the empty shop-item vector in the SAME call
    // stack, microseconds later, so no injected key press could ever arrive
    // in time (proven by two hardware runs crashing identically with the
    // guard active). The real fix is getMarketVariation above, which stops
    // the item vector from being empty in the first place.
    if (strcmp(e->name, "trackPage") == 0) {
        const char* page = (const char*)va_arg(args, jstring);
        compatLogFmt("JNI trackPage(%s)", page ? page : "null");
        compatLog("JNI activity callback received");
        return;
    }

    // fetchCountryCode: on Android this is an async Java web request whose
    // result comes back via the native returnCountryCode(jstring) — without a
    // reply the post-EULA flow spins forever. Answer immediately with "US"
    // (also keeps the game on the non-GDPR consent path).
    if (strcmp(e->name, "fetchCountryCode") == 0) {
        typedef void (*RetCC_fn)(JNIEnv*, jobject, jstring);
        RetCC_fn f = (RetCC_fn)compatFindGameSym(
            "Java_com_fingersoft_game_MainActivity_returnCountryCode");
        compatLogFmt("JNI fetchCountryCode → returnCountryCode(\"US\") cb=%p", (void*)f);
        if (f) f((JNIEnv*)g_jni_outer, nullptr, (jstring)"US");
        return;
    }

    // ── SimpleAudioEngine (Cocos2dxSound / Cocos2dxMusic) → audio.cpp ──
    // Note: jboolean promotes to int and jfloat to double in va_lists.
    if (strcmp(e->name, "playBackgroundMusic") == 0) {
        const char* p = (const char*)va_arg(args, jstring);
        int loop      = va_arg(args, int);
        compatAudioPlayMusic(p, loop != 0);
        return;
    }
    if (strcmp(e->name, "preloadBackgroundMusic") == 0) {
        compatAudioPreloadMusic((const char*)va_arg(args, jstring));
        return;
    }
    // enterInGame(): HCR fires this at the start of a stage, right before the
    // vehicle drops onto the map. During that drop-in it revs the looping engine
    // sound through a setEffectRate (pitch) sweep SDL_mixer can't do, so it plays
    // as a loud broken drone. Silence effects across the drop-in; the engine's
    // per-frame setEffectVolume restores real audio the instant the window ends.
    if (strcmp(e->name, "enterInGame") == 0) {
        compatLog("JNI enterInGame() → muting effects through the drop-in");
        compatAudioMuteEffectsFor(2500);
        return;
    }
    if (strcmp(e->name, "stopBackgroundMusic") == 0)    { compatAudioStopMusic(); return; }
    if (strcmp(e->name, "pauseBackgroundMusic") == 0)   { compatAudioPauseMusic(); return; }
    if (strcmp(e->name, "resumeBackgroundMusic") == 0)  { compatAudioResumeMusic(); return; }
    if (strcmp(e->name, "rewindBackgroundMusic") == 0)  { compatAudioRewindMusic(); return; }
    if (strcmp(e->name, "setBackgroundMusicVolume") == 0) {
        float v = (float)va_arg(args, double);
        compatLogFmt("JNI setBackgroundMusicVolume(%f)", v);
        compatAudioSetMusicVolume(v);
        return;
    }
    if (strcmp(e->name, "preloadEffect") == 0) {
        compatAudioPreloadEffect((const char*)va_arg(args, jstring));
        return;
    }
    if (strcmp(e->name, "unloadEffect") == 0) {
        compatAudioUnloadEffect((const char*)va_arg(args, jstring));
        return;
    }
    if (strcmp(e->name, "setEffectsVolume") == 0) {
        float v = (float)va_arg(args, double);
        compatLogFmt("JNI setEffectsVolume(%f)", v);
        compatAudioSetEffectsVolume(v);
        return;
    }
    if (strcmp(e->name, "stopEffect") == 0)      { compatAudioStopEffect(va_arg(args, int)); return; }
    if (strcmp(e->name, "pauseEffect") == 0)     { compatAudioPauseEffect(va_arg(args, int)); return; }
    if (strcmp(e->name, "resumeEffect") == 0)    { compatAudioResumeEffect(va_arg(args, int)); return; }
    // setEffectVolume(id, vol) — per-channel volume for a SPECIFIC playing
    // effect (distinct from the global setEffectsVolume above). HCR calls this
    // continuously to ramp the looping engine sound with RPM and to fade/mute
    // it on crash or pause. This was falling through to the generic no-op
    // logger, so the engine sound never changed volume or stopped — reported
    // as "engine noise constantly playing even after dying / in menus".
    if (strcmp(e->name, "setEffectVolume") == 0) {
        int id     = va_arg(args, int);
        double vol = va_arg(args, double);
        // Called continuously (RPM ramp) — same changing-value dedup problem
        // as debugStringOnAndroid above, so throttle logging, not the actual
        // volume call (that must still apply every time).
        static uint64_t s_lastTick = 0;
        uint64_t now = armGetSystemTick();
        uint64_t elapsedMs = (now - s_lastTick) * 1000 / armGetSystemTickFreq();
        if (elapsedMs >= 500) {
            compatLogFmt("JNI setEffectVolume(id=%d, vol=%f)", id, vol);
            s_lastTick = now;
        }
        compatAudioSetEffectVolume(id, (float)vol);
        return;
    }
    // setEffectRate(id, rate) — playback-rate/pitch change for a specific
    // effect (engine pitch rising with RPM). Not implemented: SDL_mixer's
    // Mix_Chunk playback rate isn't adjustable per-channel without a custom
    // resampling engine bypassing SDL_mixer's mixer entirely. No-op for now
    // (silent — this one is expected/logged in README, not a bug to chase).
    // setEffectRate(id, rate) — the game's playback-rate (pitch) control.
    //
    // Both arguments used to be read and thrown away. SDL_mixer cannot change
    // playback rate, so that was defensible as far as *doing* anything goes —
    // but the rate is also the only reliable signal for when the sound being
    // played bears no resemblance to the sound intended, which is what makes
    // the stage-start engine sweep come out as a loud drone. Passing it through
    // lets the mixer pull the channel down for exactly as long as the rate is
    // wrong, instead of muting on a 2.5s timer that has to guess.
    if (strcmp(e->name, "setEffectRate") == 0) {
        int   id   = va_arg(args, int);
        float rate = (float)va_arg(args, double);
        compatAudioSetEffectRate(id, rate);
        return;
    }
    if (strcmp(e->name, "stopAllEffects") == 0)  { compatAudioStopAllEffects(); return; }
    if (strcmp(e->name, "pauseAllEffects") == 0) { compatAudioPauseAllEffects(); return; }
    if (strcmp(e->name, "resumeAllEffects") == 0){ compatAudioResumeAllEffects(); return; }
    if (strcmp(e->name, "end") == 0) { compatAudioStopMusic(); compatAudioStopAllEffects(); return; }

    if (logOnce("VoidV", e->name, e->sig))
        compatLogFmt("JNI CallStaticVoidMethodV: %s %s", e->name, e->sig);
}
static void s_CallStaticVoidMethod(JNIEnv* env, jclass cls, jmethodID mid, ...) {
    va_list a; va_start(a, mid);
    s_CallStaticVoidMethodV(env, cls, mid, a);
    va_end(a);
}

// JNI A-variants carry a const jvalue[] built by the caller. The V handlers read
// C varargs, so bridge by re-invoking the variadic wrapper with unpacked values —
// never pass the jvalue pointer itself through the variadic call (the wrapper
// would read the array address as the first Java argument). Methods that take no
// arguments are relayed without extra varargs; the V handler only va_arg-reads
// for the names routed below, so the fallback stays memory-safe for them.
static void s_CallStaticVoidMethodA(JNIEnv* env,jclass cls,jmethodID mid,const jvalue* args){
    auto e=methodEntry(mid);
    if(!e || !args){s_CallStaticVoidMethod(env,cls,mid);return;}
    const char* n=e->name;
    if(cls==&adjustClass && (!strcmp(n,"onCreate") || !strcmp(n,"trackEvent")))
        return s_CallStaticVoidMethod(env,cls,mid,args[0].l);
    if(!strcmp(n,"load") || !strcmp(n,"preloadBackgroundMusic") || !strcmp(n,"preloadEffect") ||
       !strcmp(n,"debugStringOnAndroid") || !strcmp(n,"trackPage"))
        s_CallStaticVoidMethod(env,cls,mid,(const char*)args[0].l);
    else if(!strcmp(n,"setIntegerForKey"))
        s_CallStaticVoidMethod(env,cls,mid,(const char*)args[0].l,(jint)args[1].i);
    else if(!strcmp(n,"setBoolForKey"))
        s_CallStaticVoidMethod(env,cls,mid,(const char*)args[0].l,(jint)(args[1].z!=0));
    else if(!strcmp(n,"setStringForKey"))
        s_CallStaticVoidMethod(env,cls,mid,(const char*)args[0].l,(const char*)args[1].l);
    else if(!strcmp(n,"setFloatForKey"))
        s_CallStaticVoidMethod(env,cls,mid,(const char*)args[0].l,(double)args[1].f);
    else if(!strcmp(n,"setDoubleForKey"))
        s_CallStaticVoidMethod(env,cls,mid,(const char*)args[0].l,(double)args[1].d);
    else if(!strcmp(n,"setBackgroundMusicVolume") || !strcmp(n,"setEffectsVolume"))
        s_CallStaticVoidMethod(env,cls,mid,(double)args[0].f);
    else if(!strcmp(n,"setEffectVolume") || !strcmp(n,"setEffectRate"))
        s_CallStaticVoidMethod(env,cls,mid,(jint)args[0].i,(double)args[1].f);
    else if(!strcmp(n,"playBackgroundMusic"))
        s_CallStaticVoidMethod(env,cls,mid,(const char*)args[0].l,(jint)(args[1].z!=0));
    else
        s_CallStaticVoidMethod(env,cls,mid);
}
static jobject s_CallStaticObjectMethodV(JNIEnv*, jclass cls, jmethodID mid, va_list args) {
    if(cls==&uriClass)return urijni::variadic(methodEntry(mid),args);
    if(cls==&billClient && !strcmp(eventMethod(mid),"newBuilder"))return makeBuilder(va_arg(args,jobject));
    if(cls==&httpClass){
        auto op=methodEntry(mid);
        if(!op || strcmp(op->name,"downloadFile") || !compatible(downloadSig,op->sig))return nullptr;
        auto url=va_arg(args,jobject);auto dest=va_arg(args,jobject);
        (void)va_arg(args,int);
        return octoStart((const char*)url,(const char*)dest,va_arg(args,jobject));
    }
    MethodEntry* e = methodEntry(mid);
    if (!e) { compatLog("JNI CallStaticObjectMethodV"); return (jobject)""; }

    if(cls==&motionClass && !strcmp(e->name,"obtain") &&
       !strcmp(e->sig,"(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;"))
        return obtainMotion(va_arg(args,jobject));
    if(cls==&zoneClass && !strcmp(e->name,"getDefault") && !strcmp(e->sig,"()Ljava/util/TimeZone;"))
        return &zoneObject;
    if(cls==&localeClass && !strcmp(e->name,"getDefault") && !strcmp(e->sig,"()Ljava/util/Locale;"))
        return &localeObject;
    if(cls==&reflectionHelperClass && !strcmp(e->name,"getMethodID")){
        auto owner=va_arg(args,jclass);auto n=va_arg(args,const char*);auto sig=va_arg(args,const char*);
        return reflectMember(owner,n,sig,va_arg(args,int)!=0);
    }
    if(cls==&reflectionHelperClass && !strcmp(e->name,"getConstructorID")){
        auto owner=va_arg(args,jclass);return reflectMember(owner,"<init>",va_arg(args,const char*),false);
    }
    if(cls==&reflectionHelperClass && !strcmp(e->name,"newProxyInstance")){
        jlong handle=va_arg(args,jlong);auto owner=va_arg(args,jclass);
        if(!handle)return nullptr;
        if(owner==&billUpdates || owner==&billState){
            if((uint64_t)handle>UINT32_MAX)return nullptr;
            auto proxy=jmake(owner==&billState?JCls::BillingState:JCls::BillingUpdates);
            jget(proxy)->proxyHandle=handle;
            return proxy;
        }
        if(owner==&attestClass || owner==&listenerBase){
            auto obj=jmake(JCls::AttestProxy);
            jget(obj)->proxyHandle=handle;
            compatLog("LILIUM listener created");
            return obj;
        }
        if(owner!=&focusClass)return nullptr;
        auto obj=jmake(JCls::FocusListener);jget(obj)->proxyHandle=handle;return obj;
    }
    if(cls==&environmentClass && !strcmp(e->name,"getExternalStorageDirectory"))return jmake(JCls::File,dataDir());
    if(cls==&reflectionHelperClass && !strcmp(e->name,"getFieldID")){
        auto owner=va_arg(args,jclass);
        auto name=va_arg(args,const char*);
        auto sig=va_arg(args,const char*);
        return reflectField(owner,name,sig,va_arg(args,int)!=0);
    }
    if(cls==&reflectionHelperClass && !strcmp(e->name,"getFieldSignature")){
        auto field=asField(va_arg(args,jobject));return field?jdup(field->sig):nullptr;
    }
    if(cls==&packClass && !strcmp(e->name,"init") &&
       !strcmp(e->sig,"(Landroid/content/Context;)Lcom/unity3d/player/AssetPackManagerWrapper;")){
        return va_arg(args,jobject)?&packManager:nullptr;
    }
    if(cls==&environmentClass && !strcmp(e->name,"getExternalStorageState") &&
       !strcmp(e->sig,"()Ljava/lang/String;"))return (jobject)storageMounted; // Validated SD is the content root.

    if (strcmp(e->name, "getStringForKey") == 0) {
        const char* key    = (const char*)va_arg(args, jstring);
        const char* defval = (const char*)va_arg(args, jstring);
        if (key) {
            StoreLock sl;
            auto it = g_str_store.find(key);
            if (it != g_str_store.end()) return (jobject)it->second.c_str();
        }
        return (jobject)(defval ? defval : "");
    }
    if (strcmp(e->name, "retrieveDefaultsString") == 0) {
        const char* key = (const char*)va_arg(args, jstring);
        if (key) {
            StoreLock sl;
            auto it = g_str_store.find(key);
            if (it != g_str_store.end()) return (jobject)it->second.c_str();
        }
        return (jobject)"";
    }
    if (strcmp(e->name, "aesDecrypt") == 0 || strcmp(e->name, "aesEncrypt") == 0) {
        const char* data = (const char*)va_arg(args, jstring);
        // Return input unchanged — identity cipher so round-trips are consistent
        return (jobject)(data ? data : "");
    }
    // (key, defaultValue) -> String lookups with no backend behind them. Firebase
    // Remote Config's documented offline behaviour is to hand back the in-app
    // default, so returning "" (the old fall-through) silently emptied every
    // config-driven list — HCR's SkinProvider map ends up with no skins, and its
    // unchecked `lookup("jeep")` then returns null and faults the shop.
    if (strcmp(e->name, "getFirebaseRemoteConfigString") == 0 ||
        strcmp(e->name, "getSettingString") == 0) {
        const char* key    = (const char*)va_arg(args, jstring);
        const char* defval = (const char*)va_arg(args, jstring);
        if (logOnce("ObjVDef", e->name, key ? key : "?"))
            compatLogFmt("JNI %s(%s) → caller default \"%s\"", e->name,
                         key ? key : "?", defval ? defval : "");
        return (jobject)(defval ? defval : "");
    }
    // The game concatenates this onto its save/config paths; "" produced the
    // empty-path fopen failures and libxml2's "failed to load external entity".
    // Android's getFilesDir() has no trailing separator — callers add their own.
    if (strcmp(e->name, "getFilesDirectory") == 0) {
        static std::string files_dir;   // filled once; callers keep the c_str()
        if (files_dir.empty()) {
            files_dir = dataDir();
            compatLogFmt("JNI getFilesDirectory() → %s", files_dir.c_str());
        }
        return (jobject)files_dir.c_str();
    }
    if (strcmp(e->name, "getDeviceLanguage") == 0 ||
        strcmp(e->name, "getCurrentLanguage") == 0) {
        return (jobject)"en";
    }
    if (strcmp(e->name, "getAndroidVersion") == 0) {
        return (jobject)"9";
    }
    if (logOnce("ObjV", e->name, e->sig))
        compatLogFmt("JNI CallStaticObjectMethodV: %s %s → \"\"", e->name, e->sig);
    return (jobject)"";
}
static jobject s_CallStaticObjectMethod(JNIEnv* env, jclass cls, jmethodID mid, ...) {
    va_list a; va_start(a, mid);
    jobject r = s_CallStaticObjectMethodV(env, cls, mid, a);
    va_end(a);
    return r;
}

static jobject s_CallStaticObjectMethodA(JNIEnv* env,jclass cls,jmethodID mid,const jvalue* args){
    if(cls==&uriClass)return urijni::array(methodEntry(mid),args);
    if(cls==&billClient && !strcmp(eventMethod(mid),"newBuilder"))return makeBuilder((args?args[0].l:nullptr));
    if(cls==&httpClass){
        auto op=methodEntry(mid);
        if(!op || strcmp(op->name,"downloadFile") || !compatible(downloadSig,op->sig))return nullptr;
        return args?octoStart((const char*)args[0].l,(const char*)args[1].l,args[3].l):nullptr;
    }
    auto e=methodEntry(mid);
    if(cls==&motionClass && e && !strcmp(e->name,"obtain") &&
       !strcmp(e->sig,"(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;"))
        return args?obtainMotion(args[0].l):nullptr;
    if(cls==&reflectionHelperClass && e && args){
        if(!strcmp(e->name,"getConstructorID"))
            return s_CallStaticObjectMethod(env,cls,mid,args[0].l,args[1].l);
        if(!strcmp(e->name,"newProxyInstance"))
            return s_CallStaticObjectMethod(env,cls,mid,args[0].j,args[1].l);
        if(!strcmp(e->name,"getFieldID") || !strcmp(e->name,"getMethodID"))
            return s_CallStaticObjectMethod(env,cls,mid,args[0].l,args[1].l,args[2].l,(int)args[3].z);
        if(!strcmp(e->name,"getFieldSignature"))
            return s_CallStaticObjectMethod(env,cls,mid,args[0].l);
    }
    return s_CallStaticObjectMethod(env,cls,mid);
}

// Fields (get/set)
static jobject  s_GetObjField(JNIEnv*, jobject recv, jfieldID fid) {
    // Unity reads ApplicationInfo.metaData (a Bundle of manifest <meta-data>).
    // Hand back a real empty Bundle so its getString/containsKey calls resolve
    // to sane empties and Unity proceeds with defaults, instead of a null it
    // stalls/NPEs on. Field name comes from the GetFieldID entry above.
    if (g_unity_mode && (void*)fid != DUMMY_FIELD && fid) {
        const char* fname = ((MethodEntry*)fid)->name;
        if(auto r=jget(recv);r && r->transfer){
            auto x=r->transfer->read();
            const char* text=!strcmp(fname,"md5") && *x.md5?x.md5:!strcmp(fname,"errorMessage")?x.error:!strcmp(fname,"errorCode")?x.code:nullptr;
            return text?jdup(text):nullptr;
        }
        if (!strcmp(fname,"versionName")){
            auto self=jget(recv);
            return self && self->cls==JCls::PackageInfo ? (jobject)"3.7.1" : nullptr;
        }
        if (!strcmp(fname, "metaData")) return jmake(JCls::Bundle);
        if (!strcmp(fname,"sourceDir") || !strcmp(fname,"publicSourceDir"))return (jobject)jdup(bunker::path("sdmc:/rein-nx/content/base.apk"));
        if (!strcmp(fname,"nativeLibraryDir"))return (jobject)jdup("sdmc:/rein-nx/content/lib");
        if (!strcmp(fname,"dataDir"))return (jobject)jdup(dataDir().c_str());
    }
    return nullptr;
}
static jboolean s_GetBoolField(JNIEnv*, jobject recv, jfieldID fid){
    if(!fid || fid==DUMMY_FIELD)return JNI_FALSE;
    if(auto r=jget(recv);r && r->transfer){
        auto name=((MethodEntry*)fid)->name;
        if(!strcmp(name,"isComplete"))return octoComplete(*r->transfer);
        if(!strcmp(name,"isIoError"))return r->transfer->read().ioError;
    }
    return JNI_FALSE;
}
static jbyte    s_GetByteField(JNIEnv*, jobject, jfieldID){ return 0; }
static jchar    s_GetCharField(JNIEnv*, jobject, jfieldID){ return 0; }
static jshort   s_GetShortField(JNIEnv*, jobject, jfieldID){ return 0; }
static jint s_GetIntField(JNIEnv*,jobject recv,jfieldID fid) {
    if(fid && fid!=DUMMY_FIELD)if(auto r=jget(recv);r && r->transfer){
        auto key=((MethodEntry*)fid)->name;
        if(!strcmp(key,"contentLength"))return r->transfer->read().length;
        if(!strcmp(key,"writtenLength"))return r->transfer->read().written;
        if(!strcmp(key,"statusCode"))return r->transfer->read().status;
    }
    if(!g_unity_mode || !fid || fid==DUMMY_FIELD)return 0;
    auto self=jget(recv);
    const char* name=((MethodEntry*)fid)->name;
    if(self && self->cls==JCls::Metrics){
        if(!strcmp(name,"widthPixels"))return self->metricWidth;
        if(!strcmp(name,"heightPixels"))return self->metricHeight;
        if(!strcmp(name,"densityDpi"))return 320;
    }
    return self && self->cls==JCls::PackageInfo && !strcmp(name,"versionCode") ? 152 : 0;
}
static jlong    s_GetLongField(JNIEnv*, jobject, jfieldID){ return 0LL; }
static jfloat s_GetFloatField(JNIEnv*,jobject recv,jfieldID fid){
    auto obj=jget(recv);
    if(obj && obj->cls==JCls::Metrics && fid && fid!=DUMMY_FIELD){
        const char* name=((MethodEntry*)fid)->name;
        if(!strcmp(name,"density") || !strcmp(name,"scaledDensity"))return 2.f;
    }
    return 0.f;
}
static jdouble  s_GetDoubleField(JNIEnv*, jobject, jfieldID){ return 0.0; }
static void     s_SetField(JNIEnv*, jobject, jfieldID, ...) {}

static jobject s_GetStaticObjField(JNIEnv*,jclass cls,jfieldID fid){
    if(cls==&unityClass && fid==&currentActivityField)return nxActivityObject();
    if(g_unity_mode && fid && fid!=DUMMY_FIELD){
        const auto* field=static_cast<MethodEntry*>(fid);
        if(!strcmp(field->name,"AUDIO_SERVICE"))return (jobject)"audio";
        if(cls==&audioClass && !strcmp(field->name,"PROPERTY_OUTPUT_SAMPLE_RATE"))return (jobject)"android.media.property.OUTPUT_SAMPLE_RATE";
        if(cls==&audioClass && !strcmp(field->name,"PROPERTY_OUTPUT_FRAMES_PER_BUFFER"))return (jobject)"android.media.property.OUTPUT_FRAMES_PER_BUFFER";
        if(!strcmp(field->name,"DISPLAY_SERVICE"))return (jobject)"display";
        if(!strcmp(field->name,"WINDOW_SERVICE"))return (jobject)"window";
    }
    if(cls==&buildClass && fid && fid!=DUMMY_FIELD){
        auto* field=static_cast<MethodEntry*>(fid);
        if(!strcmp(field->sig,"Ljava/lang/String;")){
            // Android Build uses "unknown" for missing string properties.
            const char* value=nullptr;
            if(!strcmp(field->name,"MANUFACTURER") || !strcmp(field->name,"BRAND"))value="Nintendo";
            else if(!strcmp(field->name,"MODEL"))value="Nintendo Switch";
            else if(!strcmp(field->name,"HARDWARE"))value="tegra";
            else if(!strcmp(field->name,"DEVICE") || !strcmp(field->name,"PRODUCT") ||
                    !strcmp(field->name,"BOARD") || !strcmp(field->name,"FINGERPRINT"))value="unknown";
            if(value){compatLogFmt("JNI Build.%s = %s",field->name,value);return jdup(value);}
        }
    }
    if(cls==&environmentClass && fid && fid!=DUMMY_FIELD && !strcmp(((MethodEntry*)fid)->name,"MEDIA_MOUNTED"))return (jobject)storageMounted;
    return nullptr;
}
static jint s_GetStaticIntField(JNIEnv*,jclass cls,jfieldID fid){
    if(cls==&audioClass && fid && fid!=DUMMY_FIELD){
        const auto n=((MethodEntry*)fid)->name;
        if(!strcmp(n,"STREAM_MUSIC"))return 3;
        if(!strcmp(n,"AUDIOFOCUS_GAIN") || !strcmp(n,"AUDIOFOCUS_REQUEST_GRANTED"))return 1;
    }
    if(cls==&versionClass && fid && fid!=DUMMY_FIELD && !strcmp(((MethodEntry*)fid)->name,"SDK_INT"))return compatGet()->activity.sdkVersion;
    return 0;
}
static jlong    s_GetStaticLongField(JNIEnv*, jclass, jfieldID) { return 0LL; }
static void     s_SetStaticField(JNIEnv*, jclass, jfieldID, ...) {}

// Strings
static jstring s_NewStringUTF(JNIEnv*,const char* str){
    // Unity creates the dialog title and message before dispatching to Java.
    // On Horizon the UI Runnable may never run, so retain the text at creation.
    static thread_local bool messageNext=false;
    if(g_unity_mode && str){
        if(messageNext){compatLogFmt("ANDROID DIALOG message=%s",str);messageNext=false;}
        if(!strcmp(str,"Error") || !strcmp(str,"Warning")){messageNext=true;compatLogFmt("ANDROID DIALOG title=%s",str);}
    }
    return jdup(str);
}
static jsize   s_GetStringUTFLength(JNIEnv*, jstring s) {
    return s ? (jsize)strlen((const char*)s) : 0;
}
static const char* s_GetStringUTFChars(JNIEnv*, jstring s, jboolean* cp) {
    if (cp) *cp = JNI_TRUE;
    // ART returns a malloc'd copy, and sloppy game code free()s it directly
    // instead of calling ReleaseStringUTFChars — that only survives if the
    // pointer really is heap. Returning the jstring (often a string literal
    // in OUR rodata) made such a free() corrupt the allocator (_free_r write
    // fault into the module's RX segment, build 60 log).
    const char* src = s ? (const char*)s : "";
    size_t n = strlen(src) + 1;
    char* c = (char*)malloc(n);
    if (c) memcpy(c, src, n);
    return c;
}
static void    s_ReleaseStringUTFChars(JNIEnv*, jstring, const char* c) { free((void*)c); }
static jstring s_NewString(JNIEnv*,const jchar* units,jsize n){
    if(n<0 || (!units && n))return nullptr;
    return jdup(jnitext::encode(units,n).c_str());
}
static jsize s_GetStringLength(JNIEnv*,jstring s){return jnitext::decode((const char*)s).size();}
static const jchar* s_GetStringChars(JNIEnv*,jstring s,jboolean* copy){
    if(copy)*copy=JNI_TRUE;
    if(!s)return nullptr;
    auto units=jnitext::decode((const char*)s);units.push_back(0);
    auto* data=(jchar*)malloc(units.size()*sizeof(jchar));
    if(data)memcpy(data,units.data(),units.size()*sizeof(jchar));
    return data;
}
static void s_ReleaseStringChars(JNIEnv*,jstring,const jchar* data){free((void*)data);}
static bool stringRange(jsize start,jsize n,size_t size){
    if(start>=0 && n>=0 && size_t(start)<=size && size_t(n)<=size-size_t(start))return true;
    pendingException=&throwableMarker;return false;
}
static void s_GetStringRegion(JNIEnv*,jstring s,jsize start,jsize n,jchar* out){
    auto units=jnitext::decode((const char*)s);
    if(stringRange(start,n,units.size()) && n && out)memcpy(out,units.data()+start,n*sizeof(jchar));
}
static void s_GetStringUTFRegion(JNIEnv*,jstring s,jsize start,jsize n,char* out){
    auto units=jnitext::decode((const char*)s);
    if(stringRange(start,n,units.size()) && n && out){auto text=jnitext::encode(units.data()+start,n);memcpy(out,text.data(),text.size());}
}
static const jchar* s_GetStringCritical(JNIEnv* e,jstring s,jboolean* cp){return s_GetStringChars(e,s,cp);}
static void s_ReleaseStringCritical(JNIEnv* e,jstring s,const jchar* data){s_ReleaseStringChars(e,s,data);}

// Arrays — blob layout is [jint len][payload]; len counts ELEMENTS.
static jsize s_GetArrayLength(JNIEnv*, jarray a) { return a ? *(jint*)a : 0; }
static jbyteArray s_NewByteArray(JNIEnv*, jsize len) {
    uint8_t* p = (uint8_t*)calloc(1, 4 + (size_t)(len > 0 ? len : 0));
    if (p && len > 0) *(jint*)p = len;
    return p;
}
static jobjectArray s_NewObjectArray(JNIEnv*,jsize n,jclass,jobject initial){return objectArray(n,initial);}
static jobject s_GetObjectArrayElement(JNIEnv* env,jobjectArray array,jsize i){
    auto* a=static_cast<ObjectArray*>(array);
    if(!a || i<0 || i>=a->count){pendingException=&throwableMarker;return nullptr;}
    return s_NewLocalRef(env,a->items[i]);
}
static void s_SetObjectArrayElement(JNIEnv*,jobjectArray array,jsize i,jobject value){
    auto* a=static_cast<ObjectArray*>(array);
    if(!a || i<0 || i>=a->count){pendingException=&throwableMarker;return;}
    stringRef(value,true,1);stringRef(a->items[i],true,-1);a->items[i]=value;
}
static jbooleanArray s_NewBoolArray(JNIEnv*, jsize l)  { return (jbooleanArray)s_NewByteArray(nullptr, l); }
static jcharArray    s_NewCharArray(JNIEnv*, jsize l)  { return (jcharArray)s_NewByteArray(nullptr, l*2); }
static jshortArray   s_NewShortArray(JNIEnv*, jsize l) { return (jshortArray)s_NewByteArray(nullptr, l*2); }
static jintArray     s_NewIntArray(JNIEnv*, jsize l)   { return (jintArray)s_NewByteArray(nullptr, l*4); }
static jlongArray    s_NewLongArray(JNIEnv*, jsize l)  { return (jlongArray)s_NewByteArray(nullptr, l*8); }
static jfloatArray   s_NewFloatArray(JNIEnv*, jsize l) { return (jfloatArray)s_NewByteArray(nullptr, l*4); }
static jdoubleArray  s_NewDoubleArray(JNIEnv*, jsize l){ return (jdoubleArray)s_NewByteArray(nullptr, l*8); }

static jbyte*    s_GetByteElements(JNIEnv*, jbyteArray a, jboolean* cp) {
    if (cp) *cp = JNI_FALSE;
    return a ? (jbyte*)((uint8_t*)a + 4) : nullptr;
}
static void* s_GetElements(JNIEnv*, jarray a, jboolean* cp) {
    if (cp) *cp = JNI_FALSE;
    return a ? (uint8_t*)a + 4 : nullptr;
}
static void  s_ReleaseElements(JNIEnv*, jarray, void*, jint) {}
static void  s_GetByteRegion(JNIEnv*, jbyteArray a, jsize st, jsize l, jbyte* buf) {
    if (a && buf) memcpy(buf, (uint8_t*)a + 4 + st, (size_t)l);
}
static void  s_SetByteRegion(JNIEnv*, jbyteArray a, jsize st, jsize l, const jbyte* buf) {
    if (a && buf) memcpy((uint8_t*)a + 4 + st, buf, (size_t)l);
}
// Typed regions: the JNIEnv table has one slot per element type, so bake the
// element size into each function (cocos2d-x touch dispatch uses Int/Float).
template <size_t ES>
static void s_GetRegionT(JNIEnv*, jarray a, jsize st, jsize l, void* buf) {
    if (a && buf && l > 0) memcpy(buf, (uint8_t*)a + 4 + (size_t)st * ES, (size_t)l * ES);
}
template <size_t ES>
static void s_SetRegionT(JNIEnv*, jarray a, jsize st, jsize l, const void* buf) {
    if (a && buf && l > 0) memcpy((uint8_t*)a + 4 + (size_t)st * ES, buf, (size_t)l * ES);
}

static void* s_GetPrimArrayCritical(JNIEnv*, jarray a, jboolean* cp) {
    if (cp) *cp = JNI_FALSE;
    return a ? (uint8_t*)a + 4 : nullptr;
}
static void  s_ReleasePrimArrayCritical(JNIEnv*, jarray, void*, jint) {}

// Misc
static jint s_RegisterNatives(JNIEnv*, jclass cls, const JNINativeMethod* m, jint n) {
    for (jint i = 0; i < n; i++) {
        compatLogFmt("JNI RegisterNative %s %s @%p", m[i].name, m[i].signature, m[i].fnPtr);
        g_native_methods.push_back(m[i]);
        if(cls==&nativeLoaderClass && m[i].name && m[i].signature &&
           !strcmp(m[i].name,"load") && !strcmp(m[i].signature,"(Ljava/lang/String;)Z"))
            loadPlayer=reinterpret_cast<NativeLoaderFn>(m[i].fnPtr);
        if(cls==&unityClass && m[i].name && m[i].signature)unityNatives[{m[i].name,m[i].signature}]=m[i].fnPtr;
    }
    return JNI_OK;
}
static jint s_UnregisterNatives(JNIEnv*, jclass) { return JNI_OK; }

// Look up a RegisterNatives-registered native by method name (Unity/IL2CPP
// register their whole player API this way rather than exporting Java_ symbols,
// so the Unity runtime finds nativeRender/initJni/etc. through here).
void* jniFindRegisteredNative(const char* name) {
    if (!name) return nullptr;
    for (const auto& m : g_native_methods)
        if (m.name && strcmp(m.name, name) == 0) return (void*)m.fnPtr;
    return nullptr;
}

// Enable the Android Java object model (Unity first-frame reflection). Off by
// default so cocos2d-x games keep the original dummy JNI behavior untouched.
void jniSetUnityMode(bool on) { g_unity_mode = on; }
static jint s_MonitorEnter(JNIEnv*, jobject) { return 0; }
static jint s_MonitorExit(JNIEnv*, jobject)  { return 0; }
static jint s_GetJavaVM(JNIEnv*, JavaVM** out) {
    if (out) *out = (JavaVM*)g_vm_outer;
    return JNI_OK;
}
static jboolean s_ExceptionCheck(JNIEnv*) { return pendingException?JNI_TRUE:JNI_FALSE; }
// Unity wraps native memory with NewDirectByteBuffer (audio buffers, native
// runtime handles). Returning null there strands the managed wrapper; back the
// buffer with a tagged object holding the raw pointer.
static jobject s_NewDirectByteBuffer(JNIEnv*, void* address, jlong capacity) {
    if (!address || capacity < 0 || capacity>INT32_MAX) return nullptr;
    auto* o = static_cast<JavaObj*>(jmake(JCls::DirectBuffer));
    o->bufferPtr = address;
    o->bufferCap = capacity;
    static std::atomic<unsigned> logged{0};
    if (logged.fetch_add(1) < 4)
        compatLogFmt("JNI NewDirectByteBuffer ptr=%p cap=%lld", address, (long long)capacity);
    return (jobject)o;
}
static void*    s_GetDirectBufferAddress(JNIEnv*, jobject obj) {
    auto* o = jget(obj);
    return o && o->cls == JCls::DirectBuffer ? o->bufferPtr : nullptr;
}
static jlong    s_GetDirectBufferCapacity(JNIEnv*, jobject obj) {
    auto* o = jget(obj);
    return o && o->cls == JCls::DirectBuffer ? o->bufferCap : -1L;
}
static jweak    s_NewWeakGlobalRef(JNIEnv*, jobject o)       { return o; }
static void     s_DeleteWeakGlobalRef(JNIEnv*, jweak)        {}
static jobjectRefType s_GetObjectRefType(JNIEnv*, jobject)   { return JNILocalRefType; }

// ─── JavaVM stubs ─────────────────────────────────────────────────────────────
static jint vm_DestroyJavaVM(JavaVM*) { return 0; }
static jint vm_AttachCurrentThread(JavaVM*, JNIEnv** e, void*) {
    if (e) *e = (JNIEnv*)g_jni_outer; return JNI_OK;
}
static jint vm_DetachCurrentThread(JavaVM*) { return 0; }
static jint vm_GetEnv(JavaVM*, void** e, jint) {
    if (e) *e = g_jni_outer; return JNI_OK;
}
static jint vm_AttachDaemon(JavaVM*, JNIEnv** e, void*) {
    if (e) *e = (JNIEnv*)g_jni_outer; return JNI_OK;
}

// ─── jniSetup ─────────────────────────────────────────────────────────────────
void jniSetup(CompatLayer* cl) {
    // Reserved slots 0-3 stay null
    g_jni_funcs[4]  = (void*)s_GetVersion;
    g_jni_funcs[5]  = (void*)s_RetObj;       // DefineClass (stub)
    g_jni_funcs[6]  = (void*)s_FindClass;
    g_jni_funcs[7]  = (void*)fromReflectedMethod;       // FromReflectedMethod
    g_jni_funcs[8]  = (void*)fromReflectedField;       // FromReflectedField
    g_jni_funcs[9]  = (void*)toReflectedMethod;       // ToReflectedMethod
    g_jni_funcs[10] = (void*)s_GetSuperclass;
    g_jni_funcs[11] = (void*)s_IsAssignableFrom;
    g_jni_funcs[12] = (void*)s_RetObj;       // ToReflectedField
    g_jni_funcs[13] = (void*)s_Throw;
    g_jni_funcs[14] = (void*)s_ThrowNew;
    g_jni_funcs[15] = (void*)s_ExceptionOccurred;
    g_jni_funcs[16] = (void*)s_ExceptionDescribe;
    g_jni_funcs[17] = (void*)s_ExceptionClear;
    g_jni_funcs[18] = (void*)s_FatalError;
    g_jni_funcs[19] = (void*)s_PushLocalFrame;
    g_jni_funcs[20] = (void*)s_PopLocalFrame;
    g_jni_funcs[21] = (void*)s_NewGlobalRef;
    g_jni_funcs[22] = (void*)s_DeleteGlobalRef;
    g_jni_funcs[23] = (void*)s_DeleteLocalRef;
    g_jni_funcs[24] = (void*)s_IsSameObject;
    g_jni_funcs[25] = (void*)s_NewLocalRef;
    g_jni_funcs[26] = (void*)s_EnsureLocalCapacity;
    g_jni_funcs[27] = (void*)s_AllocObject;
    g_jni_funcs[28] = (void*)s_NewObject;     // NewObject (varargs)
    g_jni_funcs[29] = (void*)s_NewObjectV;
    g_jni_funcs[30] = (void*)s_NewObjectA;
    g_jni_funcs[31] = (void*)s_GetObjectClass;
    g_jni_funcs[32] = (void*)s_IsInstanceOf;
    g_jni_funcs[33] = (void*)s_GetMethodID;
    // CallObjectMethod 34-36
    g_jni_funcs[34] = (void*)s_CallObjectMethod;
    g_jni_funcs[35] = (void*)s_CallObjectMethodV;
    g_jni_funcs[36] = (void*)s_CallObjectMethodA;
    // CallBooleanMethod 37-39
    g_jni_funcs[37] = (void*)s_CallBoolMethod;
    g_jni_funcs[38] = (void*)s_CallBoolMethodV;
    g_jni_funcs[39] = (void*)s_CallBoolMethodA;
    // CallByte/Char/ShortMethod 40-48
    for (int i = 40; i <= 48; i++) g_jni_funcs[i] = (void*)s_RetInt;
    // CallIntMethod 49-51
    g_jni_funcs[49] = (void*)eventInt;
    g_jni_funcs[50] = (void*)eventIntV;
    g_jni_funcs[51] = (void*)eventIntA;
    // CallLongMethod 52-54
    g_jni_funcs[52] = (void*)eventLong;
    g_jni_funcs[53] = (void*)eventLongV;
    g_jni_funcs[54] = (void*)eventLongA;
    // CallFloat 55-57
    g_jni_funcs[55] = (void*)eventFloat;
    g_jni_funcs[56] = (void*)eventFloatV;
    g_jni_funcs[57] = (void*)eventFloatA;
    // CallDouble 58-60
    g_jni_funcs[58] = (void*)s_RetDouble;
    g_jni_funcs[59] = (void*)s_RetDoubleV;
    g_jni_funcs[60] = (void*)s_RetDoubleA;
    // CallVoidMethod 61-63
    g_jni_funcs[61] = (void*)s_CallVoidMethod;
    g_jni_funcs[62] = (void*)s_CallVoidMethodV;
    g_jni_funcs[63] = (void*)s_CallVoidMethodA;
    // Nonvirtual 64-93 (all void stubs)
    for (int i = 64; i <= 93; i++) g_jni_funcs[i] = (void*)s_RetVoid;
    // GetFieldID, Get/SetXxxField 94-112
    g_jni_funcs[94]  = (void*)s_GetFieldID;
    g_jni_funcs[95]  = (void*)s_GetObjField;
    g_jni_funcs[96]  = (void*)s_GetBoolField;
    g_jni_funcs[97]  = (void*)s_GetByteField;
    g_jni_funcs[98]  = (void*)s_GetCharField;
    g_jni_funcs[99]  = (void*)s_GetShortField;
    g_jni_funcs[100] = (void*)s_GetIntField;
    g_jni_funcs[101] = (void*)s_GetLongField;
    g_jni_funcs[102] = (void*)s_GetFloatField;
    g_jni_funcs[103] = (void*)s_GetDoubleField;
    for (int i = 104; i <= 112; i++) g_jni_funcs[i] = (void*)s_SetField;
    // GetStaticMethodID 113
    g_jni_funcs[113] = (void*)s_GetStaticMethodID;
    // CallStaticXxxMethod 114-143
    g_jni_funcs[114] = (void*)s_CallStaticObjectMethod;
    g_jni_funcs[115] = (void*)s_CallStaticObjectMethodV;
    g_jni_funcs[116] = (void*)s_CallStaticObjectMethodA;  // A variant
    g_jni_funcs[117] = (void*)s_CallStaticBoolMethod;
    g_jni_funcs[118] = (void*)s_CallStaticBoolMethodV;
    g_jni_funcs[119] = (void*)s_CallStaticBoolMethodA; // A variant
    for (int i = 120; i <= 128; i++) g_jni_funcs[i] = (void*)s_RetInt; // byte/char/short
    g_jni_funcs[129] = (void*)s_CallStaticIntMethod;
    g_jni_funcs[130] = (void*)s_CallStaticIntMethodV;
    g_jni_funcs[131] = (void*)s_CallStaticIntMethodA;  // A variant
    g_jni_funcs[132] = (void*)s_RetLong;
    g_jni_funcs[133] = (void*)s_RetLongV;
    g_jni_funcs[134] = (void*)s_RetLongA;
    g_jni_funcs[135] = (void*)s_CallStaticFloatMethod;
    g_jni_funcs[136] = (void*)s_CallStaticFloatMethodV;
    g_jni_funcs[137] = (void*)s_CallStaticFloatMethodA; // A variant
    g_jni_funcs[138] = (void*)s_RetDouble;
    g_jni_funcs[139] = (void*)s_RetDoubleV;
    g_jni_funcs[140] = (void*)s_RetDoubleA;
    g_jni_funcs[141] = (void*)s_CallStaticVoidMethod;
    g_jni_funcs[142] = (void*)s_CallStaticVoidMethodV;
    g_jni_funcs[143] = (void*)s_CallStaticVoidMethodA;    // A variant
    // GetStaticFieldID + Get/SetStaticXxxField 144-162
    g_jni_funcs[144] = (void*)s_GetStaticFieldID;
    g_jni_funcs[145] = (void*)s_GetStaticObjField;
    for (int i = 146; i <= 153; i++) g_jni_funcs[i] = (void*)s_GetStaticIntField;
    for (int i = 154; i <= 162; i++) g_jni_funcs[i] = (void*)s_SetStaticField;
    // Strings 163-170
    g_jni_funcs[163] = (void*)s_NewString;
    g_jni_funcs[164] = (void*)s_GetStringLength;
    g_jni_funcs[165] = (void*)s_GetStringChars;
    g_jni_funcs[166] = (void*)s_ReleaseStringChars;
    g_jni_funcs[167] = (void*)s_NewStringUTF;
    g_jni_funcs[168] = (void*)s_GetStringUTFLength;
    g_jni_funcs[169] = (void*)s_GetStringUTFChars;
    g_jni_funcs[170] = (void*)s_ReleaseStringUTFChars;
    // Arrays 171-214
    g_jni_funcs[171] = (void*)s_GetArrayLength;
    g_jni_funcs[172] = (void*)s_NewObjectArray;
    g_jni_funcs[173] = (void*)s_GetObjectArrayElement;
    g_jni_funcs[174] = (void*)s_SetObjectArrayElement;
    g_jni_funcs[175] = (void*)s_NewBoolArray;
    g_jni_funcs[176] = (void*)s_NewByteArray;
    g_jni_funcs[177] = (void*)s_NewCharArray;
    g_jni_funcs[178] = (void*)s_NewShortArray;
    g_jni_funcs[179] = (void*)s_NewIntArray;
    g_jni_funcs[180] = (void*)s_NewLongArray;
    g_jni_funcs[181] = (void*)s_NewFloatArray;
    g_jni_funcs[182] = (void*)s_NewDoubleArray;
    g_jni_funcs[183] = (void*)s_GetElements;  // GetBooleanArrayElements
    g_jni_funcs[184] = (void*)s_GetByteElements;
    g_jni_funcs[185] = (void*)s_GetElements;
    g_jni_funcs[186] = (void*)s_GetElements;
    g_jni_funcs[187] = (void*)s_GetElements;
    g_jni_funcs[188] = (void*)s_GetElements;
    g_jni_funcs[189] = (void*)s_GetElements;
    g_jni_funcs[190] = (void*)s_GetElements;
    for (int i = 191; i <= 198; i++) g_jni_funcs[i] = (void*)s_ReleaseElements;
    g_jni_funcs[199] = (void*)s_GetRegionT<1>;   // Boolean
    g_jni_funcs[200] = (void*)s_GetByteRegion;
    g_jni_funcs[201] = (void*)s_GetRegionT<2>;   // Char
    g_jni_funcs[202] = (void*)s_GetRegionT<2>;   // Short
    g_jni_funcs[203] = (void*)s_GetRegionT<4>;   // Int
    g_jni_funcs[204] = (void*)s_GetRegionT<8>;   // Long
    g_jni_funcs[205] = (void*)s_GetRegionT<4>;   // Float
    g_jni_funcs[206] = (void*)s_GetRegionT<8>;   // Double
    g_jni_funcs[207] = (void*)s_SetRegionT<1>;
    g_jni_funcs[208] = (void*)s_SetByteRegion;
    g_jni_funcs[209] = (void*)s_SetRegionT<2>;
    g_jni_funcs[210] = (void*)s_SetRegionT<2>;
    g_jni_funcs[211] = (void*)s_SetRegionT<4>;
    g_jni_funcs[212] = (void*)s_SetRegionT<8>;
    g_jni_funcs[213] = (void*)s_SetRegionT<4>;
    g_jni_funcs[214] = (void*)s_SetRegionT<8>;
    // Misc 215-232
    g_jni_funcs[215] = (void*)s_RegisterNatives;
    g_jni_funcs[216] = (void*)s_UnregisterNatives;
    g_jni_funcs[217] = (void*)s_MonitorEnter;
    g_jni_funcs[218] = (void*)s_MonitorExit;
    g_jni_funcs[219] = (void*)s_GetJavaVM;
    g_jni_funcs[220] = (void*)s_GetStringRegion;
    g_jni_funcs[221] = (void*)s_GetStringUTFRegion;
    g_jni_funcs[222] = (void*)s_GetPrimArrayCritical;
    g_jni_funcs[223] = (void*)s_ReleasePrimArrayCritical;
    g_jni_funcs[224] = (void*)s_GetStringCritical;
    g_jni_funcs[225] = (void*)s_ReleaseStringCritical;
    g_jni_funcs[226] = (void*)s_NewWeakGlobalRef;
    g_jni_funcs[227] = (void*)s_DeleteWeakGlobalRef;
    g_jni_funcs[228] = (void*)s_ExceptionCheck;
    g_jni_funcs[229] = (void*)s_NewDirectByteBuffer;
    g_jni_funcs[230] = (void*)s_GetDirectBufferAddress;
    g_jni_funcs[231] = (void*)s_GetDirectBufferCapacity;
    g_jni_funcs[232] = (void*)s_GetObjectRefType;

    // JavaVM table
    g_vm_funcs[3] = (void*)vm_DestroyJavaVM;
    g_vm_funcs[4] = (void*)vm_AttachCurrentThread;
    g_vm_funcs[5] = (void*)vm_DetachCurrentThread;
    g_vm_funcs[6] = (void*)vm_GetEnv;
    g_vm_funcs[7] = (void*)vm_AttachDaemon;

    // Build indirection chain
    g_jni_inner = (void*)g_jni_funcs;
    g_jni_outer = (void*)&g_jni_inner;
    g_vm_inner  = (void*)g_vm_funcs;
    g_vm_outer  = (void*)&g_vm_inner;

    cl->vm_outer  = g_vm_outer;
    cl->env_outer = g_jni_outer;
}

bool nxLoadUnityPlayer(const char* directory) {
    if(!loadPlayer || !g_jni_outer)return false;
    auto env=(JNIEnv*)g_jni_outer;
    return loadPlayer(env,&nativeLoaderClass,s_NewStringUTF(env,directory))==JNI_TRUE && !pendingException;
}
void* nxFindNative(const char* name,const char* signature) {
    auto i=unityNatives.find({name,signature});return i==unityNatives.end()?nullptr:i->second;
}

void nxInjectPointer(const NxPointer& state){
    keyboardPointerDown.store(state.action==0 || state.action==2);
    auto fn=(jboolean(*)(JNIEnv*,jobject,jobject))nxFindNative("nativeInjectEvent","(Landroid/view/InputEvent;)Z");
    if(!fn)return;
    uint32_t frame=0;auto previous=injectionLocals;injectionLocals=&frame;
    EventSlot* e=nullptr;mutexLock(&eventMutex);
    e=allocEvent(state);
    mutexUnlock(&eventMutex);if(!e){injectionLocals=previous;compatLog("HID MotionEvent queue full");return;}
    auto handled=fn((JNIEnv*)compatGet()->env_outer,nxPlayerObject(),(jobject)e);
    if(state.action!=2)compatLogFmt("HID nativeInjectEvent action=%d x=%.1f y=%.1f handled=%u",state.action,state.x,state.y,unsigned(handled));
    injectionLocals=previous;
    mutexLock(&eventMutex);
    for(unsigned i=0;i<32;++i)if(frame&(uint32_t(1)<<i))events[i].locals=0;
    mutexUnlock(&eventMutex);
}

static bool committingText=false;
extern "C" bool nxKeyboardPending(){return inputPending.load() || committingText;}
extern "C" bool nxKeyboardFrame(){
    // Unity polls text during Update. Never finish on the same tick
    // as editing or while the touch which focused the field is still down.
    enum class Phase {Idle,Focus,Commit,Close};
    static Phase phase=Phase::Idle;
    static unsigned session=0;
    static char submitted[128]{};
    if(phase!=Phase::Idle && session!=inputSession.load()){
        committingText=false;phase=Phase::Idle;memset(submitted,0,sizeof submitted);
        compatLog("KEYBOARD session superseded");
    }
    if(phase==Phase::Idle){
        if(!inputPending.load() || keyboardPointerDown.load())return false;
        session=inputSession.load();
        phase=Phase::Focus;
        return false; // allow one more Update for the field to become active
    }
    auto env=(JNIEnv*)compatGet()->env_outer;
    auto player=nxPlayerObject();
    using Simple=void(*)(JNIEnv*,jobject);
    auto set=(void(*)(JNIEnv*,jobject,jstring))nxFindNative("nativeSetInputString","(Ljava/lang/String;)V");
    auto selection=(void(*)(JNIEnv*,jobject,jint,jint))nxFindNative("nativeSetInputSelection","(II)V");
    auto visible=(void(*)(JNIEnv*,jobject,jboolean))nxFindNative("nativeSetKeyboardIsVisible","(Z)V");
    auto cancel=(Simple)nxFindNative("nativeSoftInputCanceled","()V");
    auto close=(Simple)nxFindNative("nativeSoftInputClosed","()V");
    if(!set||!close||!cancel){compatLog("KEYBOARD missing Unity callbacks");return false;}
    if(phase==Phase::Close){
        committingText=false;
        phase=Phase::Idle;
        if(visible)visible(env,player,JNI_FALSE);
        close(env,player);
        compatLog("KEYBOARD closed after Update");
        return false;
    }
    if(phase==Phase::Commit){
        auto units=jnitext::decode(submitted);
        memset(submitted,0,sizeof submitted);
        auto value=s_NewString(env,units.data(),(jsize)units.size());
        phase=Phase::Close;
        if(value){
            set(env,player,value);
            if(selection)selection(env,player,(jint)units.size(),0);
            s_DeleteLocalRef(env,value);
            compatLogFmt("KEYBOARD text sent units=%u exception=%d",unsigned(units.size()),int(nxJniException()));
        }else cancel(env,player);
        return false;
    }
    if(keyboardPointerDown.load())return false;
    mutexLock(&inputLock);
    if(session!=inputSession.load() || !inputPending.exchange(false)){
        phase=Phase::Idle;mutexUnlock(&inputLock);return false;
    }
    char initial[64];memcpy(initial,initialInput,sizeof initial);
    auto limit=maxInput;mutexUnlock(&inputLock);
    if(visible)visible(env,player,JNI_TRUE);
    auto rc=nxShowKeyboard(initial,limit,submitted,sizeof submitted);
    submitted[sizeof submitted-1]=0;
    auto units=jnitext::decode(submitted);
    bool accepted=R_SUCCEEDED(rc) && !units.empty() && units.size()<=limit;
    if(accepted){committingText=true;phase=Phase::Commit;}
    else{
        memset(submitted,0,sizeof submitted);
        phase=Phase::Idle;
        cancel(env,player);
        if(visible)visible(env,player,JNI_FALSE);
        close(env,player);
    }
    compatLogFmt("KEYBOARD result=%x accepted=%d units=%u",rc,int(accepted),unsigned(units.size()));
    return true;
}
