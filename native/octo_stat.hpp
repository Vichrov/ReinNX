#pragma once
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <cstdint>
#include <cstring>

namespace guestfs {
// A per-run, bounded cache for Octo directories and content-addressed
// payloads. Never cache .meta, staging files, errors or file descriptors.
class OctoStat {
    struct Entry { char key[128]{}; struct stat data{}; };
    static constexpr size_t ways=4, buckets=4096;
    Entry slots[buckets][ways];
    unsigned char next[buckets]{};
    std::mutex guard;
    uint64_t epoch=0;
    static size_t index(const std::string& p){
        uint32_t h=2166136261u;
        for(unsigned char c:p)h=(h^c)*16777619u;
        return h%buckets;
    }
    static bool payload(const std::string& p){
        auto start=p.rfind('/');
        return start!=p.npos && p.size()-start==33 &&
            p.find_first_not_of("0123456789abcdefABCDEF",start+1)==p.npos;
    }
public:
    static bool accepts(const std::string& p){
        return p.size()<128 && p.rfind("sdmc:/rein-nx/save/octo/v1/",0)==0 &&
            p.find("/.")==p.npos && p.find("//")==p.npos;
    }
    void invalidate(const std::string& p,bool tree=false){
        if(p.rfind("sdmc:/rein-nx/save/",0)!=0)return;
        std::lock_guard<std::mutex> lock(guard);
        ++epoch;
        // Only ancestors of the Octo namespace or cached subtrees need scans.
        constexpr char root[]="sdmc:/rein-nx/save/octo/v1/";
        if(tree && (p.rfind(root,0)==0 || !strncmp(root,p.c_str(),p.size()))){
            for(auto& bucket:slots)for(auto& slot:bucket)
                if(slot.key[0] && !strncmp(slot.key,p.c_str(),p.size()) &&
                   (!slot.key[p.size()] || slot.key[p.size()]=='/'))slot.key[0]=0;
        }else for(auto& slot:slots[index(p)])if(slot.key==p)slot.key[0]=0;
    }
    template<class Read>
    int lookup(const std::string& p,struct stat& out,bool& hit,Read read){
        hit=false;
        if(!accepts(p))return read(p,out);
        const auto b=index(p);auto& bucket=slots[b];
        uint64_t prior;
        {
            std::lock_guard<std::mutex> lock(guard);
            for(auto& slot:bucket)if(slot.key==p){out=slot.data;hit=true;return 0;}
            prior=epoch;
        }
        // Never hold the cache lock over filesystem IPC.
        int rc=read(p,out);
        if(!rc && (S_ISDIR(out.st_mode)||(S_ISREG(out.st_mode)&&payload(p)))){
            std::lock_guard<std::mutex> lock(guard);
            if(prior==epoch){
                Entry* chosen=nullptr;
                for(auto& slot:bucket){
                    if(slot.key==p){chosen=&slot;break;}
                    if(!slot.key[0])chosen=&slot;
                }
                if(!chosen)chosen=&bucket[next[b]++%ways];
                chosen->data=out;memcpy(chosen->key,p.c_str(),p.size()+1);
            }
        }
        return rc;
    }
};
}
