// Initial scene grants. Lunar Tear store/helpers.go and proj_inventory.go,
// Bunker lunar-tear-scene-grants.patch (MIT). Reconstruct the same records
// on every login, including an 0.4.15 save which already reached scene 2.
bool ensureCatalog(){
    if(!catalog.quests.empty())return true;
    if(!catalog.load(seed.substr(0,seed.rfind('/'))+"/master.bin.e")){
        nxLog("QUEST failed to decode master.bin.e quest tables");return false;
    }
    nxLog("QUEST master quests="+std::to_string(catalog.quests.size())+
          " scenes="+std::to_string(catalog.scenes.size())+
          " starter="+std::to_string(catalog.starter.size()));
    return true;
}
std::map<std::string,std::string> bonus;
bool prepareStarter(uint64_t stamp){
    if(!stamp || !bonus.empty())return true;
    if(!ensureCatalog())return false;
    using std::to_string;
    std::map<std::string,std::string> additions,base;
    File f(fopen(seed.c_str(),"rb"),fclose);
    if(!f)return false;
    for(auto k:{"IUserCostume","IUserWeapon","IUserCharacter","IUserCostumeActiveSkill","IUserWeaponNote"}){
        auto it=index.find(k);if(it==index.end())continue;
        auto& b=base[k];b.resize(it->second.size);
        if(fseek(f.get(),it->second.offset,SEEK_SET)||fread(b.data(),1,b.size(),f.get())!=b.size())return false;
    }
    auto has=[](const std::string& rows,const std::string& field,unsigned value){
        std::string key="\""+field+"\"";size_t pos=0;
        while((pos=rows.find(key,pos))!=rows.npos){
            pos+=key.size();auto a=rows.find_first_not_of(" :\t\n\r",pos);
            unsigned got=0;
            if(a!=rows.npos && std::from_chars(rows.data()+a,rows.data()+rows.size(),got).ec==std::errc{} && got==value)return true;
        }
        return false;
    };
    auto exists=[&](const std::string& k,const std::string& field,unsigned v){
        return has(base[k],field,v) || has(additions[k],field,v);
    };
    const auto time=to_string(stamp);
    auto add=[&](const std::string& k,const std::string& body){
        if(!base.count(k))return;
        auto& a=additions[k];if(!a.empty())a+=',';
        a+="{\"userId\":"+to_string(id)+",\"latestVersion\":"+time+","+body+"}";
    };
    unsigned serial=0;
    for(const auto& g:catalog.starter){
        for(unsigned j=0;j<g.count;++j){
            char uuid[40];
            snprintf(uuid,sizeof uuid,"%08x-%04x-8000-8000-%012llx",g.id,(++serial)&65535,
                     (unsigned long long)(checkStory(clientPrefix())&0xffffffffffffULL));
            auto item=to_string(g.id);
            std::string asset=std::string("\"")+uuid+"\",\"level\":1,\"acquisitionDatetime\":"+time;
            if(g.type==1){
                if(exists("IUserCostume","costumeId",g.id))continue;
                auto it=catalog.characters.find(g.id);
                if(it!=catalog.characters.end() && !exists("IUserCharacter","characterId",it->second))
                    add("IUserCharacter","\"characterId\":"+to_string(it->second)+",\"level\":1,\"exp\":0");
                add("IUserCostume","\"userCostumeUuid\":"+asset+",\"costumeId\":"+item+
                    ",\"limitBreakCount\":0,\"exp\":0,\"headupDisplayViewId\":1,\"awakenCount\":0,\"costumeLotteryEffectUnlockedSlotCount\":0");
                add("IUserCostumeActiveSkill","\"userCostumeUuid\":"+asset);
            }else if(g.type==2){
                add("IUserWeapon","\"userWeaponUuid\":"+asset+",\"weaponId\":"+item+
                    ",\"exp\":0,\"limitBreakCount\":0,\"isProtected\":false");
                if(!exists("IUserWeaponNote","weaponId",g.id))
                    add("IUserWeaponNote","\"weaponId\":"+item+",\"maxLevel\":1,\"maxLimitBreakCount\":0,\"firstAcquisitionDatetime\":"+time);
            }
        }
    }
    for(auto& [key,body]:additions)if(!body.empty())bonus.emplace(key,"["+body+"]");
    nxLog("QUEST scene=2 inventory tables="+to_string(bonus.size())+" items="+to_string(serial));
    return true;
}
