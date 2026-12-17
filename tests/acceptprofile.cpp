#include "../native/bunker_profile.hpp"

#include <openssl/evp.h>
#include <cassert>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>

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
    if(!hashFile(root+"/content/base.apk",originals["base.apk"]))return 1;
    if(!bunker::open(root,hashFile,track,err,&originals)){puts(err.c_str());return 1;}
    if(!bunker::active() || copiedFiles!=3)return 1;
    return 0;
}
