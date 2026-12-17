#include "../native/apb_save.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
int main(int argc,char** argv){
    assert(argc==2);std::string base=std::string(argv[1])+"/slots";
    assert(std::filesystem::create_directory(base));
    ApbSave s;std::vector<uint8_t> v;
    assert(s.read(base,"profile-a",v)==0);
    assert(s.write("one",3)&&s.write("two",3)&&s.write("new",3));
    assert(s.read(base,"profile-a",v)==1 && s.gen==3 && v[0]=='n');
    assert(s.read(base,"profile-b",v)==-1);
    std::ofstream(s.path(1),std::ios::binary|std::ios::app)<<"X";
    assert(s.read(base,"profile-a",v)==1 && s.gen==2 && v[0]=='t');
    assert(s.write("fix",3));
    std::fstream f(s.path(1),std::ios::binary|std::ios::in|std::ios::out);
    f.seekp(41);f.put('Z');f.close();
    assert(s.read(base,"profile-a",v)==1 && s.gen==2);
    std::filesystem::resize_file(s.path(0),16);
    assert(s.read(base,"profile-a",v)==-1);
    assert(!s.write("x",0)&&!s.write("x",ApbSave::limit+1));
    std::filesystem::remove_all(base);
    puts("PASS alternate generation, wrong owner, append, bit error, truncation, invalid size");
}
