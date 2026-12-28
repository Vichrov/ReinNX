#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace playerperf {
// Never accumulate a sleep debt or catch up by advancing the game clock.
inline uint64_t frameWaitNs(unsigned cap,uint64_t elapsedNs){
    if(!cap)return 0;
    const uint64_t interval=1000000000ull/cap;
    return elapsedNs<interval?interval-elapsedNs:0;
}
struct Phase {
    uint64_t sum=0,peak=0;
    void add(uint64_t ns){sum+=ns;if(ns>peak)peak=ns;}
    double meanMs(unsigned n)const{return n?double(sum)/n*1e-6:0.;}
    double maxMs()const{return peak*1e-6;}
};
// MethodInfo is stable for the lifetime of the single IL2CPP domain. A pair
// of alternating callbacks should not evict each other on every invocation.
// Thread-local native metadata pointers are never managed references.
struct MethodCache {
    const void* entries[128][2]{};
    static unsigned bucket(const void* method){
        auto key=reinterpret_cast<std::uintptr_t>(method)>>3;
        return unsigned(key^(key>>7)^(key>>14))&127u;
    }
    bool contains(const void* method) const {
        const auto& row=entries[bucket(method)];
        return method && (row[0]==method || row[1]==method);
    }
    void insert(const void* method){
        auto& row=entries[bucket(method)];
        if(row[0]!=method){row[1]=row[0];row[0]=method;}
    }
};

// A separate index for displaced entries protects callbacks which share
// one primary bucket. Exact MethodInfo identity is required in both tables.
struct DisplacedCache : MethodCache {
    const void* victim[256]{};
    static unsigned alternate(const void* m){
        auto x=reinterpret_cast<std::uintptr_t>(m)>>3;
        return unsigned((x*0x9e3779b1u)>>24)&255;
    }
    bool known(const void* m,bool base)const{
        return contains(m) || (!base && m && victim[alternate(m)]==m);
    }
    void remember(const void* m,bool base){
        const auto& row=entries[bucket(m)];
        if(!base && row[1] && row[0]!=m)victim[alternate(row[1])]=row[1];
        insert(m);
    }
};

// Resolve on the attached player thread only. Primitive field reads avoid
// boxing an Int32 for each sample. Never retain managed objects.
struct RenderInterval {
    using Read=void(*)(void*,void*);
    using Invoke=void*(*)(const void*,void*,void**,void**);
    Read read=nullptr;
    Invoke invoke=nullptr;
    void* interval=nullptr;
    void* regular=nullptr;
    const void* setter=nullptr;
    bool disabled=false;

