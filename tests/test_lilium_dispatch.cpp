#include <cassert>
static void compatLogFmt(const char*,...){}
#include "../native/lilium_dispatch.hpp"
static int listener,method,report,calls;
static bool wrong,throws;
static void* resolve(const char* key){
#define API(symbol,fn) if(!strcmp(key,"il2cpp_" #symbol))return (void*)+fn
    API(thread_current,[]()->void*{return &listener;});
    API(gchandle_get_target,[](uint32_t h)->void*{return h==75?&listener:nullptr;});
    API(object_get_class,[](void* obj){return obj;});
    API(class_get_name,[](void*){return wrong?"Other":"AttestListener";});
    API(class_get_method_from_name,[](void* cls,const char* name,int n)->void*{
        assert(cls==&listener && !strcmp(name,"onResult") && n==1);return &method;
    });
    API(method_get_param,[](void* m,uint32_t index)->const void*{assert(!index);return m;});
    API(type_get_type,[](const void* m){assert(m==&method);return 14;});
    API(string_new,[](const char* json)->void*{assert(!strcmp(json,"{}"));return &report;});
    API(runtime_invoke,[](const void* m,void* obj,void** args,void** exc)->void*{
        assert(m==&method && obj==&listener && *args==&report && !*exc);
        ++calls;if(throws)*exc=&report;return nullptr;
    });
    return nullptr;
}
int main(){
    OfflineReport r{75,"{}"};
    assert(strstr(sendOfflineReport(r,resolve),"returned") && calls==1);
    throws=true;
    assert(strstr(sendOfflineReport(r,resolve),"threw") && calls==2);
    wrong=true;
    assert(strstr(sendOfflineReport(r,resolve),"wrong") && calls==2);
    r.handle=42;
    assert(strstr(sendOfflineReport(r,resolve),"wrong") && calls==2);
    assert(strstr(sendOfflineReport(r,[](const char*)->void*{return nullptr;}),"missing"));
}
