// Global 3.7.1. OpenVideoFromFile returns a bool, which the game's async
// loader discards. Remember only a failed open on the same MediaPlayer.
// Exit via each coroutine's normal callback/cleanup path. Do not change
// IsFinished, forge a played-movie RPC or alter successfully opened movies.
namespace {
constexpr uint32_t movieGate=pad+count*32;
static_assert(movieGate+16<=0x6ad8000);
struct MovieResult {uintptr_t value,continuation;};
struct MovieSlot {uintptr_t player; bool rejected; bool book;};
MovieSlot movies[8]{};
std::atomic_flag movieLock=ATOMIC_FLAG_INIT;
unsigned movieNext=0;
bool failedOpen(uintptr_t player,int opened,bool book=false){
    if(!player)return false;
    while(movieLock.test_and_set(std::memory_order_acquire)){}
    MovieSlot* hit=nullptr;
    for(auto& m:movies)if(m.player==player){hit=&m;break;}
    if(opened>=0){
        if(!hit)hit=&movies[movieNext++ % 8];
        *hit={player,opened==0,book};
    }
    const bool failed=hit && hit->rejected && (!book || hit->book);
    if(failed && opened<0)hit->rejected=false;
    movieLock.clear(std::memory_order_release);
    return failed;
}
uintptr_t movieField(uintptr_t obj,size_t off){
    uintptr_t x=0;
    if(obj)memcpy(&x,reinterpret_cast<const void*>(obj+off),sizeof x);
    return x;
}
void movieLog(uintptr_t player,bool ok){
    // IL2CPP System.String path at MediaPlayer.m_VideoPath. No full paths in logs.
    auto str=movieField(player,0x20);
    char file[97]={};
    if(str){
        int32_t n=0;
        memcpy(&n,(void*)(str+16),4);
        if(n>0 && n<=4096){
            int pos=0;
            for(int i=n>96?n-96:0;i<n;++i){
                uint16_t c;
                memcpy(&c,(void*)(str+20+2*i),2);
                if(c=='?'||c=='#')break;
                if(c=='/'||c=='\\'){pos=0;continue;}
                file[pos++]=c>=32 && c<127?char(c):'?';
            }
            file[pos]=0;
        }
    }
    compatLogFmt("MOVIE AVPro open=%d player=%lx file=%s",int(ok),player,file);
}
}
extern "C" MovieResult nxMovieRoute(uintptr_t link,uintptr_t media,uintptr_t dark20,uintptr_t dark21,uintptr_t result,uintptr_t frame,uintptr_t title){
    const auto site=link-imageBase-4;
    int saved=errno;
    if(site==0x391838c || site==0x3918394){
        bool ok=site==0x391838c;
        auto caller=movieField(frame,0x58);
        failedOpen(media,int(ok),caller==imageBase+0x2b42bbc || caller==imageBase+0x2b435dc);
        movieLog(media,ok);
        if(caller>=imageBase && caller-imageBase<pad)
            compatLogFmt("MOVIE open caller=%lx",caller-imageBase);
        errno=saved;
        return {uintptr_t(ok),link}; // replay displaced MOV, incl. failure
    }
    // CreateBookAsync polls the control interface after the async open and
    // again after the fallback open. Both loops use the same title object.
    // Replay LDR X0,[X8,#0x50]. Only a rejected book open on this player
    // enters the game's own skip block, which sets the act flag and resolves
    // the task. UpdateBookAsync and WaitActAsync both honor that flag.
    if(site==0x2b433f0 || site==0x2b43b88){
        auto player=movieField(title,0x50);
        if(failedOpen(player,-1,true)){
            link=imageBase+0x2b43c18;
            compatLogFmt("MOVIE Picturebook rejected at %lx player=%lx -> native skip",site,player);
        }
        errno=saved;
        return {player,link};
    }
    // Framework.Render.Movie waits for event 4 even if Open returned false.
    // In that case run the existing completion delegate, Yield and SetResult.
    // Successful opens replay ADRP X8 through the entry veneer.
    if(site==0x32904ac || site==0x321c91c){
        const bool framework=site==0x32904ac;
        auto player=movieField(framework?dark20:dark21,0x18);
        if(!(result&1)){
            failedOpen(player,-1);
            auto callback=framework?0x3290544u:0x321ca80u;
            compatLogFmt("MOVIE rejected at %lx, completing via %x",site,callback);
            link=imageBase+callback;
        }
        errno=saved;
        return {framework?imageBase+0x73dc000u:player,link};
    }
    // Displaced LDR at the beginning of the IsFinished loop. X19 holds
    // the state machine; media is only X19 at the two Open return sites.
    // The start delegate already ran. A rejected video can also block
    // inside the fade before reaching the IsFinished loop.
    bool fade=site==0x321bdc4;
    auto player=movieField((fade||site==0x321bed8)?dark20:dark21,0x10);
    if(failedOpen(player,-1)){
        auto resume=(fade||site==0x321bed8)?0x321c078u:site==0x321c308?0x321c394u:0x321b8acu;
        compatLogFmt("MOVIE unavailable: leaving wait site=%lx callback=%x",site,resume);
        link=imageBase+resume;
    }
    errno=saved;
    return {fade?movieField(media,0x48):player,link};
}
// Each site has saved LR in its own prologue and has no live volatile
// values across the displaced MOV/LDR. Preserve the AAPCS64 nonvolatiles.
extern "C" void nxMovieEntry();
asm(R"(
.pushsection .text.nxMovieEntry,"ax",%progbits
.balign 4
.global nxMovieEntry
.type nxMovieEntry,%function
nxMovieEntry:
 stp x29,x30,[sp,#-16]!
 mov x29,sp
 mov x6,x8
 mov x4,x0
 add x5,sp,#16
 mov x0,x30
 mov x1,x19
 mov x2,x20
 mov x3,x21
 bl nxMovieRoute
 mov x16,x1
 mov x8,x0
 mov x1,x0
 ldp x29,x30,[sp],#16
 br x16
.size nxMovieEntry,.-nxMovieEntry
.popsection
)");
static bool movieInstall(uint8_t* mem){
    // Signatures cover the exact control flow, player layout and callbacks.
    struct Range {uint32_t start,size,fnv;};
    constexpr Range checks[]={
        {0x2b42f28,0xe44,0x510249dfu},
        {0x2b43f30,0x75c,0x5d78fcc5u},
        {0x2b44698,0x2ec,0xa76ee8b3u},
        {0x32903fc,0x2fc,0xbddb12f4u},
        {0x32903ec,0x10,0x0ec3cd8du},
        {0x321c868,0x334,0xaa3602d5u},
        {0x39181a8,0x20c,0xc389f25fu},
        {0x391866c,0x44,0x3de7b0d5u},
        {0x321bbc4,0x5f4,0x62059742u},
        {0x321c1c4,0x304,0xa8d2a936u},
        {0x321b700,0x2b8,0xa2b43307u},
        {0x321fb50,0x38,0x4693183bu},
    };
    for(auto r:checks){
        uint32_t h=2166136261u;
        for(uint32_t i=0;i<r.size;i++)h=(h^mem[r.start+i])*16777619u;
        if(h!=r.fnv)return false;
    }
    for(unsigned i=0;i<16;++i)if(mem[movieGate+i])return false;
    uint32_t gate[]={0x58000050,0xd61f0200}; // ldr x16, +8 / br x16
    uintptr_t entry=(uintptr_t)nxMovieEntry;
    memcpy(mem+movieGate,gate,8);
    memcpy(mem+movieGate+8,&entry,8);
    constexpr uint32_t sites[]={0x391838c,0x3918394,0x321bed8,0x321c308,0x321b820,0x321c91c,0x32904ac,0x321bdc4,0x2b433f0,0x2b43b88};
    for(uint32_t pc:sites){
        uint32_t bl=0x94000000u|((movieGate-pc)>>2);
        memcpy(mem+pc,&bl,4);
    }
    return true;
}
