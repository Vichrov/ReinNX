#pragma once
#include "octo_transfer.hpp"
#include "frame_cost.hpp"
#include <atomic>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <array>

namespace octolocal {
// Only the owner of the stream touches stdio, digest or temp files.
// Nothing on the worker holds a JNI handle or enters Unity.
struct Job {
    Result stream;
    Progress progress;
    std::mutex guard;
    bool cancelled=false,committing=false,background=false;
    std::atomic<bool> reported{false};
    void start(const std::string& root,const std::string& url,const std::string& path){
        stream.start(root,url,path);
        progress=stream;
    }
    Progress read(){
        std::lock_guard<std::mutex> lock(guard);
        return progress;
    }
    Progress poll(){
        std::lock_guard<std::mutex> lock(guard);
        if(!background && !progress.complete){stream.step();progress=stream;}
        return progress;
    }
    void cancel(){
        std::lock_guard<std::mutex> lock(guard);
        if(committing || progress.complete)return;
        cancelled=true;
        if(!background){stream.fail(0,"Connection is aborted by user",false);progress=stream;}
    }
    // A cancellation that wins this race always preserves the old file.
    bool reserve(){
        std::lock_guard<std::mutex> lock(guard);
        if(cancelled)return false;
        committing=true;
        return true;
    }
    void run(unsigned char* scratch,size_t capacity){
        while(!stream.complete){
            bool abort;
            {
                std::lock_guard<std::mutex> lock(guard);
                abort=cancelled;
            }
            if(abort)stream.fail(0,"Connection is aborted by user",false);
            else stream.advance(scratch,capacity,[this]{return reserve();});
            std::lock_guard<std::mutex> lock(guard);
            progress=stream;
        }
    }
};

class Worker {
    using Handle=std::shared_ptr<Job>;
    std::array<Handle,16> ring{};
    Handle active;
    unsigned first=0,count=0;
    bool stopping=false;
    std::mutex mutex;
    std::condition_variable ready;
    std::thread thread;
    alignas(64) unsigned char buffer[262144];
    void loop(){
        for(;;){
            Handle job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                ready.wait(lock,[this]{return stopping || count;});
                if(!count)return;
                job=std::move(ring[first]);first=(first+1)%ring.size();--count;
                active=job;
            }
            job->run(buffer,sizeof buffer);
            std::lock_guard<std::mutex> lock(mutex);
            active.reset();
        }
    }
public:
    // Called before publishing the jobject. On failure retain poll-based IO.
    bool submit(const Handle& job){
        std::lock_guard<std::mutex> lock(mutex);
        if(stopping || count==ring.size() || job->background || job->progress.complete)return false;
        if(!thread.joinable()){
            try{thread=std::thread(&Worker::loop,this);}
            catch(...){return false;}
        }
        job->background=true;
        ring[(first+count)%ring.size()]=job;
        ++count;ready.notify_one();return true;
    }
    void stop(){
        {
            std::lock_guard<std::mutex> lock(mutex);
            if(stopping)return;
            stopping=true;
            if(active)active->cancel();
            for(auto& job:ring)if(job)job->cancel();
        }
        ready.notify_one();
        if(thread.joinable())thread.join();
    }
    ~Worker(){stop();}
};
inline Worker worker;
}
