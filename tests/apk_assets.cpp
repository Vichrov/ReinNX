#include "apk_assets.hpp"
#include <cassert>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

// The standalone test reads the user's APK and stores scratch files in a temp dir.
void compatLogFmt(const char* format, ...) {
    va_list ap; va_start(ap,format); std::vprintf(format,ap); va_end(ap); std::puts("");
}
static std::string contents(FILE* f) {
    assert(f);
    std::vector<char> buf(64*1024);
    std::string out;
    while(size_t n=std::fread(buf.data(),1,buf.size(),f)) out.append(buf.data(),n);
    assert(!std::ferror(f));std::fclose(f);
    return out;
}
int main(int argc,char** argv){
    assert(argc==4);
    const char* apk=argv[1], *root=argv[2], *expected=argv[3];
    std::string asset="bin/Data/boot.config", cache=std::string(root)+"/cache", path;
    auto config=contents(std::fopen(expected,"rb")); assert(!config.empty());
    apkassets::configure(apk,cache.c_str());
    assert(contents(apkassets::open(root,asset.c_str(),path))==config);
    auto cached=path; assert(path.rfind(cache+"/",0)==0);
    assert(contents(apkassets::open(root,asset.c_str(),path))==config && path==cached);
    // Simulate corruption on the card between launches, including equal-size damage.
    apkassets::configure(apk,cache.c_str());
    {std::ofstream f(cached,std::ios::binary);f<<std::string(config.size(),'x');}
    assert(contents(apkassets::open(root,asset.c_str(),path))==config);
    // A user-supplied loose asset takes priority without being modified.
    {std::ofstream f(std::string(root)+"/"+asset,std::ios::binary);f<<"loose-file";}
    assert(contents(apkassets::open(root,asset.c_str(),path))=="loose-file" && path!=cached);
    std::ifstream hashes(std::string(root)+"/hashes");
    std::string first,name;
    assert(hashes>>first);
    auto ziponly=contents(std::fopen((std::string(root)+"/ziponly").c_str(),"rb"));
    std::string overrideName="bin/Data/"+first+".resG";
    auto file=std::string(root)+"/"+overrideName;
    {std::ofstream f(file);f<<"custom";}
    assert(apkassets::restoreManaged(root));
    assert(!apkassets::resident(root,("bin/Data/"+first).c_str(),path));
    assert(contents(apkassets::open(root,("bin/Data/"+first).c_str(),path))==ziponly);
    assert(contents(apkassets::open(root,overrideName.c_str(),path))=="custom");
    struct stat st{};
    assert(!apkassets::assetStat(path,st) && st.st_size==6);
    assert(!apkassets::assetStat(path,st) && st.st_size==6);
    unsigned misses=0;
    while(hashes>>name){
        auto rel="bin/Data/"+name;
        assert(apkassets::resident(root,rel.c_str(),path));
        assert(path==std::string(root)+"/"+rel);
        for(auto ext:{".res",".resG",".resS"}){
            auto optional=rel+ext;
            assert(apkassets::resident(root,optional.c_str(),path) && path=="rnxmem:/absent");
            errno=0;assert(apkassets::assetStat(path,st)==-1 && errno==ENOENT);
            errno=0;assert(!apkassets::open(root,optional.c_str(),path) && errno==ENOENT);
            ++misses;
        }
    }
    assert(misses>0);
    printf("PASS: %u indexed optional probes, ZIP bytes and loose overrides.\n",misses);
    assert(!apkassets::resident("/other",overrideName.c_str(),path));
    assert(!apkassets::resident(root,"bin/Data/boot.config",path));
    assert(!apkassets::resident(root,("bin/Data/"+first+".resG/..").c_str(),path));
    assert(!std::remove(file.c_str()));
    apkassets::configure(apk,cache.c_str());
    assert(!apkassets::resident(root,overrideName.c_str(),path));
    assert(apkassets::restoreManaged(root));
    assert(apkassets::resident(root,overrideName.c_str(),path) && path=="rnxmem:/absent");
    for(const char* bad:{"../base.apk","a/../b","./x","a//b","a\\b","/sd","sdmc:/x","bin/Data/absent"})
        assert(!apkassets::open(root,bad,path));
    std::puts("PASS: user APK boot.config byte exact, warm cache, damaged cache recovery, loose-file precedence, missing and invalid paths.");
}