    template<typename Lookup> bool bind(Lookup sym){
        using Domain=void*(*)();
        using Assemblies=const void**(*)(const void*,std::size_t*);
        using Image=const void*(*)(const void*);
        using Name=const char*(*)(const void*);
        using Class=void*(*)(const void*,const char*,const char*);
        using Field=void*(*)(void*,const char*);
        using FieldFlags=int(*)(void*);
        using FieldType=const void*(*)(void*);
        using Kind=int(*)(const void*);
        using Method=const void*(*)(void*,const char*,int);
        using Flags=std::uint32_t(*)(const void*,std::uint32_t*);
        using Parameter=const void*(*)(const void*,std::uint32_t);
        auto domain=(Domain)sym("il2cpp_domain_get");
        auto assemblies=(Assemblies)sym("il2cpp_domain_get_assemblies");
        auto image=(Image)sym("il2cpp_assembly_get_image");
        auto name=(Name)sym("il2cpp_image_get_name");
        auto klass=(Class)sym("il2cpp_class_from_name");
        auto field=(Field)sym("il2cpp_class_get_field_from_name");
        auto fieldFlags=(FieldFlags)sym("il2cpp_field_get_flags");
        auto fieldType=(FieldType)sym("il2cpp_field_get_type");
        auto kind=(Kind)sym("il2cpp_type_get_type");
        auto method=(Method)sym("il2cpp_class_get_method_from_name");
        auto flags=(Flags)sym("il2cpp_method_get_flags");
        auto parameter=(Parameter)sym("il2cpp_method_get_param");
        auto result=(Image)sym("il2cpp_method_get_return_type");
        read=(Read)sym("il2cpp_field_static_get_value");
        invoke=(Invoke)sym("il2cpp_runtime_invoke");
        if(!domain || !assemblies || !image || !name || !klass || !field || !fieldFlags ||
           !fieldType || !kind || !method || !flags || !parameter || !result || !read || !invoke)return false;
        auto d=domain();
        if(!d)return false;
        std::size_t n=0;
        auto list=assemblies(d,&n);
        if(!list || n>4096)return false;
        void *render=nullptr,*config=nullptr;
        for(std::size_t i=0;i<n && !(render && config);++i){
            auto img=list[i]?image(list[i]):nullptr;
            const char* file=img?name(img):nullptr;
            if(!file)continue;
            if(!std::strcmp(file,"UnityEngine.CoreModule.dll"))
                render=klass(img,"UnityEngine.Rendering","OnDemandRendering");
            if(!std::strcmp(file,"Assembly-CSharp.dll"))
                config=klass(img,"Dark.Component.PerformanceSetting","Config");
        }
        if(!render || !config)return false;
        constexpr int Static=0x10,Int32=8,Void=1;
        auto staticInt=[&](void* cls,const char* key)->void*{
            auto f=field(cls,key);
            auto t=f && (fieldFlags(f)&Static)?fieldType(f):nullptr;
            return t && kind(t)==Int32?f:nullptr;
        };
        interval=staticInt(render,"m_RenderFrameInterval");
        regular=staticInt(config,"UnSavePowerTargetRenderFrameRate");
        setter=method(render,"set_renderFrameInterval",1);
        std::uint32_t impl=0;
        if(!interval || !regular || !setter || !(flags(setter,&impl)&Static))return false;
        auto p=parameter(setter,0),r=result(setter);
        return p && r && kind(p)==Int32 && kind(r)==Void;
    }

    enum class Action { unchanged, repaired, failed };
    Action sample(unsigned cap,int target,bool playing,int& actual){
        actual=-1;
        if(disabled || !read || !interval)return Action::unchanged;
        read(interval,&actual);
        // Only correct a confirmed 30 Hz update / 10 Hz render combination.
        if(!playing || cap!=30 || target!=30 || actual!=3 || !regular || !setter || !invoke)
            return Action::unchanged;
        int normal=0;
        read(regular,&normal);
        if(normal!=30)return Action::unchanged;
        int wanted=1;
        void* args[]={&wanted};
        void* exception=nullptr;
        invoke(setter,nullptr,args,&exception);
        read(interval,&actual);
        if(exception || actual!=wanted){disabled=true;return Action::failed;}
        return Action::repaired;
    }
};

// A sample cannot reconstruct time before an async scene became visible in
// SceneManager. Only report durations if both edges were actually observed.
struct SceneWatch {
    struct Entry {int handle;std::uint64_t since;};
    static constexpr int capacity=16;
    Entry pending[capacity]{};
    int used=0;
    template<typename Emit> void observe(const int* handles,const bool* loaded,int n,
                                         std::uint64_t now,Emit emit){
        if(n<0 || n>capacity)return;
        for(int p=0;p<used;){
            int i=0;
            while(i<n && handles[i]!=pending[p].handle)++i;
            if(i<n && !loaded[i]){++p;continue;}
            emit(i<n?"loaded":"removed",pending[p].handle,now-pending[p].since);
            pending[p]=pending[--used];
        }
        for(int i=0;i<n && used<capacity;++i){
            if(!handles[i] || loaded[i])continue;
            int p=0;
            while(p<used && pending[p].handle!=handles[i])++p;
            if(p<used)continue;
            pending[used++]={handles[i],now};
            emit("pending",handles[i],0);
        }
    }
};
}
