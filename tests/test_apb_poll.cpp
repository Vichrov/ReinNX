#include "apb_abi.h"
#include <assert.h>
#include <chrono>
int main(){
    ApbTask vm{};
    auto call=[&](uintptr_t nr,uintptr_t a,uintptr_t b=0,uintptr_t c=0,uintptr_t d=0){
        uintptr_t args[]={a,b,c,d,0,0,0,0,nr};
        return apb_poll(&vm,args);
    };
    uint64_t event[2]={1,0xdeadbeef12345678ULL}, out[2]={}, n=1;
    auto p=(uintptr_t)&n,q=(uintptr_t)out;
    assert(call(20,0x80000)==3);
    assert(call(19,0,0x80800)==4);
    assert(call(21,3,1,4,(uintptr_t)event)==0);
    assert(call(21,3,1,4,(uintptr_t)event)==-17);
    assert(call(63,4,p,8)==-11);
    assert(call(22,3,q,1,0)==0);
    assert(call(64,4,p,8)==8 && call(64,4,p,8)==8);
    assert(call(22,3,q,1,-1)==1 && out[0]==1 && out[1]==event[1]);
    assert(call(22,3,q,1,0)==1);
    assert(call(63,4,p,8)==8 && n==2);
    auto start=std::chrono::steady_clock::now();
    assert(call(22,3,q,1,2)==0);
    assert(std::chrono::steady_clock::now()-start>=std::chrono::milliseconds(2));
    assert(call(21,3,2,4)==0);
    assert(call(64,4,p,8)==8 && call(22,3,q,1,0)==0);
    assert(call(21,3,1,5,(uintptr_t)event)==-9);
    apb_close(&vm);
    assert(call(22,3,q,1,0)==-9);
    puts("APB timer wake tests passed");
}
