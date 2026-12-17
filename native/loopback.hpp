#pragma once
#include <atomic>

// The Android shims share libnx's descriptor table with the host. A listener
// never belongs to the guest. Only its owning server thread may replace it.
namespace loopback {
struct Slot {
    std::atomic<int> fd{-1};
    std::atomic<unsigned> port{0},generation{0};
    std::atomic<bool> requested{false};
};
inline Slot slots[2];
inline bool reserved(int fd){
    return fd>=0 && (slots[0].fd.load()==fd || slots[1].fd.load()==fd);
}
inline Slot* lookup(unsigned port){
    if(port)for(auto& s:slots)if(s.port.load()==port)return &s;
    return nullptr;
}
}
