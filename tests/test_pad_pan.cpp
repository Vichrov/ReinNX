// Exercise the resolver-based code, including its real weak/strong handle use,
// with an instrumented IL2CPP boundary. No game code or assets in this fixture.
#include "../native/nx_pad_game.cpp"
#include <cassert>
#include <cstring>

void compatLogFmt(const char*,...){}
void nxInjectPointer(const NxPointer&){assert(false);}
namespace {
using namespace pad_native_game;
struct Object {int id;};
Object actor{1},camera{2},gesture{3},vCam{4},core{5},movement{6},lookData{7},battle{8};
P objectArray[]={&camera};
P handles[64]{};
unsigned nHandles=0,instances=0;
float units=60,screenX,screenY,dirX,dirY;
int level=2,applied=-1;
bool active=true,isLive=false;
std::vector<std::string> events;
uintptr_t zero(){return 0;}
uintptr_t assemblies(P,size_t *count){*count=1;return uintptr_t(objectArray);}
uintptr_t identity(P p){return uintptr_t(p);}
uintptr_t lookup(P,const char*,const char *name){return uintptr_t(name);}
uintptr_t method(P,const char *name,int){return uintptr_t(name);}
uintptr_t attr(P,const char *name){return uintptr_t(name);}
uintptr_t field(P,P,P *out){*out=&gesture;return 0;}
uintptr_t one(P){return 1;}
uintptr_t create(P){return uintptr_t(++instances==1?&movement:&lookData);}
uintptr_t handle(P p,bool){handles[++nHandles]=p;return nHandles;}
uintptr_t target(uint32_t h){return uintptr_t(handles[h]);}
uintptr_t release(uint32_t h){handles[h]=nullptr;return 0;}
uintptr_t dispatch(P method,P obj,P const *args,P *err){
    std::string m=(const char*)method;
    if(m=="get_isActiveAndEnabled")return uintptr_t(&active);
    if(m=="FindObjectsOfType")return uintptr_t(objectArray);
    if(m=="get_Instance")return uintptr_t(&core);
    if(m=="get_VirtualCamera")return uintptr_t(&vCam);
    if(m=="IsLive"){assert(obj==&core && args[0]==&vCam);return uintptr_t(&isLive);}
    if(m=="GetCentimetersToPixels")return uintptr_t(&units);
    if(m=="GetPanLevel"){assert(obj==&gesture);return uintptr_t(&level);}
    if(m=="set_Direction"){
        assert(obj==&movement);dirX=((float*)args[0])[0];dirY=((float*)args[0])[1];
    }else if(m=="set_PanLevel"){
        assert(obj==&movement);applied=*(int*)args[0];
    }else if(m=="set_ScreenPosition"){
        assert(obj==&lookData);screenX=((float*)args[0])[0];screenY=((float*)args[0])[1];
    }else if(m.rfind("GestureOn",0)==0){
        assert((obj==&actor || obj==&battle) && args[0]==&movement);
        events.push_back(m);
    }else if(m.rfind("On",0)==0){
        assert(obj==&camera && args[0]==&lookData);events.push_back(m);
    }else assert(m==".ctor");
    return 0;
}
P resolve(const char *n){
#define BIND(key,fn) if(!std::strcmp(n,"il2cpp_" #key))return (P)fn
    BIND(domain_get,zero);BIND(domain_get_assemblies,assemblies);BIND(assembly_get_image,identity);
    BIND(class_from_name,lookup);BIND(class_get_method_from_name,method);BIND(class_get_field_from_name,attr);
    BIND(object_get_class,identity);BIND(object_unbox,identity);BIND(runtime_invoke,dispatch);
    BIND(field_get_value,field);BIND(type_get_object,identity);BIND(class_get_type,identity);
    BIND(array_length,one);BIND(array_object_header_size,zero);BIND(object_new,create);
    BIND(gchandle_new,handle);BIND(gchandle_new_weakref,handle);BIND(gchandle_get_target,target);
    BIND(gchandle_free,release);
#undef BIND
    assert(false);return nullptr;
}
}
int main(){
    using namespace pad_native_game;
    start(resolve);
    desktop_move::controller.set(&actor,true);
    desktop_move::detector.set(&battle,true);
    assert(nxpad::pan(.5f,-.25f,0));
    assert(dirX==60 && dirY==-30 && applied==2);
    assert(nxpad::pan(.5f,-.25f,1) && applied==1);
    nxpad::CameraPan look;
    look.update(30,20);assert(!look.listener.id); // an inactive virtual camera
    look.update(0,0);isLive=true;
    look.update(30,20);assert(screenX==30 && screenY==20 && dirX==60);
    look.update(0,0);assert(!look.listener.id);
    assert(nxpad::pan(.5f,0,2)); // end field before beginning battle
    nxpad::pan(0,0,0);
    assert(!desktop_move::panning && applied==0 && !dirX && !dirY);
    assert((events==std::vector<std::string>{"GestureOnBegin","GestureOnRecognize","GestureOnRecognize",
       "OnBeginEvent","OnRecognizingEvent","OnEndEvent","GestureOnEnd","GestureOnBegin",
       "GestureOnRecognize","GestureOnEnd"}));
    puts("PASS managed boundary: movement, walk, camera selection, independent pan data, battle, stop");
}
