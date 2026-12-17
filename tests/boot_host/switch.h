#pragma once
#include "../diag_host/switch.h"
enum { HidNpadStyleSet_NpadStandard=1, HidNpadStyleTag_NpadJoyLeft=2,
       HidNpadStyleTag_NpadJoyRight=4, InfoType_AslrRegionSize=1,
       InfoType_StackRegionSize=2, CUR_PROCESS_HANDLE=3 };
struct SocketConfig { unsigned num_bsd_sessions; };
const SocketConfig* socketGetDefaultInitConfig();
Result socketInitialize(const SocketConfig*);
Result socketInitializeDefault();
void socketExit();
Result romfsInit();
void romfsExit();
void hidInitializeTouchScreen();
void padConfigureInput(int,int);
u64 padGetButtonsDown(PadState*);
Result svcGetInfo(u64*,int,int,int);
bool appletMainLoop();
unsigned appletGetAppletType();
unsigned hosversionGet();
inline unsigned HOSVER_MAJOR(unsigned n){return n>>24;}
inline unsigned HOSVER_MINOR(unsigned n){return (n>>16)&255;}
inline unsigned HOSVER_MICRO(unsigned n){return (n>>8)&255;}
void consoleInit(void*);
void consoleExit(void*);
void consoleUpdate(void*);
