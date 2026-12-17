// Use the same LP64 wire layout as the Android caller with a real TCP peer.
#include "../native/net_abi.hpp"
#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>
int main(){
    static_assert(sizeof(msghdr)==56);
    auto sendv=(ssize_t(*)(int,const msghdr*,int))nxNetSymbol("sendmsg");
    auto recvv=(ssize_t(*)(int,msghdr*,int))nxNetSymbol("recvmsg");
    auto sock=(int(*)(int,int,int))nxNetSymbol("socket");
    auto dial=(int(*)(int,const void*,unsigned))nxNetSymbol("connect");
    assert(sendv && recvv && sock && dial);
    int listener=socket(AF_INET,SOCK_STREAM,0),one=1;
    setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
    sockaddr_in local{};local.sin_family=AF_INET;local.sin_addr.s_addr=htonl(INADDR_LOOPBACK);local.sin_port=htons(8003);
    assert(bind(listener,(sockaddr*)&local,sizeof(local))==0 && listen(listener,1)==0);
    int fd=sock(2,1,6);assert(fd>=0 && dial(fd,&local,sizeof(local))==0);
    int peer=accept(listener,nullptr,nullptr);assert(peer>=0);
    char a[]="PRI * HTTP/2.0",b[]="\r\n\r\nSM\r\n\r\n";
    iovec v[]={{a,14},{nullptr,0},{b,10}};
    msghdr msg{};msg.msg_iov=v;msg.msg_iovlen=3;
    assert(recvv(fd,&msg,0x40)==-1 && errno==11);
    assert(sendv(fd,&msg,0x4000)==24);
    char wire[25]{};assert(recv(peer,wire,24,MSG_WAITALL)==24);
    assert(!strcmp(wire,"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"));
    char frame[9]={0,0,0,4};assert(write(peer,frame,9)==9);
    v[0].iov_len=3;msg.msg_flags=123;
    assert(recvv(fd,&msg,2)==9 && !msg.msg_flags && b[0]==4);
    assert(recvv(fd,&msg,0)==9 && !memcmp(a,frame,3) && !memcmp(b,frame+3,6));
    msg.msg_iovlen=1025;assert(sendv(fd,&msg,0)==-1 && errno==90);
    msg.msg_iovlen=3;close(peer);assert(recvv(fd,&msg,0)==0);
    close(fd);close(listener);
    puts("PASS TCP 8003 HTTP/2 preface and SETTINGS, MSG_PEEK, EAGAIN, EOF, invalid iovlen.");
}
