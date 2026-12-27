#pragma once
#include "jni_text.hpp"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Optional presentation layer for the offline client. The game database,
// original strings, URLs and target translations stay unmodified.
namespace nxui {
using Text=std::vector<uint16_t>;
using Index=std::unordered_map<uint64_t,Text>;
using Labels=std::unordered_map<std::string,std::string>;
using View=std::string_view;
inline std::atomic<unsigned> hits{},tagged{};
inline Index words,fragments;
inline bool space(unsigned c){return c==32 || (c>=9 && c<=13) || c==160;}
inline uint64_t hash(const uint16_t *src,size_t len){
    uint64_t h=14695981039346656037ull;
    bool started=false,gap=false;
    for(size_t i=0;i<len;++i){
        unsigned c=src[i];
        if(space(c)){gap=started;continue;}
        // The source catalogue is English. No dictionary lookup for
        // already localized text or markup inside a single run.
        if(c==0x2019||c==0x2018)c=39;
        if(c==0x201c||c==0x201d)c=34;
        if(c==0x2013||c==0x2014)c=45;
        if(c>=127||c<32||c=='<'||c=='>')return 0;
        if(gap)h=(h^32)*1099511628211ull;
        h=(h^c)*1099511628211ull;
        gap=false;started=true;
    }
    return started?h:0;
}
inline const Text* match(const uint16_t* data,size_t n,bool rich){
    uint64_t key=hash(data,n);
    if(!key)return nullptr;
    auto& w=static_cast<const Index&>(words);
    auto i=w.find(key);if(i!=w.end())return &i->second;
    if(!rich)return nullptr;
    auto& f=static_cast<const Index&>(fragments);
    auto j=f.find(key);return j==f.end()?nullptr:&j->second;
}
inline int hex(char v){
    if(v>='a'&&v<='f')return v-'a'+10;
    if(v>='A'&&v<='F')return v-'A'+10;
    return v>='0'&&v<='9'?v-'0':-1;
}
// ReinNX Setup emits UTF-8, ensure_ascii=False and two-space indentation.
// Parse only its flat master section. An unknown layout leaves the hooks off.
inline bool quoted(View& line,std::string& value){
    if(line.empty()||line.front()!='"')return false;
    line.remove_prefix(1);value.clear();
    while(!line.empty()){
        char ch=line.front();line.remove_prefix(1);
        if(ch=='"')return true;
        if(ch=='\\'){
            if(line.empty())return false;
            ch=line.front();line.remove_prefix(1);
            if(ch=='n')ch='\n';
            else if(ch=='r')ch='\r';
            else if(ch=='t')ch='\t';
            else if(ch!='\\'&&ch!='"'&&ch!='/')return false;
        }
        if(!ch)return false;
        value+=ch;
    }
    return false;
}
inline View next(View& data){
    auto n=data.find('\n');auto row=data.substr(0,n);
    data.remove_prefix(n==data.npos?data.size():n+1);
    if(row.size()&&row.back()=='\r')row.remove_suffix(1);
    return row;
}
inline bool language(View json,std::string& code,Labels& labels){
    if(json.size()>4*1024*1024)return false;
    bool master=false,done=false;std::string key,val;
    while(!json.empty()){
        View r=next(json);
        if(r.substr(0,14)=="  \"language\": "){
            r.remove_prefix(14);
            if(!quoted(r,code) || (r!=""&&r!=","))return false;
        }else if(r=="  \"master\": {")master=true;
        else if(r=="  \"master\": {}"||r=="  \"master\": {},")done=true;
        else if(master){
            if(r=="  }"||r=="  },"){done=true;master=false;continue;}
            if(r.substr(0,4)!="    ")return false;
            r.remove_prefix(4);
            if(!quoted(r,key)||r.substr(0,2)!=": ")return false;
            r.remove_prefix(2);
            if(!quoted(r,val)||(r!=""&&r!=",")||labels.size()>=8192)return false;
            if(val.size()<=8192)labels.emplace(key,val);
        }
    }
    for(char& c:code)if(c>='A'&&c<='Z')c+='a'-'A';
    return done&&!master&&!code.empty()&&code!="en";
}
inline bool build(View file,View json,Index& out){
    if(file.size()>512*1024 || next(file)!="RNXUI1")return false;
    std::string lang;Labels labels;Index parsed,parts;
    if(!language(json,lang,labels))return false;
    while(!file.empty()){
        auto row=next(file);if(row.empty())continue;
        if(row.size()<19||row[16]!='\t'||row.size()>8192)return false;
        uint64_t code=0;
        for(unsigned j=0;j<16;++j){
            int digit=hex(row[j]);if(digit<0)return false;code=(code<<4)|unsigned(digit);
        }
        if(!code||parsed.size()+parts.size()>=4096)return false;
        row.remove_prefix(17);std::string target;
        bool fragment=row.front()=='+';
        if(fragment)row.remove_prefix(1);
        if(row.empty())return false;
        if(row.front()=='@'){
            auto i=labels.find(std::string(row.substr(1)));
            if(i==labels.end())continue;
            target=i->second;
        }else{
            auto sep=row.find('\t');if(sep==row.npos||!sep)return false;
            if(row.substr(0,sep)!=lang && row.substr(0,sep)!=View(lang).substr(0,lang.find_first_of("-_")))continue;
            target=row.substr(sep+1);
        }
        if(target.empty()||target.find_first_of("<>")!=target.npos||target.find('\0')!=target.npos)continue;
        Text t=jnitext::decode(target.c_str());
        if(t.empty()||t.size()>2048 || std::find(t.begin(),t.end(),0xfffd)!=t.end()||
           std::find(t.begin(),t.end(),0)!=t.end())continue;
        if(!(fragment?parts:parsed).emplace(code,std::move(t)).second)return false;
    }
    if(parsed.empty()&&parts.empty())return false;
    out.swap(parsed);fragments.swap(parts);return true;
}
inline std::string file(const char* path,long max){
    std::unique_ptr<FILE,int(*)(FILE*)> fp(fopen(path,"rb"),fclose);
    if(!fp||fseek(fp.get(),0,SEEK_END))return {};
    long n=ftell(fp.get());
    if(n<=0||n>max||fseek(fp.get(),0,SEEK_SET))return {};
    std::string buf(size_t(n),'\0');
    if(fread(buf.data(),1,buf.size(),fp.get())!=buf.size())return {};
    return buf;
}
inline bool load(){
    auto overlay=file("sdmc:/rein-nx/ui-extra.tsv",512*1024);
    if(overlay.empty())return false;
    return build(overlay,file("sdmc:/rein-nx/content/server/language.json",4*1024*1024),words);
}
// Replace entire visible text runs only. Copy every rich text tag verbatim,
// including link identifiers. Never translate an attribute or a substring.
inline const Text* translate(const uint16_t* s,size_t n,Text& scratch){
    if(!s||n<2||n>1536||(words.empty()&&fragments.empty()))return nullptr;
    size_t i=0,unchanged=0;bool rich=false;
    while(i<n){
        if(s[i]=='<'){
            rich=true;
            for(++i;i<n&&s[i]!='>';++i){}
            if(i==n)return nullptr;
            ++i;continue;
        }
        size_t from=i;
        while(i<n&&s[i]!='<')++i;
        size_t to=i;
        while(from<to&&space(s[from]))++from;
        while(to>from&&space(s[to-1]))--to;
        if(to-from<2)continue;
        auto found=match(s+from,to-from,rich||i<n);
        if(!found)continue;
        if(!from&&to==n)return found;
        if(scratch.size()+from-unchanged+found->size()+n-to>4096)return nullptr;
        scratch.insert(scratch.end(),s+unchanged,s+from);
        scratch.insert(scratch.end(),found->begin(),found->end());unchanged=to;
    }
    if(!unchanged)return nullptr;
    scratch.insert(scratch.end(),s+unchanged,s+n);
    return &scratch;
}
}
