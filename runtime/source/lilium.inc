// Adapt Bunker's no-play-services failure to the Global APK's Lilium e/f
// report. Never forward a nonce or an API key and never claim attestation.
static Mutex reportMutex;
static OfflineReport reports[4];
static unsigned firstReport,reportCount;
extern "C" bool nxPollLilium(OfflineReport* out){
    mutexLock(&reportMutex);
    bool ready=reportCount!=0;
    if(ready){
        *out=reports[firstReport];
        reports[firstReport]={};
        firstReport=(firstReport+1)%4;
        --reportCount;
    }
    mutexUnlock(&reportMutex);
    return ready;
}
static bool isAttest(const MethodEntry* e){
    return e && e->owner==&liliumClass && !e->stat && !strcmp(e->name,"attest") &&
        (!strcmp(e->sig,attestSig) || !strcmp(e->sig,attestObfuscated));
}
static void queueAttest(jobject recv,const char* user,jobject callback){
    auto* proxy=jget(callback);
    if(objectType(recv)!=&liliumClass || !proxy || proxy->cls!=JCls::AttestProxy ||
       !proxy->proxyHandle || uint64_t(proxy->proxyHandle)>UINT32_MAX){
        compatLog("LILIUM invalid receiver, listener or GC handle");return;
    }
    std::string id;
    if(user)for(size_t i=0;user[i];++i){
        unsigned char c=user[i];
        if(i>=192 || c>=127){compatLog("LILIUM unexpected user ID format");return;}
        if(c<32 || c=='"' || c=='\\'){
            char buf[7];snprintf(buf,sizeof buf,"\\u%04x",unsigned(c));id+=buf;
        }else id+=char(c);
    }
    OfflineReport r{uint32_t(proxy->proxyHandle),{}};
    int n=snprintf(r.json,sizeof r.json,
        R"({"package_name":"%s","user_id":"%s","ver":"2.8.2","atn":null,"atn_error":"ATTEST_UNEXPECTED_ERROR"})",
        packageName().c_str(),id.c_str());
    if(n<0 || size_t(n)>=sizeof r.json){compatLog("LILIUM report overflow");return;}
    mutexLock(&reportMutex);
    bool ok=reportCount<4;
    if(ok){reports[(firstReport+reportCount)%4]=r;++reportCount;}
    mutexUnlock(&reportMutex);
    compatLog(ok?"LILIUM queued offline failure":"LILIUM report queue full");
}
