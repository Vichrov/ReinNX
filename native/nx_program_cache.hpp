#pragma once
// Only native binaries returned by the current GL driver are eligible. A bad
// entry must never prevent Unity from linking its own original shader sources.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <zlib.h>

namespace nxprogram {
using Byte = unsigned char;
constexpr unsigned maxPrograms=2048, maxBlock=256*1024, maxBytes=48*1024*1024;
struct Key {
    Byte bytes[32];
    bool operator==(const Key& k) const {return !std::memcmp(bytes,k.bytes,sizeof(bytes));}
};
struct Entry {
    Key key;
    uint32_t offset,size,format,check;
};
static_assert(sizeof(Entry)==48);
inline uint32_t checksum(const Entry& row,const Byte* data) {
    auto h=crc32(0,reinterpret_cast<const Byte*>(&row),offsetof(Entry,check));
    return crc32(h,data,row.size);
}
// Only the owning render thread accesses this cache. Two append-only files
// keep all record headers contiguous, avoiding thousands of seeks at boot.
class Store {
    FILE *table=nullptr,*pack=nullptr;
    unsigned count=0,end=0,dirty=0;
    bool writable=false;
    Entry rows[maxPrograms]{};
    // Index RAM only. Keep the v1 SD files byte-compatible. Row numbers
    // are 1-based so zero is the end of a chain. A new copy shadows older
    // rejected entries and only a full key comparison can be a hit.
    static_assert(maxPrograms<65535 && !(maxPrograms&(maxPrograms-1)));
    uint16_t heads[maxPrograms]{},next[maxPrograms]{};
    static unsigned bucket(const Key& key){
        uint32_t bits;
        std::memcpy(&bits,key.bytes,sizeof bits);
        return (bits^(bits>>16))&(maxPrograms-1);
    }
    void indexRow(unsigned row){
        auto &head=heads[bucket(rows[row].key)];
        next[row]=head;
        head=uint16_t(row+1);
    }
    static long length(FILE* f) {
        return std::fseek(f,0,SEEK_END)==0 ? std::ftell(f) : -1;
    }
public:
    bool open(const char* meta,const char* data) {
        table=std::fopen(meta,"a+b");
        pack=std::fopen(data,"a+b");
        if(!table||!pack)return false;
        long n=length(table),size=length(pack);
        if(n<0||size<0||n>long(sizeof(rows))||size>long(maxBytes)||
           std::fseek(table,0,SEEK_SET))return false;
        count=unsigned(n)/sizeof(Entry);
        if(count && std::fread(rows,sizeof(Entry),count,table)!=count)return false;
        end=unsigned(size);
        std::memset(heads,0,sizeof heads);
        for(unsigned i=0;i<count;++i)if(rows[i].size)indexRow(i);
        // Ignore a torn suffix, and never append to an unaligned index.
        writable=n%sizeof(Entry)==0;
        return true;
    }
    void close() {
        flush();
        if(pack)std::fclose(pack);
        if(table)std::fclose(table);
        table=pack=nullptr;
        writable=false;
        count=end=dirty=0;
    }
    bool room() const { return writable && count<maxPrograms && end<maxBytes; }
    int find(const Key& key) const {
        if(!count)return -1;
        for(unsigned id=heads[bucket(key)];id;id=next[id-1])
            if(rows[id-1].size && rows[id-1].key==key)return int(id-1);
        return -1;
    }
    bool read(unsigned i,Byte* data,uint32_t& size,uint32_t& fmt) {
        if(i>=count)return false;
        const Entry& e=rows[i];
        if(!e.size||e.size>maxBlock||e.offset>end||e.size>end-e.offset||
           std::fseek(pack,e.offset,SEEK_SET)||std::fread(data,1,e.size,pack)!=e.size||
           e.check!=checksum(e,data))return false;
        size=e.size;fmt=e.format;return true;
    }
    void reject(unsigned i){if(i<count)rows[i].size=0;}
    bool add(const Key& key,const Byte* data,uint32_t size,uint32_t fmt) {
        if(!room()||!size||size>maxBlock||size>maxBytes-end||find(key)>=0)return false;
        Entry e{key,end,size,fmt,0};
        e.check=checksum(e,data);
        if(std::fseek(pack,0,SEEK_END)||std::fwrite(data,1,size,pack)!=size){
            writable=false;return false;
        }
        rows[count]=e;
        indexRow(count++);
        end+=size;
        ++dirty;
        // A killed process may lose only the unpublished tail. A later
        // launch starts at actual EOF, independent of the last index row.
        return dirty<16 || flush();
    }
    bool flush() {
        if(writable && dirty){
            if(std::fflush(pack)||std::fseek(table,0,SEEK_END)||
               std::fwrite(rows+count-dirty,sizeof(Entry),dirty,table)!=dirty||
               std::fflush(table)){
                writable=false;return false;
            }
            dirty=0;
        }
        return true;
    }
    unsigned entries() const {return count;}
};
}
