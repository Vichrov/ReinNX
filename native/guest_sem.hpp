#pragma once
#include "futex.hpp"
#include <cerrno>
#include <climits>

namespace guestsem {
struct Sem { uint32_t count; uint32_t reserved[3]; };
static_assert(sizeof(Sem)==16);
inline int error(int n){ errno=n; return -1; }
inline int init(Sem* s,int shared,unsigned value){
    if (!s || value>INT_MAX) return error(22);
    if (shared) return error(95);
    *s={value,{}};
    return 0;
}
inline bool take(Sem* s){
    auto n=__atomic_load_n(&s->count,__ATOMIC_RELAXED);
    while(n && !__atomic_compare_exchange_n(&s->count,&n,n-1,false,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {}
    return n!=0;
}
inline bool addToken(Sem* s){
    uint32_t n=__atomic_load_n(&s->count,__ATOMIC_RELAXED);
    do {
        if(n==INT_MAX)return false;
    } while(!__atomic_compare_exchange_n(&s->count,&n,n+1,false,__ATOMIC_RELEASE,__ATOMIC_RELAXED));
    return true;
}
inline int post(Sem* s){
    if(!addToken(s))return error(75);
    guestfutex::invoke(&s->count,129,1,nullptr,0);
    return 0;
}
inline int wait(Sem* s,const timespec* deadline){
    while(!take(s)){
        long rc=guestfutex::invoke(&s->count,deadline ? (9|128|256) : 128,0,deadline,UINT32_MAX);
        if(rc<0 && rc!=-11)return error(int(-rc));
    }
    return 0;
}
inline int value(Sem* s,int* out){
    if(!s || !out)return error(22);
    *out=int(__atomic_load_n(&s->count,__ATOMIC_RELAXED));
    return 0;
}
}
