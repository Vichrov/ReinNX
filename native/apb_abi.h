#pragma once
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <malloc.h>
#include <time.h>
// This header is shared between the NRO and the AArch64 native harness.
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ApbBlock{void* ptr;size_t n;} ApbBlock;
typedef struct ApbTask {
    uintptr_t x[31],sp,pc,host,flags,pad[3],vec[64];
    void (*random)(void*,size_t);
    void (*log)(const char*,size_t);
    size_t allocated,nb;
    ApbBlock blocks[1536];
    // Private to this serialized Go worker. Keep the assembly prefix unchanged.
    uint64_t wake_count, wake_tag;
    unsigned poll_open, wake_open, watching;
} ApbTask;
void apb_swap(ApbTask*);
void apb_leave(void);
static uint32_t apb_b(int off){return 0x14000000u|((unsigned)(off/4)&0x03ffffffu);}
static int apb_load(FILE* f,uint32_t* h,void* dest,uintptr_t base,ApbTask* a){
    uint8_t* d=(uint8_t*)dest;
    if(h[0]!=0x31425041||h[1]>48*1024*1024||h[2]>=h[3]||h[3]>=h[4]||h[4]>=h[5]||h[5]>=h[1]||
      ((h[1]|h[3]|h[4]|h[5])&4095)||h[6]>500000||h[7]>512||h[1]-h[5]<64*h[7]||
      fread(dest,1,h[5],f)!=h[5])return 0;
    memset(d+h[5],0,h[1]-h[5]);
    for(unsigned i=0;i<h[6];i++){
        uint32_t p;
        if(fread(&p,4,1,f)!=1||p>h[5]-8)return 0;
        uint64_t v;memcpy(&v,d+p,8);if(v>=h[5])return 0;v+=base;memcpy(d+p,&v,8);
    }
    for(unsigned i=0;i<h[7];i++){
        uint32_t p,g=h[5]+i*64;
        if(fread(&p,4,1,f)!=1||p>=h[3]||(p&3)||*(uint32_t*)(d+p)!=0xd4000001)return 0;
        // stp x16,x17,[sp,#-16]! / adr x17,return / ldr x16,task /
        // str x17,[x16,#256] / ldr x17,leave / br x17 / return: ldp / b
        uint32_t stub[]={0xa9bf47f0,0x100000b1,0x580000d0,0xf9008211,0x580000d1,0xd61f0220,0xa8c147f0,apb_b((int)p+4-(int)g-28)};
        uintptr_t info[]={(uintptr_t)a,(uintptr_t)apb_leave};
        memcpy(d+g,stub,sizeof stub);memcpy(d+g+32,info,sizeof info);
        *(uint32_t*)(d+p)=apb_b(g-p);
    }
    return fgetc(f)==EOF&&!ferror(f);
}
static int apb_contains(ApbTask* a,uintptr_t p,size_t n){
    for(size_t i=0;i<a->nb;i++){
        ApbBlock* b=&a->blocks[i];
        if(n<=b->n && p-(uintptr_t)b->ptr<=b->n-n)return 1;
    }return 0;
}
static intptr_t apb_alloc(ApbTask* a,size_t n,size_t align){
    if(!n||a->nb>=1536||n>(240u<<20)-a->allocated)return -12;
    void* v=memalign(align,n);
    if(!v)return -12;
    memset(v,0,n);
    a->blocks[a->nb].ptr=v;a->blocks[a->nb++].n=n;a->allocated+=n;
    return (intptr_t)v;
}
static void apb_close(ApbTask* a){while(a->nb)free(a->blocks[--a->nb].ptr);a->allocated=0;a->watching=a->poll_open=a->wake_open=0;}
static int apb_init(ApbTask* a,uintptr_t pc){
    intptr_t stack=apb_alloc(a,512<<10,4096);if(stack<0)return 0;
    uintptr_t* s=(uintptr_t*)(stack+(508<<10));
    a->sp=(uintptr_t)s;a->pc=pc;
    char* env=(char*)(s+100);
    const char* vars[]={"nx","GOMAXPROCS=1","GODEBUG=asyncpreemptoff=1,madvdontneed=1","GOMEMLIMIT=145MiB","TZ=UTC"};
    *s++=1;
    for(int i=0;i<5;i++){
        if(i==1)*s++=0;
        *s++=(uintptr_t)env;strcpy(env,vars[i]);env+=strlen(env)+1;
    }
    *s++=0;*s++=6;*s++=4096;*s++=25;*s++=(uintptr_t)env;a->random(env,16);*s++=0;*s++=0;
    return 1;
}
// Linux arm64 netpoll subset. All sockets are owned by the outer server.
// The only guest event source is Go's nonblocking timer wake counter.
enum { APB_EP=3, APB_WAKE=4 };
static intptr_t apb_poll(ApbTask* a,uintptr_t* x){
    switch(x[8]){
    case 20: // epoll_create1
        if(x[0]&~0x80000UL)return -22;
        if(a->poll_open)return -24;
        a->poll_open=1;return APB_EP;
    case 19: // eventfd2
        if((x[1]&~0x80800UL)||!(x[1]&0x800))return -22;
        if(a->wake_open)return -24;
        a->wake_open=1;a->wake_count=(uint32_t)x[0];return APB_WAKE;
    case 21: // epoll_ctl
        if(!a->poll_open||x[0]!=APB_EP||!a->wake_open||x[2]!=APB_WAKE)return -9;
        if(x[1]==1 && a->watching)return -17;
        if((x[1]==2||x[1]==3)&&!a->watching)return -2;
        if(x[1]==2){a->watching=0;return 0;}
        if(x[1]!=1&&x[1]!=3)return -22;
        if(!x[3])return -14;
        if(*(uint32_t*)x[3]!=1)return -22;
        memcpy(&a->wake_tag,(void*)(x[3]+8),8);
        a->watching=1;return 0;
    case 22:{ // epoll_pwait, 16-byte ARM64 epoll_event
        if(!a->poll_open||x[0]!=APB_EP)return -9;
        if((int32_t)x[2]<=0||x[4])return -22;
        if(a->watching&&a->wake_count){
            if(!x[1])return -14;
            uint64_t ev[2]={1,a->wake_tag};
            memcpy((void*)x[1],ev,16);return 1;
        }
        int32_t ms=(int32_t)x[3];
        if(!ms)return 0;
        // A single worker cannot signal itself during an infinite wait.
        // Yield in bounded slices and let the scheduler recheck its timers.
        int slice=(ms<0||ms>50)?50:ms;
        struct timespec delay={0,slice*1000000L};
        if(nanosleep(&delay,NULL)||slice!=ms)return -4;
        return 0;
    }
    case 63:case 64:{
        if(!a->wake_open||x[0]!=APB_WAKE)return -9;
        if(x[2]<8)return -22;
        if(!x[1])return -14;
        if(x[8]==63){
            if(!a->wake_count)return -11;
            memcpy((void*)x[1],&a->wake_count,8);
            a->wake_count=0;
        }else{
            uint64_t n;memcpy(&n,(void*)x[1],8);
            if(n==UINT64_MAX)return -22;
            if(n>=UINT64_MAX-a->wake_count)return -11;
            a->wake_count+=n;
        }
        return 8;
    }
    default:return -38;
    }
}
static int apb_run(ApbTask* a){
    uintptr_t* x=a->x;
    for(unsigned steps=0;steps<2000000;steps++){
        apb_swap(a);
        intptr_t r=0;
#ifdef APB_TRACE
        fprintf(stderr,"svc %lu %lx %lx %lx %lx\n",x[8],x[0],x[1],x[2],x[3]);
#endif
        switch(x[8]){
        case 1000:case 1001:case 1003:return (int)x[8];
        case 93:case 94:case 220:return -1;
        case 25:r=(x[0]<=2&&x[1]==1)?0:-9;break;
        case 56:r=-2;break;
        case 19:case 20:case 21:case 22:case 63:r=apb_poll(a,x);break;
        case 64:if(x[0]==APB_WAKE){r=apb_poll(a,x);break;}if(a->log&&x[0]==2)a->log((char*)x[1],x[2]);r=x[2];break;
        case 113:{
            struct timespec ts;
            if(clock_gettime(x[0]?CLOCK_MONOTONIC:CLOCK_REALTIME,&ts))return -2;
            int64_t* out=(int64_t*)x[1];out[0]=ts.tv_sec;out[1]=ts.tv_nsec;break;
        }
        case 123: if(!x[1]){r=-22;break;}memset((void*)x[2],0,x[1]);*(uint8_t*)x[2]=1;r=8;break;
        case 172:case 178:r=1;break;
        case 278:a->random((void*)x[0],x[1]);r=x[1];break;
        case 222:
            if(x[0]&&apb_contains(a,x[0],x[1]))r=x[0];
            else if(x[0]||!(x[3]&32))r=-12;
            else r=apb_alloc(a,x[1],x[1]>=(4u<<20)?(4u<<20):4096);
            break;
        case 215:case 226:case 233:
            if(!apb_contains(a,x[0],x[1]))r=-12;
            else if(x[8]==233 && x[2]==4)memset((void*)x[0],0,x[1]);
            break;
        case 98: if((x[1]&127)==0 && *(uint32_t*)x[0]==x[2])return -3;r=(x[1]&127)==0?-11:0;break;
        case 132:case 134:case 135:case 124:case 99:break; // no OS signals or other threads
        default:r=-38;break;
        }
        x[0]=(uintptr_t)r;
    }return -4;
}
#ifdef __cplusplus
}
#endif
