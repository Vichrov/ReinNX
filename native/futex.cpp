#include "futex.hpp"
#include <climits>
#include <cerrno>
#include <mutex>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <chrono>
#include <condition_variable>
#endif

namespace guestfutex {
namespace {
#ifdef __SWITCH__
struct QueueMutex {
    Mutex mutex{};
    void lock() { mutexLock(&mutex); }
    void unlock() { mutexUnlock(&mutex); }
};
struct Event {
    CondVar condition{};
    void signal() { condvarWakeOne(&condition); }
    int sleep(std::unique_lock<QueueMutex>& lock, int64_t ns) {
        Result rc = condvarWaitTimeout(&condition, &lock.mutex()->mutex, ns < 0 ? UINT64_MAX : uint64_t(ns));
        return rc == 0 ? 0 : rc == 0xea01 ? -110 : -4;
    }
};
#else
using QueueMutex = std::mutex;
struct Event {
    std::condition_variable condition;
    void signal() { condition.notify_one(); }
    int sleep(std::unique_lock<QueueMutex>& lock, int64_t ns) {
        if (ns < 0) { condition.wait(lock); return 0; }
        return condition.wait_for(lock, std::chrono::nanoseconds(ns)) == std::cv_status::timeout ? -110 : 0;
    }
};
#endif
struct Waiter {
    uint32_t* address;
    uint32_t mask;
    Waiter* next;
    bool signalled{};
    Event event{};
};
QueueMutex queueMutex;
Waiter* head{};
using Wide = __int128;
Wide nanos(const timespec& t) { return Wide(t.tv_sec) * 1000000000 + t.tv_nsec; }
}
// Guest monotonic deadlines and futex waits must use the same epoch.
int readClock(int androidClock, timespec* out) {
    if (!out) { errno = 14; return -1; }
    switch (androidClock) {
        case 0: case 5: return clock_gettime(CLOCK_REALTIME, out);
        case 1: case 4: case 6: case 7:
#ifdef __SWITCH__
        {
            uint64_t ticks = armGetSystemTick();
            out->tv_sec = ticks / 19200000;
            out->tv_nsec = armTicksToNs(ticks % 19200000);
            return 0;
        }
#else
            return clock_gettime(CLOCK_MONOTONIC, out);
#endif
#ifdef CLOCK_PROCESS_CPUTIME_ID
        case 2: return clock_gettime(CLOCK_PROCESS_CPUTIME_ID, out);
#endif
#ifdef CLOCK_THREAD_CPUTIME_ID
        case 3: return clock_gettime(CLOCK_THREAD_CPUTIME_ID, out);
#endif
        default: errno = 22; return -1;
    }
}
long invoke(uint32_t* address, int operation, uint32_t value, const timespec* timeout, uint32_t mask) {
    const int cmd = operation & ~(128 | 256);
    // Bionic's contended pthread_mutex path escalates through
    // FUTEX_CMP_REQUEUE(4)/FUTEX_REQUEUE(3); without them the escalation
    // returns ENOSYS and every contended lock spins in userspace.
    if (cmd != 0 && cmd != 1 && cmd != 9 && cmd != 10 && cmd != 3 && cmd != 4) return -38;
    if ((operation & 256) && cmd != 9) return -38;
    if (!address) return -14;
    if (reinterpret_cast<uintptr_t>(address) % alignof(uint32_t)) return -22;
    if (cmd < 9) mask = UINT32_MAX;
    if (!mask) return -22;
    bool wake = cmd == 1 || cmd == 10;
    if (!wake && timeout && (timeout->tv_sec < 0 || timeout->tv_nsec < 0 || timeout->tv_nsec >= 1000000000)) return -22;
    const int clock = (operation & 256) ? 0 : 1;
    Wide deadline = 0;
    if (!wake && timeout && (cmd == 0 || cmd == 9)) {
        deadline = nanos(*timeout);
        if (cmd == 0) {
            timespec now{};
            if (readClock(clock, &now)) return -22;
            deadline += nanos(now);
        }
    }
    std::unique_lock<QueueMutex> lock(queueMutex);
    if (wake) {
        if (value > INT_MAX) return -22;
        unsigned count = 0;
        for (auto* p = head; p && count < value; p = p->next) {
            if (p->address == address && !p->signalled && (p->mask & mask)) {
                p->signalled = true;
                p->event.signal();
                ++count;
            }
        }
        return count;
    }
    if (cmd == 3 || cmd == 4) return -38; // handled by requeue() below
    if (__atomic_load_n(address, __ATOMIC_SEQ_CST) != value) return -11;
    Waiter node{address, mask, head};
    head = &node;
    int result = 0;
    while (!node.signalled) {
        int64_t ns = -1;
        if (timeout) {
            timespec now{};
            if (readClock(clock, &now)) { result = -22; break; }
            Wide remaining = deadline - nanos(now);
            if (remaining <= 0) { result = -110; break; }
            // Bound each sleep so a realtime clock adjustment is observed.
            ns = remaining > 1000000000 ? 1000000000 : int64_t(remaining);
        }
        int rc = node.event.sleep(lock, ns);
        if (rc && rc != -110) { result = rc; break; }
    }
    Waiter** link = &head;
    while (*link != &node) link = &(*link)->next;
    *link = node.next;
    return result;
}
// FUTEX_REQUEUE(3)/FUTEX_CMP_REQUEUE(4). Wake up to wakeCount waiters on
// address, then move up to requeueCount remaining waiters of that address to
// address2 (they block there; their next wake arrives from whatever guards the
// new address). CMP_REQUEUE returns -EAGAIN when the expected check fails.
long requeue(uint32_t* address, int operation, uint32_t expected,
             uint32_t* address2, uint32_t wakeCount, uint32_t requeueCount) {
    const int cmd = operation & ~(128 | 256);
    if (cmd != 3 && cmd != 4) return -38;
    if (!address || !address2) return -14;
    if (reinterpret_cast<uintptr_t>(address) % alignof(uint32_t) ||
        reinterpret_cast<uintptr_t>(address2) % alignof(uint32_t)) return -22;
    if (address == address2) return -22;
    if (operation & 256) return -38;
    if (wakeCount > INT32_MAX || requeueCount > INT32_MAX) return -22;
    std::unique_lock<QueueMutex> lock(queueMutex);
    if (cmd == 4 && __atomic_load_n(address, __ATOMIC_SEQ_CST) != expected) return -11;
    unsigned woken = 0;
    for (auto* p = head; p && woken < wakeCount; p = p->next) {
        if (p->address == address && !p->signalled) {
            p->signalled = true;
            p->event.signal();
            ++woken;
        }
    }
    unsigned moved = 0;
    for (auto* p = head; p && moved < requeueCount; p = p->next) {
        if (p->address == address && !p->signalled) {
            p->address = address2;
            ++moved;
        }
    }
    return long(woken) + long(moved);
}
}
