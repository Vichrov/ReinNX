// Typed SharedPreferences calls. Both JNI A and V use this exact signature
// table. Never inspect a va_list unless the overload and receiver match.
namespace prefsjni {
using namespace nxprefs;
struct Handle {
    unsigned local=0,global=0;
    bool editor=false;
    std::string file;
    Edit edit;
};
static Handle pool[128];
static std::mutex handles;
static Handle* find(jobject o){
    auto start=(uintptr_t)pool,delta=(uintptr_t)o-start;
    return delta<sizeof pool && delta%sizeof(Handle)==0?(Handle*)o:nullptr;
}
static void ref(jobject o,bool global,int delta){
    auto h=find(o);if(!h)return;
    std::lock_guard<std::mutex> lock(handles);
    auto& count=global?h->global:h->local;
    if(delta>0)++count;else if(count)--count;
    if(!h->global&&!h->local)*h=Handle{};
}
static jclass type(jobject o){
    auto h=find(o);if(!h)return nullptr;
    std::lock_guard<std::mutex> lock(handles);
    return h->editor?&editorClass:&prefsClass;
}
static Handle* acquire(const std::string& file,bool editor){
    Handle* free=nullptr;
    for(auto& h:pool){
        if(!h.local&&!h.global){if(!free)free=&h;continue;}
        if(!editor&&!h.editor&&h.file==file){++h.local;return &h;}
    }
    if(free){free->local=1;free->file=file;free->editor=editor;}
    return free;
}
struct Op { const char *name,*sig; char kind; bool editor; };
#define RNX_PREF_KEY "(Ljava/lang/String;"
#define RNX_PREF_EDITOR ")Landroid/content/SharedPreferences$Editor;"
#define RNX_PREF_PAIR(t,s,k) {"get" t,RNX_PREF_KEY s ")" s,k,false},{"put" t,RNX_PREF_KEY s RNX_PREF_EDITOR,k,true}
static constexpr Op ops[]={
    {"getSharedPreferences",RNX_PREF_KEY "I)Landroid/content/SharedPreferences;",'O',false},
    {"edit","(" RNX_PREF_EDITOR,'E',false},
    {"contains",RNX_PREF_KEY ")Z",'?',false},
    {"apply","()V",'A',true},{"commit","()Z",'C',true},
    {"clear","(" RNX_PREF_EDITOR,'X',true},{"remove",RNX_PREF_KEY RNX_PREF_EDITOR,'R',true},
    RNX_PREF_PAIR("Boolean","Z",'Z'),RNX_PREF_PAIR("Int","I",'I'),RNX_PREF_PAIR("Long","J",'J'),
    RNX_PREF_PAIR("Float","F",'F'),RNX_PREF_PAIR("String","Ljava/lang/String;",'S')
};
#undef RNX_PREF_KEY
#undef RNX_PREF_EDITOR
#undef RNX_PREF_PAIR
static const Op* lookup(jobject o,const MethodEntry* e){
    if(!e||e->stat)return nullptr;
    const bool receiver=find(o)!=nullptr;
    if(!receiver && strcmp(e->name,"getSharedPreferences"))return nullptr;
    for(const auto& op:ops)
        if((op.kind!='O')==receiver && !strcmp(op.name,e->name)&&!strcmp(op.sig,e->sig))return &op;
    return nullptr;
}
static jvalue call(const Op& op,jobject o,const jvalue* args){
    jvalue ret{};
    std::unique_lock<std::mutex> lock(handles);
    const char* key=op.sig[1]==')'||!args?nullptr:(const char*)args[0].l;
    if(op.kind=='O'){ret.l=acquire(key?key:"null",false);return ret;}
    auto* h=find(o);
    if(!h||h->editor!=op.editor||(!h->local&&!h->global))return ret;
    if(op.kind=='E'){ret.l=acquire(h->file,true);return ret;}
    if(op.kind=='A'||op.kind=='C'){
        ++submitted;store.apply(h->file,h->edit);lock.unlock();
        if(op.kind=='C')ret.z=store.flush();
        return ret;
    }
    if(!key && op.kind!='X')return ret;
    if(op.editor){
        ++edits;
        if(op.kind=='X')h->edit.clear=true;
        else {
            auto& v=h->edit.changes[key];
            switch(op.kind){
            case 'R':v={};break;
            case 'S':v=args[1].l?Value{'S',(const char*)args[1].l}:Value{};break;
            case 'J':v=Value::number('J',args[1].j);break;
            case 'I':v=Value::number('I',args[1].i);break;
            case 'F':v=Value::number('F',args[1].f);break;
            case 'Z':v=Value::number('Z',jboolean(args[1].z!=0));break;
            }
        }
        ++h->local;ret.l=h;return ret;
    }
    ++reads;Value v=store.read(h->file,key);if(v.type)++found;
    switch(op.kind){
    case '?':ret.z=v.type!=0;break;
    case 'S':ret.l=jdup(v.type=='S'?v.bytes.c_str():(const char*)args[1].l);break;
    case 'J':ret.j=v.get('J',args[1].j);break;
    case 'I':ret.i=v.get('I',args[1].i);break;
    case 'F':ret.f=v.get('F',args[1].f);break;
    case 'Z':ret.z=v.get('Z',args[1].z);break;
    }
    return ret;
}
static jvalue variadic(const Op& op,jobject o,va_list args){
    jvalue a[2]{};
    if(op.sig[1]!=')')a[0].l=va_arg(args,jobject);
    switch(op.kind){
    case 'S':a[1].l=va_arg(args,jobject);break;
    case 'I':case 'O':a[1].i=va_arg(args,int);break;
    case 'Z':a[1].z=jboolean(va_arg(args,int));break;
    case 'J':a[1].j=va_arg(args,jlong);break;
    case 'F':a[1].f=jfloat(va_arg(args,double));break;
    }
    return call(op,o,a);
}
}
