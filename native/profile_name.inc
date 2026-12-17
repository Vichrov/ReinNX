// Adapted from Lunar Tear UserService.SetUserName and IUserProfile (MIT).
// Only overlay the profile name and timestamp. Never alter player.seed.
std::string displayName;
uint64_t renamedAt=0;
static bool validName(const std::string& s){
    if(s.empty() || s.size()>40 || s.find('\0')!=s.npos)return false;
    auto units=jnitext::decode(s.c_str());
    if(units.empty()||units.size()>10)return false;
    bool nonspace=false;
    for(size_t i=0;i<units.size();++i){
        auto c=units[i];
        if(c<32 || c==127 || c==0xfffd || (c>=0xdc00 && c<=0xdfff))return false;
        if(c>=0xd800 && c<=0xdbff){
            if(++i==units.size() || units[i]<0xdc00 || units[i]>0xdfff)return false;
        }
        if(c!=' ' && c!=0x3000)nonspace=true;
    }
    for(size_t i=0;i+1<s.size();++i)
        if((unsigned char)s[i]==0xed && (unsigned char)s[i+1]>=0xa0)return false;
    return nonspace;
}
void loadName(){
    displayName.clear();renamedAt=0;
    for(auto leaf:{"/local-name.bin","/local-name.prev"}){
        File f(fopen((save+leaf).c_str(),"rb"),fclose);
        if(!f)continue;
        auto prefix=clientPrefix();
        char data[600];auto n=fread(data,1,sizeof data,f.get());
        if(ferror(f.get())||n<=prefix.size()+8||memcmp(data,prefix.data(),prefix.size()))continue;
        std::string s(data+prefix.size()+8,n-prefix.size()-8);
        if(!validName(s))continue;
        memcpy(&renamedAt,data+prefix.size(),8);displayName=s;return;
    }
}
bool saveName(const std::string& name){
    auto stamp=uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    auto data=clientPrefix()+std::string((const char*)&stamp,8)+name;
    auto dest=save+"/local-name.bin",tmp=save+"/local-name.tmp",prev=save+"/local-name.prev";
    File f(fopen(tmp.c_str(),"wb"),fclose);
    if(!f || fwrite(data.data(),1,data.size(),f.get())!=data.size() || fclose(f.release()))return false;
    if(rename(tmp.c_str(),dest.c_str())){
        if(errno!=EEXIST || (remove(prev.c_str()) && errno!=ENOENT) || rename(dest.c_str(),prev.c_str()))return false;
        if(rename(tmp.c_str(),dest.c_str())){rename(prev.c_str(),dest.c_str());return false;}
    }
    remove(prev.c_str());
    renamedAt=stamp;displayName=name;return true;
}
// Bunker exports one flat JSON object. Skip escaped content inside strings.
static bool replaceProfileField(std::string& row,const std::string& key,const std::string& value){
    auto endString=[&](size_t i){
        while(++i<row.size()){
            if(row[i]=='\\')++i;
            else if(row[i]=='"')return i;
        }
        return row.npos;
    };
    for(size_t i=0;i<row.size();++i){
        if(row[i]!='"')continue;
        size_t end=endString(i);if(end==row.npos)return false;
        bool match=row.compare(i+1,end-i-1,key)==0;i=end;
        if(!match)continue;
        auto colon=row.find_first_not_of(" \t\r\n",i+1);
        if(colon==row.npos || row[colon]!=':')continue;
        auto start=row.find_first_not_of(" \t\r\n",colon+1);
        if(start==row.npos)return false;
        size_t stop=start;
        if(row[start]=='"'){
            stop=endString(start);if(stop==row.npos)return false;
            ++stop;
        }else while(stop<row.size() && row[stop]>='0' && row[stop]<='9')++stop;
        if(stop==start)return false;
        row.replace(start,stop-start,value);return true;
    }
    return false;
}
bool applyName(std::string& row,const std::string& name,uint64_t time){
    std::string text="\"";
    for(char c:name){if(c=='"'||c=='\\')text+='\\';text+=c;}
    text+='"';
    return replaceProfileField(row,"name",text) &&
           replaceProfileField(row,"nameUpdateDatetime",std::to_string(time));
}
int setName(const std::string& name){
    if(!validName(name))return 3;
    auto it=index.find("IUserProfile");if(it==index.end())return 9;
    File f(fopen(seed.c_str(),"rb"),fclose);
    std::string row(it->second.size,' ');
    if(!f || fseek(f.get(),it->second.offset,SEEK_SET) ||
       fread(row.data(),1,row.size(),f.get())!=row.size() || !applyName(row,name,0))return 13;
    return saveName(name)?0:13;
}
