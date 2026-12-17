#pragma once
// Port of Lunar Tear's memorydb + MQuest, MQuestScene fields (MIT,
// vendor/lunar-tear/LICENSE). Keep compact indexes only.
#include <stdexcept>
#if defined(__SWITCH__) || defined(REIN_APB_LINUX)
#include <mbedtls/aes.h>
#include <lz4.h>
#else
#include <openssl/evp.h>
extern "C" int LZ4_decompress_safe(const char*,char*,int,int);
#endif
namespace story {
using Buffer=std::vector<unsigned char>;
inline void require(bool ok){if(!ok)throw std::runtime_error("invalid quest catalog");}
struct Pack {
    const unsigned char* p;
    size_t left;
    const unsigned char* take(size_t n){require(n<=left);auto a=p;p+=n;left-=n;return a;}
    unsigned get(unsigned n=1){unsigned v=0;auto a=take(n);while(n--)v=v*256+*a++;return v;}
    unsigned length(unsigned t,unsigned first){require(t>=first && t<=first+2);return get(1u<<(t-first));}
    unsigned array(){auto t=get();if((t&240)==144)return t&15;require(t==220||t==221);return get(t==220?2:4);}
    uint64_t wide(){
        auto t=get();if(t<=127)return t;
        if(t==194||t==195||t==192)return t==195;
        if(t>=224)return 0; // negative sentinel in unused columns
        require(t>=204 && t<=211);
        unsigned len=1u<<((t-204)%4);
        if(len==8){uint64_t hi=get(4);return hi<<32 | get(4);}
        return get(len);
    }
    unsigned num(){return unsigned(wide());}
    std::string name(){
        unsigned t=get(),n=(t&224)==160?t&31:length(t,217);
        require(n<=256);return std::string((const char*)take(n),n);
    }
};
struct Catalog {
    struct Scene {unsigned quest,order;};
    struct Quest {bool playable=false;unsigned first=0;};
    std::map<unsigned,Scene> scenes;
    std::map<unsigned,Quest> quests;
    struct Item {unsigned type,id,count;};
    std::vector<Item> starter;
    std::map<unsigned,unsigned> characters;
    // Lunar Tear masterdata/gimmick.go and conditions.go (MIT).
    struct Schedule {unsigned key,seq,condition;uint64_t start,end;};
    std::vector<Schedule> schedules;
    std::map<unsigned,unsigned> types,groups,seqTypes,conditions,required;
    bool scheduleReady=false;
    void readTable(Pack raw,int table){
        Buffer decoded;
        if(raw.left && *raw.p>=199 && *raw.p<=201){
            auto n=raw.length(raw.get(),199);require(raw.get()==99 && raw.left==n);
            auto bytes=raw.num();require(bytes && bytes<=16*1024*1024);
            decoded.resize(bytes);
            require(LZ4_decompress_safe((const char*)raw.p,(char*)decoded.data(),raw.left,bytes)==int(bytes));
            raw={decoded.data(),decoded.size()};
        }
        auto rows=raw.array();require((rows || table>=2) && rows<=200000);
        while(rows--){
            unsigned cols=raw.array();require(cols>=(table==0?19u:table==1?3u:table==2?4u:2u) && cols<=128);
            if(table>=4){
                static constexpr unsigned widths[]={2,3,4,4,3,5};
                require(cols>=widths[table-4]);
                uint64_t a[5]{};
                for(unsigned i=0;i<cols;i++){auto v=raw.wide();if(i<5)a[i]=v;}
                unsigned k=a[0];
                switch(table){
                case 4:types[k]=a[1];break;
                case 5:if(types.count(a[2]))groups.emplace(k,types.at(a[2]));break;
                case 6:if(groups.count(a[3]))seqTypes[k]=groups.at(a[3]);break;
                case 7:if(a[1]==4 && a[2]==4)conditions[k]=a[3];break;
                case 8:if(a[1]==1)required[k]=a[2];break;
                case 9:if(k && a[3])schedules.push_back({k,unsigned(a[3]),unsigned(a[4]),a[1],a[2]});break;
                }
                continue;
            }
            unsigned fields[19]{};
            for(unsigned i=0;i<cols;i++){unsigned v=raw.num();if(i<19)fields[i]=v;}
            if(table==2){
                if(fields[0]==2 && (fields[1]==1 || fields[1]==2) && fields[2] && fields[3] && fields[3]<=64 && !fields[4] && !fields[5]){
                    require(starter.size()<128);starter.push_back({fields[1],fields[2],fields[3]});
                }
            }else if(table==3){
                if(fields[1])characters[fields[0]]=fields[1];
            }else if(table==1){
                auto id=fields[0],q=fields[1];
                scenes[id]={q,fields[2]};
                auto it=quests.find(q);
                if(it!=quests.end()){
                    auto& first=it->second.first;
                    if(!first || fields[2]<scenes.at(first).order)first=id;
                }
            }else quests[fields[0]].playable=fields[17]?fields[6]>0:fields[18]!=0;
        }
    }
    bool load(const std::string& path){
        try {
            std::unique_ptr<FILE,decltype(&fclose)> f(fopen(path.c_str(),"rb"),fclose);
            require(f && !fseek(f.get(),0,SEEK_END));
            long n=ftell(f.get());require(n>0 && n<=32*1024*1024 && n%16==0);
            rewind(f.get());Buffer data(n);require(fread(data.data(),1,n,f.get())==size_t(n));
            unsigned char key[]="6Cb01321EE5e6bBe",iv[]="EfcAef4CAe5e6DaA";
#if defined(__SWITCH__) || defined(REIN_APB_LINUX)
            mbedtls_aes_context ctx;mbedtls_aes_init(&ctx);
            bool ok=!mbedtls_aes_setkey_dec(&ctx,key,128) && !mbedtls_aes_crypt_cbc(&ctx,MBEDTLS_AES_DECRYPT,n,iv,data.data(),data.data());
            mbedtls_aes_free(&ctx);require(ok);
#else
            std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);
            int len=0;require(ctx && EVP_DecryptInit_ex(ctx.get(),EVP_aes_128_cbc(),nullptr,key,iv)==1 &&
                EVP_CIPHER_CTX_set_padding(ctx.get(),0)==1 && EVP_DecryptUpdate(ctx.get(),data.data(),&len,data.data(),n)==1 && len==n);
#endif
            unsigned pad=data.back();require(pad && pad<=16);
            for(unsigned i=0;i<pad;i++)require(data[data.size()-1-i]==pad);
            Pack raw{data.data(),data.size()-pad};
            auto t=raw.get();require((t&240)==128 || t==222 || t==223);
            auto count=t==222?raw.get(2):t==223?raw.get(4):t&15;require(count<=8192);
            std::pair<unsigned,unsigned> span[10]{};
            const char* extra[]={"m_gimmick","m_gimmick_group","m_gimmick_sequence",
                "m_evaluate_condition","m_evaluate_condition_value_group","m_gimmick_sequence_schedule"};
            while(count--){
                auto k=raw.name();require(raw.array()==2);
                auto off=raw.num(),size=raw.num();
                if(k=="m_quest" || k=="m_quest_scene")span[k=="m_quest_scene"]={off,size};
                else if(k=="m_user_quest_scene_grant_possession")span[2]={off,size};
                else if(k=="m_costume")span[3]={off,size};
                else for(int i=0;i<6;i++)if(k==extra[i])span[i+4]={off,size};
            }
            for(int i=0;i<4;++i){
                if(i>=2 && !span[i].second)continue;
                auto [off,size]=span[i];require(size && off<=raw.left && size<=raw.left-off);
                readTable({raw.p+off,size},i);
            }
            // A damaged optional table must not block opening the existing quest save.
            try{
                for(int i=4;i<10;i++){
                    auto [off,size]=span[i];require(size && off<=raw.left && size<=raw.left-off);
                    readTable({raw.p+off,size},i);
                }
                scheduleReady=true;
            }catch(const std::exception&){scheduleReady=false;}
            types.clear();groups.clear();
            return true;
        }catch(const std::exception&){scenes.clear();quests.clear();starter.clear();characters.clear();return false;}
    }
};
}
