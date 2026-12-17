#include "futex.hpp"
#include <cassert>
#include <chrono>
#include <climits>
#include <cstdio>
#include <thread>
using guestfutex::invoke;
int main() {
    uint32_t word = 42, other = 42;
    constexpr int wait = 128, wake = 129, maskedWait = 137, maskedWake = 138;
    assert(invoke(&word, wait, 41, nullptr, 0) == -11);
    assert(invoke(&word, wake, 1, nullptr, 0) == 0);
    assert(invoke(&word, maskedWait, 42, nullptr, 0) == -22);
    assert(invoke(&word, maskedWake, 42, nullptr, 0) == -22);
    assert(invoke(nullptr, wait, 0, nullptr, 0) == -14);
    assert(invoke(&word, 99, 0, nullptr, 0) == -38);
    timespec relative{0, 10000000};
    auto start = std::chrono::steady_clock::now();
    assert(invoke(&word, wait, 42, &relative, 0) == -110);
    assert(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(10));
    timespec expired{};
    assert(invoke(&word, maskedWait, 42, &expired, 1) == -110);
    assert(invoke(&word, maskedWait | 256, 42, &expired, 1) == -110);
    timespec invalid{1, 1000000000};
    assert(invoke(&word, wait, 42, &invalid, 0) == -22);
    auto worker = [&](unsigned mask) { assert(invoke(&word, maskedWait, 42, nullptr, mask) == 0); };
    std::thread a(worker, 1), b(worker, 2), c(worker, 2);
    auto wakeOne = [&](unsigned mask) {
        auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (invoke(&word, maskedWake, 1, nullptr, mask) == 0) {
            assert(std::chrono::steady_clock::now() < until);
            std::this_thread::yield();
        }
    };
    assert(invoke(&other, wake, INT_MAX, nullptr, 0) == 0);
    assert(invoke(&word, maskedWake, INT_MAX, nullptr, 4) == 0);
    wakeOne(1);
    a.join();
    assert(invoke(&word, maskedWake, INT_MAX, nullptr, 1) == 0);
    wakeOne(2);
    wakeOne(2);
    b.join(); c.join();
    assert(invoke(&word, wake, INT_MAX, nullptr, 0) == 0);
    puts("PASS: threaded wait/wake, mask and address isolation, errno and deadline checks.");
}
