#include <cassert>
static void compatLogFmt(const char*,...){}
#include "../native/billing_dispatch.hpp"
static int listener,wrapper,ctor,fn,token,result,fallback,done,failed;
static bool wrong,throws,noCtor;
extern "C" void* nxBillingResult(){return &token;}
static void* resolve(const char* key){
#define API(symbol,fn) if(!strcmp(key,"il2cpp_" #symbol))return (void*)+fn
    API(thread_current,[]()->void*{return &listener;});
    API(gchandle_get_target,[](uint32_t h)->void*{return h==75?&listener:nullptr;});
    API(object_get_class,[](void* obj){return obj;});
    API(class_get_name,[](void* c){return c==&wrapper?"AndroidJavaObject":wrong?"Other":"BillingClientStateListener";});
    API(class_get_method_from_name,[](void* c,const char* name,int n)->void*{
        assert(c==&listener);
        if(n==1 && !strcmp(name,"onBillingSetupFinished"))return &fn;
        assert(!n && !strcmp(name,"onBillingServiceDisconnected"));return &fallback;
    });
    API(method_get_param,[](void* m,uint32_t index)->const void*{assert(!index);return m;});
    API(class_from_type,[](const void* t)->void*{assert(t==&fn);return &wrapper;});
    API(class_get_methods,[](void* c,void** it)->void*{assert(c==&wrapper);if(*it||noCtor)return nullptr;return *it=&ctor;});
    API(method_get_name,[](void*){return ".ctor";});
    API(method_get_param_count,[](void*){return 1u;});
    API(type_get_type,[](const void* m){assert(m==&ctor);return 24;});
    API(object_new,[](void* c)->void*{assert(c==&wrapper);return &result;});
    API(runtime_invoke,[](const void* m,void* obj,void** args,void** exc)->void*{
        assert(!*exc);
        if(m==&ctor){assert(obj==&result && *(void**)*args==&token);result=1;}
        else if(m==&fallback){assert(!args && obj==&listener);++failed;}
        else{assert(m==&fn && obj==&listener && *args==&result && result);++done;if(throws)*exc=&result;}
        return nullptr;
    });
    return nullptr;
}
int main(){
    assert(strstr(sendBillingFailure(75,resolve),"UNAVAILABLE") && done==1);
    wrong=true;assert(strstr(sendBillingFailure(75,resolve),"wrong") && done==1);
    wrong=false;throws=true;assert(strstr(sendBillingFailure(75,resolve),"threw") && done==2 && !failed);
    noCtor=true;assert(strstr(sendBillingFailure(75,resolve),"disconnected") && failed==1 && done==2);
}
