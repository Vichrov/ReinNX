#include "guest_sem.hpp"
#include <cassert>
#include <thread>
#include <atomic>
#include <chrono>
int main(){
    using namespace guestsem;
    Sem input{}, output{};
    assert(!init(&input,0,0)&&!init(&output,0,0));
    std::atomic<int> sequence{0};
    auto wait=[](Sem* s){
        timespec t{};assert(!guestfutex::readClock(0,&t));t.tv_sec+=3;
        assert(!guestsem::wait(s,&t));
    };
    std::thread worker([&]{
        for(int i=1;i<=20000;++i){
            wait(&input);assert(sequence==i);assert(!post(&output));
        }
    });
    for(int i=1;i<=20000;++i){
        sequence=i;assert(!post(&input));wait(&output);
    }
    worker.join();
    timespec expired{1,0};
    assert(guestsem::wait(&output,&expired)==-1 && errno==110);
    assert(!post(&output)); assert(!guestsem::wait(&output,&expired));
    uint32_t first=0,second=0;
    assert(guestfutex::requeue(&first,4,1,&second,0,1)==-11);
    std::thread sleeper([&]{
        timespec limit{3,0};
        assert(!guestfutex::invoke(&first,128,0,&limit,0));
    });
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(guestfutex::requeue(&first,4,0,&second,0,1)!=1){
        assert(std::chrono::steady_clock::now()<deadline);std::this_thread::yield();
    }
    assert(guestfutex::invoke(&second,129,1,nullptr,0)==1);
    sleeper.join();
}
