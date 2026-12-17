// Verify the production loader on a user's libunity.so; no GPU or game assets needed.
#undef NDEBUG
#include "../native/image.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

int main(int argc,char** argv){
    if(argc!=3)return 2;
    nxelf::Group group([](const std::string&){},[](const std::string&){return reinterpret_cast<void*>(1);},
                       [](const std::string&){return true;});
    assert(group.add(argv[1]) && group.useHorizonFrameClock());
    assert(group.link() && !group.useHorizonFrameClock());
    auto anchor=reinterpret_cast<uintptr_t>(group.symbol("libunity.so","UnitySwappy_version"));
    assert(anchor);
    auto page=reinterpret_cast<const void*>(anchor-0x4130f8+0x425000);
    FILE* out=fopen(argv[2],"wb");
    assert(out && fwrite(page,1,4096,out)==4096 && fclose(out)==0);
}
