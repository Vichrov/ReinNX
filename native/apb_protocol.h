#pragma once
#include "apb_abi.h"
typedef struct ApbServer {
    ApbTask vm;
    FILE* master;
    const void* initial;
    size_t size;
    void* opaque;
    int (*commit)(void*,const void*,size_t);
} ApbServer;
static int apb_request(ApbServer* s,const char* path,const void* body,size_t n){
    ApbTask* a=&s->vm;
    uintptr_t* x=a->x;
    size_t k=strlen(path)+1;
    if(x[8]!=1000||k>x[1]||n>x[1]-k)return 8;
    memcpy((void*)x[0],path,k);
    if(n)memcpy((void*)(x[0]+k),body,n);
    x[0]=k+n;
    for(;;){
        int gate=apb_run(a);
        if(gate==1000){
            if(x[2]>16||x[5]>8192||x[4]<x[5]||x[4]-x[5]>(8<<20)||(!x[3]&&x[4]))return -5;
            return (int)x[2];
        }
        if(gate==1001){
            x[0]=s->commit(s->opaque,(void*)x[0],x[1])?0:(uintptr_t)-5;
        }else if(gate==1003){
            void* p=(void*)x[0];size_t len=x[1],off=x[2];
            if(x[3]==1){
                if(!s->initial||off>s->size||len>s->size-off){x[0]=(uintptr_t)-5;continue;}
                memcpy(p,(const char*)s->initial+off,len);x[0]=len;
            }else if(x[3]==0&&off<=0x7fffffff&&len<=64u<<20&&!fseek(s->master,(long)off,SEEK_SET)){
                x[0]=fread(p,1,len,s->master);
            }else x[0]=(uintptr_t)-5;
        }else return gate<0?gate:-6;
    }
}
static int apb_open(ApbServer* s,uint64_t id,const void* initial,size_t n,int snapshot){
    if(fseek(s->master,0,SEEK_END))return -7;
    long ms=ftell(s->master);if(ms<=0||ms>64*1024*1024)return -8;
    uint64_t body[]={id,(uint64_t)ms,n,(uint64_t)snapshot};
    s->initial=initial;s->size=n;
    int rc=apb_request(s,"@open",body,25);
    s->initial=NULL;s->size=0;return rc;
}
