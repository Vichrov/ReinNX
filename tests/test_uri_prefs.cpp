// Exercise Unity's name -> encoded name -> SharedPreferences -> decoded
// value sequence through the actual bridge. Use a disposable store only.
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include "../runtime/include/compat/jni.h"
#include "../native/android_uri.hpp"
#include "../native/nx_preferences.hpp"

static char prefsClass,editorClass;
static char* jdup(const char* s){return s?strdup(s):nullptr;}
struct MethodEntry {const char* name,*sig;jclass owner;bool stat;};
#include "../runtime/source/uri.inc"
#include "../runtime/source/preferences.inc"

static const MethodEntry enc{"encode",nxuri::signature,&uriClass,true};
static const MethodEntry dec{"decode",nxuri::signature,&uriClass,true};
static jobject invokeV(const MethodEntry* e,...){
    va_list ap;va_start(ap,e);
    jobject r=urijni::variadic(e,ap);
    va_end(ap);return r;
}
static std::string take(jobject str){
    assert(str);std::string value((char*)str);free(str);return value;
}
static std::string escaped(const char* text){
    return take(invokeV(&enc,(jstring)text));
}
static std::string unescaped(const char* text){
    jvalue a{};a.l=(jstring)text;
    return take(urijni::array(&dec,&a));
}
static jvalue pref(jobject target,const char* name,jobject key=nullptr,jobject value=nullptr){
    for(auto& op:prefsjni::ops)if(!strcmp(name,op.name)){
        MethodEntry entry{name,op.sig,op.editor?(jclass)&editorClass:(jclass)&prefsClass,false};
        auto action=prefsjni::lookup(target,&entry);
        assert(action);
        jvalue args[2]{};args[0].l=key;args[1].l=value;
        return prefsjni::call(*action,target,args);
    }
    abort();
}
static const char file[]="org.example.app.v2.playerprefs";
static std::string read(jobject prefs,const char* key){
    auto k=escaped(key);
    auto v=take(pref(prefs,"getString",(jobject)k.c_str()).l);
    return unescaped(v.c_str());
}
static void put(jobject editor,const char* key,const char* data){
    auto k=escaped(key),v=escaped(data);
    auto h=pref(editor,"putString",(jobject)k.c_str(),(jobject)v.c_str()).l;
    assert(h==editor);prefsjni::ref(h,false,-1);
}
int main(){
    namespace fs=std::filesystem;
    assert(escaped("")=="");
    assert(escaped("Az09_-!.~'()* /+%=:&?#")=="Az09_-!.~'()*%20%2F%2B%25%3D%3A%26%3F%23");
    assert(escaped("Я/名")=="%D0%AF%2F%E5%90%8D");
    assert(unescaped("a+b%20c%2bd%252F")=="a+b c+d%2F");
    assert(unescaped("Я%2f名")=="Я/名");
    assert(unescaped("%FF")=="\xef\xbf\xbd");
    assert(unescaped("%E2%82")=="\xef\xbf\xbd");
    assert(unescaped("%")=="\xef\xbf\xbd");
    assert(unescaped("%ED%A0%80")=="\xef\xbf\xbd");
    const char* modified="a\xc0\x80\xed\xa0\xbd\xed\xb8\x80z";
    assert(escaped(modified)=="a%00%F0%9F%98%80z");
    assert(unescaped(escaped(modified).c_str())==modified);
    assert(escaped("\xf0\x9f\x98\x80")=="%F0%9F%98%80");
    for(unsigned c=0;c<=0x10ffff;c+=509){
        if(c>=0xd800 && c<=0xdfff)continue;
        uint16_t u[2]={uint16_t(c),0};
        if(c>0xffff){u[0]=0xd800+((c-0x10000)>>10);u[1]=0xdc00+(c&1023);}
        auto original=jnitext::encode(u,1+(c>0xffff));
        assert(unescaped(escaped(original.c_str()).c_str())==original);
    }
    jvalue a{};a.l=(jobject)"a+b";
    assert(take(urijni::array(&enc,&a))=="a%2Bb");
    assert(take(invokeV(&dec,(jobject)"a%2Bb"))=="a+b");
    assert(!invokeV(&enc,(jobject)nullptr));
    assert(!urijni::array(&enc,nullptr));
    auto bad=enc;bad.owner=&prefsClass;assert(!invokeV(&bad));
    bad=enc;bad.stat=false;assert(!invokeV(&bad));
    bad=enc;bad.sig="()I";assert(!invokeV(&bad));
    assert(!urijni::array(&bad,&a));

    // The rc4/5 fallback returned "" for both names and values. The one
    // old empty record cannot identify any of the original preferences.
    assert(fs::create_directory("uri-restart"));
    using nxprefs::store;
    assert(store.open("uri-restart")==0);
    nxprefs::Edit old;
    old.changes[""]={'S',""};
    old.changes["__UNITY_PLAYERPREFS_VERSION__"]=nxprefs::Value::number('I',1);
    old.changes["unrelated"]={'S',"keep"};
    store.apply(file,old);
    assert(store.flush() && store.open("uri-restart")==1);
    auto prefs=pref(nullptr,"getSharedPreferences",(jobject)file).l;
    auto first=escaped("setup/graphics"),second=escaped("setup+graphics");
    assert(first!=second && !first.empty() && !second.empty());
    assert(!pref(prefs,"contains",(jobject)first.c_str()).z);
    assert(!pref(prefs,"getString",(jobject)second.c_str()).l);
    auto editor=pref(prefs,"edit").l;
    put(editor,"setup/graphics","High + 30");
    put(editor,"setup+graphics","A/B==");
    put(editor,"user/name","Имя №1");
    put(editor,"blank","");
    assert(!pref(prefs,"contains",(jobject)first.c_str()).z);
    pref(editor,"apply");
    assert(pref(prefs,"contains",(jobject)first.c_str()).z);
    assert(read(prefs,"setup/graphics")=="High + 30");
    assert(store.read(file,"setup%2Bgraphics").bytes=="A%2FB%3D%3D");
    prefsjni::ref(editor,false,-1);prefsjni::ref(prefs,false,-1);
    assert(store.flush() && store.open("uri-restart")==1);
    prefs=pref(nullptr,"getSharedPreferences",(jobject)file).l;
    assert(read(prefs,"setup/graphics")=="High + 30");
    assert(read(prefs,"setup+graphics")=="A/B==");
    assert(read(prefs,"user/name")=="Имя №1");
    assert(read(prefs,"blank")=="");
    assert(read(prefs,"unrelated")=="keep");
    assert(store.read(file,"").type=='S');
    assert(store.read(file,"__UNITY_PLAYERPREFS_VERSION__").get('I',0)==1);
    prefsjni::ref(prefs,false,-1);
    for(const auto& item:fs::directory_iterator("uri-restart"))
        assert(item.path().filename().string().find("unity-prefs-")==0);
    puts("PASS Android Uri A/V, UTF-8, distinct PlayerPrefs keys, legacy blank entry, apply and reload");
}
