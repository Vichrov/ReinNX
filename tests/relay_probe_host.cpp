// Loopback test only. Production configuration remains private-address only.
#include "../native/net_abi.cpp"
#include <cassert>
#include <thread>
#include <string>
#include <cstdio>
int main(){
    const int listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    assert(listener>=0);
    int reuse=1;
    setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof reuse);
    sockaddr_in local{};local.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    local.sin_family=AF_INET;local.sin_port=htons(18080);
    assert(!bind(listener,(sockaddr*)&local,sizeof(local)) && listen(listener,3)==0);
    assert(!nxSetBunkerHost("127.0.0.1"));
    pcHost.store(local.sin_addr.s_addr);
    for(int status:{200,503,0}){
        std::thread service([&]{
            int fd=accept(listener,nullptr,nullptr);assert(fd>=0);
            std::string input;char b[128];
            do{
                auto n=recv(fd,b,sizeof(b),0);assert(n>0);input.append(b,n);
            }while(input.find("\r\n\r\n")==std::string::npos);
            assert(input.rfind("GET /companion/health HTTP/1.1\r\n",0)==0);
            if(status){
                assert(send(fd,"HTTP/1.",7,0)==7);
                usleep(10000);
                auto rest="1 "+std::to_string(status)+" Result\r\nContent-Length: 0\r\n\r\n";
                assert(send(fd,rest.data(),rest.size(),0)==(ssize_t)rest.size());
            }
            close(fd);
        });
        int got=-1;
        assert(!nxProbeBunkerPort(8080,&got) && got==status);
        service.join();
    }
    close(listener);
    puts("PASS: LAN health probe distinguishes HTTP 200, HTTP 503 and TCP-only closure, including a fragmented response.");
}
