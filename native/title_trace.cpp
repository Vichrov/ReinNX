// Global 3.7.1, observe title transitions without changing their result.
// Install only before publish. Each probe moves a single PC-independent
// stack prologue into unused alignment space after the executable segment.
#ifdef __SWITCH__
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cerrno>
extern void compatLogFmt(const char*,...);
namespace {
struct Point {uint32_t rva,signature; const char* name;};
constexpr Point points[]={
    {0x2c51534,0xe34b2e66u,"Loader.EndLoad"},
    {0x2c513f4,0xe34b2e66u,"Loader.StartLoad"},
    {0x2c50f78,0xd0c60c35u,"Loader.Completed"},
    {0x306890c,0x58385db9u,"InGameHeaderAction.Start"},
    {0x53f4d84,0x15d4f7f2u,"LocalizeTime.GetLocalTimeZoneId"},
    {0x2794a30,0xb5a97fb8u,"HandleNet.ShowStayError"},
    {0x2794aec,0x6d43c290u,"HandleNet.ShowMoveFunctionTopError"},
    {0x2794bb4,0xa1954629u,"HandleNet.ShowMoveTitleError"},
    {0x2794c88,0x05413183u,"HandleNet.ShowMoveTitleMaintenanceError"},
    {0x2794d24,0x05413183u,"HandleNet.ShowMoveTitlePermissionDeniedErrorAsync"},
    {0x2794dc0,0x05413183u,"HandleNet.ShowAuthRetryError"},
    {0x2794e5c,0xb38662b4u,"HandleNet.ShowClientFatalError"},
    {0x2794f04,0x47d51dcbu,"HandleNet.ShowOtherFatalError"},
    {0x2794fbc,0x05413183u,"HandleNet.ShowRetryErrorDialog"},
    {0x2795058,0xfc3f91d9u,"HandleNet.ShowDownloadErrorDialog"},
    {0x2795104,0xd537a3b5u,"HandleNet.ShowAssetErrorRetryDialog"},
    {0x2795794,0x05413183u,"HandleNet.OnTitleErrorAsync"},
    {0x2795830,0xb38662b4u,"HandleNet.OnAuthRetryErrorAsync"},
    {0x27958d8,0x05413183u,"HandleNet.OnOtherFatalAsync"},
    {0x2795a10,0x47d51dcbu,"HandleNet.ShowStayErrorDialog"},
    {0x2795ac0,0xbb996f96u,"HandleNet.ShowErrorDialog"},
    {0x27e0020,0xfd4df5beu,"IGamePlayService.CheckBeforeGamePlayAsync"},
    {0x292c10c,0x53e4ac45u,"OnFinish"},
    {0x292c544,0xdbfc7dedu,"OnFirstDownload"},
    {0x292cf3c,0xaeadc546u,"OnGraphicQualitySetting"},
    {0x292d63c,0x3f5d24abu,"OnRegistUserName"},
    {0x2ed49cc,0x05413183u,"CommonDialogManager.ShowAssetError"},
    {0x2ed4a68,0x05413183u,"CommonDialogManager.ShowAssetFatalError"},
    {0x2ed4b04,0x05413183u,"CommonDialogManager.ShowAssetStorageFullError"},
    {0x2ed4ba0,0x300d582eu,"CommonDialogManager.ShowAssetError"},
    {0x2ed4c78,0x300d582eu,"CommonDialogManager.ShowOctoDatabaseError"},
    {0x2ed4d50,0x2bddf9b6u,"CommonDialogManager.ShowAssetStorageFullError"},
    {0x2ed4e44,0x2bddf9b6u,"CommonDialogManager.ShowAssetFatalError"},
    {0x2ed6a60,0x94335a30u,"ShowOctoDatabaseError"},
    {0x2ed8c14,0x2bddf9b6u,"DialogHelper.ShowDialogConfirmDownload"},
    {0x30bdb44,0x75f17eccu,"Title.OnComplete"},
    {0x30bdb98,0x05413183u,"Title.OnFinish"},
    {0x30bdc34,0xb5c8abf9u,"Title.OnFirstDownload"},
    {0x30bf7dc,0xf5cf09a7u,"GetFirstDownloadSizeAsync"},
    {0x30d2470,0x71834e21u,"CalculatorAsset.IsFatalErrorCode"},
    {0x3e44104,0x99576e19u,"GamePlayServiceClient.CheckBeforeGamePlayAsync"},
    {0x3e4419c,0xa788fbf0u,"GamePlayServiceClient.CheckBeforeGamePlayAsync"},
    {0x2d94d84,0xd537a3b5u,"DarkNetworkError.ctor"},
    {0x36371a8,0x2a740837u,"AssetBundleLookupTableOctoDatabase.DownloadErrorHandler"},
    {0x3d949a4,0xd537a3b5u,"AsyncLoadException.ctor"},
    {0x3da0138,0x58385db9u,"Error.ctor"},
    {0x3da5670,0x58385db9u,"DownloadErrorCode.ConvertErrorCode"},
    {0x4c29c60,0xd537a3b5u,"NamedError.ctor"},
};
constexpr size_t count=sizeof(points)/sizeof(*points);
constexpr uintptr_t pad=0x6ad79f0;
static_assert(pad+count*32<=0x6ad8000);
std::atomic<unsigned> hits[count]{};
uintptr_t imageBase;
}
extern "C" void nxTitleReport(uintptr_t link,uintptr_t caller,const uintptr_t* args){
    auto index=(link-imageBase-pad-12)/32;
    if(index>=count || hits[index].fetch_add(1)>=8)return;
    const auto& p=points[index];
    int saved=errno;
    // Only small scalar values. Never follow a possibly stale managed pointer.
    auto small=[](uintptr_t v)->int{return v<=0xffff?int(v):-1;};
    compatLogFmt("TITLE %s site=%x caller=%lx small=%d/%d/%d/%d",p.name,p.rva,
        caller>=imageBase && caller-imageBase<pad?caller-imageBase:0,
        small(args[0]),small(args[1]),small(args[2]),small(args[3]));
    errno=saved;
}
extern "C" void nxTitleEntry();
asm(R"(
.pushsection .text.nxTitleEntry,"ax",%progbits
.balign 4
.global nxTitleEntry
.type nxTitleEntry,%function
nxTitleEntry:
 sub sp,sp,#288
 stp x0,x1,[sp]
 stp x2,x3,[sp,#16]
 stp x4,x5,[sp,#32]
 stp x6,x7,[sp,#48]
 stp x8,x9,[sp,#64]
 stp x10,x11,[sp,#80]
 stp x12,x13,[sp,#96]
 stp x14,x15,[sp,#112]
 stp x17,x18,[sp,#128]
 stp x29,x30,[sp,#144]
 stp q0,q1,[sp,#160]
 stp q2,q3,[sp,#192]
 stp q4,q5,[sp,#224]
 stp q6,q7,[sp,#256]
 mov x0,x30
 ldr x1,[sp,#296]
 mov x2,sp
 bl nxTitleReport
 ldp q6,q7,[sp,#256]
 ldp q4,q5,[sp,#224]
 ldp q2,q3,[sp,#192]
 ldp q0,q1,[sp,#160]
 ldp x29,x30,[sp,#144]
 ldp x17,x18,[sp,#128]
 ldp x14,x15,[sp,#112]
 ldp x12,x13,[sp,#96]
 ldp x10,x11,[sp,#80]
 ldp x8,x9,[sp,#64]
 ldp x6,x7,[sp,#48]
 ldp x4,x5,[sp,#32]
 ldp x2,x3,[sp,#16]
 ldp x0,x1,[sp]
 add sp,sp,#288
 ret
.size nxTitleEntry,.-nxTitleEntry
.popsection
)");
#include "movie_wait.inc"
extern "C" unsigned nxTraceTitle(uint8_t* mem,uintptr_t base,size_t end){
    if(!mem || !base || end!=0x6ad79ec)return 0;
    for(size_t i=0;i<32*count;i++)if(mem[pad+i])return 0;
    for(auto& p:points){
        uint32_t hash=2166136261,op;
        for(unsigned j=0;j<16;++j)hash=(hash^mem[p.rva+j])*16777619u;
        memcpy(&op,mem+p.rva,4);
        if(hash!=p.signature || ((op&0xffc003ff)!=0xd10003ff &&
           (op&0xffc003e0)!=0xa98003e0 && (op&0xffe00fe0)!=0xf8000fe0))return 0;
    }
    // Global 3.7.1 ThreadPool.InitializeVMTp computes a desktop-sized
    // worker ceiling. Keep the CPU-derived minimum and scheduler intact.
    uint32_t poolHash=2166136261u;
    for(size_t i=0x25c2b60;i<0x25c2bb4;i++)poolHash=(poolHash^mem[i])*16777619u;
    if(poolHash==0x65ab6a97u){
        // mov w9,#12 / cmp w0,w9 / csel w9,w0,w9,gt
        constexpr uint32_t limit[]={0x52800189,0x6b09001f,0x1a89c009};
        memcpy(mem+0x25c2b8c,limit,sizeof limit);
        compatLogFmt("OCTO IL2CPP worker pool ceiling=max(12,cores)");
    }else compatLogFmt("OCTO worker pool signature mismatch");
    imageBase=base;
    auto branch=[](uint32_t from,uint32_t to){return 0x14000000u|(((to-from)>>2)&0x03ffffffu);};
    for(size_t i=0;i<count;i++){
        uint32_t pc=points[i].rva,slot=pad+i*32;
        // stp x16,lr; ldr x16,literal; blr x16; ldp x16,lr; original; b pc+4
        uint32_t code[]={0xa9bf7bf0,0x580000b0,0xd63f0200,0xa8c17bf0,0,branch(slot+20,pc+4)};
        memcpy(code+4,mem+pc,4);
        memcpy(mem+slot,code,sizeof code);
        uintptr_t entry=(uintptr_t)nxTitleEntry;
        memcpy(mem+slot+24,&entry,8);
        auto b=branch(pc,slot);
        memcpy(mem+pc,&b,4);
    }
    compatLogFmt("MOVIE failed-open guard=%d", int(movieInstall(mem)));
    return count;
}
#endif
