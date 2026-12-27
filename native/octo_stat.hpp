#pragma once
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <cstdint>
#include <cstring>

namespace guestfs {
// Per-run cache for Octo directories and content-addressed payloads. Never
// retain file contents, staging files, failures or descriptors. The two
// candidate sets share the same 16,384 slots as rc2.
class OctoStat {
    struct Entry { char key[128]{}; struct stat data{}; };
    static constexpr size_t ways=4,buckets=4096;
    Entry slots[buckets][ways];
    unsigned char next[buckets]{};
    // A writable .meta open permanently disables caching that path this
    // session. More fingerprint bits avoid disabling a whole set of files.
    uint64_t mutated[buckets]{};
    std::mutex guard;
    uint64_t epoch=0;
    struct Index {
        size_t first,second;
        uint64_t bit;
        explicit Index(const std::string& p){
            uint32_t h=2166136261u;
            for(unsigned char c:p)h=(h^c)*16777619u;
            first=h%buckets;second=(h>>12)%buckets;
            bit=uint64_t(1)<<(h>>26);
            if(first==second)second^=1;
        }
    };
    static bool payload(const std::string& p){
        auto start=p.rfind('/');
        return start!=p.npos && p.size()-start==33 &&
            p.find_first_not_of("0123456789abcdefABCDEF",start+1)==p.npos;
    }
    static bool metadata(const std::string& p){
        return p.size()>6 && p.find("/.")==p.size()-6 && p.compare(p.size()-6,6,"/.meta")==0;
    }
    Entry* choose(const Index& id,const std::string& p){
        Entry *free=nullptr;
        for(auto b:{id.first,id.second})for(auto& slot:slots[b]){
            if(!slot.key[0]){if(!free)free=&slot;}
            else if(slot.key==p)return &slot;
        }
        if(free)return free;
        return &slots[id.first][next[id.first]++%ways];
    }
public:
    static bool accepts(const std::string& p){
        return p.size()<128 && p.rfind("sdmc:/rein-nx/save/octo/v1/",0)==0 &&
            (p.find("/.")==p.npos || metadata(p)) && p.find("//")==p.npos;
    }
    void invalidate(const std::string& p,bool tree=false){
        if(p.rfind("sdmc:/rein-nx/save/",0)!=0)return;
        const Index id(p);
        std::lock_guard<std::mutex> lock(guard);
        ++epoch;
        constexpr char root[]="sdmc:/rein-nx/save/octo/v1/";
        if(metadata(p))mutated[id.first]|=id.bit;
        if(tree && !metadata(p) && !payload(p) &&
           (p.rfind(root,0)==0 || !strncmp(root,p.c_str(),p.size()))){
            size_t prefix=p.size();
            while(prefix && p[prefix-1]=='/')--prefix;
            for(auto& bucket:slots)for(auto& slot:bucket)
                if(slot.key[0] && !strncmp(slot.key,p.c_str(),prefix) &&
                   (!slot.key[prefix] || slot.key[prefix]=='/'))slot.key[0]=0;
        }else for(auto b:{id.first,id.second})for(auto& slot:slots[b])
            if(slot.key[0] && slot.key==p)slot.key[0]=0;
    }
    template<class Read>
    int lookup(const std::string& p,struct stat& out,bool& hit,Read read){
        hit=false;
        if(!accepts(p))return read(p,out);
        const Index id(p);
        const bool meta=metadata(p);
        uint64_t prior;
        {
            std::lock_guard<std::mutex> lock(guard);
            for(auto b:{id.first,id.second})for(auto& slot:slots[b])
                if(slot.key[0] && slot.key==p){out=slot.data;hit=true;return 0;}
            prior=epoch;
        }
        // Never hold the cache lock over filesystem IPC.
        int rc=read(p,out);
        if(!rc && (S_ISDIR(out.st_mode)||(S_ISREG(out.st_mode)&&(payload(p)||meta)))){
            std::lock_guard<std::mutex> lock(guard);
            if(prior==epoch && !(meta && (mutated[id.first]&id.bit))){
                Entry* chosen=choose(id,p);
                chosen->data=out;memcpy(chosen->key,p.c_str(),p.size()+1);
            }
        }
        return rc;
    }
};
}
