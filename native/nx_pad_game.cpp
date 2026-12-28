#include "nx_pad.hpp"
#include "pad/pad-native-game.h"
#include <atomic>

extern void compatLogFmt(const char*,...);
extern "C" void nxPadTrace(const char *action,int ok){
    compatLogFmt("PAD action=%s dispatched=%d",action,ok);
}

namespace nxpad {
using namespace pad_native_game;
using namespace pad_native_game::desktop_skip;
static std::atomic<uint64_t> reticle;
static uint64_t pack(Marker m){
    if(!m.show)return 0;
    return uint64_t(m.x*65535) | (uint64_t(m.y*65535)<<16) |
        (uint64_t(1+m.manual+2*m.pressed)<<32);
}

// The registered listener reads ScreenPosition relative to the beginning,
// clamps each axis at 100 and eases back on end. Do not write a Transform,
// enable a disabled camera or share the movement gesture's data.
struct CameraPan {
    desktop_move::Handle listener,data;
    uint64_t retry=0;
    void stop(){
        P c=listener.target(), d=data.target();
        if(c && d && desktop_move::activeObject(c))call(classOf(c),c,"OnEndEvent",{d});
        listener.set(nullptr,true);
    }
    void update(float x,float y){
        P c=listener.target();
        if(!x && !y){if(listener.id)stop();retry=0;return;}
        if(c && !available(c)){stop();c=nullptr;}
        if(!c){
            const auto time=GetTickCount64();
            if(time<retry)return;
            retry=time+700;
            P cameras=objects("Dark.Animation.Camera","CameraAngleOffset");
            for(int i=0;i<desktop_focus::length(cameras);++i){
                P candidate=desktop_focus::at(cameras,i);
                if(available(candidate)){c=candidate;break;}
            }
            if(!c){if(!reported){compatLogFmt("PAD camera=no active gesture");reported=true;}return;}
            P d=data.target();
            if(!d){
                auto cls=type("Adam.Framework.HumanInterfaceDevice.Gesture","GesturePanData");
                d=cls?P(invoke("il2cpp_object_new",cls)):nullptr;
                if(!d || !call(cls,d,".ctor",{}))return;
                data.set(d,false);
                if(!data.id)return;
            }
            float origin[2]{};
            listener.set(c,true);
            if(!listener.id || !call(classOf(d),d,"set_ScreenPosition",{origin}) ||
               !call(classOf(c),c,"OnBeginEvent",{d})){
                listener.set(nullptr,true);return;
            }
            if(!started){compatLogFmt("PAD camera=CameraAngleOffset begin");started=true;}
        }
        float displacement[]={x,y};
        P d=data.target();
        if(!d || !call(classOf(d),d,"set_ScreenPosition",{displacement}) ||
           !call(classOf(c),c,"OnRecognizingEvent",{d}))stop();
    }
    static bool available(P c){
        if(!desktop_move::activeObject(c) || !desktop_move::activeObject(screenObjectField(c,"_gesture")))return false;
        // An enabled extension may belong to another virtual camera in the
        // scene. Only send the gesture to a camera Cinemachine considers live.
        static P core=type("Cinemachine","CinemachineCore");
        P instance=nullptr,vcam=get(c,"get_VirtualCamera");
        bool live=false;
        return vcam && call(core,nullptr,"get_Instance",{},&instance) &&
               value(get(instance,"IsLive",{vcam}),live) && live;
    }
    bool reported=false,started=false;
};

static int pan(float x,float y,int walk){
    const bool was=desktop_move::panning;
    int accepted=desktop_move::DesktopPadMove(x,y,walk);
    if(!was && desktop_move::panning)compatLogFmt("PAD begin motion=%s walk=%d",walk&2?"battle":"field",walk&1);
    return accepted;
}
static int focus(int direction,int confirm,int field,const float *from,float *at){
    bool held=desktop_focus::holding;
    int result=DesktopPadFocus(direction,confirm,field,from,at);
    if(direction || held!=desktop_focus::holding || (result&4))
        compatLogFmt("PAD ui dir=%d buttons=%d result=%d controls=%u",direction,confirm,result,unsigned(desktop_focus::items.size()));
    return result;
}

struct Port {
    CameraPan look;
    int width=1280,height=720;
    bool usable=false,deferred=false;
    P system=nullptr;
    int lastScreen=-1;
    void pointer(const NxPointer &src){
        NxPointer e=src;e.x*=width/1280.f;e.y*=height/720.f;
        nxInjectPointer(e);
    }
    void mode(bool cursor,int level){compatLogFmt("PAD cursor=%d sensitivity=%d",int(cursor),level);}
    static bool init(Resolve resolve){
        start(resolve);
        const char *names[]={
            "domain_get","domain_get_assemblies","assembly_get_image","class_from_name",
            "class_get_method_from_name","class_get_field_from_name","field_get_value",
            "class_get_type","type_get_object","object_get_class","object_new","object_unbox",
            "runtime_invoke","array_length","array_object_header_size","gchandle_new",
            "gchandle_new_weakref","gchandle_get_target","gchandle_free","class_is_subclass_of",
            "string_length","string_chars"
        };
        for(auto name:names){
            char full[96];std::snprintf(full,sizeof full,"il2cpp_%s",name);
            if(!resolve(full)){compatLogFmt("PAD unavailable export=%s",full);return false;}
        }
        if(!il2cpp_domain_get() || !type("UnityEngine.EventSystems","EventSystem"))return false;
        bunker_pad_perf(!nxperf::comparison);
        bunker_pad_prepare(resolve);
        compatLogFmt("PAD IL2CPP ready field=%d camera=%d battle=%d buttons=%d",
            type("Dark.Animation","ActorControllerWithGesturePan")!=nullptr,
            type("Dark.Animation.Camera","CameraAngleOffset")!=nullptr,
            type("Dark.Game.TurnBattle","TurnBattleGesturePanDetector")!=nullptr,
            type("Dark.View.UserInterface.Parts","DarkButton")!=nullptr);
        return true;
    }
    bool begin(Context &ctx,bool refresh){
        if(!usable)return false;
        system=bunker_pad_begin(refresh,&ctx.state);
        if(!system)return false;
        if(refresh || ctx.state.screen!=(lastScreen&3))desktop_focus::invalidatePause();
        ctx.screen=ctx.state.screen;
        ctx.paused=ctx.screen==Field?desktop_focus::fieldPaused():ctx.screen==Battle && battlePaused();
        int screen=ctx.screen+4*int(ctx.ui());
        if(screen!=lastScreen){
            compatLogFmt("PAD screen=%d overlay=%d prompt=%d",ctx.screen,int(ctx.ui()),ctx.state.confirm);
            lastScreen=screen;
        }
        return true;
    }
    bool holding() const {return desktop_focus::holding;}
    void camera(float x,float y){look.update(x,y);}
    void scroll(float x,float y,float amount){bunker_pad_scroll(x,y,0,amount);}
    Game game(){return {focus,pan,desktopGameMoving};}
    static bool desktopGameMoving(){return desktop_move::DesktopPadMoving()!=0;}
    void request(int button){bunker_pad_request(button);}
    void finish(){bunker_pad_frame(system,0);system=nullptr;}
    void clearFocus(){desktop_focus::resetFocus();bunker_pad_forget();desktop_focus::invalidatePause();}
    void cancel(){
        if(!usable){deferred=true;return;}
        deferred=false;
        look.stop();
        desktop_move::DesktopPadMove(0,0,0);
        clearFocus();
        bunker_pad_walk(0);
        bunker_pad_request(BUNKER_PAD_CLEAR);
        bunker_pad_frame(nullptr,1);
    }
};
void sceneChange(){bunker_pad_forget();desktop_focus::invalidatePause();}
void poll(Sample sample,Resolve resolve,int w,int h){
    static Controller pad;
    static Port port;
    static bool initialized=false;
    static uint64_t nextTry=0;
    port.width=w;port.height=h;
    if(resolve && !initialized && sample.ms>=nextTry){
        nextTry=sample.ms+3000;
        initialized=Port::init(resolve);
    }
    port.usable=resolve && initialized;
    if(port.usable && port.deferred)port.cancel();
    const auto at=GetTickCount64();
    unsigned n0,h0; bunker_pad_counts(&n0,&h0);
    const auto find0=typedMs+bunker_pad_lookup_ms(), extra0=typedScans, ray0=raycasts;
    unsigned b0,v0,max0,fail0;bunker_pad_snapshot_counts(&b0,&v0,&max0,&fail0);
    Marker marker=pad.frame(sample,port);
    // Also end the query scope on touch, keyboard and early return paths.
    bunker_pad_end_poll();
    const auto took=GetTickCount64()-at;
    static uint64_t after=0;
    if(took>=33 && at>=after){
        unsigned n,h,b,v,largest,rejected;
        bunker_pad_counts(&n,&h);
        bunker_pad_snapshot_counts(&b,&v,&largest,&rejected);
        compatLogFmt("PAD slow ms=%llu held=%x screen=%d scans=%u reused=%u batches=%u views=%u maxObjects=%u fallback=%u extra=%u find_ms=%u rays=%u",
          (unsigned long long)took,sample.buttons,port.lastScreen,n-n0,h-h0,b-b0,v-v0,largest,rejected-fail0,
          typedScans-extra0,typedMs+bunker_pad_lookup_ms()-find0,raycasts-ray0);
        after=at+750;
    }
    port.system=nullptr;
    reticle.store(pack(marker),std::memory_order_relaxed);
}
} // namespace nxpad

uint64_t nxPadMarker(){return nxpad::reticle.load(std::memory_order_relaxed);}
