#pragma once
#include "input_bridge.hpp"
#include "pad/pad-native.h"
extern "C" {
#include "pad/controller_actions.h"
}
#include <cmath>

namespace nxpad {
using namespace pad_native;
enum : unsigned { ZL=1u<<16, ZR=1u<<17 };
static_assert(int(Field)==int(PAD_SCREEN_FIELD) && int(Battle)==int(PAD_SCREEN_BATTLE) && int(Menus)==int(PAD_SCREEN_MENUS));

struct Axis {
    float x=0, y=0;
    explicit operator bool() const { return x!=0 || y!=0; }
};
// Full-scale diagonal deflection is never faster than full-scale axial deflection.
inline Axis stick(int x,int y,float dead=.18f){
    float a=x/32768.f,b=y/32768.f, r=std::sqrt(a*a+b*b);
    if(r<=dead)return {};
    float scale=std::min(1.f,(r-dead)/(1.f-dead))/r;
    return {a*scale,b*scale};
}
inline unsigned direction(Axis a,unsigned prior){
    float x=std::fabs(a.x),y=std::fabs(a.y);
    if(std::max(x,y)<(prior?.30f:.50f))return 0;
    if(prior && std::fabs(x-y)<.12f){
        if((prior==Left && a.x<0)||(prior==Right && a.x>0)||
           (prior==Up && a.y>0)||(prior==Down && a.y<0))return prior;
    }
    return x>y?(a.x>0?Right:Left):(a.y>0?Up:Down);
}
struct Sample {
    uint64_t ms=0;
    bool focused=true,connected=true,typing=false,touch=false;
    unsigned buttons=0;
    Axis left{},right{};
    float x=0,y=0; // Physical touch in 1280x720 pixels, top left
    int finger=0;
};
struct Context {
    int screen=Field;
    bool paused=false;
    BunkerPadState state{};
    bool ui() const {return screen==Menus || paused || state.popover;}
};
struct Marker {bool show=false, manual=false, pressed=false;float x=.5f,y=.5f;};
// Physical and pad contacts share Unity's one MotionEvent slot. A source change is
// CANCEL then DOWN, never a MOVE from one source to an unrelated position.
struct Pointer {
    int owner=0, id=0;
    int64_t since=0;
    float x=0,y=0;
    template<class Port> void send(Port &p,int src,const Sample &s,float px,float py,bool cancel=false){
        auto t=int64_t(s.ms);
        if(owner && (cancel || (src && owner!=src) || (src==1 && id!=s.finger))){
            p.pointer(NxPointer{3,x,y,since,t});owner=0;
        }
        if(!src){
            if(owner)p.pointer(NxPointer{1,x,y,since,t});
            owner=0;return;
        }
        if(!owner)since=t;
        if(!owner || x!=px || y!=py)p.pointer(NxPointer{owner?2:0,px,py,since,t});
        x=px;y=py;owner=src;id=s.finger;
    }
};
class Controller {
    Router router;
    Pointer point;
    Marker ring;
    unsigned previous=0,blocked=0,nav=0;
    uint64_t last=0,menuAt=0,watchUntil=0;
    bool fence=true,waitFinger=false,menuHeld=false,manual=false,aim=false;
    bool live=false,neutralL=false,neutralR=false,focusVisible=false;
    int context=-1,speed=1;
    void resetPad(){
        router.reset();nav=0;context=-1;live=false;focusVisible=false;
        aim=manual=menuHeld=false;ring.show=false;watchUntil=0;
    }
    void aimAt(float x,float y){
        if(std::isfinite(x)&&std::isfinite(y)){
            ring.x=std::clamp(x,.001f,.999f);ring.y=std::clamp(y,.002f,.998f);
        }
    }
public:
    template<class Port> Marker frame(Sample s,Port &p){
        const bool gap=last && (s.ms<last || s.ms-last>1200);
        const float dt=std::min<uint64_t>(s.ms-last,50)*.001f;
        last=s.ms;
        bool cover=!s.focused || s.typing;
        if(cover || gap)waitFinger=s.touch;
        if(!s.touch)waitFinger=false;
        bool finger=s.touch && !waitFinger && !cover;
        if(cover || gap || !s.connected || s.touch || waitFinger){
            if(live)p.cancel();
            resetPad();fence=true;blocked=previous=0;
            point.send(p,finger?1:0,s,s.x,s.y,cover || gap || point.owner==2);
            if(finger)aimAt(s.x/1280.f,1.f-s.y/720.f);
            return ring;
        }
        if(point.owner==1)point.send(p,0,s,0,0);
        if(fence){
            blocked=s.buttons;neutralL=bool(s.left);neutralR=bool(s.right);
            fence=false;
        }
        blocked&=s.buttons;s.buttons&=~blocked;
        if(!s.left)neutralL=false;
        if(!s.right)neutralR=false;
        if(neutralL)s.left={};
        if(neutralR)s.right={};
        unsigned down=s.buttons&~previous,up=previous&~s.buttons;
        previous=s.buttons;
        if(down&Back){menuAt=s.ms;menuHeld=true;}
        if(menuHeld && s.ms-menuAt>=450){
            manual=!manual;menuHeld=false;aim=false;
            if(live)p.cancel();
            router.reset();live=false;context=-1;nav=0;
            blocked|=s.buttons&~Back;focusVisible=false;
            point.send(p,0,s,0,0,true);
            down=0;s.buttons&=Back;
            p.mode(manual,speed);
        }
        bool menuClick=(up&Back) && menuHeld;
        if(up&Back)menuHeld=false;
        if(s.buttons || down || up || s.left || s.right || manual || aim || focusVisible)
            watchUntil=s.ms+1000;
        if(s.ms>watchUntil && !live){ring.show=false;return ring;}
        Context ctx;
        bool ready=!manual && p.begin(ctx,down!=0 || menuClick);
        if(ready){
            int next=ctx.screen+(ctx.ui()?4:0);
            if(context!=-1 && next!=context){
                p.cancel();router.reset();nav=0;aim=focusVisible=false;
                blocked|=s.buttons&~down;
                s.buttons&=~blocked;
                if(s.left){neutralL=true;s.left={};}
                if(s.right){neutralR=true;s.right={};}
                point.send(p,0,s,0,0,true);menuHeld=false;menuClick=false;
            }
            context=next;live=true;
        }else if(live){
            p.cancel();router.reset();context=-1;live=false;aim=focusVisible=false;
            blocked|=s.buttons;
            point.send(p,0,s,0,0,true);
        }
        bool ui=ready && ctx.ui();
        // A held for an earlier interaction cannot start a second pointer.
        bool canAim=!(s.buttons&A) || (down&A);
        if(ui && s.right && canAim && !focusVisible && !p.holding())aim=true;
        if(ui && s.right && canAim && focusVisible && !p.holding()){
            p.clearFocus();router.reset();focusVisible=false;aim=true;
        }
        if(!ui)aim=false;
        if(aim && !s.right && !(s.buttons&A) && point.owner!=2 && (s.left || (s.buttons&Arrows)))aim=false;
        if(manual || aim){
            if((down&B) || menuClick){
                aim=manual=false;ring.show=false;fence=true;previous=0;
                point.send(p,0,s,0,0,true);
                p.mode(false,speed);
                return ring;
            }
            float rate=(s.buttons&ZL)?.23f:.85f;
            aimAt(ring.x+s.right.x*rate*dt,ring.y+s.right.y*rate*(1280.f/720)*dt);
            bool tap=(s.buttons&A)!=0;
            point.send(p,tap?2:0,s,ring.x*1280,(1-ring.y)*720);
            ring.show=ring.manual=true;ring.pressed=tap;
            if(ready)p.finish();
            return ring;
        }
        if(point.owner==2)point.send(p,0,s,0,0,true);
        ring.show=ring.manual=ring.pressed=false;
        if(!ready)return ring;
        if(s.ms>watchUntil){
            p.clearFocus();resetPad();return ring;
        }
        if((down&R3) && ctx.screen==Field && !ui){
            speed=(speed+1)%3;p.mode(false,speed);
        }
        static constexpr float reach[]={55,80,100};
        Axis look=ctx.screen==Field && !ui?s.right:Axis{};
        p.camera(look.x*reach[speed],look.y*reach[speed]);
        Input input;
        input.connected=true;input.ms=s.ms;input.screen=ui?Menus:ctx.screen;
        input.x=s.left.x;input.y=s.left.y;input.walk=ctx.state.walking;
        input.ringX=ring.x;input.ringY=ring.y;
        nav=ui && !(s.buttons&Arrows)?direction(s.left,nav):0;
        input.buttons=(s.buttons|nav)&(Arrows|A|B);
        // Only a down edge may arm focus. A press already sent to a field
        // prompt cannot confirm the dialog it subsequently opens.
        if(!(down&A) && !p.holding())input.buttons&=~A;
        if(down&B){
            if(p.holding())p.clearFocus();
            input.buttons=B;
            blocked|=s.buttons&A;
        }
        Game game=p.game();
        // Screen detection precedes this frame. No desktop reconnect delay after idle.
        game.moving=nullptr;
        if(!ui)game.focus=nullptr;
        if(ctx.state.confirm && !focusVisible && !p.holding() && (down&A))
            input.buttons&=~A;
        if(ctx.state.popover)game.focus=nullptr;
        if(ui && (s.buttons&(ZL|ZR)) && !(s.buttons&A)){
            float delta=float(bool(s.buttons&ZR))-float(bool(s.buttons&ZL));
            if(delta)p.scroll(ring.x,ring.y,delta*dt*1.6f);
        }
        auto out=router.frame(game,input);
        focusVisible=out.park;
        if(out.park){aimAt(out.parkX,out.parkY);ring.show=true;ring.pressed=s.buttons&A;}
        else if(ctx.screen==Battle && !ui && ctx.state.park){
            aimAt(ctx.state.park_x,ctx.state.park_y);ring.show=true;
        }
        unsigned press=down&~out.taken;
        // One semantic action per edge. A rejected by focus may reach only the
        // live Bunker confirm handler. Never turn it into a blind screen tap.
        if(down&B){if(press&B)p.request(PAD_BTN_B);}
        else if(down&A){if(press&A)p.request(PAD_BTN_A);}
        else if(menuClick && !ctx.paused)p.request(PAD_BTN_MENU);
        else if(!ctx.state.popover && !p.holding()){
            if(ui){
                if(ctx.screen==Menus){
                    if(press&LB)p.request(PAD_BTN_LB);
                    if(press&RB)p.request(PAD_BTN_RB);
                }
                if(ctx.screen!=Battle && (press&Y))p.request(PAD_BTN_Y);
            }else{
                if(press&X)p.request(PAD_BTN_X);
                if(press&Y)p.request(PAD_BTN_Y);
                if(ctx.screen==Field && (press&L3))p.request(PAD_BTN_L3);
                if(ctx.screen==Battle){
                    if(press&LB)p.request(PAD_BTN_LB);
                    if(press&RB)p.request(PAD_BTN_RB);
                    if(press&ZL)p.request(PAD_BTN_LT);
                    if(press&ZR)p.request(PAD_BTN_RT);
                    if(press&R3)p.request(PAD_BTN_R3);
                    if(press&Up)p.request(PAD_BTN_DPAD_UP);
                    if(press&Right)p.request(PAD_BTN_DPAD_RIGHT);
                }
            }
        }
        p.finish();
        return ring;
    }
};
}
namespace nxpad {
void sceneChange();
void poll(Sample,void *(*resolve)(const char*),int width,int height);
}
