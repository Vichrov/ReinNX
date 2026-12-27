#include <cassert>
#include <cstdio>
#define RNX_EXIT_MOCK 1
#include <switch.h>
enum { AppletType_Application=0, AppletType_LibraryApplet=2, AppletType_SystemApplication=4 };
struct Service {int id;};
static Service self{1},library{2};
static int mode,called,result;
static bool active;
unsigned appletGetAppletType(){return mode;}
Service* appletGetServiceSession_LibraryAppletSelfAccessor(){return &library;}
Service* appletGetServiceSession_SelfController(){return &self;}
bool serviceIsActive(Service*){return active;}
Result serviceDispatch(Service* s,unsigned command){called=100*s->id+command;return result;}
void svcSleepThread(s64){throw 1;}
void svcExitProcess(){throw 2;}
#include "../native/nx_exit.hpp"
void test(int app,bool live,int rc,int ipc,int end){
    mode=app;active=live;result=rc;called=-1;
    try{nxexit::finish();}catch(int n){assert(n==end&&called==ipc);}
}
int main(){
    test(0,true,0,100,1);test(4,true,0,100,1);test(2,true,0,210,1);
    test(0,false,0,-1,2);test(0,true,1,100,2);test(9,true,0,-1,2);
    puts("PASS Horizon exit: application, system, applet, unavailable or rejected IPC");
}