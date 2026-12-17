#pragma once
#include <cstdint>
#include <ctime>

namespace guestfutex {
int readClock(int androidClock, timespec* out);
// Negative results use Linux arm64 errno numbers.
long invoke(uint32_t* address, int operation, uint32_t value,
            const timespec* timeout, uint32_t mask);
// FUTEX_REQUEUE(3)/FUTEX_CMP_REQUEUE(4): wake `wakeCount` waiters on `address`,
// move up to `requeueCount` more onto `address2`.
long requeue(uint32_t* address, int operation, uint32_t expected,
             uint32_t* address2, uint32_t wakeCount, uint32_t requeueCount);
}
