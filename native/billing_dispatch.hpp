#pragma once
#include <cstring>
#include <cstdint>
extern "C" uint32_t nxPollBilling();
extern "C" void* nxBillingResult();

// Deliver a failed setup through the game's own listener. IL2CPP takes
// IntPtr by address, but a managed reference directly in the argument array.
template<class Resolver>
const char* sendBillingFailure(uint32_t handle,Resolver resolve){
    auto attached=(void*(*)())resolve("il2cpp_thread_current");
    auto target=(void*(*)(uint32_t))resolve("il2cpp_gchandle_get_target");
    auto klass=(void*(*)(void*))resolve("il2cpp_object_get_class");
    auto name=(const char*(*)(void*))resolve("il2cpp_class_get_name");
    auto method=(void*(*)(void*,const char*,int))resolve("il2cpp_class_get_method_from_name");
    auto param=(const void*(*)(void*,uint32_t))resolve("il2cpp_method_get_param");
    auto type=(int(*)(const void*))resolve("il2cpp_type_get_type");
    auto fromType=(void*(*)(const void*))resolve("il2cpp_class_from_type");
    auto next=(void*(*)(void*,void**))resolve("il2cpp_class_get_methods");
    auto label=(const char*(*)(void*))resolve("il2cpp_method_get_name");
    auto count=(uint32_t(*)(void*))resolve("il2cpp_method_get_param_count");
    auto alloc=(void*(*)(void*))resolve("il2cpp_object_new");
    auto invoke=(void*(*)(const void*,void*,void**,void**))resolve("il2cpp_runtime_invoke");
    if(!attached||!target||!klass||!name||!method||!invoke)return "missing listener exports";
    if(!attached())return "thread detached";
    void* listener=target(handle);
    auto cls=listener?klass(listener):nullptr;
    if(!cls || strcmp(name(cls),"BillingClientStateListener"))return "wrong listener";
    auto fn=method(cls,"onBillingSetupFinished",1);
    void* exc=nullptr;
    auto trace=[&](){
        auto format=(void(*)(void*,char*,int))resolve("il2cpp_format_stack_trace");
        if(format && exc){
            char buffer[1024]={};
            format(exc,buffer,sizeof(buffer)-1);
            compatLogFmt("BILLING managed stack %.1023s",buffer);
        }
    };
    if(fn && param && type && fromType && next && label && count && alloc){
        auto arg=param(fn,0);
        auto wrapper=arg?fromType(arg):nullptr;
        if(wrapper && !strcmp(name(wrapper),"AndroidJavaObject")){
            void* it=nullptr;
            while(auto ctor=next(wrapper,&it)){
                if(count(ctor)!=1 || strcmp(label(ctor),".ctor"))continue;
                auto p=param(ctor,0);
                if(!p || type(p)!=0x18)continue; // IL2CPP_TYPE_I
                void* result=alloc(wrapper);
                void* token=nxBillingResult();
                if(!result || !token)break;
                void* a[]={&token};
                invoke(ctor,result,a,&exc);
                if(exc){trace();break;}
                void* args[]={result};
                invoke(fn,listener,args,&exc);
                if(exc){trace();return "onBillingSetupFinished threw";}
                return "onBillingSetupFinished returned BILLING_UNAVAILABLE (3)";
            }
        }
    }
    // Older Unity Purchasing versions may lack the expected wrapper.
    auto disconnected=method(cls,"onBillingServiceDisconnected",0);
    if(!disconnected)return "no usable setup callback";
    exc=nullptr;
    invoke(disconnected,listener,nullptr,&exc);
    if(exc){trace();return "onBillingServiceDisconnected threw";}
    return "fallback service disconnected (-1)";
}
