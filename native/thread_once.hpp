#pragma once
#include <condition_variable>
#include <mutex>

// Bionic pthread_once_t is a single 32-bit word. Run guest callbacks with
// the wait mutex released so they can initialize other once controls.
inline int nxGuestOnce(int* state, void (*init)()) {
    if (__atomic_load_n(state, __ATOMIC_ACQUIRE) == 2) return 0;
    static std::mutex guard;
    static std::condition_variable changed;
    std::unique_lock<std::mutex> lock(guard);
    changed.wait(lock, [&]{ return __atomic_load_n(state, __ATOMIC_RELAXED) != 1; });
    if (__atomic_load_n(state, __ATOMIC_RELAXED) == 2) return 0;
    __atomic_store_n(state, 1, __ATOMIC_RELAXED);
    lock.unlock();
    try {
        init();
    } catch (...) {
        lock.lock();
        __atomic_store_n(state, 0, __ATOMIC_RELEASE);
        lock.unlock();
        changed.notify_all();
        throw;
    }
    lock.lock();
    __atomic_store_n(state, 2, __ATOMIC_RELEASE);
    lock.unlock();
    changed.notify_all();
    return 0;
}
