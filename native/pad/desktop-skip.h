// The game-side helpers of the native controller (desktop-move.h, desktop-focus.h). Every player compiles
// them: Windows here, the others through pad-native-game.h, which gives them the IL2CPP calls.
#ifndef PAD_EXPORT
#define PAD_EXPORT extern "C" __declspec(dllexport)
#endif
static P screenObjectField(P object,const char *name){
    if(!object)return nullptr;
    auto type=reinterpret_cast<P>(invoke("il2cpp_object_get_class",object));
    auto field=il2cpp_class_get_field_from_name(type,name);
    P value=nullptr;
    if(field)invoke("il2cpp_field_get_value",object,field,&value);
    return value;
}
// Resolve the current scene's own HUD control when a shortcut is pressed.
// Raycast at its centre so a modal, a disabled canvas, or a different scene
// cannot turn the shortcut into a click on an underlying button.
namespace desktop_skip {
static P type(const char *ns,const char *name){
    struct Entry { const char *ns,*name;P cls; };
    static Entry slots[80];
    static unsigned used;
    for(unsigned i=0;i<used;++i)
        if(slots[i].name==name && slots[i].ns==ns)return slots[i].cls;
    size_t count=0;
    auto assemblies=static_cast<P *>(il2cpp_domain_get_assemblies(il2cpp_domain_get(),&count));
    for(size_t i=0;i<count;++i)
        if(auto cls=il2cpp_class_from_name(il2cpp_assembly_get_image(assemblies[i]),ns,name)){
            if(used<80)slots[used++]={ns,name,cls};
            return cls;
        }
    return nullptr;
}
static P classOf(P object){
    return object?reinterpret_cast<P>(invoke("il2cpp_object_get_class",object)):nullptr;
}
// Void methods return null on success too. Report dispatch separately.
static bool call(P cls,P instance,const char *name,std::initializer_list<P> args,P *out=nullptr){
    auto method=cls?il2cpp_class_get_method_from_name(cls,name,int(args.size())):nullptr;
    if(!method)return false;
    P error=nullptr;
    P result=reinterpret_cast<P>(invoke("il2cpp_runtime_invoke",method,instance,args.begin(),&error));
    if(out)*out=error?nullptr:result;
    return !error;
}
static unsigned typedScans,typedMs,raycasts;
// Only the one-argument System.Type overload is present in the supported client.
static P objects(const char *ns,const char *name){
    if(P a=bunker_pad_press_objects(ns,name))return a;
    P cls=type(ns,name), result=nullptr;
    static P base=type("UnityEngine","Object");
    P t=cls?il2cpp_type_get_object(il2cpp_class_get_type(cls)):nullptr;
    if(!t)return nullptr;
    auto before=GetTickCount64();++typedScans;
    bool ok=call(base,nullptr,"FindObjectsOfType",{t},&result);
    typedMs+=unsigned(GetTickCount64()-before);
    return ok?result:nullptr;
}
static P get(P object,const char *name,std::initializer_list<P> args={}){
    P value=nullptr;
    return call(classOf(object),object,name,args,&value)?value:nullptr;
}
template<class T> static bool value(P box,T &out){
    if(!box)return false;
    std::memcpy(&out,reinterpret_cast<P>(invoke("il2cpp_object_unbox",box)),sizeof(out));
    return true;
}
struct HitTest {
    P system{},pointer{},results{},lastHit{};
    int casts=0;      // raycasts made since init()
    // The frontmost object at each point already cast since init(). Lists stack many cells at one point
    // (pooled or hidden rows); one raycast answers them all.
    std::vector<std::pair<uint64_t,P>> fronts;
    bool init(){
        static P systemType=type("UnityEngine.EventSystems","EventSystem");
        static P pointerType=type("UnityEngine.EventSystems","PointerEventData");
        fronts.clear();
        casts=0;
        if(!call(systemType,nullptr,"get_current",{},&system) || !system || !pointerType)return false;
        auto cache=screenObjectField(get(system,"get_currentInputModule"),"m_RaycastResultCache");
        if(!cache)return false;
        pointer=reinterpret_cast<P>(invoke("il2cpp_object_new",pointerType));
        results=reinterpret_cast<P>(invoke("il2cpp_object_new",classOf(cache)));
        return pointer && results && call(pointerType,pointer,".ctor",{system}) &&
               call(classOf(results),results,".ctor",{});
    }
    bool hits(P control,float (&position)[2],int width,int height){
        lastHit=nullptr;
        bool active=false;
        if(!value(get(control,"get_isActiveAndEnabled"),active) || !active)return false;
        P transform=get(control,"get_transform");
        float rect[4],world[3];
        if(!value(get(transform,"get_rect"),rect))return false;
        float centre[]={rect[0]+rect[2]*.5f,rect[1]+rect[3]*.5f,0.f};
        if(!value(get(transform,"TransformPoint",{centre}),world))return false;
        static P casterClass=type("UnityEngine.UI","GraphicRaycaster");
        static P casterType=casterClass?il2cpp_type_get_object(il2cpp_class_get_type(casterClass)):nullptr;
        P caster=casterType?get(control,"GetComponentInParent",{casterType}):nullptr;
        if(!caster)return false;
        P camera=get(caster,"get_eventCamera"),box=nullptr;
        static P utility=type("UnityEngine","RectTransformUtility");
        if(!call(utility,nullptr,"WorldToScreenPoint",{camera,world},&box) || !value(box,position))return false;
        if(!(position[0]>=0 && position[0]<width && position[1]>=0 && position[1]<height))return false;
#ifdef _WIN32
        using bunker::windows::BunkerView;
        if(BunkerView::HasControllerArea()){
            auto window=player_window::attached.load();
            RECT bounds{};
            if(!GetClientRect(window,&bounds))return false;
            auto x=long(position[0]*bounds.right/width);
            auto y=bounds.bottom-1-long(position[1]*bounds.bottom/height);
            uint32_t dashboard=0;
            if(BunkerView::ControllerTarget(window,x,y,&dashboard) || dashboard)return false;
        }
#endif
        const uint64_t at=uint64_t(uint32_t(std::lround(position[0])))<<32|uint32_t(std::lround(position[1]));
        P hit=nullptr;
        bool known=false;
        for(auto &front:fronts)if(front.first==at){hit=front.second;known=true;break;}
        if(!known){
            ++casts;++raycasts;
            int count=0,index=0;
            if(!call(classOf(pointer),pointer,"set_position",{position}) ||
               !call(classOf(system),system,"RaycastAll",{pointer,results}))return false;
            // RaycastResult starts with m_GameObject in the pinned Unity player.
            if(!value(get(results,"get_Count"),count) || !count || !value(get(results,"get_Item",{&index}),hit))hit=nullptr;
            fronts.push_back({at,hit});
        }
        if(!hit)return false;
        lastHit=hit;
        P hitTransform=get(hit,"get_transform");
        bool descendant=false;
        return hitTransform && value(get(hitTransform,"IsChildOf",{transform}),descendant) && descendant;
    }
};
// Dialogs open in the game's dialog managers (as Bunker's confirm finds them).
static int openDialogs(){
    int open=0;
    for(const char *name:{"CommonDialogManager","DialogManager"}){
        P manager=nullptr,managerClass=type("Dark.View.UserInterface.Dialog",name);
        if(!managerClass || !call(managerClass,nullptr,"get_Instance",{},&manager) || !manager)continue;
        auto listField=il2cpp_class_get_field_from_name(classOf(manager),"_dialogs");
        P list=nullptr;
        if(listField)invoke("il2cpp_field_get_value",manager,listField,&list);
        auto sizeField=list?il2cpp_class_get_field_from_name(classOf(list),"_size"):nullptr;
        int size=0;
        if(sizeField)invoke("il2cpp_field_get_value",list,sizeField,&size);
        open+=size;
    }
    return open;
}
}
