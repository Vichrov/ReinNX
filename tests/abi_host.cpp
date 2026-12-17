#include "../native/net_abi.hpp"
#include "../native/vm_abi.hpp"
#include "../native/thread_once.hpp"
#include <arpa/inet.h>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <sys/socket.h>
#include <thread>
#include <vector>
#include <atomic>
#include <unistd.h>
struct Info{int flags,af,type,proto;uint32_t len,pad;char* canon;void* addr;Info* next;};
int main(){
    static int outer=0,inner=0,count=0;
    std::atomic<int> waiting{0};
    std::vector<std::thread> threads;
    for(int i=0;i<8;i++)threads.emplace_back([&]{
        ++waiting;
        while(waiting<8)std::this_thread::yield();
        nxGuestOnce(&outer,[]{nxGuestOnce(&inner,[]{++count;});++count;});
        assert(count==2);
    });
    for(auto& thread:threads)thread.join();
    int retry=0;
    try {nxGuestOnce(&retry,[]{throw 5;});assert(false);} catch(int n){assert(n==5);}
    nxGuestOnce(&retry,[]{++count;});
    assert(count==3 && outer==2 && inner==2 && retry==2);
    puts("PASS nested, concurrent and retried Bionic pthread_once");
    FILE* file=tmpfile();assert(file);char buf[4096]{};fwrite(buf,1,sizeof(buf),file);fputs("METADATA",file);fflush(file);
    auto p=(char*)nxMmap(nullptr,32,1,2,fileno(file),4096);assert(p!=(void*)-1 && !memcmp(p,"METADATA",8) && p[9]==0);
    assert(nxMprotect(p,32,3)==0);p[0]='X';rewind(file);fseek(file,4096,SEEK_SET);assert(fgetc(file)=='M');
    assert(nxMunmap(p,32)==0 && nxMunmap(p,32)<0);
    int alias=nxDup(fileno(file));
    assert(alias>=0 && alias!=fileno(file));
    assert(lseek(alias,4096,SEEK_SET)==4096 && lseek(fileno(file),0,SEEK_CUR)==4096);
    fclose(file);
    char first=0;
    assert(read(alias,&first,1)==1 && first=='M');
    p=(char*)nxMmap(nullptr,32,1,1,alias,4096);
    assert(p!=(void*)-1 && !memcmp(p,"METADATA",8));
    close(alias);
    assert(!memcmp(p,"METADATA",8) && !nxMunmap(p,32));
    assert(nxDup(-1)==-1 && errno==EBADF);
    puts("PASS dup shares offset; read-only mapping survives closing both descriptors");
    p=(char*)nxMmap(nullptr,8192,0,0x22,-1,0);assert(p!=(void*)-1);
    assert(nxMprotect(p+4096,4096,3)==0);p[4096]=42;assert(nxMprotect(p+8192,4096,1)<0);
    assert(nxMunmap(p,8192)==0);
    p=(char*)nxMmap(nullptr,12288,3,0x22,-1,0); assert(p!=(void*)-1);
    memset(p,42,12288);
    assert(nxMmap(p+8192,8192,0,0x32,-1,0)==(void*)-1 && p[8192]==42);
    assert(nxMmap(p+4096,4096,0,0x32,-1,0)==p+4096);
    assert(!nxMprotect(p+4096,4096,3));
    for (size_t i=0;i<12288;++i) assert(p[i]==(i>=4096 && i<8192 ? 0 : 42));
    assert(!nxMunmap(p,12288));
    puts("PASS IL2CPP fixed page discard, exact address, zero-fill, adjacent data and bounds");
    const size_t reserve=0x1ffff000, alignment=1u<<28;
    auto region=(char*)nxMmap(nullptr,reserve,0,0x22,-1,0);assert(region!=(void*)-1);
    auto middle=(char*)(((uintptr_t)region+alignment-1)&~(alignment-1));
    size_t before=middle-region,tail=reserve-before-alignment;
    if(before)assert(!nxMunmap(region,before));
    if(tail)assert(!nxMunmap(middle+alignment,tail));
    assert(!nxMprotect(middle,1<<20,3));middle[0]=42;middle[8192]=99;
    assert(!nxMprotect(middle,4096,0) && !nxMprotect(middle,4096,3) && middle[0]==42);
    assert(!nxMadvise(middle,4096,4) && middle[0]==0 && middle[8192]==99);
    assert(!nxMunmap(middle+4096,4096));assert(nxMprotect(middle,12288,3)<0);
    assert(!nxMunmap(middle,4096) && !nxMunmap(middle+8192,alignment-8192));
    puts("PASS Unity-sized sparse reserve, prefix/suffix trim, partial commit, retained protection, discard, hole and release");
    assert(nxTestEventCounter()==0);
    auto efd=(int(*)(unsigned,int))nxNetSymbol("eventfd");
    auto er=(int(*)(int,uint64_t*))nxNetSymbol("eventfd_read");
    auto ew=(int(*)(int,uint64_t))nxNetSymbol("eventfd_write");
    auto counter=efd(0,0x800|1);uint64_t value=0;
    assert(counter>=0 && er(counter,&value)<0 && errno==EAGAIN);
    assert(!ew(counter,3) && !er(counter,&value) && value==1 && !er(counter,&value) && value==1);
    assert(efd(0,0x20)<0 && errno==22);close(counter);
    assert(!nxSetBunkerHost("8.8.8.8") && nxSetBunkerHost("192.168.10.2") && nxHasBunkerHost());
    assert(nxSetBunkerHost("") && !nxHasBunkerHost());
    puts("PASS eventfd nonblocking counter, semaphore reads, invalid flags, private Bunker route configuration");
    int listener=socket(AF_INET,SOCK_STREAM,0);int on=1;setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&on,sizeof(on));
    sockaddr_in local{};local.sin_family=AF_INET;local.sin_addr.s_addr=htonl(INADDR_LOOPBACK);local.sin_port=htons(8080);
    assert(bind(listener,(sockaddr*)&local,sizeof(local))==0 && listen(listener,2)==0);
    std::thread server([&]{int c=accept(listener,nullptr,nullptr);assert(c>=0);char ch;assert(read(c,&ch,1)==1 && ch=='?');assert(write(c,"!",1)==1);close(c);});
    auto gai=(int(*)(const char*,const char*,void*,Info**))nxNetSymbol("getaddrinfo");
    Info* res=nullptr;assert(gai("localhost","8080",nullptr,&res)==0 && res && res->addr && res->len==16);
    auto ns=(int(*)(int,int,int))nxNetSymbol("socket");int fd=ns(2,1,0);assert(fd>=0);
    auto nc=(int(*)(int,const void*,unsigned))nxNetSymbol("connect");assert(nc(fd,res->addr,res->len)==0);
    auto tx=(ssize_t(*)(int,const void*,size_t,int))nxNetSymbol("send");auto rx=(ssize_t(*)(int,void*,size_t,int))nxNetSymbol("recv");
    char c=0;assert(tx(fd,"?",1,0)==1 && rx(fd,&c,1,0)==1 && c=='!');
    free(res);assert(gai("unavailable.invalid","8080",nullptr,&res)==8 && !res);
    close(fd);close(listener);server.join();
    puts("PASS private file mmap, offset/EOF/anonymous/protection/free, Bionic LP64 TCP loopback exchange");
}
