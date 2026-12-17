#include "../native/guest_keys.hpp"
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>
namespace {
int key; thread_local int invocations;
void rearm(void* p){++invocations;assert(guestkeys::get(key)==nullptr);assert(!guestkeys::set(key,p));}
}
int main(){
    std::array<int,guestkeys::count> all{};
    for(auto& k:all)assert(!guestkeys::create(&k,nullptr));
    int extra=-7;assert(guestkeys::used()==all.size() && guestkeys::create(&extra,nullptr)==11 && extra==-7);
    for(auto k:all)assert(!guestkeys::remove(k));
    assert(!guestkeys::create(&key,rearm));int original=key,mainValue=89;assert(!guestkeys::set(key,&mainValue));
    std::atomic<int> stage{0};
    std::thread worker([&]{int v=17;assert(!guestkeys::get(original));assert(!guestkeys::set(original,&v));
        stage.store(1);while(stage.load()!=2)std::this_thread::yield();
        assert(!guestkeys::get(original) && guestkeys::set(original,&v)==22 && !guestkeys::get(key));
        assert(!guestkeys::set(key,&v));guestkeys::finishThread();assert(invocations==4 && !guestkeys::get(key));});
    while(stage.load()!=1)std::this_thread::yield();
    assert(guestkeys::get(original)==&mainValue && !guestkeys::remove(original));
    assert(!guestkeys::create(&key,rearm) && original!=key && !guestkeys::get(key));stage.store(2);worker.join();
    assert(!guestkeys::remove(key) && invocations==0);
    std::vector<std::thread> contenders;
    for(int i=0;i<8;i++)contenders.emplace_back([]{for(int j=0;j<1000;j++){
        int k=-1;assert(!guestkeys::create(&k,nullptr));assert(!guestkeys::set(k,&k));
        assert(guestkeys::get(k)==&k);assert(!guestkeys::remove(k));}});
    for(auto& t:contenders)t.join();assert(guestkeys::used()==0);
    puts("PASS 128 guest keys; limit, stale generations, thread isolation, four destructor passes and concurrent reuse");
}
