#include "../native/journal_queue.hpp"
#include <cassert>
#include <string>
#include <thread>
#include <vector>

int main() {
    JournalQueue<4> queue;
    const std::string large(2048,'x');
    for(unsigned i=0;i<4;i++) assert(queue.push(i,large.data(),large.size()));
    assert(!queue.push(5,"full",4));
    JournalLine line;
    for(unsigned i=0;i<4;i++) {
        assert(queue.pop(line) && line.tick==i && strlen(line.text)==1023);
    }
    assert(!queue.pop(line));
    assert(queue.dropped.exchange(0)==1);
    constexpr int workers=8, calls=4000;
    std::atomic<int> alive{workers};
    std::vector<std::thread> writers;
    for(int w=0;w<workers;w++) writers.emplace_back([&,w] {
        for(int i=0;i<calls;i++) {
            auto id=w*calls+i;
            auto msg=std::to_string(id);
            queue.push(id,msg.data(),msg.size());
        }
        --alive;
    });
    unsigned received=0;
    std::vector<bool> seen(workers*calls);
    auto check=[&] {
        assert(line.tick<seen.size() && !seen[line.tick]);
        assert(line.text==std::to_string(line.tick)); seen[line.tick]=true; ++received;
    };
    while(alive.load()) if(queue.pop(line)) check();
    for(auto& thread:writers) thread.join();
    while(queue.pop(line)) check();
    assert(received+queue.dropped.load()==workers*calls);
}
