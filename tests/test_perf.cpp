#include "octo_jobs.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <future>
#include <cstring>
#include <iostream>

using namespace octolocal;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
static const std::string source(620000,'X');
bool localOctoSlice(const std::string&,const std::string& u,std::string& file,uint64_t& off,uint64_t& n){
    file="pack";off=3;n=source.size()+(u=="short");
    return u!="missing";
}
std::string value(const std::string& path){
    std::ifstream in(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(in),{}};
}
static void transactions(){
    const std::string dir="sdmc:/rein-nx/save/octo/";
    fs::create_directories(dir);
    std::ofstream("pack",std::ios::binary)<<"abc"<<source;
    std::ofstream(dir+"stable")<<"prior";
    auto create=[&](std::string url,std::string output){
        auto job=std::make_shared<Job>();job->start(".",url,dir+output);return job;
    };
    auto miss=create("missing","stable");
    assert(!worker.submit(miss) && miss->read().status==404);
    assert(create("ok","../unsafe")->poll().ioError);
    auto aborted=create("ok","stable");
    assert(aborted->poll().written==262144);
    aborted->cancel();
    assert(aborted->poll().complete && !aborted->read().ioError && !strcmp(aborted->read().code,"octo.network.cancel"));
    auto control=create("ok","control");
    while(!control->poll().complete){}
    assert(control->read().status==200 && value(dir+"control")==source);
    auto cancel=create("ok","stable");
    cancel->background=true;
    cancel->cancel();assert(!cancel->reserve());
    unsigned char buf[64];cancel->run(buf,sizeof buf);
    assert(cancel->poll().complete && cancel->poll().error);
    auto late=create("ok","stable");
    assert(late->reserve());late->cancel();assert(!late->cancelled);
    // Force a cancellation immediately before rename and after the last write.
    late->stream.advance(buf,64,[]{return true;});
    while(!late->stream.complete)late->stream.advance(buf,64,[]{return false;});
    assert(late->stream.error && !late->stream.ioError && value(dir+"stable")=="prior");
    fs::create_directory(dir+"folder");
    std::vector<std::shared_ptr<Job>> jobs;
    for(int i=0;i<8;i++){
        auto j=create(i==0?"short":"ok",i==0?"stable":i==1?"folder":std::to_string(i));
        assert(worker.submit(j));jobs.push_back(j);
    }
    const auto deadline=std::chrono::steady_clock::now()+15s;
    for(size_t i=0;i<jobs.size();++i){
        auto j=jobs[i];int prev=0;
        for(;;){
            auto view=j->poll();assert(view.written>=prev && view.written<=view.length);prev=view.written;
            if(view.complete)break;
            assert(std::chrono::steady_clock::now()<deadline);std::this_thread::yield();
        }
        auto done=j->read();
        if(i<2)assert(done.ioError && done.error && value(dir+"stable")=="prior");
        else assert(!done.ioError && !done.error && done.status==200 && done.written==done.length &&
            !std::strcmp(done.md5,control->read().md5) && strlen(done.md5)==32 && value(dir+std::to_string(i))==source);
    }
    auto last=create("ok","last");assert(worker.submit(last));
    worker.stop();assert(last->poll().complete);
    if(last->read().error)assert(!fs::exists(dir+"last"));
    else assert(value(dir+"last")==source);
    auto fallback=create("ok","fallback");assert(!worker.submit(fallback));while(!fallback->poll().complete){}
    assert(value(dir+"fallback")==source);
    for(auto& d:fs::directory_iterator(dir))assert(d.path().string().find(".nxpart-")==std::string::npos);
    std::cout<<"PASS Octo real slices, digest parity, abort, read error, failed rename, shutdown, fallback\n";
}
static void contention(){
    std::recursive_mutex m;
    std::atomic<int> slow{0};std::promise<void> blocked;
    auto lock=[&](bool fast){nxperf::acquire(fast,[&]{return m.try_lock()?0:1;},[&]{
        if(++slow==1)blocked.set_value();
        m.lock();
    });};
    nxperf::player=true;
    lock(true);lock(true);m.unlock();assert(slow==0 && nxperf::local.fast==2);
    int status=0;
    std::thread second([&]{lock(true);assert(status==1);status=2;m.unlock();});
    assert(blocked.get_future().wait_for(5s)==std::future_status::ready);
    status=1;m.unlock();second.join();
    assert(slow==1 && status==2);
    lock(false);assert(slow==2);m.unlock();
    uint64_t ticks[60]={0,1,UINT64_MAX};char line[1024];
    assert(nxperf::series(line,sizeof line,ticks,60));
    assert(std::string(line).find("0,1,ffffffffffffffff,0,")==0);
    assert(!nxperf::series(line,4,ticks,60) && !line[0]);
    using J=nxperf::JournalPolicy;
    assert(J::action(true,false,999*J::ms,800*J::ms,false)==0);
    assert(J::action(true,false,999*J::ms,800*J::ms,true)==1);
    assert(J::action(true,false,2000*J::ms,1500*J::ms,false)==1);
    assert(J::action(true,false,5000*J::ms,0,false)==2 && J::action(true,true,0,0,false)==2);
    std::cout<<"PASS recursive acquisition, forced contention, tick serialization and journal deadlines\n";
}
int main(){contention();transactions();}
