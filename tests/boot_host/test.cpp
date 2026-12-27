// Execute the actual entry point with model services. Run in an empty temporary directory.
#include <cassert>
#include <filesystem>
#include <fstream>
#include <vector>
#define REIN_VERSION "host"
#define main runReinNX
#include "../../native/main.cpp"
#undef main
namespace fs=std::filesystem;
static bool touch,lan,attempt,healthy=true,romOK=true;
static unsigned width,height,fps,probes;
static std::string events;
namespace startupdiag {Result open(const char*){return 0;} void close(){events+='C';}}
void openJournal(){events="J";attempt=touch=false;probes=0;}
void closeJournal(){events+='E';}
const char* journalPath(){return "test.log";}
const char* gamePath(){return "sdmc:/rein-nx/content";}
void nxLog(const std::string&){}
void nxMemory(const char*){}
unsigned hosversionGet(){return 0x16010000;}
unsigned appletGetAppletType(){return 1;}
void padConfigureInput(int,int){}
void padInitializeAny(PadState*){}
void hidInitializeTouchScreen(){touch=true;}
void padUpdate(PadState*){assert(false);}
u64 padGetButtonsDown(PadState*){assert(false);return 0;}
bool appletMainLoop(){assert(events.back()=='!');return false;}
void consoleInit(void*){events+='!';}
void consoleUpdate(void*){}
void consoleExit(void*){}
void svcSleepThread(s64){assert(false);}
u64 armGetSystemTick(){return 1;}
Result svcGetInfo(u64*,int,int,int){return 0;}
void svcExitProcess(){throw 42;}
const SocketConfig* socketGetDefaultInitConfig(){static SocketConfig c{3};return &c;}
Result socketInitialize(const SocketConfig* c){assert(c->num_bsd_sessions==6);return 0;}
Result socketInitializeDefault(){assert(false);return 1;}
void socketExit(){}
Result romfsInit(){return !romOK;}
void romfsExit(){}
void SDL_SetMainReady(){}
int SDL_Init(int){events+='S';return 0;}
const char* SDL_GetError(){return "";}
void SDL_Quit(){}
bool nxSetBunkerHost(const char* ip){lan=*ip;return std::string(ip)!="invalid";}
bool nxHasBunkerHost(){return lan;}
int nxProbeBunkerPort(unsigned,int*){assert(lan);probes++;return 0;}
bool serverStart(const std::string& root,int h,int g,const std::string& save){
    assert(root=="sdmc:/rein-nx/content/server" && save=="sdmc:/rein-nx/save");
    assert(!lan && h==8080 && g==8003);events+='B';return true;
}
bool serverHealth(int){return healthy;}
void serverQuiesce(){events+='Q';}
void serverStop(){events+='X';}
bool guestAttempted(){return attempt;}
void setRenderSize(unsigned w,unsigned h){width=w;height=h;}
void setRenderLimit(unsigned f){fps=f;}
bool runModules(bool execute,std::string&){
    assert(touch && execute && !attempt);attempt=true;events+='U';return true;
}
void run(const std::string& expected){
    try {runReinNX(0,nullptr);} catch(int n){assert(n==42 && attempt);}
    assert(events==expected);
}
void settings(int slot,unsigned seq,unsigned w,bool broken){
    Settings s;s.sequence=seq;s.width=w;s.fps=60;
    s.crc=crc32(0,(const Bytef*)&s,offsetof(Settings,crc))^broken;
    std::ofstream("sdmc:/rein-nx/settings"+std::to_string(slot)+".bin",std::ios::binary).write((char*)&s,sizeof s);
}
int main(){
    assert(!fs::exists("sdmc:"));
    fs::create_directories("sdmc:/rein-nx/content/server");
    run("JSUQCE");assert(width==1280 && height==720 && fps==30 && !probes);
    std::ofstream("sdmc:/rein-nx/540p.flag").close();
    run("JSUQCE");assert(width==960 && height==540 && fps==30);
    fs::remove("sdmc:/rein-nx/540p.flag");
    run("JSUQCE");assert(width==1280 && height==720 && fps==30);
    std::ofstream("sdmc:/rein-nx/content/server/player.seed")<<"seed";
    settings(1,1,960,false);settings(0,2,1280,true);
    run("JSBUQCE");assert(width==960 && height==540 && fps==60 && !probes);
    healthy=false;run("JSB!CEX");
    std::ofstream("sdmc:/rein-nx/bunker-host.txt")<<"192.168.1.2\r\n";
    run("JSUQCE");assert(probes==3);
    std::ofstream("sdmc:/rein-nx/bunker-host.txt")<<"invalid";
    run("JS!CEX");
    romOK=false;run("J!CEX");
    puts("PASS: direct boot, local seed, settings fallback, LAN override, error paths, no menu input.");
}
