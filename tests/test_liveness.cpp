#include "liveness_storage.hpp"
#include <cassert>
#include <thread>
#include <vector>
#include <fstream>
using namespace nxlive;
static void* fail(size_t){return nullptr;}
int main(int argc,char** argv){
    Storage<16,8> s;
    Vector a{},b{},c{};
    assert(s.grow(a,4,fail)&&a.capacity==16);
    assert(s.grow(b,2,fail)&&b.capacity==8);
    for(size_t i=0;i<16;++i)a.data[a.size++]=i+1;
    auto p=a.data;
    assert(!s.grow(a,32,fail)&&a.data==p&&a.capacity==16&&a.size==16);
    assert(!s.grow(a,SIZE_MAX));
    assert(s.grow(a,32)&&a.size==16);
    for(size_t i=0;i<16;++i)assert(a.data[i]==i+1);
    assert(s.grow(c,16,fail)&&c.data==p);
    s.destroy(c);s.destroy(a);s.destroy(b);
    uintptr_t borrowedRoot=123;
    a={&borrowedRoot,2,borrowed|1};
    assert(s.grow(a,2,fail)&&a.data[0]==123);
    s.destroy(a);
    auto repeat=[&s](){
        for(unsigned i=0;i<10000;++i){
            Vector v{};assert(s.grow(v,2));
            v.data[0]=i;v.size=1;assert(s.grow(v,17)&&v.data[0]==i);
            s.destroy(v);
        }
    };
    std::thread one(repeat),two(repeat),three(repeat);
    one.join();two.join();three.join();
    assert(!s.pools[0].busy&&!s.pools[1].busy);
    assert(!install(nullptr,0));
    if(argc>1){
        std::vector<uint8_t> elf(0x6ad79ec);
        std::ifstream in(argv[1],std::ios::binary);
        assert(in.read((char*)elf.data(),elf.size()));
        assert(matches(elf.data(),elf.size()));
        elf[0x257dc24]^=1;
        assert(!install(elf.data(),elf.size()));
        elf[0x257dc24]^=1;
        assert(install(elf.data(),elf.size()));
        assert(!install(elf.data(),elf.size()));
        for(size_t r:{0x257d4a8,0x257d578}){
            uintptr_t target;memcpy(&target,elf.data()+r+8,8);
            assert(target==(r==0x257d4a8?(uintptr_t)&nxlive::reserve:(uintptr_t)&nxlive::destroy));
        }
    }
}
