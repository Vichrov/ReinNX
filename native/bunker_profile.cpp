// Stream a user-generated Bunker update into a separate cache. Fixed target
// names and exact native/metadata digests bind this format to the Global game.
#include "bunker_profile.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace bunker {
namespace {
const char* names[] = {"lib/libil2cpp.so","assets/bin/Data/Managed/Metadata/global-metadata.dat","base.apk"};
const char* files[] = {"libil2cpp.so","global-metadata.dat","base.apk"};
const char* pinned[] = {"861ef3ba2c4f62877e98950ea92c4150965501a8112bd3b98d302abeda1f5bed",
                        "d8d394028474cb70eab0be03f2adf5772d82a7bf76c29217ee14c676fd5f0cf0",nullptr};
std::array<std::string,3> sources, targets;
bool enabled=false;
using File=std::unique_ptr<FILE,decltype(&fclose)>;
bool exact(FILE* f,void* p,size_t n){return fread(p,1,n,f)==n;}
bool part(FILE* input,FILE* output,uint64_t count,std::vector<char>& buffer,Progress notify,const char* file,uint64_t& copied){
    while(count){
        size_t n=std::min<uint64_t>(count,buffer.size());
        if(!exact(input,buffer.data(),n) || (output && fwrite(buffer.data(),1,n,output)!=n)) return false;
        count-=n; copied+=n; if(notify)notify(file,"copy",copied);
    }
    return true;
}
bool member(FILE* pack,unsigned i,Hash hash,Progress notify,std::vector<char>& buf,std::string& error,const std::map<std::string,std::string>* originals){
    if(notify)notify(files[i],"profile",0);
    unsigned char digest[32]; uint32_t ops;
    if(!exact(pack,digest,32)||!exact(pack,&ops,4)||ops>4096) return false;
    char want[65]; for(unsigned j=0;j<32;++j)std::snprintf(want+j*2,3,"%02x",digest[j]);
    if(pinned[i] && std::strcmp(want,pinned[i]))return false;
    if(i==2 && ops==0 && originals){
        // FontUpdate 0.6.2 ships the final APK. Require both the manifest and
        // the profile to match it, even when an older cache is still present.
        const auto it=originals->find(names[i]);
        std::string got;
        if(notify)notify(files[i],"source",0);
        if(it==originals->end() || it->second!=want || !hash(sources[i],got) || got!=want){
            error="FontUpdate mismatch. Copy the complete FontUpdate/rein-nx folder together.";
            return false;
        }
        targets[i]=sources[i];
        return true;
    }
    if(notify)notify(files[i],"cache",0);
    std::string actual; bool cached=hash(targets[i],actual)&&actual==want;
    // A verified target is the only file visible to the guest. Hash its
    // shadowed source only if it will actually supply patch bytes.
    if(!cached && originals){
        auto it=originals->find(names[i]);
        if(notify)notify(files[i],"source",0);
        if(it==originals->end() || !hash(sources[i],actual) || it->second!=actual){
            error="Damaged input file: "+std::string(names[i]);return false;
        }
    }
    File src(fopen(sources[i].c_str(),"rb"),fclose);
    if(!src || fseeko(src.get(),0,SEEK_END))return false;
    auto length=ftello(src.get()); if(length<0 || length>(512LL<<20) || fseeko(src.get(),0,SEEK_SET))return false;
    const auto temp=targets[i]+".part";
    File out(cached?nullptr:fopen(temp.c_str(),"wb"),fclose);
    if(!cached && !out){error="Cannot create the Bunker cache on the microSD.";return false;}
    // The pinned library and metadata patches preserve length. Reserve their
    // FAT chains once instead of extending each file on every chunk write.
    if(!cached && i<2){
        if(notify)notify(files[i],"reserve",0);
        if(ftruncate(fileno(out.get()),length) && errno==ENOSPC){
            error="Not enough space for the Bunker cache.";return false;
        }
    }
    uint64_t cursor=0, literals=0, copied=0;
    Progress copyProgress=cached?nullptr:notify;
    for(uint32_t j=0;j<ops;++j){
        uint32_t op[3]; if(!exact(pack,op,sizeof(op)))return false;
        uint64_t at=op[0], drop=op[1], bytes=op[2]; literals+=bytes;
        if(at<cursor || at+drop>uint64_t(length) || literals>(16u<<20))return false;
        if(!cached && (!part(src.get(),out.get(),at-cursor,buf,copyProgress,files[i],copied) || fseeko(src.get(),drop,SEEK_CUR)))return false;
        if(!part(pack,out.get(),bytes,buf,copyProgress,files[i],copied))return false;
        cursor=at+drop;
    }
    if(cached)return true;
    if(!part(src.get(),out.get(),length-cursor,buf,copyProgress,files[i],copied) || fclose(out.release())!=0)return false;
    if(notify)notify(files[i],"verify",0);
    if(!hash(temp,actual)){error="Cannot read back the Bunker cache.";return false;}
    if(actual!=want){
        error=i==2?"APK cache mismatch. Rebuild and copy FontUpdate/rein-nx with Setup 0.6.2 or newer.":"Bunker cache checksum mismatch.";
        error+=" Expected "+std::string(want,12)+", got "+actual.substr(0,12);
        errno=0;
        return false;
    }
    // A previous interrupted generation may have left another target. Only
    // remove our disposable cache after the replacement is fully verified.
    if(std::rename(temp.c_str(),targets[i].c_str())!=0){
        if(std::remove(targets[i].c_str()) || std::rename(temp.c_str(),targets[i].c_str()))return false;
    }
    return true;
}
}
bool open(const std::string& root,Hash hash,Progress notify,std::string& error,const std::map<std::string,std::string>* originals){
    enabled=false;
    File pack(fopen((root+"/bunker.rnp").c_str(),"rb"),fclose);
    if(!pack){if(errno==ENOENT)return true;error="Cannot read bunker.rnp.";return false;}
    error="Invalid Bunker profile or cache write error.";
    char magic[8]; if(!exact(pack.get(),magic,8)||memcmp(magic,"RNXBPR01",8))return false;
    auto cache=root+"/bunker-cache";
    if(mkdir(cache.c_str(),0777)!=0 && errno!=EEXIST)return false;
    std::vector<char> buf(256*1024);
    for(unsigned i=0;i<3;i++){
        sources[i]=root+"/content/"+names[i]; targets[i]=cache+"/"+files[i];
        if(!member(pack.get(),i,hash,notify,buf,error,originals)){error+=" ("+std::string(files[i])+")";remove((targets[i]+".part").c_str());return false;}
    }
    if(fgetc(pack.get())!=EOF || ferror(pack.get()))return false;
    enabled=true; error.clear(); return true;
}
bool active(){return enabled;}
const char* path(const char* original){
    if(enabled && original)for(unsigned i=0;i<3;++i)if(sources[i]==original)return targets[i].c_str();
    return original;
}
}
