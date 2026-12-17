#include "apk_assets.hpp"
#ifdef __SWITCH__
#include "ram_files.hpp"
#include "timing.hpp"
#endif
#include "bunker_profile.hpp"
#include "compat/apkcache.h"
#include <minizip/unzip.h>
#include <zlib.h>
#include <cerrno>
#include <cstring>
#include <strings.h>
#include <mutex>
#include <sys/stat.h>
#include <dirent.h>
#include <chrono>
#include <set>
#include <map>
#include <vector>

extern void compatLogFmt(const char*, ...);

namespace apkassets {
namespace {
std::mutex lock;
std::string apk, cache;
unzFile archive = nullptr;
bool indexComplete=false;
#ifdef __SWITCH__
std::map<std::string,std::string> memory;
std::map<std::string,std::string> hot;
unsigned hits=0;
// Only Unity's small, immutable 32-hex serialized objects are eligible.
// Keep the original ZIP and all user overrides untouched.
bool tiny(const char* relative){
    return !strncmp(relative,"bin/Data/",9) && strlen(relative+9)==32 &&
        strspn(relative+9,"0123456789abcdef")==32;
}
#endif
std::set<std::string> verified,absent;
std::map<std::string,unz64_file_pos> positions;

// A snapshot of immutable Unity objects only. Never index the save, APK
// cache or streaming directory. An incomplete listing must not hide a file.
struct Catalog {
    std::string base;
    std::set<std::string> files;
    std::map<std::string,struct stat> stats;
    unsigned skipped=0,positive=0,repeated=0;
};
Catalog catalog;
bool hashFile(const char* name){
    return strlen(name)>=32 && strspn(name,"0123456789abcdefABCDEF")==32 &&
        (name[32]==0 || !strcasecmp(name+32,".res") ||
         !strcasecmp(name+32,".resG") || !strcasecmp(name+32,".resS"));
}
std::string fileKey(const char* raw){
    std::string name(raw);
#ifdef __SWITCH__
    // FAT matches ASCII names case-insensitively. The ZIP index stays exact.
    for(char& c:name)if(c>='A'&&c<='Z')c+='a'-'A';
#endif
    return name;
}
void scan(const char* base){
    catalog=Catalog{};
    auto begin=std::chrono::steady_clock::now();
    std::string folder=std::string(base)+"/bin/Data";
    DIR* dir=opendir(folder.c_str());
    if(!dir){compatLogFmt("ASSET INDEX fallback opendir errno=%d",errno);return;}
    bool complete=false;
    for(;;){
        errno=0;
        auto* entry=readdir(dir);
        if(!entry){
            complete=errno==0;
#ifdef __SWITCH__
            // libnx fsdev_dirnext signals end of directory with ENOENT.
            complete=complete || errno==ENOENT;
#endif
            break;
        }
        if(!hashFile(entry->d_name))continue;
        if(catalog.files.size()>=8192)break;
        catalog.files.emplace(fileKey(entry->d_name));
    }
    if(closedir(dir)!=0)complete=false;
#ifdef __SWITCH__
    if(complete && !ramfiles::mount())complete=false;
#endif
    if(!complete){catalog=Catalog{};compatLogFmt("ASSET INDEX incomplete, normal lookup");return;}
    catalog.base=base;
    auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now()-begin).count();
    compatLogFmt("ASSET INDEX ready loose=%zu zip=%zu ms=%lld",catalog.files.size(),
                 positions.size(),(long long)elapsed);
}

bool matches(FILE* file, unsigned long crc) {
    std::vector<unsigned char> chunk(32 * 1024);
    uLong actual = crc32(0, Z_NULL, 0);
    size_t n;
    while ((n = std::fread(chunk.data(), 1, chunk.size(), file)) != 0)
        actual = crc32(actual, chunk.data(), n);
    return !std::ferror(file) && actual == crc && std::fseek(file, 0, SEEK_SET) == 0;
}


// Use the runtime's shared ZIP-tail and stream block cache for Minizip's
// byte-wise central-directory parser. All non-APK reads still go through stdio.
voidpf ZCALLBACK zipOpen(voidpf,const void* filename,int){
    auto* name=static_cast<const char*>(filename);
    FILE* f=std::fopen(name,"rb");
    if(f)apkcache::adopt(f,name,true);
    return f;
}
uLong ZCALLBACK zipRead(voidpf,voidpf file,void* out,uLong n){
#ifdef __SWITCH__
    timing::Scope sample{timing::zip};
#endif
    auto* f=static_cast<FILE*>(file);
    return apkcache::owns(f)?apkcache::read(f,out,1,n):std::fread(out,1,n,f);
}
ZPOS64_T ZCALLBACK zipTell(voidpf,voidpf file){
    auto* f=static_cast<FILE*>(file);return apkcache::owns(f)?apkcache::tell(f):ftello(f);
}
long ZCALLBACK zipSeek(voidpf,voidpf file,ZPOS64_T at,int origin){
    auto* f=static_cast<FILE*>(file);
    return apkcache::owns(f)?apkcache::seek(f,static_cast<int64_t>(at),origin):fseeko(f,(off_t)at,origin);
}
int ZCALLBACK zipClose(voidpf,voidpf file){
    auto* f=static_cast<FILE*>(file);apkcache::close(f);return std::fclose(f);
}
int ZCALLBACK zipError(voidpf,voidpf file){return std::ferror(static_cast<FILE*>(file));}
bool ready(){
    if(!archive && !apk.empty()){
        zlib_filefunc64_def io{};
        fill_fopen64_filefunc(&io);
        io.zopen64_file=zipOpen;io.zread_file=zipRead;io.ztell64_file=zipTell;
        io.zseek64_file=zipSeek;io.zclose_file=zipClose;io.zerror_file=zipError;
        archive=unzOpen2_64(apk.c_str(),&io);
    }
    return archive!=nullptr;
}

bool validName(const char* name) {
    if (!name || !*name || std::strpbrk(name, "\\:")) return false;
    for (const char* segment = name;;) {
        const char* end = std::strchr(segment, '/');
        size_t len = end ? size_t(end - segment) : std::strlen(segment);
        if (!len || (len == 1 && segment[0] == '.') ||
            (len == 2 && std::memcmp(segment, "..", 2) == 0)) return false;
        if (!end) return true;
        segment = end + 1;
    }
}

FILE* extract(const std::string& path, const unz_file_info64& info) {
    if (unzOpenCurrentFile(archive) != UNZ_OK) return nullptr;
    auto temp = path + ".part";
    FILE* out = std::fopen(temp.c_str(), "wb");
    bool ok = out != nullptr;
    uint64_t size = 0;
    std::vector<char> buffer(32 * 1024);
    while (ok) {
        int n = unzReadCurrentFile(archive, buffer.data(), buffer.size());
        if (n <= 0) { ok = n == 0 && size == info.uncompressed_size; break; }
        size += n;
        ok = size <= info.uncompressed_size && std::fwrite(buffer.data(), 1, n, out) == size_t(n);
    }
    if (out && std::fclose(out) != 0) ok = false;
    if (unzCloseCurrentFile(archive) != UNZ_OK) ok = false;  // Includes ZIP CRC.
    if (!ok || std::rename(temp.c_str(), path.c_str()) != 0) {
        std::remove(temp.c_str());
        return nullptr;
    }
    return std::fopen(path.c_str(), "rb");
}
}

