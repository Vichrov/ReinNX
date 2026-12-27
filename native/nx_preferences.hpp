#pragma once
#include "apb_save.hpp"
#include <atomic>
#include <map>
#include <mutex>

// Android PlayerPrefs live independently from APB player snapshots. Preserve
// modified UTF-8 bytes and the exact binary value of floats (including -0).
namespace nxprefs {
struct Value {
    char type=0; // zero is a pending remove, never a stored value
    std::string bytes;
    template<class T> static Value number(char tag,T v){return {tag,std::string((const char*)&v,sizeof v)};}
    template<class T> T get(char tag,T fallback) const {
        if(type==tag && bytes.size()==sizeof(T))memcpy(&fallback,bytes.data(),sizeof(T));
        return fallback;
    }
    bool valid()const{
        switch(type){
        case 'Z':return bytes.size()==1 && (bytes[0]==0||bytes[0]==1);
        case 'I':case 'F':return bytes.size()==4;
        case 'J':return bytes.size()==8;
        case 'S':return bytes.find('\0')==std::string::npos;
        default:return false;
        }
    }
};
using Values=std::map<std::string,Value>;
struct Edit {bool clear=false;Values changes;};
class Store {
    using Table=std::map<std::string,Values>;
    Table table;
    std::mutex guard,writer;
    ApbSave disk;
    bool writable=false;
    std::atomic<bool> dirty{false};
    uint64_t revision=0;
    static constexpr size_t maxBytes=4*1024*1024;
    static bool decode(Table& dest,const std::vector<uint8_t>& in){
        if(in.size()<4||in.size()>maxBytes||memcmp(in.data(),"PFX1",4))return false;
        size_t pos=4;
        auto field=[&](std::string& str){
            if(in.size()-pos<4)return false;
            uint32_t n;memcpy(&n,in.data()+pos,4);pos+=4;
            if(n>in.size()-pos)return false;
            str.assign((const char*)in.data()+pos,n);pos+=n;return true;
        };
        unsigned count=0;
        while(pos<in.size()){
            std::string file,key;Value v;v.type=char(in[pos++]);
            if(++count>32768||!field(file)||!field(key)||!field(v.bytes)||!v.valid()||
               file.find('\0')!=std::string::npos||key.find('\0')!=std::string::npos||
               !dest[file].emplace(key,std::move(v)).second)return false;
        }
        return true;
    }
    bool encode(std::string& out)const{
        out.assign("PFX1");unsigned count=0;
        auto field=[&](const std::string& s){
            if(s.size()>maxBytes||out.size()+4+s.size()>maxBytes)return false;
            uint32_t n=s.size();out.append((const char*)&n,4);out.append(s);return true;
        };
        for(auto& file:table)for(auto& it:file.second){
            out+=it.second.type;
            if(++count>32768||!it.second.valid()||!field(file.first)||!field(it.first)||!field(it.second.bytes))return false;
        }
        return true;
    }
public:
    // Called once before Unity starts. Never overwrite an unreadable store.
    int open(const std::string& path){
        std::lock_guard<std::mutex> w(writer);
        std::lock_guard<std::mutex> lock(guard);
        disk.stem="unity-prefs-";
        std::vector<uint8_t> in;
        int status=disk.read(path,"ReinNX.SharedPreferences.v1",in);
        Table parsed;
        if(status==1&&!decode(parsed,in))status=-1;
        if(status>=0)table.swap(parsed);
        writable=status>=0;dirty=false;revision=0;return status;
    }
    Value read(const std::string& file,const std::string& key){
        std::lock_guard<std::mutex> lock(guard);
        auto it=table.find(file);
        if(it==table.end())return {};
        auto found=it->second.find(key);
        return found==it->second.end()?Value{}:found->second;
    }
    void apply(const std::string& file,Edit& edit){
        std::lock_guard<std::mutex> lock(guard);
        auto& current=table[file];bool changed=false;
        if(edit.clear&&!current.empty()){current.clear();changed=true;}
        for(auto& item:edit.changes){
            auto& v=item.second;
            if(!v.type){changed|=bool(current.erase(item.first));continue;}
            auto& old=current[item.first];
            if(old.type!=v.type||old.bytes!=v.bytes){old=std::move(v);changed=true;}
        }
        edit.changes.clear();edit.clear=false;
        if(changed){revision++;dirty=true;}
    }
    bool pending()const{return dirty.load();}
    bool flush(){
        std::lock_guard<std::mutex> w(writer);
        std::string out;uint64_t saved;
        {
            std::lock_guard<std::mutex> lock(guard);
            if(!writable)return false;
            if(!dirty)return true;
            if(!encode(out))return false;
            saved=revision;
        }
        // Do not block preference reads or apply() on microSD writes.
        if(!disk.write(out.data(),out.size()))return false;
        std::lock_guard<std::mutex> lock(guard);
        if(saved==revision)dirty=false;
        return true;
    }
};
inline Store store;
inline std::atomic<unsigned> reads{},found{},edits{},submitted{};
}
