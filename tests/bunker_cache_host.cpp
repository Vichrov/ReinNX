#include "../native/bunker_profile.hpp"
#include "../native/file_abi.hpp"
#include <openssl/evp.h>
#include <cassert>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#include "../native/apk_assets.hpp"
#include <fstream>
#include <iterator>

void compatLogFmt(const char*,...) {}
#include <cstdio>
#include <memory>
#include <string>

static unsigned sourceReads=0;
bool hashFile(const std::string& path,std::string& hex){
    if(path.find("/content/")!=std::string::npos)++sourceReads;
    std::unique_ptr<FILE,decltype(&fclose)> f(fopen(path.c_str(),"rb"),fclose);
    if(!f)return false;
    auto ctx=EVP_MD_CTX_new();
    if(!ctx)return false;
    bool ok=EVP_DigestInit_ex(ctx,EVP_sha256(),nullptr);
    char b[65536];size_t n;while(ok && (n=fread(b,1,sizeof(b),f.get())))ok=EVP_DigestUpdate(ctx,b,n);
    unsigned char digest[EVP_MAX_MD_SIZE];unsigned len;
    ok=ok&&!ferror(f.get())&&EVP_DigestFinal_ex(ctx,digest,&len);
    EVP_MD_CTX_free(ctx);hex.clear();
    if(ok)for(unsigned i=0;i<len;i++){char pair[3];snprintf(pair,3,"%02x",digest[i]);hex+=pair;}
    return ok;
}
static unsigned profiles=0, copiedFiles=0;
static unsigned long long bytes=0;
static void track(const char*,const char* stage,unsigned long long value){
    std::string step(stage);
    if(step=="profile"){++profiles;bytes=0;}
    if(step=="copy"){assert(value>bytes);bytes=value;}
    if(step=="verify"){assert(bytes>0);++copiedFiles;}
}
int main(int argc,char** argv){
    if(argc!=2)return 2;
    std::string root=argv[1],err;
    std::map<std::string,std::string> originals={
        {"lib/libil2cpp.so","ff5c66ad2fdaa957fa005f1957988b3277331abefcdedcdb0c82e59ba2e80522"},
        {"assets/bin/Data/Managed/Metadata/global-metadata.dat","7ae75b594082b3a603a82f68d497d6c3aea30881b94496b2c11d8de71f8321d2"},
        {"base.apk","9ded0797ee607b6892b531ba3a02f4c4510774f5fe098ccada78ccff881c9209"}};
    if(!bunker::open(root,hashFile,track,err,&originals)){puts(err.c_str());return 1;}
    auto mk=reinterpret_cast<int(*)(const char*,mode_t)>(guestfs::resolve("mkdir"));
    assert(mk);
    assert(mk("/sdmc:",0755)==-1 && errno==EEXIST);
    assert(mk("/sdmc:/rein-nx/test-dir",0755)==0);
    assert(mk("sdmc:/rein-nx/test-dir",0755)==-1 && errno==EEXIST);
    assert(rmdir("sdmc:/rein-nx/test-dir")==0);
    for(auto invalid:{"bad:/tmp","/sdmc:/other","sdmc:/rein-nx/../outside","sdmc:/rein-nx/foo:/bar"})
        assert(mk(invalid,0755)==-1 && errno==EACCES);
    assert(guestfs::path("/sdmc:/rein-nx/save/sdmc:/rein-nx/save/file")=="sdmc:/rein-nx/save/file");
    {
        const std::string guest=guestfs::androidData,host="sdmc:/rein-nx/save";
        const std::string octo="/octo/v1/301/7/523131514B7A47";
        assert(guestfs::path(guest.c_str())==host);
        for(auto prefix:{"","file:","file://"})
            assert(guestfs::readPath((prefix+guest+octo).c_str())==host+octo);
        assert(guestfs::path((guest+"X"+octo).c_str())==guest+"X"+octo);
        assert(guestfs::path((guest+"/../x").c_str()).empty());
        auto remote="file://example.org"+guest+octo;
        assert(guestfs::path(remote.c_str())==remote);
        if(bunker::active())
            assert(guestfs::path((guest+"/il2cpp/Metadata").c_str())==host+"/il2cpp-bunker/Metadata");
    }
    const std::string apk=bunker::path((root+"/content/base.apk").c_str());
    const std::string data=apk+"/assets/bin/Data/";
    const std::string local=root+"/content/assets/bin/Data/";
    const std::string manager="globalgamemanagers";
    for (const std::string& prefix : {data, data+data, data+data+data, "assets/bin/Data/"+data})
        assert(guestfs::path((prefix+manager).c_str())==local+manager);
    // A similar package name or a component below a different directory is literal.
    for (const std::string& part : {apk+"x/assets/file", "subfolder/"+data+manager})
        assert(guestfs::path((data+part).c_str())==local+part);
    const std::string meta="Managed/Metadata/global-metadata.dat";
    assert(guestfs::path((data+data+meta).c_str())==bunker::path((local+meta).c_str()));
    if(bunker::active()){assert(profiles==3);assert(sourceReads==copiedFiles && copiedFiles<=3);}
    apkassets::configure(apk.c_str(),(root+"/jar-test-cache").c_str());
    const std::string uri="jar:file://"+apk+"!/assets/Icon-60@3x.jpg";
    const auto resolved=guestfs::readPath(uri.c_str());
    std::ifstream actual(resolved,std::ios::binary),expected("expected-icon.jpg",std::ios::binary);
    assert(actual.good() && expected.good());
    assert(std::string(std::istreambuf_iterator<char>(actual),{})==std::string(std::istreambuf_iterator<char>(expected),{}));
    for(auto invalid:{uri+"/../x",std::string("jar:file://other.apk!/assets/Icon-60@3x.jpg")}){
        assert(guestfs::readPath(invalid.c_str())==invalid);
    }
    puts(apk.c_str());
    return bunker::active()?0:3;
}
