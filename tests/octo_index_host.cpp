#include "../native/server.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>

static unsigned hits=0,reads=0;
void nxLog(const std::string& line){
    unsigned count;
    if(sscanf(line.c_str(),"OCTO index lookups=%u hits=%u rowReads=%u",&count,&hits,&reads)==3 && count==4096)
        std::cout<<line<<std::endl;
}
int main(int argc,char** argv){
    assert(argc==2);
    std::string root=argv[1],path;
    std::ofstream idx(root+"/objects.idx",std::ios::binary);
    for(uint64_t j=0;j<65536;++j){
        char row[116]={};
        snprintf(row,96,"assetbundle|%05u",unsigned(j));
        uint64_t len=1;
        memcpy(row+100,&j,8);memcpy(row+108,&len,8);
        idx.write(row,sizeof row);
    }
    idx.close();
    std::ofstream(root+"/part-0000.bin",std::ios::binary)<<std::string(65536,'x');
    uint64_t offset,length;
    for(unsigned i=0;i<4096;++i){
        unsigned want=(i*40503u)&65535;
        char request[96];
        snprintf(request,sizeof request,"/unso-200116832-assetbundle/%05u",want);
        assert(localOctoSlice(root,request,path,offset,length));
        assert(path==root+"/part-0000.bin" && offset==want && length==1);
    }
    assert(hits>reads && reads && hits+reads>=50000);
    assert(!localOctoSlice(root,"/unso-test-assetbundle/99999",path,offset,length));
    std::ofstream(root+"/part-0000.bin",std::ios::trunc).close();
    assert(!localOctoSlice(root,"/unso-test-assetbundle/32768",path,offset,length));
    std::cout<<"PASS Octo offsets, misses and truncated part on cache hit"<<std::endl;
}
