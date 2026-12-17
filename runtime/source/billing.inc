// No Play service on Horizon. Complete setup on the Unity thread, never
// while the caller is still building its Java proxy or holding a store lock.
static Mutex billLock;
static std::atomic<bool> billQueued{false};
static std::vector<JavaObj*> billQueue;
static jobject makeBuilder(jobject activity){
    if(activity!=nxActivityObject())return nullptr;
    compatLog("BILLING newBuilder offline");
    return jmake(JCls::BillingBuilder);
}
static jobject builderCall(jobject recv,const char* method,va_list args){
    auto b=jget(recv);
    if(!b || b->cls!=JCls::BillingBuilder)return nullptr;
    if(!strcmp(method,"setListener")){
        auto updates=jget(va_arg(args,jobject));
        if(!updates || updates->cls!=JCls::BillingUpdates)return nullptr;
        b->updates=updates;
        return recv;
    }
    if(!strcmp(method,"enablePendingPurchases")){b->pendingEnabled=true;return recv;}
    if(strcmp(method,"build") || !b->updates || !b->pendingEnabled)return nullptr;
    auto client=jmake(JCls::BillingClient);
    jget(client)->updates=b->updates;
    return client;
}
static void billingConnection(jobject recv,jobject listener,bool start){
    auto c=jget(recv);
    if(!c || c->cls!=JCls::BillingClient)return;
    auto s=start?jget(listener):nullptr;
    if(start && (!s || s->cls!=JCls::BillingState || !s->proxyHandle))return;
    mutexLock(&billLock);
    if(!start){
        c->connection=3; // CLOSED
        for(auto it=billQueue.begin();it!=billQueue.end();){
            if(*it==c)it=billQueue.erase(it);else ++it;
        }
    }else if(c->connection==0){
        c->connection=1;
        c->proxyHandle=s->proxyHandle;
        billQueue.push_back(c);
        billQueued.store(true);
    }
    mutexUnlock(&billLock);
    compatLog(start?"BILLING startConnection":"BILLING endConnection");
}
