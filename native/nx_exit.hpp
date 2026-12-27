#pragma once
#include <switch.h>

// The guest has live Unity and IL2CPP workers and cannot safely unwind into
// the homebrew loader or run global destructors. Use the same *process exit*
// requests as libnx _appletSelfExit/_appletExitProcessAndReturn while the
// sessions still exist. Horizon terminates the process after the successful IPC.
namespace nxexit {
[[noreturn]] inline void finish(){
#if defined(__SWITCH__) || defined(RNX_EXIT_MOCK)
    auto type=appletGetAppletType();
    Service* s=nullptr;
    unsigned command=0;
    if(type==AppletType_Application||type==AppletType_SystemApplication)
        s=appletGetServiceSession_SelfController();
    else if(type==AppletType_LibraryApplet){
        s=appletGetServiceSession_LibraryAppletSelfAccessor();command=10;
    }
    if(s && serviceIsActive(s) && R_SUCCEEDED(serviceDispatch(s,command))){
        for(;;)svcSleepThread(1000000000LL);
    }
#endif
    svcExitProcess();
}
}
