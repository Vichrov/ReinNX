// Android LP64 TCP client ABI. Android uses Linux sockaddr, fd flags and socket
// options. libnx uses BSD sockaddr structures. The game uses the three Bunker services.
#include "net_abi.hpp"
#include "timing.hpp"
#include "loopback.hpp"
#include <thread>
#include <chrono>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <climits>
#include <atomic>
#include <cstddef>
#include <memory>
#ifdef __SWITCH__
#include <switch.h>
extern void compatLogFmt(const char*,...);
extern "C" {
#include <switch/services/bsd.h>
}
#include <sys/iosupport.h>
#else
#include <sys/eventfd.h>
#endif

namespace {
std::atomic<uint32_t> pcHost{0};
struct AndroidInet {uint16_t family,port;uint32_t address;uint8_t zero[8];};
struct AndroidInfo {
    int flags,family,type,protocol;uint32_t len;uint32_t padding;
    // Bionic places the canonical name before ai_addr (bionic/libc/include/netdb.h).
    char* canon;AndroidInet* addr;AndroidInfo* next;
};
static_assert(sizeof(AndroidInet)==16 && sizeof(AndroidInfo)==48);
int linuxError(int code){
    switch(code){
        case EAGAIN:return 11;case EINPROGRESS:return 115;case EALREADY:return 114;
        case ECONNREFUSED:return 111;case ECONNRESET:return 104;case ENOTCONN:return 107;
        case EAFNOSUPPORT:return 97;case ENETUNREACH:return 101;case EHOSTUNREACH:return 113;
        case ETIMEDOUT:return 110;case EISCONN:return 106;case ENOPROTOOPT:return 92;
        default:return code;
    }
}
template<class T> T result(T n){if(n<0)errno=linuxError(errno);return n;}
int fail(int error){errno=error;return -1;}
int openSocket(int af,int type,int proto){
    if(af!=2 || (type&15)!=1 || (proto!=0 && proto!=6))return fail(97);
    int s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if(s<0)return result(s);
    if((type&0x800) && fcntl(s,F_SETFL,O_NONBLOCK)<0){int e=errno;close(s);return fail(linuxError(e));}
    return s;
}
int connectSocket(int fd,const AndroidInet* a,uint32_t len){
    if(!a || len<16 || a->family!=2)return fail(97);
    uint16_t port=ntohs(a->port);
    auto pc = pcHost.load();
    if (a->address != htonl(INADDR_LOOPBACK) && (!pc || a->address != pc)) return fail(101);
    if (port != 8003 && port != 8080 && port != 3000) return fail(101);
    sockaddr_in native{};native.sin_family=AF_INET;native.sin_port=pc?htons(port+10000):a->port;native.sin_addr.s_addr=pc?pc:a->address;
#ifdef __SWITCH__
    auto start=armGetSystemTick();
#endif
    auto* listener=pc?nullptr:loopback::lookup(port);
    if(listener && (listener->requested || listener->fd<0) && !(fcntl(fd,F_GETFL)&O_NONBLOCK)){
        // Only wait on blocking sockets while the owner repairs its listener.
        for(int i=0;i<30 && (listener->requested || listener->fd<0);++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    int rc=connect(fd,(sockaddr*)&native,sizeof(native));
    int err=errno;
    if(listener && rc<0 && err==ECONNREFUSED)listener->requested=true;
#ifdef __SWITCH__
    if(listener && rc<0 && err!=EINPROGRESS)
        compatLogFmt("LOCAL connect failure listener=%d generation=%u raw_errno=%d bsd_rc=%08x",
                     listener->fd.load(),listener->generation.load(),err,socketGetLastResult());
    timing::net.add(start);
    if(timing::net.calls.load()<=64 || (rc<0 && err!=EINPROGRESS))
        compatLogFmt("BUNKER game connect mode=%s port=%u fd=%d rc=%d errno=%d",pc?"LAN":"local",port,fd,rc,rc<0?linuxError(err):0);
#endif
    errno=err;
    return result(rc);
}
int flags(int f){return (f&0x40?MSG_DONTWAIT:0)|(f&2?MSG_PEEK:0);}
ssize_t sendBytes(int fd,const void* p,size_t n,int f){
    auto rc=result(send(fd,p,n,flags(f)));
#ifdef __SWITCH__
    if(rc>0)timing::sent.bytes.fetch_add(rc,std::memory_order_relaxed);
#endif
    return rc;
}
ssize_t recvBytes(int fd,void* p,size_t n,int f){
    auto rc=result(recv(fd,p,n,flags(f)));
#ifdef __SWITCH__
    if(rc>0)timing::received.bytes.fetch_add(rc,std::memory_order_relaxed);
#endif
    return rc;
}
// Bionic LP64 msghdr is not the BSD msghdr. gRPC submits connected
// stream slices. One native operation keeps partial writes and EAGAIN visible.
struct Vec {void* base;size_t len;};
struct Msg {void* name;uint32_t nameLen;uint32_t pad;Vec* iov;size_t count;void* control;size_t controlLen;int msgFlags;};
static_assert(sizeof(Msg)==56 && offsetof(Msg,iov)==16 && offsetof(Msg,msgFlags)==48);
static ssize_t transfer(int fd,const Msg* m,Msg* output,int f){
    if(!m || (m->count && !m->iov))return fail(14);
    if(m->count>1024)return fail(90);
    if(f & ~(output?0x42:0xc040))return fail(95);
    if(!output && (m->controlLen || (m->name && m->nameLen)))return fail(95);
    constexpr size_t cap=65536;
    size_t bytes=0;
    for(size_t i=0;i<m->count && bytes<cap;++i){
        auto v=m->iov[i];
        if(v.len && !v.base)return fail(14);
        bytes+=v.len<cap-bytes?v.len:cap-bytes;
    }
    if(!bytes){if(output){output->msgFlags=0;output->controlLen=0;output->nameLen=0;}return 0;}
    std::unique_ptr<unsigned char[]> buffer;
    void* data=m->iov[0].base;
    if(m->count>1){
        buffer.reset(new(std::nothrow) unsigned char[bytes]);
        if(!buffer)return fail(12);
        data=buffer.get();
    }
    auto scatter=[&](size_t amount){
        size_t pos=0;
        for(size_t i=0;i<m->count && pos<amount;++i){
            auto v=m->iov[i];size_t n=v.len<amount-pos?v.len:amount-pos;
            if(!n)continue;
            if(output)memcpy(v.base,buffer.get()+pos,n);
            else memcpy(buffer.get()+pos,v.base,n);
            pos+=n;
        }
    };
    if(buffer && !output)scatter(bytes);
    ssize_t rc=output?recvBytes(fd,data,bytes,f):sendBytes(fd,data,bytes,f);
    int err=errno;
    if(output && rc>=0){
        if(buffer)scatter(size_t(rc));
        output->msgFlags=0;output->nameLen=0;output->controlLen=0;
    }
#ifdef __SWITCH__
    static std::atomic<unsigned> msgs{},wouldBlock{};
    if((rc<0 && err==11?wouldBlock:msgs).fetch_add(1)<24)
        compatLogFmt("NET %smsg fd=%d vectors=%zu bytes=%ld errno=%d",output?"recv":"send",fd,m->count,long(rc),rc<0?err:0);
#endif
    errno=err;return rc;
}
ssize_t sendMessage(int fd,const Msg* m,int f){return transfer(fd,m,nullptr,f);}
ssize_t recvMessage(int fd,Msg* m,int f){return transfer(fd,m,m,f);}
int getName(int fd,AndroidInet* a,uint32_t* length){
    if(!a || !length)return fail(22);
    sockaddr_in v{};socklen_t n=sizeof(v);int rc=getsockname(fd,(sockaddr*)&v,&n);if(rc<0)return result(rc);
    AndroidInet out{2,v.sin_port,v.sin_addr.s_addr,{}};memcpy(a,&out,*length<16?*length:16);*length=16;return 0;
}
int option(int level,int key){
    if(level==6 && key==1)return TCP_NODELAY;
    if(level==1)switch(key){case 2:return SO_REUSEADDR;case 4:return SO_ERROR;case 7:return SO_SNDBUF;
        case 8:return SO_RCVBUF;case 9:return SO_KEEPALIVE;case 20:return SO_RCVTIMEO;case 21:return SO_SNDTIMEO;}
    return -1;
}
int setOpt(int fd,int level,int key,const void* val,uint32_t len){
    int opt=option(level,key);if(opt<0)return fail(92);
    return result(setsockopt(fd,level==1?SOL_SOCKET:IPPROTO_TCP,opt,val,len));
}
int getOpt(int fd,int level,int key,void* val,uint32_t* len){
    int opt=option(level,key);if(opt<0 || !len)return fail(92);
    socklen_t n=*len;int rc=getsockopt(fd,level==1?SOL_SOCKET:IPPROTO_TCP,opt,val,&n);
    if(rc==0 && key==4 && level==1 && n==sizeof(int)){
        *(int*)val=linuxError(*(int*)val);
#ifdef __SWITCH__
        if(*(int*)val)compatLogFmt("NET SO_ERROR fd=%d errno=%d",fd,*(int*)val);
#endif
    }
    if(rc==0 && n==sizeof(int) && ((level==1 && (key==2 || key==9)) || (level==6 && key==1)))
        *(int*)val=!!*(int*)val;
    *len=n;return result(rc);
}
int fileCtl(int fd,int cmd,...){
    if(cmd==1 || cmd==2)return 0; // descriptor inheritance has no effect in this single process
    if(cmd==3){int f=fcntl(fd,F_GETFL);return f<0?result(f):(f&O_NONBLOCK?0x800:0)|(f&O_ACCMODE);}
    if(cmd!=4)return fail(22);
    __builtin_va_list args;__builtin_va_start(args,cmd);int flags=__builtin_va_arg(args,int);__builtin_va_end(args);
    int current=fcntl(fd,F_GETFL);if(current<0)return result(current);
    return result(fcntl(fd,F_SETFL,(current&~O_NONBLOCK)|(flags&0x800?O_NONBLOCK:0)));
}
int resolve(const char* host,const char* service,const AndroidInfo* hints,AndroidInfo** answer){
    if(!answer)return 4;
    *answer=nullptr;
    if (!host) return 8;
#ifdef __SWITCH__
    static std::atomic<unsigned> dnsCount{};
    if(dnsCount.fetch_add(1)<32)
        compatLogFmt("NET resolve local=%d port=%d",int(!strcmp(host,"localhost") || !strcmp(host,"127.0.0.1")),service?atoi(service):0);
#endif
    if (strcmp(host,"localhost") && strcmp(host,"127.0.0.1")) {
        in_addr ip{}; auto pc = pcHost.load();
        if (!pc || inet_pton(AF_INET,host,&ip) != 1 || ip.s_addr != pc) return 8;
    }
    if(hints && ((hints->family && hints->family!=2)||(hints->type && hints->type!=1)))return 5;
    char* end=nullptr;long port=service?strtol(service,&end,10):0;
    if(service && (!*service || *end || port<0 || port>65535))return 9;
    auto r=(AndroidInfo*)calloc(1,sizeof(AndroidInfo)+sizeof(AndroidInet));if(!r)return 6;
    r->family=2;r->type=1;r->protocol=6;r->len=16;r->addr=(AndroidInet*)(r+1);
    r->addr->family=2;r->addr->port=htons(port);r->addr->address=htonl(INADDR_LOOPBACK);*answer=r;return 0;
}
int pollFds(pollfd* f,unsigned long n,int ms){
    if(n>4096)return fail(22);
    // Translate Linux POLLOUT (4) and error/hup bits; BSD POLLWRNORM may differ.
    auto p=(pollfd*)calloc(n?n:1,sizeof(pollfd));if(!p)return fail(12);
    for(size_t i=0;i<n;i++){p[i].fd=f[i].fd;p[i].events=(f[i].events&1?POLLIN:0)|(f[i].events&4?POLLOUT:0)|(f[i].events&2?POLLPRI:0);}
    int r=poll(p,n,ms);if(r>=0)for(size_t i=0;i<n;i++){auto e=p[i].revents;
        f[i].revents=(e&POLLIN?1:0)|(e&POLLPRI?2:0)|(e&POLLOUT?4:0)|(e&POLLERR?8:0)|(e&POLLHUP?16:0)|(e&POLLNVAL?32:0);}
    int err=errno;
#ifdef __SWITCH__
    static std::atomic<unsigned> reports{};
    if(r<0 && reports.fetch_add(1)<8)compatLogFmt("NET poll n=%lu ms=%d errno=%d",n,ms,linuxError(err));
#endif
    free(p);errno=err;return result(r);
}
int eventCounter(unsigned initial, int flags) {
    constexpr int nonblock = 0x800, cloexec = 0x80000, semaphore = 1;
    if (flags & ~(nonblock | cloexec | semaphore)) return fail(22);
#ifdef __SWITCH__
    if (!hosversionAtLeast(7,0,0)) return fail(38);
    int device = FindDevice("soc:"); if (device < 0) return fail(19);
    int fd = __alloc_handle(device); if (fd < 0) return fail(24);
    // bsd:u EventFd (31). Its descriptors use the same libnx read/write/poll
    // and close path as sockets. Horizon's NONBLOCK bit is 4.
    Service clone{};
    struct { u32 flags, pad; u64 value; } in{u32((flags&1) | ((flags&nonblock)?4:0)),0,initial};
    struct { s32 fd, error; } out{};
    Result rc = serviceClone(bsdGetServiceSession(), &clone);
    if (R_SUCCEEDED(rc)) { rc=serviceDispatchInOut(&clone,31,in,out); serviceClose(&clone); }
    if (R_FAILED(rc) || out.fd < 0) { __release_handle(fd); return fail(R_FAILED(rc)?5:out.error); }
    *static_cast<int*>(__get_handle(fd)->fileStruct) = out.fd;
    return fd;
#else
    return eventfd(initial, flags);
#endif
}
int counterRead(int fd, uint64_t* value) {
    if (!value) return fail(14);
    ssize_t n=read(fd,value,sizeof(*value));return n==8?0:n<0?result(-1):fail(5);
}
int counterWrite(int fd, uint64_t value) {
    ssize_t n=write(fd,&value,sizeof(value));return n==8?0:n<0?result(-1):fail(5);
}
int shut(int fd,int how){
    if(loopback::reserved(fd)){
#ifdef __SWITCH__
        compatLogFmt("LOCAL blocked guest shutdown listener fd=%d",fd);
#endif
        return fail(9);
    }
    return result(shutdown(fd,how));
}
int parseIp(int family,const char* text,void* dest){return family==2?inet_pton(AF_INET,text,dest):fail(97);}
const char* printIp(int family,const void* data,char* out,unsigned n){if(family!=2){errno=97;return nullptr;}return inet_ntop(AF_INET,data,out,n);}
}
bool nxSetBunkerHost(const char* host) {
    if (!host || !*host) { pcHost.store(0); return true; }
    in_addr ip{}; if (inet_pton(AF_INET,host,&ip)!=1) return false;
    auto addr=ntohl(ip.s_addr);
    if ((addr>>24)!=10 && (addr>>20)!=0xac1 && (addr>>16)!=0xc0a8) return false;
    pcHost.store(ip.s_addr); return true;
}
// Probe only the three local relay listeners before Unity starts. Applications
// make their own connections later, recorded separately by connectSocket.
int nxProbeBunkerPort(unsigned port,int* httpStatus){
    if(httpStatus)*httpStatus=-1;
    sockaddr_in dest{};
    dest.sin_family=AF_INET;
    dest.sin_addr.s_addr=pcHost.load();
    if(!dest.sin_addr.s_addr)return EINVAL;
    dest.sin_port=htons(port+10000);
    int fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if(fd<0)return errno;
    int err=0;
    if(fcntl(fd,F_SETFL,O_NONBLOCK)<0)err=errno;
    else if(connect(fd,(sockaddr*)&dest,sizeof(dest))<0){
        err=errno;
        if(err==EINPROGRESS){
            pollfd p{fd,POLLOUT,0};
            int n=poll(&p,1,1200);
            socklen_t len=sizeof(err);
            if(n<=0)err=n==0?ETIMEDOUT:errno;
            else if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&err,&len)<0)err=errno;
        }
    }
    if(!err && httpStatus && (port==3000 || port==8080)){
        // HTTP status only. Do not copy tokens or server responses to the log.
        *httpStatus=0;
        const char request[]="GET /companion/health HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        if(send(fd,request,sizeof(request)-1,0)==sizeof(request)-1){
            char header[16]{};size_t got=0;
            for(int tries=0;got<12 && tries<3;tries++){
                pollfd p{fd,POLLIN,0};if(poll(&p,1,160)<=0)break;
                auto n=recv(fd,header+got,sizeof(header)-got,0);
                if(n<=0)break;
                got+=n;
            }
            if(got>=12 && !memcmp(header,"HTTP/1.",7) && header[8]==' ' &&
               header[9]>='1' && header[9]<='5' && header[10]>='0' && header[10]<='9' &&
               header[11]>='0' && header[11]<='9')
                *httpStatus=(header[9]-'0')*100+(header[10]-'0')*10+header[11]-'0';
        }
    }
    close(fd);return err;
}
int nxTestEventCounter(){
    int fd=eventCounter(0,0x800);
    if(fd<0)return errno;
    uint64_t got=0; pollfd p{fd,POLLIN,0}; int rc=0;
    if(counterWrite(fd,3)<0)rc=errno;
    else if(poll(&p,1,100)!=1 || !(p.revents&POLLIN))rc=110;
    else if(counterRead(fd,&got)<0)rc=errno;
    else if(got!=3)rc=5;
    close(fd); return rc;
}
bool nxHasBunkerHost(){ return pcHost.load()!=0; }
void* nxNetSymbol(const char* name){
    struct Entry {const char* name;void* fn;};
    static const Entry entries[]={{"socket",(void*)openSocket},{"connect",(void*)connectSocket},{"recv",(void*)recvBytes},{"send",(void*)sendBytes},
        {"sendmsg",(void*)sendMessage},{"recvmsg",(void*)recvMessage},{"getsockname",(void*)getName},{"getsockopt",(void*)getOpt},{"setsockopt",(void*)setOpt},{"shutdown",(void*)shut},
        {"eventfd",(void*)eventCounter},{"eventfd_read",(void*)counterRead},{"eventfd_write",(void*)counterWrite},
        {"poll",(void*)pollFds},{"fcntl",(void*)fileCtl},{"getaddrinfo",(void*)resolve},{"freeaddrinfo",(void*)&free},
        {"inet_addr",(void*)&inet_addr},{"inet_pton",(void*)parseIp},{"inet_ntop",(void*)printIp}};
    for(auto& e:entries)if(!strcmp(name,e.name))return e.fn;return nullptr;
}
