#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

struct JournalLine {
    uint64_t tick;
    char text[1024];
};

template<size_t Capacity>
class JournalQueue {
    JournalLine lines[Capacity]{};
    size_t read=0, write=0, count=0;
    std::atomic_flag guard=ATOMIC_FLAG_INIT;
public:
    std::atomic<unsigned> dropped{0};
    bool push(uint64_t tick,const char* text,size_t length) {
        if (guard.test_and_set(std::memory_order_acquire)) { ++dropped; return false; }
        bool room=count<Capacity;
        if (room) {
            auto& line=lines[write];
            size_t n=length<sizeof(line.text)?length:sizeof(line.text)-1;
            line.tick=tick;
            std::memcpy(line.text,text,n); line.text[n]=0;
            write=(write+1)%Capacity; ++count;
        } else ++dropped;
        guard.clear(std::memory_order_release);
        return room;
    }
    bool pop(JournalLine& line) {
        if (guard.test_and_set(std::memory_order_acquire)) return false;
        bool available=count!=0;
        if (available) { line=lines[read]; read=(read+1)%Capacity; --count; }
        guard.clear(std::memory_order_release);
        return available;
    }
};
