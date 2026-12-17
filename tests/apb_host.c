#include "apb_abi.h"
#include <sys/random.h>
#include <sys/mman.h>
static void randomBytes(void* p,size_t n){if(getrandom(p,n,0)!=(long)n)abort();}
static void logger(const char* p,size_t n){fwrite(p,1,n,stderr);}
int main(int argc,char** argv){
    static ApbTask a;
    a.log=logger;a.random=randomBytes;
    FILE* f=fopen(argv[1],"rb");unsigned h[8];
    if(!f||fread(h,4,8,f)!=8)return 1;
    void* d=mmap(NULL,h[1],7,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(d==MAP_FAILED||!apb_load(f,h,d,(uintptr_t)d,&a)||!apb_init(&a,(uintptr_t)d+h[2]))return 2;
    int r=apb_run(&a);fprintf(stderr,"boot=%d gate=%lu bytes=%zu\n",r,a.x[8],a.allocated);
    apb_close(&a);return r==1000?0:3;
}
