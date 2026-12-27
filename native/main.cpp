#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <switch.h>
#include <zlib.h>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include "platform.hpp"
#include "diagnostics.hpp"
#include "net_abi.hpp"
#include "server.hpp"
#include "nx_exit.hpp"

namespace {
PadState pad;

// Preserve both settings slots written by the old diagnostics menu.
struct Settings {
    uint32_t magic=0x31584e52, sequence=0, width=1280, fps=30, crc=0;
};
Settings readSettings() {
    Settings best;
    for (int i=0; i<2; ++i) {
        char path[80];
        snprintf(path,sizeof(path),"sdmc:/rein-nx/settings%d.bin",i);
        FILE* file=fopen(path,"rb");
        if (!file) continue;
        Settings s;
        bool read=fread(&s,1,sizeof(s),file)==sizeof(s);
        fclose(file);
        if (read && s.magic==best.magic && s.sequence>best.sequence &&
            (s.width==960 || s.width==1280) && (s.fps==30 || s.fps==60) &&
            s.crc==crc32(0,reinterpret_cast<const Bytef*>(&s),offsetof(Settings,crc)))
            best=s;
    }
    return best;
}

bool launch(bool sockets, std::string& status) {
    char ip[64]{};
    if (FILE* cfg=fopen("sdmc:/rein-nx/bunker-host.txt","r")) {
        if (fgets(ip,sizeof(ip),cfg)) ip[strcspn(ip,"\r\n")]=0;
        fclose(cfg);
    }
    if (!nxSetBunkerHost(ip)) {
        status="Check the IPv4 address in /rein-nx/bunker-host.txt.";
        return false;
    }
    // Preserve the explicit LAN opt-in. Never probe external hosts by default.
    if (nxHasBunkerHost()) {
        nxLog(std::string("GAME backend Bunker LAN ")+ip);
        const auto start=armGetSystemTick();
        if (sockets) for (unsigned port : {8003u,8080u,3000u}) {
            int http=-1, err=nxProbeBunkerPort(port,&http);
            nxLog("BUNKER relay TCP port="+std::to_string(port+10000)+" errno="+std::to_string(err)+
                  (http<0?"":" HTTP health="+std::to_string(http)));
        }
        nxLog("STAGE Bunker LAN probes ms="+std::to_string(armTicksToNs(armGetSystemTick()-start)/1000000));
    } else {
        const std::string dir=std::string(gamePath())+"/server";
        if (FILE* seed=fopen((dir+"/player.seed").c_str(),"rb")) {
            fclose(seed);
            if (!sockets || !serverStart(dir,8080,8003,"sdmc:/rein-nx/save") || !serverHealth()) {
                status="Local Bunker failed to start. Check LOCAL and APB in the log.";
                return false;
            }
            nxLog("GAME backend local Bunker seed 2.0.1, offline preview");
        } else {
            nxLog("GAME no player.seed found, launching APK-only test without a server");
        }
    }
    u64 aslr=0,stack=0;
    auto aslrRc=svcGetInfo(&aslr,InfoType_AslrRegionSize,CUR_PROCESS_HANDLE,0);
    auto stackRc=svcGetInfo(&stack,InfoType_StackRegionSize,CUR_PROCESS_HANDLE,0);
    nxLog("VA aslr_bytes="+std::to_string(aslr)+" stack_region_bytes="+std::to_string(stack)+
          " rc="+std::to_string(aslrRc)+"/"+std::to_string(stackRc));
    auto settings=readSettings();
    if(FILE* opt=fopen("sdmc:/rein-nx/540p.flag","rb")){
        fclose(opt);settings.width=960;
    }
    setRenderLimit(settings.fps);
    setRenderSize(settings.width,settings.width==1280?720:540);
    nxLog("BOOT direct Unity launch "+std::to_string(settings.width)+" wide, "+std::to_string(settings.fps)+" FPS");
    return runModules(true,status);
}

// Never take ownership of the display after launching guest threads.
void reportFailure(const std::string& status) {
    consoleInit(nullptr);
    printf("ReinNX " REIN_VERSION "\n\n%s\n\nLog: %s\n\nPress + to exit.\n", status.c_str(), journalPath());
    consoleUpdate(nullptr);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad)&HidNpadButton_Plus) break;
        svcSleepThread(16000000);
    }
    consoleExit(nullptr);
}
}

int main(int,char**) {
    openJournal();
    auto diagRc=startupdiag::open(journalPath());
    nxLog("DIAGNOSTICS reporter rc="+std::to_string(diagRc));
    nxLog("BOOT rein-nx " REIN_VERSION);
    nxMemory("boot");
    auto fw=hosversionGet();
    nxLog("FW "+std::to_string(HOSVER_MAJOR(fw))+"."+std::to_string(HOSVER_MINOR(fw))+"."+std::to_string(HOSVER_MICRO(fw))+" applet="+std::to_string(appletGetAppletType()));
    padConfigureInput(8,HidNpadStyleSet_NpadStandard|HidNpadStyleTag_NpadJoyLeft|HidNpadStyleTag_NpadJoyRight);
    padInitializeAny(&pad);
    hidInitializeTouchScreen();

    // Local service loops may poll concurrently with UnityWebRequest, gRPC and eventfd.
    auto socketConfig=*socketGetDefaultInitConfig();
    socketConfig.num_bsd_sessions=6;
    Result netRc=socketInitialize(&socketConfig);
    if (R_FAILED(netRc)) {
        nxLog("NET BSD pool init rc="+std::to_string(netRc)+" retry defaults");
        socketConfig=*socketGetDefaultInitConfig();
        netRc=socketInitializeDefault();
    }
    const bool sockets=R_SUCCEEDED(netRc);
    nxLog("NET BSD sessions="+std::to_string(socketConfig.num_bsd_sessions)+" rc="+std::to_string(netRc));
    const Result rom=romfsInit();
    SDL_SetMainReady();
    std::string status;
    bool ok=false;
    if (R_FAILED(rom)) {
        status="Cannot mount the built-in RomFS. Replace rein-nx.nro.";
    } else {
        // Unity creates the first EGL surface. Do not allocate a launcher window.
        if (SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO|SDL_INIT_JOYSTICK)!=0)
            nxLog(std::string("SDL init: ")+SDL_GetError());
        ok=launch(sockets,status);
    }
    nxLog("RESULT "+status);
    if (!ok && !guestAttempted()) reportFailure(status);
    if(guestAttempted()){serverQuiesce();nxLog("EXIT Horizon request, server drained");}
    nxLog("EXIT");
    startupdiag::close();
    closeJournal();
    if (guestAttempted()) nxexit::finish();
    serverStop();
    if (sockets) socketExit();
    SDL_Quit();
    if (R_SUCCEEDED(rom)) romfsExit();
    return 0;
}
