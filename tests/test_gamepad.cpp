#include "nx_pad.hpp"
#include "pad/pad-native-game.h"
#include <cassert>
#include <vector>
#include <cstdio>

using namespace nxpad;
struct MockPort {
    Context ctx{};
    bool available=true,held=false,selected=false;
    int decisions=0,steps=0,back=0,stops=0,pace=0;
    float scrollBy=0;
    Axis motion{},look{};
    std::vector<NxPointer> touch;
    std::vector<int> actions;
    static MockPort *self;
    void mode(bool,int){}
    void pointer(NxPointer e){touch.push_back(e);}
    bool begin(Context &c,bool){c=ctx;self=this;return available;}
    void cancel(){motion={};look={};clearFocus();++stops;}
    void clearFocus(){held=selected=false;}
    bool holding() const {return held;}
    void camera(float x,float y){look={x,y};}
    void request(int b){actions.push_back(b);}
    void scroll(float,float,float d){scrollBy+=d;}
    void finish(){}
    static int focus(int d,int a,int,const float*,float *xy){
        if(d){++self->steps;self->selected=true;}
        if(a&2){++self->back;return 4;}
        if(!self->selected)return 0;
        xy[0]=.33f;xy[1]=.66f;
        if(a&1)self->held=true;
        else if(self->held){self->held=false;++self->decisions;}
        return 1|(a&1?2:0);
    }
    static int move(float x,float y,int walk){self->motion={x,y};self->pace=walk;return 1;}
    Game game(){return {focus,move,[]{return true;}};}
};
MockPort *MockPort::self;
struct Test {
    Controller c;
    Sample s;
    MockPort p;
    Test(){frame();}
    Marker frame(int ms=33){s.ms+=ms;return c.frame(s,p);}
    Marker key(unsigned b,int ms=33){s.buttons=b;return frame(ms);}
    void pulse(unsigned b){key(b);key(0);}
};
static void analog(){
    assert(!stick(4300,0));assert(!stick(3400,-3400));
    auto d=stick(32767,-32768);assert(std::abs(std::hypot(d.x,d.y)-1)<1e-5f && d.y<0);
    assert(stick(-32768,0).x==-1);
    assert(stick(15000,0).x>0 && stick(15000,0).x<.5f);
    assert(direction({.48,.01},0)==0 && direction({.48,.01},Right)==Right);
    assert(direction({.65,.69},Right)==Right);
    Test t;t.s.left=stick(22000,0);t.s.right={.5f,0};
    t.frame();t.frame();t.frame();assert(t.p.motion.x==t.s.left.x && t.p.look.x==40);
    t.pulse(R3);assert(t.p.look.x==50);t.pulse(R3);assert(t.p.look.x==27.5);
    t.s.left={};t.s.right={};t.frame();assert(!t.p.motion && !t.p.look);
    t.key(Up|Right);assert(std::abs(t.p.motion.x-.7071f)<.001f);
    t.key(0);assert(!t.p.motion);assert(t.p.touch.empty());
}
static void menus(){
    Test t;t.p.ctx.screen=Menus;
    auto r=t.key(Down);assert(r.show && r.x==.33f && t.p.steps==1);
    t.frame(359);assert(t.p.steps==1);t.frame(1);assert(t.p.steps==2);
    t.frame(109);assert(t.p.steps==2);t.frame(1);assert(t.p.steps==3);
    t.key(0);t.key(A);t.frame();assert(t.p.decisions==0);
    t.key(0);assert(t.p.decisions==1);t.key(0);assert(t.p.decisions==1);
    t.pulse(B);assert(t.p.back==1 && t.p.actions.empty());
    t.s.left={0,.9};t.frame();assert(!t.p.motion && t.p.steps==4);
    t.s.left={};t.pulse(LB);t.pulse(RB);
    assert((t.p.actions==std::vector<int>{PAD_BTN_LB,PAD_BTN_RB}));
    t.pulse(ZR);assert(t.p.scrollBy>0);assert(t.p.touch.empty());
}
static void actionEdges(){
    Test t;t.key(A);t.frame();t.frame();assert(t.p.actions.size()==1 && t.p.actions[0]==PAD_BTN_A);
    t.p.ctx.paused=true;t.frame();t.frame();t.key(0);
    assert(t.p.actions.size()==1 && !t.p.held);
    t.pulse(Right);t.key(A);t.p.ctx.paused=false;t.frame();t.key(0);
    assert(!t.p.decisions && !t.p.held);
    t.pulse(X);t.pulse(L3);t.pulse(Back);
    assert((t.p.actions==std::vector<int>{PAD_BTN_A,PAD_BTN_X,PAD_BTN_L3,PAD_BTN_MENU}));
    t.p.ctx.screen=Battle;t.p.actions.clear();t.p.steps=0;
    for(unsigned b:{X,Y,LB,RB,L3,R3,Up,Right})t.pulse(b);
    t.pulse(ZL);t.pulse(ZR);
    assert((t.p.actions==std::vector<int>{PAD_BTN_X,PAD_BTN_Y,PAD_BTN_LB,PAD_BTN_RB,PAD_BTN_R3,
           PAD_BTN_DPAD_UP,PAD_BTN_DPAD_RIGHT,PAD_BTN_LT,PAD_BTN_RT}));
    assert(t.p.pace==2);
    t.p.ctx.paused=true;t.pulse(Up);t.pulse(Right);t.pulse(X);t.pulse(Y);t.pulse(ZL);
    assert(t.p.actions.size()==9 && t.p.steps==2 && !t.p.motion);
    PadSettings settings;pad_settings_defaults(&settings);
    assert(pad_action(Battle,PAD_BTN_RT,&settings)==PAD_ACT_OWN_SKILL);
    assert(pad_action(Battle,PAD_BTN_LT,&settings)==PAD_ACT_COMPANION);
    assert(pad_action(Field,PAD_BTN_X,&settings)==PAD_ACT_AUTO_RUN);
    assert(pad_action(Menus,PAD_BTN_RB,&settings)==PAD_ACT_NEXT_TAB);
    unsigned char alive[]={1,0,1};assert(pad_next_alive(alive,3,0,1)==2);
}
static void ownership(){
    Test t;t.key(Back);assert(!t.frame(449).manual);auto m=t.frame(1);
    assert(m.show && m.manual);t.key(0);assert(t.p.actions.empty());
    t.key(A);t.s.right={.5f,0};t.frame();t.s.touch=true;t.s.x=183;t.s.y=400;t.frame();
    auto &ev=t.p.touch; assert(ev.size()==4 && ev[0].action==0 && ev[1].action==2 &&
        ev[2].action==3 && ev[3].action==0 && ev[3].x==183 && ev[3].y==400);
    t.s.finger=8;t.frame();assert(ev[4].action==3 && ev[5].action==0);
    t.s.touch=false;t.frame();assert(ev.back().action==1 && t.p.actions.empty());
    t.frame();t.key(0);assert(!t.p.look);
    t.s.right={};t.frame();t.s.right={1,0};t.frame();assert(t.p.look.x==80);
    t.s.connected=false;t.frame();assert(!t.p.look);
    t.s.touch=true;t.frame();assert(ev.back().action==0);
    t.s.focused=false;t.frame();assert(ev.back().action==3);
    t.s.focused=true;t.frame();assert(ev.back().action==3);
}
static void interruption(){
    Test t;t.p.ctx.screen=Menus;t.pulse(Up);t.key(A);assert(t.p.held);
    t.s.typing=true;t.frame();assert(!t.p.held);t.s.typing=false;t.frame();t.key(0);
    assert(t.p.actions.empty() && !t.p.decisions);
    t.p.ctx.screen=Field;t.frame();t.s.left={1,0};for(int i=0;i<4;i++)t.frame();assert(t.p.motion.x==1);
    t.s.focused=false;t.key(A);t.s.focused=true;
    for(int i=0;i<4;i++)t.frame();
    assert(!t.p.motion && t.p.actions.empty());
    t.s.left={};t.key(0);t.s.left={1,0};t.frame();assert(t.p.motion.x==1);
    t.frame(1800);assert(!t.p.motion);t.frame();assert(!t.p.motion);
    t.s.left={};t.frame();t.s.left={1,0};t.frame();t.p.available=false;t.frame();
    assert(!t.p.motion);
}
static void promptToPointer(){
    Test t;t.p.ctx.screen=Menus;t.p.ctx.state.confirm=true;
    t.key(A);assert(t.p.actions.size()==1 && t.p.actions.front()==PAD_BTN_A);
    t.s.right={.5f,0};t.frame();assert(t.p.touch.empty());
    auto m=t.key(0);assert(m.show && m.manual);
    t.key(A);assert(t.p.touch.size()==1 && t.p.touch.back().action==0);
    t.s.right={};t.key(0);assert(t.p.touch.back().action==1);
    m=t.key(Down);assert(m.show && !m.manual);
    t.key(0);t.pulse(A);assert(t.p.decisions==1 && t.p.actions.size()==1);
    t.p.ctx.state.popover=1;t.pulse(B);assert(t.p.actions.back()==PAD_BTN_B);
}
static void realRanking(){
    using namespace pad_native_game::desktop_focus;
    items={{nullptr,Tap,50,80},{nullptr,Click,90,52},{nullptr,Gesture,53,120},
           {nullptr,Backdrop,51,50},{nullptr,Tap,45,95}};
    assert(nearest(50,50,1)==0 && nearest(50,50,4)==1 && nearest(50,50,3)==-1);
    items.clear();
}
int main(){
    analog();menus();actionEdges();ownership();interruption();promptToPointer();realRanking();
    puts("PASS Switch controls: sticks, UI repeat, Bunker routes, pointer ownership, interruption, focus geometry");
}
