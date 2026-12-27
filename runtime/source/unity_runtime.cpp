#include "platform.hpp"
extern void* nxFindNative(const char*,const char*);
#include "unity/unity_runtime.h"

// From VNX-Translation-Core (this module is compiled into it as a submodule).
#include "compat/loader.h"
#include "compat/jni.h"   // JNIEnv, jobject, jboolean

#include <switch.h>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

// The original libmain owns NativeLoader.load(String). Its registered method
// dlopens libunity, resolves and invokes Unity's JNI_OnLoad exactly once.
extern bool nxJniException();
extern void nxReapGameThreads();
extern bool nxLoadUnityPlayer(const char*);
namespace {
bool registerMain(LoadedSo* library,void* vm) {
    if(!library)return false;
    auto fn=reinterpret_cast<int(*)(void*,void*)>(library->findSym("JNI_OnLoad"));
    if(!fn)return false;
    compatLogFmt("unity: libmain JNI_OnLoad @%p",(void*)fn);
    auto version=fn(vm,nullptr);
    compatLogFmt("unity: libmain JNI_OnLoad returned 0x%X",version);
    return version==JNI_VERSION_1_6 && !nxJniException();
}
}

bool unityIsGame(const std::string& lib_dir) {
    struct stat st;
    return stat((lib_dir + "/libunity.so").c_str(),  &st) == 0
        || stat((lib_dir + "/libil2cpp.so").c_str(), &st) == 0;
}

