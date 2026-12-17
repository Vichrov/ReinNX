// Lunar Tear (MIT) service/gimmick.go, masterdata/gimmick.go, userdata/proj_gimmick.go.
// Store membership only. Cleared seed records retain all their original fields.
using GKey=std::pair<unsigned,unsigned>;
using GRows=std::map<GKey,std::string>;
const std::string sequenceTable="IUserGimmickSequence";
GRows sequences;
bool sequencesLoaded=false;
uint64_t sequenceGeneration=0;
std::string sequencePath(unsigned slot)const{return save+"/local-gimmick-"+std::to_string(slot)+".bin";}
std::string sequenceKey(GKey k)const{
    return "{\"userId\":"+std::to_string(id)+",\"gimmickSequenceScheduleId\":"+std::to_string(k.first)+
        ",\"gimmickSequenceId\":"+std::to_string(k.second)+"}";
}
std::string newSequence(GKey k)const{
    auto s=sequenceKey(k);s.pop_back();
    return s+",\"isGimmickSequenceCleared\":false,\"clearDatetime\":0,\"latestVersion\":1}";
}
static unsigned rowValue(const std::string& row,const std::string& key){
    auto a=row.find("\""+key+"\"");if(a==row.npos)return 0;
    a=row.find(':',a+key.size()+2);if(a==row.npos)return 0;
    a=row.find_first_not_of(" \t\r\n",a+1);if(a==row.npos)return 0;
    if(!row.compare(a,4,"true"))return 1;
    unsigned n=0;return std::from_chars(row.data()+a,row.data()+row.size(),n).ec==std::errc{}?n:0;
}
bool flatRows(const std::string& key,const std::function<bool(const std::string&)>& visit){
    auto it=index.find(key);if(it==index.end())return true;
    File f(fopen(seed.c_str(),"rb"),fclose);
    std::string data(it->second.size,' ');
    if(!f||fseek(f.get(),it->second.offset,SEEK_SET)||fread(data.data(),1,data.size(),f.get())!=data.size())return false;
    size_t pos=0;
    while((pos=data.find('{',pos))!=data.npos){
        auto end=data.find('}',pos);if(end==data.npos||!visit(data.substr(pos,end-pos+1)))return false;
        pos=end+1;
    }
    return true;
}
bool loadSequences(){
    if(sequencesLoaded)return true;
    GRows base;
    if(!flatRows(sequenceTable,[&](const std::string& row){
        GKey k{rowValue(row,"gimmickSequenceScheduleId"),rowValue(row,"gimmickSequenceId")};
        return k.first && k.second && base.size()<1000 && base.emplace(k,row).second;
    }))return false;
    const auto prefix="RNXG01"+clientPrefix();
    sequences=base;
    for(unsigned slot=0;slot<2;slot++){
        File f(fopen(sequencePath(slot).c_str(),"rb"),fclose);
        if(!f)continue;
        std::string b(prefix.size()+8017,0);b.resize(fread(b.data(),1,b.size(),f.get()));
        if(ferror(f.get())||b.size()<prefix.size()+16||(b.size()-prefix.size())%8||b.compare(0,prefix.size(),prefix))continue;
        auto get=[&](size_t i){uint64_t x;memcpy(&x,b.data()+i,8);return x;};
        auto gen=get(prefix.size());
        if(gen<=sequenceGeneration||get(b.size()-8)!=checkStory(b.substr(0,b.size()-8)))continue;
        GRows rows;
        for(size_t i=prefix.size()+8;i<b.size()-8;i+=8){
            auto v=get(i);GKey k{unsigned(v>>32),unsigned(v)};
            rows[k]=base.count(k)?base.at(k):newSequence(k);
        }
        sequences.swap(rows);sequenceGeneration=gen;
    }
    sequencesLoaded=true;return true;
}
bool commitSequences(const GRows& rows){
    auto b="RNXG01"+clientPrefix();
    auto put=[&](uint64_t v){b.append((const char*)&v,8);};
    put(sequenceGeneration+1);
    for(const auto& [k,r]:rows)put(uint64_t(k.first)<<32|k.second);
    put(checkStory(b));
    File f(fopen(sequencePath((sequenceGeneration+1)%2).c_str(),"wb"),fclose);
    if(!f||fwrite(b.data(),1,b.size(),f.get())!=b.size()||fclose(f.release()))return false;
    ++sequenceGeneration;return true;
}
static void addJson(std::string& array,const std::string& row){
    if(array.size()>1)array+=',';
    array+=row;
}
int sequenceRequest(bool init,const Request& req,Bytes& out){
    if(!ensureCatalog()||!catalog.scheduleReady){nxLog("GIMMICK schedule tables unavailable");return 9;}
    if(!loadSequences())return 13;
    GRows next=sequences;
    if(init){
        const uint64_t nowMs=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        std::set<unsigned> cleared;
        if(!flatRows("IUserQuest",[&](const std::string& row){
            if(rowValue(row,"questStateType")==2)cleared.insert(rowValue(row,"questId"));
            return true;
        }))return 13;
        for(const auto& [q,v]:storyState.starts)if(v.cleared)cleared.insert(q);
        std::map<unsigned,story::Catalog::Schedule> best;
        auto score=[&](const auto& s){return std::make_tuple(s.end<=nowMs,s.start,s.key);};
        for(auto& s:catalog.schedules){
            auto it=best.find(s.seq);
            if(it==best.end()||score(s)<score(it->second))best[s.seq]=s;
        }
        std::set<GKey> eligible;
        std::vector<std::pair<unsigned,GKey>> sorted;
        for(auto& [seq,s]:best){
            if(s.start>nowMs)continue;
            static constexpr unsigned ranks[]={8,2,7,3,4,5,3,6,7,0,1,6};
            unsigned type=catalog.seqTypes.count(seq)?catalog.seqTypes.at(seq):0;
            unsigned rank=type<12?ranks[type]:8;
            auto c=catalog.conditions.find(s.condition);
            // Bunker lunar-tear-vanilla.patch gates hidden stories and archives too.
            if(c!=catalog.conditions.end()){
                auto q=catalog.required.find(c->second);
                if(q!=catalog.required.end() && q->second && !cleared.count(q->second))continue;
            }
            GKey k{s.key,seq};eligible.insert(k);sorted.emplace_back(rank,k);
        }
        for(auto i=next.begin();i!=next.end();){
            if(!eligible.count(i->first)&&!rowValue(i->second,"isGimmickSequenceCleared"))i=next.erase(i);
            else ++i;
        }
        std::sort(sorted.begin(),sorted.end());
        for(auto& [rank,k]:sorted){
            if(next.size()>=1000)break;
            if(!next.count(k))next.emplace(k,newSequence(k));
        }
    }else{
        auto value=[&](unsigned i){auto it=req.nums.find(i);return it==req.nums.end()?0ull:it->second;};
        if(!value(1)||!value(2)||value(1)>INT32_MAX||value(2)>INT32_MAX)return 3;
        GKey k{value(1),value(2)};
        if(!next.count(k)){
            if(next.size()>=1000)return 8;
            next.emplace(k,newSequence(k));
        }
    }
    nxLog(std::string("GIMMICK ")+(init?"init":"update")+" schedules="+std::to_string(catalog.schedules.size())+
        " before="+std::to_string(sequences.size())+" after="+std::to_string(next.size()));
    if(next==sequences)return 0;
    std::string added="[",deleted="[";
    for(auto& [k,row]:next)if(!sequences.count(k))addJson(added,row);
    for(auto& [k,row]:sequences)if(!next.count(k))addJson(deleted,sequenceKey(k));
    if(!commitSequences(next))return 13;
    sequences.swap(next);
    Bytes diff,entry;stringField(diff,1,added+"]");stringField(diff,2,deleted+"]");
    stringField(entry,1,sequenceTable);message(entry,2,diff);message(out,99,entry);
    return 0;
}
