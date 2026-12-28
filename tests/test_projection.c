#include <assert.h>
#include <stdio.h>
#include "../native/pad/controller_actions.c"
void nxPadTrace(const char* action,int ok){}

static unsigned tests;
static _Bool derived(void *t,void *base,_Bool iface){
    ++tests;return (((uintptr_t)t>>13)&3)==0;
}
int main(void){
    void *seen[128]={0};
    unsigned hits=0,base=0;
    snap.subclass=derived;project_begin();view_id=1;
    for(unsigned i=0;i<8192;++i){
        void *type=(void*)(uintptr_t)(0x10000+(i%64)*8192);
        unsigned slot=((uintptr_t)type>>6)&127;
        if(seen[slot]!=type){seen[slot]=type;++base;}
        projection.key[i]=project_index(type);
        int yes=accepts_type(i,type,(void*)1);
        assert(yes==((i&3)==0));hits+=yes;
    }
    printf("PASS projection 8192 objects, 64 colliding types: %u -> %u subtype calls, %u matches\n",base,tests,hits);
    assert(tests==64 && hits==2048);
    projection.key[0]=SPILL;
    assert(accepts_type(0,(void*)0x10000,(void*)1) && tests==65);
    return 0;
}
