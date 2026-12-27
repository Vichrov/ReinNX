#pragma once
#include <stdint.h>
#include <string.h>
// One attached Unity thread, one domain. Names are copied, not borrowed.
// A null lookup can succeed later during startup and must never be retained.
typedef struct {
    void *klass,*meta;
    int arity;
    char name[48];
} NxPadMeta;
static inline NxPadMeta *pad_slot(NxPadMeta *slots,void *k,const char *s,int arity){
    uintptr_t h=(uintptr_t)k>>4;
    for(const unsigned char *p=(const unsigned char*)s; *p; ++p)h=(h^*p)*16777619u;
    return &slots[(h^(uintptr_t)arity)&255];
}
static inline void *pad_hit(const NxPadMeta *s,void *k,const char *name,int arity){
    return s->klass==k && s->meta && s->arity==arity && !strcmp(s->name,name)?s->meta:NULL;
}
static inline void pad_store(NxPadMeta *s,void *k,const char *name,int arity,void *meta){
    if(!meta)return;
    size_t n=strlen(name);
    if(n>=sizeof(s->name))return;
    s->klass=k;s->meta=meta;s->arity=arity;memcpy(s->name,name,n+1);
}
