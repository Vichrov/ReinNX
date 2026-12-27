#include <cassert>
#include <filesystem>
#include <fstream>
#include <cstdarg>
#include <thread>
#include "../runtime/include/compat/jni.h"
#include "../native/nx_preferences.hpp"
static char prefsClass,editorClass;
static char* jdup(const char* s){return s?strdup(s):nullptr;}
struct MethodEntry {const char* name,*sig;bool stat=false;};
#include "../runtime/source/preferences.inc"
using namespace prefsjni;
// Select actual descriptors used by Unity, not integer opcodes.
static const Op& resolveOp(void* h,const char* method){
    for(auto& op:ops)if(!strcmp(op.name,method)){
        MethodEntry m{method,op.sig};
        auto p=lookup(h,&m);assert(p);return *p;
    }
    abort();
}
static jvalue v(void* h,const char* method,...){
    va_list ap;va_start(ap,method);
    auto result=variadic(resolveOp(h,method),h,ap);va_end(ap);return result;
}
static void put(void* h,const char* method,jvalue value){
    jvalue a[2]{};a[0].l=(void*)"key";a[1]=value;
    assert(call(resolveOp(h,method),h,a).l==h);ref(h,false,-1);
}
int main(){
    namespace fs=std::filesystem;
    fs::create_directory("prefs");
    assert(store.open("prefs")==0);
    auto prefs=v(nullptr,"getSharedPreferences",(void*)"Unity",0).l;
    auto other=v(nullptr,"getSharedPreferences",(void*)"other",0).l;
    auto a=v(prefs,"edit").l,b=v(prefs,"edit").l;
    assert(a!=b&&type(a)==&editorClass&&type(other)==&prefsClass);
    ref(a,true,1);ref(a,false,-1);
    auto key=(void*)"key";
    MethodEntry bad{"getInt","(D)I"};
    assert(!lookup(prefs,&bad));
    assert(!v(prefs,"contains",key).z&&v(prefs,"getInt",key,41).i==41);
    assert(v(a,"putInt",key,-99).l==a);ref(a,false,-1);
    v(b,"putInt",key,81);ref(b,false,-1);
    assert(!v(prefs,"contains",key).z);
    v(a,"apply");
    assert(store.pending()&&v(prefs,"getInt",key,0).i==-99&&!v(other,"contains",key).z);
    assert(store.flush()&&!store.pending());
    assert(v(b,"commit").z&&v(prefs,"getInt",key,0).i==81);
    assert(store.open("prefs")==1&&v(prefs,"getInt",key,0).i==81);
    std::ofstream("prefs/unity-prefs-0.bin",std::ios::trunc)<<"torn write";
    assert(store.open("prefs")==1&&v(prefs,"getInt",key,0).i==-99);
    v(a,"putBoolean",(void*)"tracking",0);ref(a,false,-1);
    v(a,"putLong",(void*)"time",jlong(-9000000000LL));ref(a,false,-1);
    v(a,"putFloat",(void*)"gain",0.125);ref(a,false,-1);
    jvalue value{};value.l=(void*)"Имя";put(a,"putString",value);
    assert(v(a,"commit").z&&store.open("prefs")==1);
    assert(!v(prefs,"getBoolean",(void*)"tracking",1).z);
    assert(v(prefs,"getLong",(void*)"time",jlong(1)).j==-9000000000LL);
    assert(v(prefs,"getFloat",(void*)"gain",1.0).f==0.125f);
    jvalue args[2]{};args[0].l=key;
    auto text=(char*)call(resolveOp(prefs,"getString"),prefs,args).l;
    assert(text&&!strcmp(text,"Имя"));free(text);
    v(a,"remove",key);ref(a,false,-1);v(a,"apply");
    assert(!v(prefs,"contains",key).z);
    value.i=55;put(a,"putInt",value);
    v(a,"clear");ref(a,false,-1);v(a,"apply");
    assert(!v(prefs,"contains",(void*)"time").z && v(prefs,"getInt",key,9).i==55);
    value.l=nullptr;put(a,"putString",value);v(a,"apply");
    assert(!v(prefs,"getString",key,(void*)nullptr).l);
    std::thread writer([]{for(int i=0;i<80;i++)assert(store.flush());});
    for(int i=0;i<800;i++){
        auto temp=v(prefs,"edit").l;assert(temp);
        value.i=i;put(temp,"putInt",value);v(temp,"apply");ref(temp,false,-1);
    }
    writer.join();assert(store.flush() && store.open("prefs")==1 && v(prefs,"getInt",key,-1).i==799);
    ref(a,true,-1);ref(b,false,-1);ref(prefs,false,-1);ref(other,false,-1);
    assert(!fs::exists("prefs/apb-player-0.bin"));
    for(auto& file:fs::directory_iterator("prefs"))std::ofstream(file.path())<<"bad";
    assert(store.open("prefs")==-1&&!store.flush());
    puts("PASS JNI preferences: defaults, typed A/V, two editors, apply/commit, no tracking, restart, torn write, concurrent flush, read-only on corruption");
}