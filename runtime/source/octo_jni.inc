static jobject octoStart(const char* url,const char* dest,jobject callback){
    if(callback || !url || !dest){compatLog("OCTO JNI unsupported callback or null path");return nullptr;}
    auto task=jmake(JCls::OctoTask), result=jmake(JCls::OctoResult);
    auto* t=jget(task);auto* r=jget(result);
    t->octoResult=result;
    r->transfer=std::make_shared<octolocal::Job>();
    auto path=guestfs::path(dest);
    std::string endpoint(url);endpoint.resize(std::min(endpoint.size(),endpoint.find_first_of("?#")));
    auto& job=*r->transfer;
    job.start(std::string(gamePath())+"/server",endpoint,path);
    if(!nxperf::comparison)octolocal::worker.submit(r->transfer);
    auto x=job.read();
    static std::atomic<unsigned> calls{};
    unsigned n=++calls;
    if(n<=12 || !(n%128) || x.error)
        compatLogFmt("OCTO JNI #%u %.150s -> %.150s bytes=%d state=%s errno=%d async=%d",n,endpoint.c_str(),path.c_str(),x.length,x.error?x.error:"opened",x.error?errno:0,int(job.background));
    return task;
}
static void octoAbort(jobject recv){
    auto* t=jget(recv);auto* r=t?jget(t->octoResult):nullptr;
    if(r && r->transfer)r->transfer->cancel();
}
static bool octoComplete(octolocal::Job& job){
    auto x=job.poll();
    if(x.complete && !job.reported.exchange(true)){
            static std::atomic<unsigned> done{};
            unsigned n=++done;
            if(n<=12 || !(n%128) || x.error)
                compatLogFmt("OCTO JNI finish #%u bytes=%d/%d status=%d md5=%s error=%s",n,x.written,x.length,x.status,x.md5,x.error?x.error:"none");
    }
    return x.complete;
}