void configure(const char* apkPath, const char* cacheDir) {
    std::lock_guard<std::mutex> guard(lock);
    if (archive) { unzClose(archive); archive = nullptr; }
#ifdef __SWITCH__
    memory.clear();hot.clear();hits=0;
#endif
    catalog=Catalog{};
    verified.clear();positions.clear();absent.clear();indexComplete=false;
    apk = apkPath ? apkPath : "";
    cache = cacheDir ? cacheDir : "";
    apkcache::setApkPath(apk.c_str());
}

bool restoreManaged(const char* base){
    if(!base || !*base)return false;
    std::lock_guard<std::mutex> guard(lock);
    catalog=Catalog{};
    if(!ready())return false;
    constexpr char prefix[]="assets/bin/Data/Managed/";
    unsigned found=0,recovered=0;
    int rc=unzGoToFirstFile(archive);
    for(;rc==UNZ_OK;rc=unzGoToNextFile(archive)){
        char name[768]{};
        unz_file_info64 info{};
        if(unzGetCurrentFileInfo64(archive,&info,name,sizeof(name),nullptr,0,nullptr,0)!=UNZ_OK)return false;
        if(info.size_filename>=sizeof(name)){
            if(!std::strncmp(name,prefix,sizeof(prefix)-1))return false;
            continue;
        }
        if(!std::strncmp(name,"assets/",7) && info.size_filename && name[info.size_filename-1]!='/'){
            unz64_file_pos pos{};
            if(unzGetFilePos64(archive,&pos)!=UNZ_OK)return false;
            positions.emplace(name,pos);
        }
        if(std::strncmp(name,prefix,sizeof(prefix)-1))continue;
        size_t length=std::strlen(name);
        if(!length || name[length-1]=='/')continue;
        if(length!=info.size_filename || !validName(name))return false;
        ++found;
        std::string target=std::string(base)+"/"+(name+7);
        struct stat st{};
        // Existing loose resources can be user-localised or profile-specific.
        if(stat(bunker::path(target.c_str()),&st)==0){
            if(!S_ISREG(st.st_mode))return false;
            continue;
        }
        if(errno!=ENOENT && errno!=ENOTDIR)return false;
        for(size_t slash=target.find('/',std::strlen(base)+1);slash!=target.npos;slash=target.find('/',slash+1)){
            if(::mkdir(target.substr(0,slash).c_str(),0777) && errno!=EEXIST)return false;
        }
        // Do not touch the user's original files. Only publish complete entries.
        FILE* restored=extract(target,info);if(!restored)return false;
        if(std::fclose(restored)!=0)return false;
        ++recovered;
    }
    compatLogFmt("APK Managed checked=%u recovered=%u rc=%d",found,recovered,rc);
    indexComplete=rc==UNZ_END_OF_LIST_OF_FILE;
    if(found && indexComplete)scan(base);
    return found!=0 && indexComplete;
}