UnityLaunchResult unityRun(const std::string& lib_dir, const std::string& apk_path,
                           const std::string& data_path, const std::string& pkg_name) {
    const auto playerBegin=armGetSystemTick();
    UnityLaunchResult r;
    r.handled = true;  // we own this launch from here

    compatLog("═══ Viridite Unity Runtime: bringup start ═══");
    compatLogFmt("unity: pkg=%s lib_dir=%s", pkg_name.c_str(), lib_dir.c_str());
    (void)apk_path; (void)data_path;

    void* vm = compatGet()->vm_outer;

    if (!registerMain(elfDlopen("libmain.so"),vm)) {
        r.errorStage="libmain JNI_OnLoad"; r.errorDetail="NativeLoader registration failed"; return r;
    }
    compatLog("unity: calling original NativeLoader.load(String)");
    if (!nxLoadUnityPlayer(lib_dir.c_str())) {
        r.errorStage="NativeLoader.load"; r.errorDetail="Check dlopen, JNI registration and exception lines"; return r;
    }
    compatLog("unity: original NativeLoader.load returned true");
    // ── 3. Look up the registered player entry points ────────────────────────
    // Unity registers these via RegisterNatives (not exported symbols), so we
    // fetch them from the Core's registered-natives table. Signatures were
    // recovered from libunity's method tables:
    //   initJni(JNIEnv*, jobject, jobject context)            (Landroid/content/Context;)V
    //   nativeRecreateGfxState(JNIEnv*, jobject, jint, jobject surface)  (ILandroid/view/Surface;)V
    //   nativeSendSurfaceChangedEvent(JNIEnv*, jobject)       ()V
    //   nativeRender(JNIEnv*, jobject) -> jboolean            ()Z
    typedef void     (*InitJni_fn)(void*, void*, void*);
    typedef jboolean (*Render_fn)(void*, void*);
    typedef void     (*Gfx_fn)(void*, void*, jint, void*);  // nativeRecreateGfxState(env,thiz,id,surface)
    typedef void     (*Surf_fn)(void*, void*);              // nativeSendSurfaceChangedEvent(env,thiz)
    auto initJni       = (InitJni_fn)nxFindNative("initJni","(Landroid/content/Context;)V");
    auto nativeRender  = (Render_fn) nxFindNative("nativeRender","()Z");
    auto recreateGfx   = (Gfx_fn)    nxFindNative("nativeRecreateGfxState","(ILandroid/view/Surface;)V");
    auto surfaceChanged= (Surf_fn)   nxFindNative("nativeSendSurfaceChangedEvent","()V");
    void* il2cpp_init = compatFindGameSym("il2cpp_init");
    compatLogFmt("unity: entry points — initJni=%p nativeRender=%p recreateGfx=%p surfaceChanged=%p il2cpp_init=%p",
                 (void*)initJni, (void*)nativeRender, (void*)recreateGfx, (void*)surfaceChanged, il2cpp_init);

    if (!initJni) {
        r.ok = false;
        r.errorStage  = "Unity init entry (initJni not registered)";
        r.errorDetail = "libunity ran JNI_OnLoad but didn't register initJni — can't "
                        "start the player. See the RegisterNative lines in compat_log.txt.";
        compatLog("unity: FATAL — initJni not found among registered natives");
        return r;
    }

    // The player receives lifecycle calls. The Activity is its Context.
    jniSetUnityMode(true);

    JNIEnv* env = (JNIEnv*)compatGet()->env_outer;
    auto player=nxPlayerObject();
    compatLog("unity: calling initJni(env, activity, context) — Unity init begins");
    compatLogFlush();
    initJni(env,player,nxActivityObject());
    if(nxJniException()){r.errorStage="initJni exception";r.errorDetail="See JNI Throw in run log";return r;}
    compatLog("unity: initJni returned");
    compatLogFlush();

    // ── 5. Stand up graphics + run the player loop (M5) ──────────────────────
    // Configure the default nwindow before Unity creates its first EGL surface.
    if (recreateGfx) {
        compatUnityReleaseWindow();
        compatLog("unity: nativeRecreateGfxState(id=0, surface) — Unity builds its GL context");
        compatLogFlush();
        recreateGfx(env,player,0,nxSurfaceObject());
        if(nxJniException()){r.errorStage="nativeRecreateGfxState exception";return r;}
        compatLog("unity: nativeRecreateGfxState returned");
        if (surfaceChanged) { surfaceChanged(env,player); compatLog("unity: nativeSendSurfaceChangedEvent returned"); }
        compatLogFlush();
    } else {
        compatLog("unity: nativeRecreateGfxState not registered — can't set up graphics");
    }

    if(auto resume=(void(*)(void*,void*))nxFindNative("nativeResume","()V")) {
        compatLog("unity: nativeResume");resume(env,player);
    }
    if(auto focus=(void(*)(void*,void*,jboolean))nxFindNative("nativeFocusChanged","(Z)V")) {
        compatLog("unity: nativeFocusChanged");focus(env,player,JNI_TRUE);
    }
    // Player loop. Unity's Android nativeRender presents via its own EGL context
    // (swaps internally), so we just call it each frame. Cap the run so a stuck
    // loop still ends and flushes a log rather than hanging forever; log cadence
    // is sparse to avoid the per-frame logging cost.
    if (nativeRender) {
        compatLogFmt("STAGE Unity JNI to render loop ms=%.2f",armTicksToNs(armGetSystemTick()-playerBegin)*1e-6);
        compatLog("unity: entering nativeRender loop");
        compatLogFlush();
        int frame = 0, stop = 0;
        for (;; frame++) {
            // The HID and managed controller work consumes the same frame
            // budget as nativeRender. Do not sleep again for that time.
            uint64_t begin = armGetSystemTick();
            if (!nxContinueUnity()) break;
            jboolean keep = nativeRender(env,player);
            if(nxJniException()){r.errorStage="nativeRender exception";return r;}
            nxUnityFrame(begin,frame);
            if((frame%60)==0)nxReapGameThreads();
            if (frame == 0 || frame == 5 || frame == 30 || (frame % 300) == 0)
                compatLogFmt("unity: nativeRender frame %d -> keep=%d", frame, (int)keep);
            if (!keep) { stop = 1; break; }
        }
        compatLogFmt("unity: nativeRender loop ended at frame %d (%s)",
                     frame, stop ? "game asked to stop" : "user exit or applet exit");
        r.ok = false;  // A nativeRender return does not prove a game scene or a menu.
    }

    r.errorStage  = r.ok ? nullptr : "Unity player loop";
    r.errorDetail = r.ok ? "" : "Graphics/render sequence was driven — see the run log "
                                "for the EGL setup and how many frames nativeRender ran.";
    compatLog("═══ Viridite Unity Runtime: render sequence driven; see EGL + frame trace above ═══");
    return r;
}
