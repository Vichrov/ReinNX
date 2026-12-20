// Loopback-only bridge to the initial player projected by Bunker 2.0.1.
// DataService table selection and UserService wire format follow Lunar Tear
// (MIT, vendor/lunar-tear/LICENSE). No LAN account credentials are imported.
struct Request {
    std::map<unsigned,uint64_t> nums;
    std::map<unsigned,std::vector<std::string>> text;
    std::string first(unsigned key)const{
        auto it=text.find(key);return it==text.end()?"":it->second.front();
    }
    bool parse(const Bytes& src){
        size_t at=5;
        auto read=[&](uint64_t& v){
            v=0;
            for(unsigned bit=0;bit<64 && at<src.size();bit+=7){
                auto x=src[at++];if(bit==63 && x>1)return false;
                v|=uint64_t(x&127)<<bit;if(!(x&128))return true;
            }
            return false;
        };
        while(at<src.size()){
            uint64_t key=0,n=0;
            if(!read(key)||!(key>>3)||key>UINT32_MAX)return false;
            if(!(key&7)){if(!read(n))return false;nums[unsigned(key>>3)]=n;continue;}
            if((key&7)==2){if(!read(n))return false;}
            else if((key&7)==1)n=8;else if((key&7)==5)n=4;else return false;
            if(n>src.size()-at)return false;
            if((key&7)==2)text[unsigned(key>>3)].emplace_back((const char*)src.data()+at,size_t(n));
            at+=n;
        }
        return true;
    }
};
static uint64_t nowSeconds(){return uint64_t(std::time(nullptr));}
static std::string sessionToken(){
    unsigned char b[24];
#ifdef __SWITCH__
    randomGet(b,sizeof b);
#else
    std::random_device rnd;for(auto& x:b)x=uint8_t(rnd());
#endif
    std::string out;const char* hex="0123456789abcdef";
    for(auto x:b){out+=hex[x>>4];out+=hex[x&15];}return out;
}
struct LocalPlayer {
    struct Location {long offset;uint32_t size;};
    std::map<std::string,Location> index;
    Bytes version,names;
    // Bunker GetHeaderNotification snapshot. Legacy exports contain no inbox.
    uint32_t headerCounts[3]{};
    uint64_t id=0,expiry=0;
    std::string seed,save,identity,clientId,session;
#include "profile_name.inc"
#include "quest_local.inc"
#include "gimmick.inc"
#ifdef REIN_EMBEDDED_APB
#include "apb_worker.inc"
#endif
    bool open(const std::string& base,const std::string& saveDir){
        seed=base+"/player.seed";save=saveDir;
        File f(fopen(seed.c_str(),"rb"),fclose);
        if(!f)return false;
        auto get=[&](void* p,size_t n){return fread(p,1,n,f.get())==n;};
        char magic[8];uint32_t v,n,count;
        if(!get(magic,8)||memcmp(magic,"RNXSEED1",8)||!get(&id,8)||!id||
            !get(&v,4)||!v||v>512||!get(&n,4)||!n||n>131072||!get(&count,4)||!count||count>1024)return false;
        version.resize(v);names.resize(n);
        if(!get(version.data(),v)||!get(names.data(),n))return false;
        // Change only the client catalogue version. Keep player.seed immutable.
        File lang(fopen((base+"/language.rev").c_str(),"rb"),fclose);
        uint64_t stamp=0;
        if(lang && fread(&stamp,1,8,lang.get())==8 && stamp>0 && stamp<10000000000000ULL){
            version.clear();stringField(version,1,"20240404193219_"+std::to_string(stamp));
        }
        for(uint32_t i=0;i<count;++i){
            uint32_t k,size;
            if(!get(&k,4)||!get(&size,4)||!k||k>200||size<2||size>4*1024*1024)return false;
            std::string key(k,' ');if(!get(key.data(),k))return false;
            auto off=ftell(f.get());
            if(off<0||off>32*1024*1024||!index.emplace(key,Location{off,size}).second)return false;
            if(fseek(f.get(),size-1,SEEK_CUR)||fgetc(f.get())!=']')return false;
        }
        if(!index.count("IUser"))return false;
        int tag=fgetc(f.get());
        if(tag!=EOF){
            char suffix[3];
            if(tag!='N'||!get(suffix,3)||memcmp(suffix,"TF1",3)||
               !get(headerCounts,sizeof headerCounts)||headerCounts[0]>0x7fffffffu||
               headerCounts[1]>0x7fffffffu||headerCounts[2]>1||fgetc(f.get())!=EOF)return false;
        }
        if(ferror(f.get()))return false;
        if(mkdir(save.c_str(),0777)&&errno!=EEXIST)return false;
        File old(fopen((save+"/local-player.id").c_str(),"rb"),fclose);
        if(old){
            char user[257];size_t len=fread(user,1,sizeof user,old.get());
            if(!len||len>256||ferror(old.get())||memchr(user,0,len))return false;
            identity.assign(user,len);
            loadClient();
            loadName();
            loadStory();
        }else if(errno!=ENOENT)return false;
        nxLog("LOCAL Bunker player ready tables="+std::to_string(index.size())+
              " identity="+(identity.empty()?"new":"saved")+" client="+(clientId.empty()?"primary":"linked"));return true;
    }
    // Bunker OnePlayer (MIT, vendor/bunker/LICENSE): repeat registration
    // selects the save's player. Keep the original local-player.id stable.
    // The local-only bridge also remembers the last registered client so a
    // cold Auth can identify it without accepting arbitrary unregistered IDs.
    std::string clientPrefix()const{
        return std::to_string(id)+"|"+identity+char(0);
    }
    void loadClient(){
        File f(fopen((save+"/local-client.id").c_str(),"rb"),fclose);
        if(!f)return;
        char data[560];
        size_t n=fread(data,1,sizeof data,f.get());
        auto prefix=clientPrefix();
        if(ferror(f.get()) || n<=prefix.size() || n>prefix.size()+256 ||
           memcmp(data,prefix.data(),prefix.size()) ||
           memchr(data+prefix.size(),0,n-prefix.size())){
            nxLog("LOCAL ignored stale client link");return;
        }
        clientId.assign(data+prefix.size(),n-prefix.size());
    }
    bool linkClient(const std::string& uuid){
        if(clientId==uuid)return true;
        auto record=clientPrefix()+uuid;
        auto tmp=save+"/local-client.tmp",dest=save+"/local-client.id";
        File file(fopen(tmp.c_str(),"wb"),fclose);
        if(!file || fwrite(record.data(),1,record.size(),file.get())!=record.size() ||
           fclose(file.release())!=0)return false;
        if(rename(tmp.c_str(),dest.c_str())){
            // Some FAT implementations refuse to replace an existing file.
            // Only rotate our derived link, never the canonical player file.
            if(errno!=EEXIST)return false;
            auto prev=save+"/local-client.prev";
            if(remove(prev.c_str()) && errno!=ENOENT)return false;
            if(rename(dest.c_str(),prev.c_str()))return false;
            if(rename(tmp.c_str(),dest.c_str())){rename(prev.c_str(),dest.c_str());return false;}
            remove(prev.c_str());
        }
        clientId=uuid;
        nxLog("LOCAL OnePlayer linked new registration to saved player");
        return true;
    }
    bool bindIdentity(const std::string& uuid){
        if(!identity.empty())return uuid==identity;
        auto tmp=save+"/local-player.tmp";
        File file(fopen(tmp.c_str(),"wb"),fclose);
        if(!file || fwrite(uuid.data(),1,uuid.size(),file.get())!=uuid.size() ||
           fclose(file.release())!=0 || rename(tmp.c_str(),(save+"/local-player.id").c_str()))return false;
        identity=uuid;return true;
    }
#ifdef REIN_EMBEDDED_APB
    // Run on the serialized h2 worker, with embedded.guard held.
    void prepareProfile(const std::string& token){
            if(!embedded.attempted){
                embedded.attempted=true;
                Bytes initial;
                int state=embedded.slots.read(save,clientPrefix(),initial);
                bool ok=state>=0;
                if(state==0){
                    Bytes query(5,0);
                    for(auto& row:index)stringField(query,1,row.first);
                    ok=call("/apb.api.data.DataService/GetUserData",query,token,initial,nullptr)==0;
                    // IUserQuest on the wire omits deck numbers. Preserve the actual
                    // numbers from RNXQ02 without ever sending this table to Unity.
                    if(ok && !storyState.starts.empty()){
                        std::string decks="[";
                        for(auto& row:storyState.starts)if(row.second.deck)
                            addJson(decks,"{\"questId\":"+std::to_string(row.first)+",\"userDeckNumber\":"+std::to_string(row.second.deck)+"}");
                        Bytes pair;stringField(pair,1,"ReinLegacyDeck");stringField(pair,2,decks+"]");message(initial,1,pair);
                    }
                    if(storyState.starterAt && catalog.quests.empty())ok=false;
                }
                nxLog("APB open source="+std::to_string(state)+" bytes="+std::to_string(initial.size()));
                if(!ok||!embedded.load(seed.substr(0,seed.rfind('/')),initial,id)){
                    embedded.blocked=state!=0;
                    nxLog(embedded.blocked?"APB save unavailable, legacy writes blocked":"APB unavailable, 0.4.18 fallback");
                    embedded.stop();
                }
            }
    }
    void warmOnIdle(){
        if(session.empty() || nowSeconds()>=expiry)return;
        std::lock_guard<std::mutex> lock(embedded.guard);
        if(embedded.attempted)return;
        nxLog("APB preparing authenticated profile during idle time");
        prepareProfile(session);
    }
#endif
    int call(const std::string& path,const Bytes& input,const std::string& token,Bytes& out,std::string* updates=nullptr){
        static const std::string user="/apb.api.user.UserService/",data="/apb.api.data.DataService/";
        Request req;if(!req.parse(input))return 3;
        // UserService.GetAndroidArgs (Lunar Tear/Bunker 2.0.1, MIT).
        // Called before Auth, including a restart where RegisterUser is skipped.
        // Match the offline server's protobuf fields without creating a session,
        // modifying the saved UUID, or using the device's network credentials.
        if(path==user+"GetAndroidArgs"){
            stringField(out,1,"Mama");       // nonce
            stringField(out,2,"1234567890"); // apiKey
            return 0;
        }
        if(path==data+"GetLatestMasterDataVersion"){out=version;return 0;}
        if(path==data+"GetUserDataNameV2"){out=names;return 0;}
        uint64_t now=nowSeconds();
        if(path==user+"RegisterUser"||path==user+"TransferUser"||path==user+"Auth"){
            auto uuid=req.first(1);
            if(uuid.empty()||uuid.size()>256||uuid.find('\0')!=uuid.npos)return 3;
            if(identity.empty()){
                if(!bindIdentity(uuid))return 13;
            }else if(identity!=uuid){
                if(path==user+"RegisterUser"){
                    if(!linkClient(uuid)){nxLog("LOCAL client link write failed");return 13;}
                }else if(clientId!=uuid){
                    nxLog("LOCAL unregistered client for "+path.substr(user.size()));
                    return 7;
                }
            }
            if(path==user+"Auth"){
                session=sessionToken();expiry=now+86400;Bytes timestamp;number(timestamp,1,expiry);
                stringField(out,1,session);message(out,2,timestamp);stringField(out,3,req.first(2));number(out,4,id);
            }else{
                number(out,1,id);stringField(out,2,"sig_"+std::to_string(id)+"_"+std::to_string(now));
            }
            return 0;
        }
#ifdef REIN_EMBEDDED_APB
        if(updates){
            if(path.rfind("/apb.api.",0)!=0)return 12;
            std::lock_guard<std::mutex> lock(embedded.guard);
            if(token.empty()||session!=token||now>=expiry)return 16;
            prepareProfile(token);
            if(embedded.blocked)return 13;
            if(embedded.ready)return embedded.call(path,input,out,*updates);
        }
#endif
        const std::string gimmick="/apb.api.gimmick.GimmickService/";
        if(path==gimmick+"InitSequenceSchedule"||path==gimmick+"UpdateSequence"){
            if(token.empty()||session!=token||now>=expiry)return 16;
            return sequenceRequest(path==gimmick+"InitSequenceSchedule",req,out);
        }
        const std::string quest="/apb.api.quest.QuestService/";
        if(path.rfind(quest,0)==0){
            if(token.empty()||session!=token||now>=expiry)return 16;
            return storyRequest(path.substr(quest.size()),req,out);
        }
        const bool beforePlay=path=="/apb.api.gameplay.GamePlayService/CheckBeforeGamePlay";
        const bool header=path=="/apb.api.notification.NotificationService/GetHeaderNotification";
        if(!header && !beforePlay && path!=data+"GetUserData" && path!=user+"GameStart" && path!=user+"SetUserName")return 12;
        if(token.empty()||session!=token||now>=expiry)return 16;
        if(header){
            // Lunar Tear notification.proto, proto3 omits zero counters and false.
            // No new gift/friend transactions or user table diffs in this profile.
            for(unsigned i=0;i<3;i++)if(headerCounts[i])number(out,i+1,headerCounts[i]);
            return 0;
        }
        if(beforePlay){
            // Lunar Tear internal/service/gameplay.go (MIT): false unread,
            // no summon badges, no table deltas, all omitted by proto3.
            // This bootstrap profile has no live summon catalog.
            // Do not store the client's device report (tr).
            nxLog("LOCAL CheckBeforeGamePlay session valid, unread=0 badges=0");
            return 0;
        }
        if(path==user+"SetUserName")return setName(req.first(1));
        if(path==user+"GameStart"){
            // Bunker has applied the first GameStart to the exported tables.
            // Keep a local start history. Daily restocks and quest mutations
            // still require the full Bunker server.
            File journal(fopen((save+"/local-starts.bin").c_str(),"ab"),fclose);
            if(!journal||fwrite(&now,8,1,journal.get())!=1||fclose(journal.release()))return 13;
            return 0;
        }
        File f(fopen(seed.c_str(),"rb"),fclose);if(!f)return 13;
        std::set<std::string> seen;
        for(const auto& key:req.text[1]){
            if(key.empty()||key.size()>200)return 3;
            if(!seen.insert(key).second)continue;
            std::string rows="[]";
            if(auto it=index.find(key);it!=index.end()){
                auto x=it->second;
                if(out.size()+x.size>8*1024*1024)return 8;
                rows.resize(x.size);
                if(fseek(f.get(),x.offset,SEEK_SET)||fread(rows.data(),1,x.size,f.get())!=x.size)return 13;
            }
            if(key==sequenceTable){
                if(!loadSequences())return 13;
                rows="[";
                for(const auto& pair:sequences)addJson(rows,pair.second);
                rows+="]";
            }
            if(!projectStory(storyState,key,rows))return 13;
            if(key=="IUserProfile" && !displayName.empty() && !applyName(rows,displayName,renamedAt))return 13;
            Bytes pair;stringField(pair,1,key);stringField(pair,2,rows);message(out,1,pair);
        }
        return 0;
    }
};
