#include "../native/server.hpp"
#include "../native/loopback.hpp"
#include <sys/socket.h>
#include <cassert>
#include <iostream>
#include <csignal>
#include <thread>
#include <chrono>
static volatile sig_atomic_t active=1,interrupt=0;
void nxLog(const std::string& s){std::cout<<s<<std::endl;}
int main(int argc,char** argv){
    if(argc!=4 && argc!=5)return 2;
    std::signal(SIGPIPE,SIG_IGN);std::signal(SIGTERM,[](int){active=0;});
    if(!serverStart(argv[1],std::stoi(argv[2]),std::stoi(argv[3]),argc==5?argv[4]:""))return 3;
    // Host fixture only. Break the real kernel listener (not a mock) and
    // acknowledge only once the owner has published a replacement.
    std::signal(SIGUSR1,[](int){interrupt=1;});
    std::signal(SIGUSR2,[](int){interrupt=2;});
    while(active){
        if(interrupt){
            int i=interrupt-1;interrupt=0;
            auto& slot=loopback::slots[i];
            unsigned gen=slot.generation;
            assert(loopback::reserved(slot.fd));
            assert(::shutdown(slot.fd,SHUT_RDWR)==0);
            for(unsigned k=0;k<200 && slot.generation==gen;++k)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            assert(slot.generation!=gen && loopback::reserved(slot.fd));
            std::cerr<<"recovered "<<i<<std::endl;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    serverStop();
}
