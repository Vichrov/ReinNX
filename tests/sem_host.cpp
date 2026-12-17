#include "guest_sem.hpp"
#include <cassert>
#include <chrono>
#include <thread>
#include <cstdio>

int main(){
    using namespace std::chrono;
    guestsem::Sem s{};
    assert(guestsem::init(&s,0,1)==0);
    timespec expired{};
    assert(guestsem::wait(&s,&expired)==0);
    assert(guestsem::wait(&s,&expired)==-1 && errno==110);
    auto future=system_clock::now()+milliseconds(40);
    auto ns=duration_cast<nanoseconds>(future.time_since_epoch()).count();
    timespec deadline{ns/1000000000,ns%1000000000};
    assert(guestsem::wait(&s,&deadline)==-1 && errno==110);
    assert(system_clock::now()>=future);
    std::thread a([&]{assert(guestsem::wait(&s,nullptr)==0);});
    std::thread b([&]{assert(guestsem::wait(&s,nullptr)==0);});
    assert(guestsem::post(&s)==0 && guestsem::post(&s)==0);
    a.join();b.join();
    int n=-1;assert(guestsem::value(&s,&n)==0 && n==0);
    assert(guestsem::init(&s,0,INT_MAX)==0 && guestsem::post(&s)==-1 && errno==75);
    puts("PASS semaphore timeout, fast path, two consumers, count and overflow");
}
