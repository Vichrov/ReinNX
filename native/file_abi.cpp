#include "file_abi.hpp"
#include "octo_stat.hpp"
#include "apk_assets.hpp"
#include "bunker_profile.hpp"
#ifdef __SWITCH__
#include "process_stat.hpp"
#include "timing.hpp"
#include "frame_cost.hpp"
#include "vm_abi.hpp"
#include <sys/iosupport.h>
#endif
#include <cerrno>
#include <atomic>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <new>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
extern void compatLogFmt(const char*, ...);

namespace guestfs {
static OctoStat octoStats;
void invalidateOcto(const std::string& p){octoStats.invalidate(p);}
namespace {
bool under(const char* path,const char* root){
    size_t n=std::strlen(root);
    return !std::strncmp(root,path,n) && (!path[n] || path[n]=='/');
}
}
static std::atomic<unsigned> fileMask{0022};
unsigned checkedUmask(unsigned mode){
    if(mode & ~0777u) std::abort();
    return fileMask.exchange(mode);
}
unsigned creationMode(unsigned mode){return mode & ~fileMask.load();}
std::string path(const char* raw){
    if(!raw)return {};
#ifdef __SWITCH__
    if(!std::strncmp(raw,"/proc/",6)){auto snapshot=processstat::snapshot(raw);if(!snapshot.empty())return snapshot;}
    if(!std::strcmp(raw,"/proc/self/stat")){
        const char* record=processstat::path();
        if(record)return record;
    }
#endif
    // Android getcwd() is "/". Make absolute versions of our device
    // names round-trip through stat/access/open as well as mkdir.
    // A native backend may pass a decoded absolute path, a file URI, or
    // an older sdmc path. Only unwrap local URIs under our own data root.
    if(!std::strncmp(raw,"file:///",8) && under(raw+7,androidData))raw+=7;
    else if(!std::strncmp(raw,"file:/",6) && under(raw+5,androidData))raw+=5;
    const char* stripped=raw;
    while(*stripped=='/')++stripped;
    if(under(stripped,"sdmc:"))raw=stripped;
    if(under(raw,"sdmc:/rein-nx/save")){
        const char* nested=std::strstr(raw,"/sdmc:/rein-nx/save");
        while(nested && under(nested+1,"sdmc:/rein-nx/save")){
            raw=nested+1;
            nested=std::strstr(raw,"/sdmc:/rein-nx/save");
        }
    }
    // Ordinary Octo requests cannot reference APK entries or the Bunker
    // il2cpp override. Avoid constructing two APK paths per stat/open.
    constexpr char octo[]="sdmc:/rein-nx/save/octo/v1";
    if(under(raw,octo))return raw;
    if(under(raw,androidData)){
        const char* tail=raw+sizeof(androidData)-1;
        if(under(tail,"/octo/v1") && !std::strpbrk(tail,":\\") && !std::strstr(tail,"/.."))
            return std::string("sdmc:/rein-nx/save")+tail;
    }
    std::string host;
    constexpr char content[]="sdmc:/rein-nx/content";
    constexpr char save[]="sdmc:/rein-nx/save";

    const std::string apk=bunker::path("sdmc:/rein-nx/content/base.apk");
    const std::string apkAssets=apk+"/assets";
    const char* member=nullptr;
    if(under(raw,apkAssets.c_str())) member=raw+apk.size()+1;
    else if(under(raw,"assets") || under(raw,"/assets")) member=raw+(raw[0]=='/');
    if(member){
        // Unity's serialized-object loader sometimes joins the data directory
        // with an already APK-qualified name (sdmc: is relative to Android).
        // Strip a repeated package root only at that exact directory boundary.
        constexpr char dataRoot[]="assets/bin/Data/";
        while(!std::strncmp(member,dataRoot,sizeof(dataRoot)-1)){
            const char* nested=member+sizeof(dataRoot)-1;
            if(!under(nested,apkAssets.c_str())) break;
            member=nested+apk.size()+1;
        }
        host=std::string(content)+"/"+member;
    }
    else if(under(raw,"/il2cpp"))host=std::string(save)+raw;
    else if(under(raw,androidData)){
        const char* suffix=raw+sizeof(androidData)-1;
        if(std::strchr(suffix,':') || std::strchr(suffix,'\\') ||
           (std::string(suffix)+"/").find("/../")!=std::string::npos){
            errno=EACCES;return {};
        }
        host=std::string(save)+suffix;
    }
    else host=raw;
    constexpr char ilCache[]="sdmc:/rein-nx/save/il2cpp";
    if(bunker::active() && under(host.c_str(),ilCache))
        host.insert(sizeof(ilCache)-1,"-bunker");
    return bunker::path(host.c_str());
}
static std::string resolveRead(const char* name,struct stat* first,bool* valid){
    if(name && !std::strncmp(name,"/sys/devices/system/cpu/",24)){
        auto file=processstat::snapshot(name);
        if(!file.empty())return file;
    }
    if(name && !std::strncmp(name,"jar:file://",11)){
        std::string prefix=std::string("jar:file://")+bunker::path("sdmc:/rein-nx/content/base.apk")+"!/assets/";
        if(!std::strncmp(name,prefix.c_str(),prefix.size())){
            const char* entry=name+prefix.size();
            std::string resolved;
            if(auto* f=apkassets::open("sdmc:/rein-nx/content/assets",entry,resolved)){
                std::fclose(f);
                compatLogFmt("APK jar opened %s",entry);
                return resolved;
            }
        }
        return name;
    }
    auto local=path(name);
    constexpr char base[]="sdmc:/rein-nx/content/assets";
    if(local.size()<=sizeof(base) || !under(local.c_str(),base))return local;
    std::string resident;
    if(apkassets::resident(base,local.c_str()+sizeof(base),resident))return resident;
    struct stat st{};
    if(!stat(local.c_str(),&st)){
        if(first && valid){*first=st;*valid=true;}
        return local;
    }
    if(errno!=ENOENT && errno!=ENOTDIR)return local;
    std::string cached;
    if(FILE* f=apkassets::open(base,local.c_str()+sizeof(base),cached)){std::fclose(f);return cached;}
    return local;
}
std::string readPath(const char* name){return resolveRead(name,nullptr,nullptr);}
namespace {
// Bionic arm64 uses the asm-generic kernel stat ABI. Newlib has different
// offsets even for st_mode and st_size.
struct GuestStat {
    uint64_t dev,ino;uint32_t mode,nlink,uid,gid;uint64_t rdev,pad;
    int64_t size;int32_t blksize,pad2;int64_t blocks,atime,ansec,mtime,mnsec,ctime,cnsec;uint32_t unused[2];
};
static_assert(sizeof(GuestStat)==128 && offsetof(GuestStat,mode)==16 && offsetof(GuestStat,size)==48);
void copyStat(GuestStat& dst,const struct stat& st){
    dst={};dst.dev=st.st_dev;dst.ino=st.st_ino;dst.mode=st.st_mode;dst.nlink=st.st_nlink;
    dst.uid=st.st_uid;dst.gid=st.st_gid;dst.rdev=st.st_rdev;dst.size=st.st_size;
    dst.blksize=st.st_blksize;dst.blocks=st.st_blocks;dst.atime=st.st_atim.tv_sec;dst.ansec=st.st_atim.tv_nsec;
    dst.mtime=st.st_mtim.tv_sec;dst.mnsec=st.st_mtim.tv_nsec;dst.ctime=st.st_ctim.tv_sec;dst.cnsec=st.st_ctim.tv_nsec;
}
// libnx fsdev_fstat clears st_dev and st_ino. Global IL2CPP compares
// these two 64-bit fields before checking the sharing mask. Provide the
// same logical identity for stat, lstat and fstat. No bypass of FileShare.
static void identify(GuestStat& dst,const std::string& local){
    if(local.compare(0,6,"sdmc:/")!=0)return;
    uint64_t id=14695981039346656037ULL;
    for(size_t i=6;i<local.size();){
        auto end=local.find('/',i);
        if(end==std::string::npos)end=local.size();
        if(end>i && !(end==i+1 && local[i]=='.')){
            id=(id^'/')*1099511628211ULL;
            for(size_t j=i;j<end;++j){
                unsigned char c=local[j];
                if(c>='A' && c<='Z')c+='a'-'A';
                id=(id^c)*1099511628211ULL;
            }
        }
        i=end+1;
    }
    dst.dev=0x53444d43;dst.ino=id?id:1;
}
// These are virtual ancestors of the app directory. Do not give them a
// writable path alias: only metadata and existence probes should see them.
static bool dataAncestor(const std::string& path){
    return path=="/data" || path=="/data/user" || path=="/data/user/0";
}
int statByName(const char* name,struct stat& st,std::string* resolved=nullptr){
#ifdef __SWITCH__
    // Includes resolution of APK, loose and negative paths plus the final
    // stat. Overlaps assets/zip counters and does not include ordinary reads.
    timing::Scope track{timing::pathStat};
    struct MainStat {
        uint64_t start;
        ~MainStat(){if(nxperf::player)nxperf::local.stats.add(armGetSystemTick()-start);}
    } measured{track.start};
#endif
    bool direct=false;
    auto local=resolveRead(name,&st,&direct);
#ifdef __SWITCH__
    if(direct && !nxperf::comparison){
        if(resolved)*resolved=std::move(local);
        return 0;
    }
#endif
    if(dataAncestor(local)){
        st={};st.st_mode=S_IFDIR|0555;st.st_nlink=2;
        if(resolved)*resolved=local;
        return 0;
    }
    bool hit=false;
    int rc=octoStats.lookup(local,st,hit,[](const std::string& p,struct stat& out){
#ifdef __SWITCH__
        // Paths in the writable cache cannot be in the APK asset catalog.
        if(!nxperf::comparison && p.compare(0,sizeof("sdmc:/rein-nx/save/octo/")-1,"sdmc:/rein-nx/save/octo/")==0)
            return ::stat(p.c_str(),&out);
#endif
        return apkassets::assetStat(p,out);
    });
    int err=errno;
#ifdef __SWITCH__
    if(hit && nxperf::player)++nxperf::local.hits;
#endif
    if(under(local.c_str(),"sdmc:/rein-nx/save/octo/v1")){
        static std::atomic<unsigned> probes{},hits{},errors{};
        if(hit)++hits;
        auto n=++probes;
        if(!(n%4096))compatLogFmt("OCTO stat probes=%u hits=%u errors=%u",n,hits.load(),errors.load());
        static std::atomic<unsigned> hashErrors{};
        if(rc && (++errors<=8 || (local.size()>=33 && local[local.size()-33]=='/' && (++hashErrors<=12 || !(hashErrors.load()%64))) || (err!=ENOENT && !(errors.load()%16))))
            compatLogFmt("OCTO stat errno=%d %.180s",err,local.c_str());
    }
    errno=err;
    if(resolved)*resolved=std::move(local);
    return rc;
}
int fileStat(const char* name,GuestStat* out){
    if(!name || !out){errno=EFAULT;return -1;}
    struct stat st{};
    std::string local;
    if(statByName(name,st,&local))return -1;
    copyStat(*out,st);identify(*out,local);return 0;
}
int fdStat(int fd,GuestStat* out){
    if(!out){errno=EFAULT;return -1;}
    struct stat st{};
    if(fstat(fd,&st))return -1;
    copyStat(*out,st);
#ifdef __SWITCH__
    auto local=nxTrackedPath(fd);
    identify(*out,local);
    if(under(local.c_str(),"sdmc:/rein-nx/save/octo")){
        static std::atomic<unsigned> samples{};
        unsigned n=++samples;
        if(n<=8 || !(n%1024))
            compatLogFmt("CACHE identity #%u raw=%llu/%llu inode=%llx fd=%d %.150s",
                n,(unsigned long long)st.st_dev,(unsigned long long)st.st_ino,
                (unsigned long long)out->ino,fd,local.c_str());
    }
#endif
    return 0;
}
struct GuestFs {
    uint64_t type,bsize,blocks,bfree,bavail,files,ffree,fsid,namelen,frsize,flags,spare[4];
};
static_assert(sizeof(GuestFs)==120 && offsetof(GuestFs,bavail)==32);
int fileSystemStat(const char* name,GuestFs* out){
    if(!name || !out){errno=EFAULT;return -1;}
    struct statvfs volume{};
    auto local=path(name);
    if(statvfs(local.c_str(),&volume)){compatLogFmt("statfs %s errno=%d",local.c_str(),errno);return -1;}
    *out={};out->bsize=volume.f_bsize;out->frsize=volume.f_frsize;out->blocks=volume.f_blocks;
    out->bfree=volume.f_bfree;out->bavail=volume.f_bavail;out->files=volume.f_files;out->ffree=volume.f_ffree;
    out->fsid=volume.f_fsid;out->flags=volume.f_flag;out->namelen=volume.f_namemax;
    // Horizon exposes capacity in bytes through libnx with a fragment size of one.
    compatLogFmt("statfs %s available_blocks=%llu fragment_bytes=%llu",local.c_str(),
                 (unsigned long long)out->bavail,(unsigned long long)out->frsize);
    return 0;
}
struct GuestStatVfs {uint64_t bsize,frsize,blocks,bfree,bavail,files,ffree,favail,fsid,flags,namemax;uint32_t reserved[6];};
static_assert(sizeof(GuestStatVfs)==112);
int volumeStat(const char* name,GuestStatVfs* out){
    if(!name || !out){errno=EFAULT;return -1;}
    struct statvfs v{};
    if(statvfs(path(name).c_str(),&v))return -1;
    *out={};out->bsize=v.f_bsize;out->frsize=v.f_frsize;out->blocks=v.f_blocks;
    out->bfree=v.f_bfree;out->bavail=v.f_bavail;out->files=v.f_files;out->ffree=v.f_ffree;
    out->favail=v.f_favail;out->fsid=v.f_fsid;out->flags=v.f_flag;out->namemax=v.f_namemax;return 0;
}
struct GuestDirent {uint64_t ino;int64_t off;uint16_t size;uint8_t type;char name[256];};
static_assert(offsetof(GuestDirent,name)==19 && sizeof(GuestDirent)==280);
struct Directory { DIR* handle; GuestDirent entry; };
Directory* openDir(const char* name){
    if(!name){errno=EFAULT;return nullptr;}
    auto* handle=opendir(path(name).c_str());if(!handle)return nullptr;
    auto* dir=new(std::nothrow) Directory{handle,{}};
    if(!dir){closedir(handle);errno=ENOMEM;}return dir;
}
GuestDirent* readDir(Directory* dir){
    if(!dir){errno=EBADF;return nullptr;}
    auto e=readdir(dir->handle);if(!e)return nullptr;
    auto& out=dir->entry;out={};out.ino=e->d_ino;out.off=telldir(dir->handle);out.type=e->d_type;
    size_t n=strnlen(e->d_name,sizeof(out.name));
    if(n>=sizeof(out.name)){errno=ENAMETOOLONG;return nullptr;}
    std::memcpy(out.name,e->d_name,n+1);
    out.size=(offsetof(GuestDirent,name)+n+1+7)&~size_t(7);return &out;
}
int closeDir(Directory* dir){if(!dir){errno=EBADF;return -1;}int rc=closedir(dir->handle);delete dir;return rc;}
void rewindDir(Directory* dir){if(dir)rewinddir(dir->handle);}
int makeDir(const char* name,mode_t mode){
    if(!name){errno=EFAULT;return -1;}
    const int saved=errno;
    auto local=path(name);
    static std::atomic<unsigned> attempts{0}, errors{0};
    const bool trace=attempts.fetch_add(1)<24;
    if(trace)compatLogFmt("MKDIR begin raw=%.300s mapped=%.300s mode=%o",name,local.c_str(),unsigned(mode));
    auto finish=[&](int rc,int err){
        if(trace || (rc && err!=EEXIST && errors.fetch_add(1)<16))
            compatLogFmt("MKDIR rc=%d errno=%d raw=%.300s mapped=%.300s",rc,err,name,local.c_str());
        errno=rc?err:saved;
        return rc;
    };
    if(local.empty())return finish(-1,ENOENT);
    if(dataAncestor(local) || local=="/" || local=="sdmc:" || local=="sdmc:/")return finish(-1,EEXIST);
    if(!under(local.c_str(),"sdmc:/rein-nx") || local.find(':',5)!=std::string::npos ||
       (local+"/").find("/../")!=std::string::npos || local.find('\\')!=std::string::npos)
        return finish(-1,EACCES);
#ifdef __SWITCH__
    // newlib mkdir dereferences devoptab_list[-1] on unknown devices.
    const int dev=FindDevice(local.c_str());
    if(dev<0 || !devoptab_list[dev])return finish(-1,ENODEV);
    if(!devoptab_list[dev]->mkdir_r)return finish(-1,ENOSYS);
#endif
    const int rc=mkdir(local.c_str(),creationMode(mode));
    return finish(rc,rc?errno:0);
}
int fileAccess(const char* name,int mode){
    if(!name){errno=EFAULT;return -1;}
    if(mode & ~7){errno=EINVAL;return -1;}
#ifdef __SWITCH__
    struct stat st{};
    if(statByName(name,st))return -1;
    if(((mode&R_OK) && !(st.st_mode&0444)) || ((mode&W_OK) && !(st.st_mode&0222)) ||
       ((mode&X_OK) && !(st.st_mode&0111))){errno=EACCES;return -1;}
    return 0;
#else
    return access(path(name).c_str(),mode);
#endif
}
}
void traceCacheOpen(const char* local){
    if(!local || !under(local,"sdmc:/rein-nx/save/octo/v1"))return;
    static std::atomic<unsigned> reads{};
    unsigned n=++reads;
    if(n<=12 || !(n%128))compatLogFmt("CACHE open #%u %.190s",n,local);
}
namespace {
// Use the same translation at promotion time as at open/stat. In particular,
// never pass /data/user/... to newlib rename or unlink on Horizon.
bool mutablePath(const char* raw,std::string& p){
    if(!raw){errno=EFAULT;return false;}
    p=path(raw);
    constexpr char prefix[]="sdmc:/rein-nx/save/";
    if(p.compare(0,sizeof(prefix)-1,prefix) || p.size()<=sizeof(prefix)-1 ||
       p.find(':',5)!=p.npos || p.find('\\')!=p.npos ||
       (p+"/").find("/../")!=p.npos || (p+"/").find("/./")!=p.npos){
        errno=EROFS;return false;
    }
    return true;
}
int moveFile(const char* from,const char* to){
    std::string src,dst;
    if(!mutablePath(from,src) || !mutablePath(to,dst))return -1;
    int rc=std::rename(src.c_str(),dst.c_str());
    if(!rc){octoStats.invalidate(src,true);octoStats.invalidate(dst,true);}
#ifdef __SWITCH__
    if(!rc)nxMovedPath(src,dst);
#endif
    int e=errno;
    static std::atomic<unsigned> calls{};
    auto n=++calls;
    if(n<=12 || (rc && n<=64) || !(n%128))
        compatLogFmt("CACHE rename #%u %.145s -> %.145s rc=%d errno=%d",n,src.c_str(),dst.c_str(),rc,rc?e:0);
    errno=e;return rc;
}
int removeFile(const char* name){std::string p;if(!mutablePath(name,p))return -1;int rc=std::remove(p.c_str());if(!rc)octoStats.invalidate(p,true);return rc;}
int unlinkFile(const char* name){std::string p;if(!mutablePath(name,p))return -1;int rc=unlink(p.c_str());if(!rc)octoStats.invalidate(p,true);return rc;}
int removeDir(const char* name){std::string p;if(!mutablePath(name,p))return -1;int rc=rmdir(p.c_str());if(!rc)octoStats.invalidate(p,true);return rc;}
}
int unlinkAt(int dir,const char* name,int flags){
    if(!name){errno=EFAULT;return -1;}
    if(dir!=-100 && *name!='/' && std::strncmp(name,"sdmc:/",6)){errno=ENOTSUP;return -1;}
    if(flags & ~0x200){errno=EINVAL;return -1;}
    return flags?removeDir(name):unlinkFile(name);
}
void* resolve(const char* n){
    if(!n)return nullptr;
    struct Binding{const char* name;void* code;};
    static const Binding table[]={
        {"rename",(void*)moveFile},{"remove",(void*)removeFile},{"unlink",(void*)unlinkFile},
        {"rmdir",(void*)removeDir},{"unlinkat",(void*)unlinkAt},{"stat",(void*)fileStat},{"lstat",(void*)fileStat},{"fstat",(void*)fdStat},
        {"statfs",(void*)fileSystemStat},{"statvfs",(void*)volumeStat},{"mkdir",(void*)makeDir},{"access",(void*)fileAccess},{"opendir",(void*)openDir},
        {"readdir",(void*)readDir},{"closedir",(void*)closeDir},{"rewinddir",(void*)rewindDir}};
    for(auto& binding:table)if(!strcmp(binding.name,n))return binding.code;
    return nullptr;
}
}