// No FAT lookup is necessary to disprove an optional sidecar that is
// missing from both complete indexes. ZIP-only objects use the old CRC path.
bool resident(const char* base,const char* relative,std::string& path){
    if(!base || !relative || strncmp(relative,"bin/Data/",9))return false;
    std::lock_guard<std::mutex> guard(lock);
#ifdef __SWITCH__
    auto it=hot.find(std::string(base)+"/"+relative);
    if(it!=hot.end()){
        path=it->second;
        if(++hits==1 || hits%512==0)compatLogFmt("APK fast hits=%u entries=%zu",hits,hot.size());
        return true;
    }
#endif
    if(catalog.base.empty() || catalog.base!=base || !hashFile(relative+9))return false;
    if(catalog.files.count(fileKey(relative+9))){
        path=catalog.base+"/"+relative;
        ++catalog.positive;
        return true;
    }
    if(!indexComplete || positions.count(std::string("assets/")+relative))return false;
    path="rnxmem:/absent";
    if(++catalog.skipped==1 || !(catalog.skipped%512))
        compatLogFmt("ASSET INDEX missing=%u loose=%u statHits=%u",catalog.skipped,
                     catalog.positive,catalog.repeated);
    return true;
}
// Use only real stat results. A failed stat is never stored, and a new
// configure/restore discards the whole catalog (including user overrides).
int assetStat(const std::string& path,struct stat& out){
    if(path=="rnxmem:/absent"){errno=ENOENT;return -1;}
    auto slash=path.rfind('/');
    if(slash==path.npos || !hashFile(path.c_str()+slash+1))return ::stat(path.c_str(),&out);
    {
        std::lock_guard<std::mutex> guard(lock);
        auto hit=catalog.stats.find(path);
        if(hit!=catalog.stats.end()){out=hit->second;++catalog.repeated;return 0;}
    }
    int rc=::stat(path.c_str(),&out);
    if(!rc && S_ISREG(out.st_mode)){
        std::lock_guard<std::mutex> guard(lock);
        if(!catalog.base.empty() && path.compare(0,slash,catalog.base+"/bin/Data")==0 &&
           catalog.files.count(fileKey(path.c_str()+slash+1)) && catalog.stats.size()<8192)
            catalog.stats.emplace(path,out);
    }
    return rc;
}
FILE* open(const char* base, const char* relative, std::string& resolved) {
#ifdef __SWITCH__
    timing::Scope assetTiming{timing::assets};
#endif
    resolved.clear();
    if (!base || !validName(relative)) return nullptr;
    if(resident(base,relative,resolved)){
        if(resolved=="rnxmem:/absent"){errno=ENOENT;return nullptr;}
        if(FILE* f=std::fopen(resolved.c_str(),"rb"))return f;
    }
    auto loose = std::string(base) + "/" + relative;
    resolved = bunker::path(loose.c_str());
    if (FILE* f = std::fopen(resolved.c_str(), "rb")) return f;
    if (errno != ENOENT && errno != ENOTDIR) return nullptr;
    std::lock_guard<std::mutex> guard(lock);
    if (apk.empty() || cache.empty()) return nullptr;
    if (!ready()) return nullptr;
    auto entry = std::string("assets/") + relative;
    unz_file_info64 info{};
#ifdef __SWITCH__
    if(auto it=memory.find(entry);it!=memory.end()){
        resolved=it->second;
        if(auto f=std::fopen(resolved.c_str(),"rb"))return f;
        memory.erase(it);
    }
#endif
    if(absent.count(entry))return nullptr;
    auto place=positions.find(entry);
    if(place==positions.end()){
        if(indexComplete){
#ifdef __SWITCH__
            // Both the loose lookup and the APK index missed. Only remember
            // immutable Unity package names during this launch, never save data.
            if(!strncmp(relative,"bin/Data/",9) && hot.size()<4096 && ramfiles::mount()){
                hot.emplace(loose,"rnxmem:/absent");
                static unsigned misses=0;
                if(++misses<=8 || !(misses%512))compatLogFmt("APK miss #%u %.130s",misses,relative);
            }
#endif
            errno=ENOENT;return nullptr;
        }
        int rc=unzLocateFile(archive,entry.c_str(),1);
        if(rc!=UNZ_OK){if(rc==UNZ_END_OF_LIST_OF_FILE)absent.insert(entry);return nullptr;}
        unz64_file_pos pos{};
        if(unzGetFilePos64(archive,&pos)!=UNZ_OK)return nullptr;
        place=positions.emplace(entry,pos).first;
    }else if(unzGoToFilePos64(archive,&place->second)!=UNZ_OK)return nullptr;
    if(unzGetCurrentFileInfo64(archive,&info,nullptr,0,nullptr,0,nullptr,0)!=UNZ_OK)return nullptr;
#ifdef __SWITCH__
    if(tiny(relative) && info.uncompressed_size>0 && info.uncompressed_size<=128*1024){
        std::vector<unsigned char> data(size_t(info.uncompressed_size));
        if(unzOpenCurrentFile(archive)!=UNZ_OK)return nullptr;
        size_t used=0;
        while(used<data.size()){
            int n=unzReadCurrentFile(archive,data.data()+used,data.size()-used);
            if(n<=0)break;
            used+=n;
        }
        if(unzCloseCurrentFile(archive)!=UNZ_OK || used!=data.size() ||
           crc32(0,data.data(),data.size())!=info.crc){
            compatLogFmt("APK invalid bytes %s",relative);return nullptr;
        }
        resolved=ramfiles::publish(std::move(data));
        if(!resolved.empty())if(auto f=std::fopen(resolved.c_str(),"rb")){
            memory.emplace(entry,resolved);hot[loose]=resolved;
            timing::assets.bytes.fetch_add(used,std::memory_order_relaxed);
            if(memory.size()==1 || !(memory.size()%64))
                compatLogFmt("APK RAM entries=%zu bytes=%llu",memory.size(),(unsigned long long)timing::assets.bytes.load());
            return f;
        }
        // The SD cache remains usable if devoptab or the memory budget is exhausted.
    }
#endif
    if (::mkdir(cache.c_str(), 0777) != 0 && errno != EEXIST) return nullptr;
    // The full APK is verified at startup. Name the cached entry by its ZIP
    // position, expected size and CRC, including across stock/Bunker profiles.
    const auto& pos=place->second;
    char key[96];
    std::snprintf(key, sizeof(key), "/%llx-%08lx-%llx.asset",
        (unsigned long long)pos.pos_in_zip_directory, (unsigned long)info.crc,
        (unsigned long long)info.uncompressed_size);
    resolved = cache + key;
    struct stat st{};
    if (::stat(resolved.c_str(), &st) == 0) {
        if (st.st_size >= 0 && uint64_t(st.st_size) == info.uncompressed_size) {
            if (FILE* f = std::fopen(resolved.c_str(), "rb")) {
                if (verified.count(resolved) || matches(f, info.crc)) {
                    verified.insert(resolved);
                    return f;
                }
                std::fclose(f);
            }
        }
        verified.erase(resolved);
        if (std::remove(resolved.c_str()) != 0) return nullptr; // Only our disposable cache.
    }
    FILE* f = extract(resolved, info);
    if (f) verified.insert(resolved);
    compatLogFmt("APK asset %s size=%llu %s", relative,
                 (unsigned long long)info.uncompressed_size, f ? "ready" : "read failed");
    return f;
}
}
