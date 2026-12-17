static jobject octoStart(const char* url,const char* dest,jobject callback){
    if(callback || !url || !dest){compatLog("OCTO JNI unsupported callback or null path");return nullptr;}
    auto task=jmake(JCls::OctoTask), result=jmake(JCls::OctoResult);
    auto* t=jget(task);auto* r=jget(result);
    t->octoResult=result;
    r->transfer=std::make_unique<octolocal::Result>();
    auto path=guestfs::path(dest);
    std::string endpoint(url);endpoint.resize(std::min(endpoint.size(),endpoint.find_first_of("?#")));
    auto& x=*r->transfer;
    x.start(std::string(gamePath())+"/server",endpoint,path);
    static std::atomic<unsigned> calls{};
    unsigned n=++calls;
    if(n<=12 || !(n%128) || x.error)
        compatLogFmt("OCTO JNI #%u %.150s -> %.150s bytes=%d state=%s errno=%d",n,endpoint.c_str(),path.c_str(),x.length,x.error?x.error:"opened",x.error?errno:0);
    return task;
}
static void octoAbort(jobject recv){
    auto* t=jget(recv);auto* r=t?jget(t->octoResult):nullptr;
    if(r && r->transfer)r->transfer->fail(0,"Connection is aborted by user",false);
}
static bool octoComplete(octolocal::Result& x){
    if(!x.complete){
        x.step();
        if(x.complete){
            static std::atomic<unsigned> done{};
            unsigned n=++done;
            if(n<=12 || !(n%128) || x.error)
                compatLogFmt("OCTO JNI finish #%u bytes=%d/%d status=%d md5=%s error=%s",n,x.written,x.length,x.status,x.md5,x.error?x.error:"none");
        }
    }
    return x.complete;
}
