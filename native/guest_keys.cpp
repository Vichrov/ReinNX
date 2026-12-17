#include "guest_keys.hpp"
#include <atomic>
#include <climits>
#include <cstdint>

namespace guestkeys {
namespace {
constexpr unsigned indexBits = 7;
static_assert(count == (1u << indexBits));
constexpr unsigned indexMask = count - 1;
constexpr unsigned reserved = UINT32_MAX;
constexpr unsigned lastGeneration = INT_MAX >> indexBits;
constexpr int invalid = 22, exhausted = 11; // Android EINVAL, EAGAIN
struct Key {
    std::atomic<unsigned> generation{0}; // even: free, odd: in use
    std::atomic<Destructor> destructor{nullptr};
};
struct Value {
    unsigned generation;
    void* pointer;
};
Key keys[count];
// Ordinary compiler TLS on Horizon. The host needs no pthread key per guest key.
thread_local Value values[count]{};

unsigned generationOf(int key) { return static_cast<unsigned>(key) >> indexBits; }
bool live(unsigned slot, unsigned generation) {
    return (generation & 1) && keys[slot].generation.load(std::memory_order_acquire) == generation;
}
}

int create(int* key, Destructor destructor) {
    if (!key) return invalid;
    for (unsigned i = 0; i < count; ++i) {
        unsigned old = keys[i].generation.load(std::memory_order_relaxed);
        if ((old & 1) || old >= lastGeneration) continue;
        if (!keys[i].generation.compare_exchange_strong(old, reserved, std::memory_order_acq_rel)) continue;
        keys[i].destructor.store(destructor, std::memory_order_relaxed);
        keys[i].generation.store(old + 1, std::memory_order_release);
        *key = static_cast<int>(((old + 1) << indexBits) | i);
        return 0;
    }
    return exhausted;
}

int remove(int key) {
    unsigned generation = generationOf(key);
    if (!(generation & 1)) return invalid;
    // Stale per-thread values become invisible, including on threads still running.
    unsigned next = generation + 1;
    return keys[key & indexMask].generation.compare_exchange_strong(generation, next) ? 0 : invalid;
}

void* get(int key) {
    unsigned slot = key & indexMask, generation = generationOf(key);
    if (!live(slot, generation) || values[slot].generation != generation) return nullptr;
    return values[slot].pointer;
}

int set(int key, const void* value) {
    unsigned slot = key & indexMask, generation = generationOf(key);
    if (!live(slot, generation)) return invalid;
    values[slot] = {generation, const_cast<void*>(value)};
    return 0;
}

unsigned used() {
    unsigned n = 0;
    for (const auto& key : keys) {
        unsigned generation = key.generation.load(std::memory_order_relaxed);
        if ((generation & 1) && generation != reserved) ++n;
    }
    return n;
}

void finishThread() {
    // POSIX allows destructors to set a new value. Clear it before each callback.
    for (unsigned pass = 0; pass < 4; ++pass) {
        bool invoked = false;
        for (unsigned i = 0; i < count; ++i) {
            Value value = values[i];
            values[i] = {};
            if (!value.pointer || !live(i, value.generation)) continue;
            auto destroy = keys[i].destructor.load(std::memory_order_acquire);
            if (destroy && live(i, value.generation)) {
                invoked = true;
                destroy(value.pointer);
            }
        }
        if (!invoked) return;
    }
    for (auto& value : values) value = {};
}
}
