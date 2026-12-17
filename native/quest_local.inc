// Initial story route. Adapted from Lunar Tear questflow/{scene,quest}.go,
// userdata/{proj_quest,diffset}.go and Bunker (MIT). No invented drops.
story::Catalog catalog;
struct Start {
    uint64_t stamp=0;
    unsigned deck=0,battle=0,cleared=0;
};
struct Story {
    uint64_t starterAt=0;
    uint64_t stamp=0;
    unsigned main=0,progress=0,head=0,flow=1,active=0;
    std::map<unsigned,Start> starts;
} storyState;
static uint64_t checkStory(const std::string& data){
    uint64_t h=14695981039346656037ull;
    for(unsigned char c:data)h=(h^c)*1099511628211ull;
    return h;
}
int storySlot=-1;
std::string slotPath(int slot)const{return save+"/local-quest-"+std::to_string(slot)+".bin";}
bool saveStory(const Story& s){
    if(s.starts.size()>4096)return false;
    auto b="RNXQ02"+clientPrefix();
    auto put=[&](uint64_t x){b.append((const char*)&x,8);};
    put(s.stamp);put(s.main);put(s.progress);put(s.head);put(s.flow);put(s.active);put(s.starterAt);put(s.starts.size());
    for(const auto& [key,v]:s.starts){put(key);put(v.stamp);put(v.deck);put(v.battle);put(v.cleared);}
    put(checkStory(b));
    int slot=storySlot==0?1:0;
    File file(fopen(slotPath(slot).c_str(),"wb"),fclose);
    if(!file || fwrite(b.data(),1,b.size(),file.get())!=b.size() || fclose(file.release()))return false;
    storySlot=slot;return true;
}
#include "scene_starter.inc"
void loadStory(){
    auto prefix="RNXQ01"+clientPrefix();
    for(int slot=0;slot<2;slot++){
        File f(fopen(slotPath(slot).c_str(),"rb"),fclose);
        if(!f || fseek(f.get(),0,SEEK_END))continue;
        long len=ftell(f.get());if(len<long(prefix.size()+64)||len>170000)continue;
        rewind(f.get());std::string b(len,' ');
        if(fread(b.data(),1,b.size(),f.get())!=b.size())continue;
        bool v2=!b.compare(0,prefix.size(),"RNXQ02"+clientPrefix());
        if(v2 && b.size()<prefix.size()+72)continue;
        if(!v2 && b.compare(0,prefix.size(),prefix))continue;
        uint64_t hash;memcpy(&hash,b.data()+len-8,8);b.resize(len-8);
        if(hash!=checkStory(b)){nxLog("QUEST invalid save slot "+std::to_string(slot));continue;}
        size_t pos=prefix.size();
        auto get=[&](){uint64_t x;memcpy(&x,b.data()+pos,8);pos+=8;return x;};
        Story s;s.stamp=get();s.main=get();s.progress=get();s.head=get();s.flow=get();s.active=get();
        if(v2)s.starterAt=get();
        else if(s.main==2)s.starterAt=s.stamp;
        auto count=get();if(count>4096 || pos+count*40!=b.size() || s.stamp<=storyState.stamp)continue;
        while(count--){unsigned key=get();auto& v=s.starts[key];v.stamp=get();v.deck=get();v.battle=get();v.cleared=get();}
        storyState=std::move(s);storySlot=slot;
    }
    if(storyState.starterAt && !prepareStarter(storyState.starterAt))nxLog("QUEST starter unavailable");
    if(storySlot>=0)nxLog("QUEST resumed scene="+std::to_string(storyState.main)+" active="+std::to_string(storyState.active));
}
static constexpr const char* mainKey="IUserMainQuestMainFlowStatus";
static constexpr const char* flowKey="IUserMainQuestFlowStatus";
static constexpr const char* progressKey="IUserMainQuestProgressStatus";
static constexpr const char* questKey="IUserQuest";
std::string startRow(unsigned key,const Start& v)const{
    using std::to_string;
    return "{\"userId\":"+to_string(id)+",\"questId\":"+to_string(key)+
        ",\"questStateType\":"+(v.cleared?"2":"1")+",\"isBattleOnly\":"+(v.battle?"true":"false")+
        ",\"latestStartDatetime\":"+to_string(v.cleared?0:v.stamp)+",\"clearCount\":"+to_string(v.cleared)+
        ",\"dailyClearCount\":"+to_string(v.cleared)+",\"lastClearDatetime\":"+to_string(v.cleared?v.stamp:0)+
        ",\"shortestClearFrames\":0,\"latestVersion\":"+to_string(v.stamp)+"}";
}
bool projectStory(const Story& s,const std::string& key,std::string& rows)const{
    if(!s.stamp)return true;
    if(s.starterAt){
        auto it=bonus.find(key);
        if(it!=bonus.end()){
            if(rows=="[]")rows=it->second;
            else if(rows.size()>=2 && rows.back()==']'){
                rows.pop_back();rows+=","+it->second.substr(1);
            }else return false;
            return true;
        }
    }
    if(key==questKey && !s.starts.empty()){
        // This table contains flat numeric/boolean rows. Preserve seed quests.
        std::string merged="[";
        auto append=[&](const std::string& row){if(merged.size()>1)merged+=',';merged+=row;};
        for(size_t p=0;(p=rows.find('{',p))!=rows.npos;){
            auto e=rows.find('}',p);if(e==rows.npos)return false;
            auto row=rows.substr(p,e+1-p);p=e+1;
            auto field=row.find("\"questId\"");if(field==row.npos)return false;
            auto sep=row.find(':',field);if(sep==row.npos)return false;
            auto a=row.find_first_not_of(" \t",sep+1);if(a==row.npos)return false;
            unsigned q=0;if(std::from_chars(row.data()+a,row.data()+row.size(),q).ec!=std::errc{})return false;
            if(!s.starts.count(q))append(row);
        }
        for(const auto& [q,v]:s.starts)append(startRow(q,v));
        rows=merged+"]";return true;
    }
    if(key!=flowKey && !(key==mainKey && s.main) && !(key==progressKey && s.progress))return true;
    if(rows=="[]")rows="[{\"userId\":"+std::to_string(id)+"}]";
    auto set=[&](const std::string& k,unsigned long long value){
        if(!replaceProfileField(rows,k,std::to_string(value))){
            auto at=rows.find('}');if(at==rows.npos)return false;
            rows.insert(at,",\""+k+"\":"+std::to_string(value));
        }
        return true;
    };
    if(!set("latestVersion",s.stamp))return false;
    if(key==flowKey)return set("currentQuestFlowType",s.flow);
    if(key==progressKey)return set("currentQuestSceneId",s.progress)&&set("headQuestSceneId",s.head)&&set("currentQuestFlowType",2);
    return set("currentQuestSceneId",s.main)&&set("headQuestSceneId",s.main);
}
int storyRequest(const std::string& method,const Request& req,Bytes& out){
    using std::to_string;
    const bool start=method=="StartMainQuest",restart=method=="RestartMainQuest";
    bool main=method=="UpdateMainFlowSceneProgress";
    if(!main && !start && !restart && method!="UpdateMainQuestSceneProgress")return 12;
    auto field=[&](unsigned k)->uint64_t{auto it=req.nums.find(k);return it==req.nums.end()?0:it->second;};
    if(field(1)>INT32_MAX || (start && field(3)>INT32_MAX))return 3;
    unsigned key=field(1);
    nxLog("QUEST "+method+" id="+to_string(key)+" flow="+to_string(field(2))+" deck="+to_string(field(3)));
    if(start && (field(5)||field(6)))return 12;
    if(!ensureCatalog())return 9;
    Story s=storyState;
    s.stamp=std::max<uint64_t>(s.stamp+1,std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    auto ahead=[&](unsigned a,unsigned b){return !catalog.scenes.count(b)||catalog.scenes.at(a).order>catalog.scenes.at(b).order;};
    auto advance=[&](unsigned scene){if(ahead(scene,s.main))s.main=scene;s.flow=1;};
    auto diff=[&](const std::string& k,const std::string& rows){
        Bytes changes,entry;stringField(changes,1,rows);stringField(changes,2,"[]");
        stringField(entry,1,k);message(entry,2,changes);message(out,99,entry);
    };
    if(start || restart){
        auto it=catalog.quests.find(key);if(it==catalog.quests.end())return 5;
        auto& quest=it->second;
        if(restart && (!s.starts.count(key)||s.active!=key))return 9;
        auto& v=s.starts[key];
        if(!restart && (!v.stamp || !v.cleared)){
            v={s.stamp,unsigned(field(3)),unsigned(field(4)!=0),unsigned(!quest.playable)};
            s.active=quest.playable?key:0;
            if(!quest.playable && quest.first)advance(quest.first);
            if(quest.playable){s.flow=1;if(!field(2) && quest.first)s.progress=s.head=quest.first;}
        }
        if(restart && v.deck)number(out,3,v.deck);
        diff(questKey,"["+startRow(key,v)+"]");
    }else{
        auto scene=catalog.scenes.find(key);if(scene==catalog.scenes.end())return 5;
        auto quest=catalog.quests.find(scene->second.quest);if(quest==catalog.quests.end())return 5;
        if(main && key==2 && !s.starterAt){
            s.starterAt=s.stamp;
            if(!prepareStarter(s.starterAt))return 13;
            for(const auto& [k,rows]:bonus)diff(k,rows);
        }
        if(main || !quest->second.playable)advance(key);
        else {s.progress=key;if(ahead(key,s.head))s.head=key;s.flow=2;}
    }
    for(auto k:{flowKey,mainKey,progressKey}){
        if((k==mainKey && !s.main)||(k==progressKey && !s.progress))continue;
        auto it=index.find(k);if(it==index.end())continue;
        File f(fopen(seed.c_str(),"rb"),fclose);std::string rows(it->second.size,' ');
        if(!f || fseek(f.get(),it->second.offset,SEEK_SET) || fread(rows.data(),1,rows.size(),f.get())!=rows.size() ||
           !projectStory(s,k,rows))return 13;
        diff(k,rows);
    }
    if(!saveStory(s)){nxLog("QUEST save failed");return 13;}
    storyState=std::move(s);
    nxLog("QUEST committed main="+to_string(storyState.main)+" progress="+to_string(storyState.progress)+" active="+to_string(storyState.active));
    return 0;
}
