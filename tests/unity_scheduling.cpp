#include "../native/unity_scheduling.hpp"
#include <cassert>
#include <cstdio>

namespace {
int interval=3,normal=30,count=0;
bool fails=false;
void read(void* f,void* out){*static_cast<int*>(out)=*static_cast<int*>(f);}
void* invoke(const void* m,void* self,void** args,void** error){
    assert(m==&count && !self && args && *static_cast<int*>(args[0])==1);
    ++count;
    if(fails)*error=&count;
    else interval=*static_cast<int*>(args[0]);
    return nullptr;
}
}
int main(){
    using namespace playerperf;
    assert(frameWaitNs(30,5000000+24000000)==4333333);
    assert(frameWaitNs(30,12000000+24000000)==0);
    assert(frameWaitNs(30,33333333)==0 && frameWaitNs(0,0)==0);
    assert(frameWaitNs(60,7000000)==9666666 && frameWaitNs(30,5000000000ull)==0);
    Phase input;input.add(1000000);input.add(3000000);
    assert(input.meanMs(2)==2.0 && input.maxMs()==3.0);
    using Action=RenderInterval::Action;
    RenderInterval p;
    assert(!p.bind([](const char*)->void*{return nullptr;}));
    p={read,invoke,&interval,&normal,&count,false};
    int out;
    assert(p.sample(30,30,false,out)==Action::unchanged && out==3);
    assert(p.sample(60,30,true,out)==Action::unchanged);
    assert(p.sample(30,10,true,out)==Action::unchanged);
    normal=20;
    assert(p.sample(30,30,true,out)==Action::unchanged);
    normal=30;
    assert(p.sample(30,30,true,out)==Action::repaired && out==1 && count==1);
    assert(p.sample(30,30,true,out)==Action::unchanged && count==1);
    interval=3;fails=true;
    assert(p.sample(30,30,true,out)==Action::failed && out==3 && count==2);
    assert(p.sample(30,30,true,out)==Action::unchanged && count==2);
    SceneWatch w;
    int ids[]={12,42};bool loaded[]={true,false};int events=0;
    auto emit=[&](const char* name,int id,std::uint64_t duration){
        assert(id==42);
        const char* expected[]={"pending","loaded","pending","removed"};
        assert(events<4 && !std::strcmp(name,expected[events]));
        assert(duration==((events==1)?20u:(events==3)?10u:0u));
        ++events;
    };
    w.observe(ids,loaded,2,10,emit);
    w.observe(ids,loaded,2,15,emit);
    w.observe(ids,loaded,17,28,emit);
    loaded[1]=true;
    w.observe(ids,loaded,2,30,emit);
    loaded[1]=false;
    w.observe(ids,loaded,2,40,emit);
    w.observe(ids,loaded,1,50,emit);
    assert(events==4 && !w.used);
    MethodCache cache;
    assert(!cache.contains(nullptr));
    int entries[512]{};
    const void* first=&entries[0];
    const void* second=nullptr;
    for(unsigned i=1;i<512;++i)
        if(cache.bucket(first)==cache.bucket(&entries[i])){second=&entries[i];break;}
    assert(second);
    cache.insert(first);cache.insert(second);
    assert(cache.contains(first)&&cache.contains(second));
    DisplacedCache extra;
    unsigned match=0;
    const void* third=nullptr;
    for(unsigned i=0;i<512;++i){
        const void* x=reinterpret_cast<const void*>(uintptr_t(0x70000000u+i*8));
        if(cache.bucket(first)!=cache.bucket(x))continue;
        if(++match==1){third=x;extra.remember(x,false);}
        else if(match<4)extra.remember(x,false);
    }
    assert(match>=3 && !extra.known(third,true) && extra.known(third,false));
    assert(!extra.known(nullptr,false));
    MethodCache mixed;
    const void* methods[192];
    for(unsigned i=0;i<192;++i)methods[i]=reinterpret_cast<const void*>(uintptr_t(0x70000000u+i*64));
    unsigned hits=0;
    for(unsigned n=0;n<20;++n)for(auto& method:methods){
        if(mixed.contains(method))++hits;
        else mixed.insert(method);
    }
    assert(hits>3000);
    std::printf("Mixed metadata lookups: %u hits / 3840\n",hits);
    std::puts("Unity scheduling, scene sampling and metadata cache passed");
}
