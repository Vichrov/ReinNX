#include "../native/image.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cmath>

#if defined(__aarch64__)
static int testScoped(nxelf::Group& group) {
    const std::vector<std::string> boot{"libprobe_plugin.so", "libguestmath.so"};
    auto call=[&](const char* name) {
        auto fn=reinterpret_cast<int(*)()>(group.global(name));
        return fn ? fn() : -1;
    };
    if(group.link({"libdeferred.so"}) || group.global("deferred_call") || group.createTlsBlock())return 10;
    if(!group.link(boot) || call("check_math")!=0)return 11;
    if(!group.initialize(boot) || !group.initialized("libprobe_base.so"))return 11;
    if(!group.initialize(boot) || call("check_math")!=1 || call("rein_probe")!=42)return 12;
    if(group.global("deferred_value") || group.global("tls_probe") || group.link({"absent.so"}))return 13;
    if(group.link({"libdeferred.so"}) || call("rein_probe")!=42)return 14;
    if(!group.link({"libprovider.so"}) || !group.initialize({"libprovider.so"}))return 15;
    if(!group.link({"libdeferred.so"}) || !group.initialize({"libdeferred.so"}) || call("deferred_call")!=17)return 16;
    void* a=group.createTlsBlock();
    void* b=group.createTlsBlock();
    if(!a || !b || !group.link({"libprobe_tls.so"}) || !group.initialize({"libprobe_tls.so"}))return 17;
    void* tls=group.global("tls_probe");
    bool ok=tls && nxCallGuestTls(a,tls)==6 && nxCallGuestTls(a,tls)==7 && nxCallGuestTls(b,tls)==6;
    free(a);free(b);
    if(!ok)return 18;
    puts("Scoped startup, math imports, optional failure/retry, once-only constructors and late TLS: PASS");
    return 0;
}
#endif

int main(int argc,char** argv){
    if(argc<3)return 2;
    nxelf::Group group([](const std::string& line){puts(line.c_str());},[](const std::string& name)->void*{
        if(name=="isgraph")return (void*)&::isgraph;
        if(name=="nearbyintf")return (void*)&::nearbyintf;
        return nullptr;
    });
    for(int i=2;i<argc;i++)if(!group.add(argv[i]))return 3;
#if defined(__aarch64__)
    if(!strcmp(argv[1],"scoped"))return testScoped(group);
#endif
    if(!group.link())return 4;
    if(!strcmp(argv[1],"link"))return 0;
#if defined(__aarch64__)
    if(!group.initialize())return 5;
    if(!strcmp(argv[1],"tls")){
        auto entry=group.global("tls_probe");void* a=group.createTlsBlock();void* b=group.createTlsBlock();
        if(!entry||!a||!b)return 6;
        int first=nxCallGuestTls(a,entry),second=nxCallGuestTls(a,entry),third=nxCallGuestTls(b,entry);
        free(a);free(b);printf("TLS isolation: %d %d %d (expected 6 7 6)\n",first,second,third);
        return (first==6&&second==7&&third==6)?0:7;
    }
    auto entry=(int(*)())group.global("rein_probe");if(!entry)return 6;
    int actual=entry();printf("ARM64 rein_probe returned %d (expected 42)\n",actual);return actual==42?0:7;
#else
    return 8;
#endif
}
