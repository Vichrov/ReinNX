#pragma once
#include "lilium.hpp"
#include <cstring>
// Unity AndroidJNIHelper.CreateJavaProxy supplies a GCHandle, not an object
// pointer. Unity retains the handle for the lifetime of the Java proxy.
template<typename Resolver>
const char* sendOfflineReport(const OfflineReport& report,Resolver resolve){
    auto attached=(void*(*)())resolve("il2cpp_thread_current");
    auto target=(void*(*)(uint32_t))resolve("il2cpp_gchandle_get_target");
    auto klass=(void*(*)(void*))resolve("il2cpp_object_get_class");
    auto name=(const char*(*)(void*))resolve("il2cpp_class_get_name");
    auto method=(void*(*)(void*,const char*,int))resolve("il2cpp_class_get_method_from_name");
    auto param=(const void*(*)(void*,uint32_t))resolve("il2cpp_method_get_param");
    auto type=(int(*)(const void*))resolve("il2cpp_type_get_type");
    auto stringNew=(void*(*)(const char*))resolve("il2cpp_string_new");
    auto invoke=(void*(*)(const void*,void*,void**,void**))resolve("il2cpp_runtime_invoke");
    if(!attached||!target||!klass||!name||!method||!param||!type||!stringNew||!invoke)
        return "missing IL2CPP exports";
    if(!attached())return "thread detached";
    void* listener=target(report.handle);
    auto cls=listener?klass(listener):nullptr;
    auto label=cls?name(cls):nullptr;
    if(!label||strcmp(label,"AttestListener"))return "wrong listener";
    auto fn=method(cls,"onResult",1);
    auto arg=fn?param(fn,0):nullptr;
    if(!arg||type(arg)!=14)return "missing onResult(string)";
    void* args[]={stringNew(report.json)};
    if(!args[0])return "string allocation failed";
    void* exception=nullptr;
    invoke(fn,listener,args,&exception);
    if(exception){
        auto format=(void(*)(void*,char*,int))resolve("il2cpp_format_stack_trace");
        if(format){
            char trace[1024]={};
            format(exception,trace,sizeof(trace)-1);
            compatLogFmt("LILIUM managed stack %.1023s",trace);
        }
        return "onResult threw";
    }
    return "onResult returned (ATTEST_UNEXPECTED_ERROR)";
}
