// 0.2.0 futex addition: FUTEX_CMP_REQUEUE / FUTEX_REQUEUE semantics over the
// guestfutex implementation (host build uses the std::mutex backend).
#include "../native/futex.hpp"
#include <atomic>
#include <cstdio>
#include <thread>
#include <unistd.h>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS:" : "FAIL:", what);
    if (!ok) ++failures;
}
}

int main() {
    alignas(4) uint32_t addr = 0, addr2 = 0;
    expect(guestfutex::requeue(&addr,3,0,&addr2,0,UINT32_MAX)==-22, "negative requeue count rejected");
    expect(guestfutex::requeue(&addr,4,0,&addr2,UINT32_MAX,0)==-22, "negative wake count rejected");
    expect(guestfutex::requeue(&addr,4|256,0,&addr2,0,0)==-38, "invalid realtime modifier rejected");
    std::atomic<int> arrivedA{0}, arrivedB{0}, wokenA{0}, wokenB{0};

    auto waiter = [&](uint32_t* slot, std::atomic<int>* arrived, std::atomic<int>* woken) {
        arrived->fetch_add(1);
        // FUTEX_WAIT timeout is relative (monotonic epoch inside guestfutex).
        timespec rel{4, 0};
        long r = guestfutex::invoke(slot, 0 /*FUTEX_WAIT*/, 0, &rel, UINT32_MAX);
        woken->fetch_add(1);
        if (r) printf("  waiter on %p returned %ld\n", (void*)slot, r);
    };

    std::thread a(waiter, &addr, &arrivedA, &wokenA);
    while (arrivedA.load() == 0) usleep(200);
    std::thread b(waiter, &addr, &arrivedB, &wokenB);
    while (arrivedB.load() == 0) usleep(200);
    usleep(2000);  // both parked on addr now

    // CMP_REQUEUE with a wrong expected value must fail with EAGAIN.
    long r = guestfutex::requeue(&addr, 4, 0xDEADBEEF, &addr2, 1, 10);
    expect(r == -11, "CMP_REQUEUE wrong expected value -> -EAGAIN");

    // Correct expected value: wake 1 on addr, move the other to addr2.
    r = guestfutex::requeue(&addr, 4, 0, &addr2, 1, 10);
    expect(r == 2, "CMP_REQUEUE woke 1 and requeued 1 (returns 2)");
    usleep(2000);
    expect(wokenA.load() + wokenB.load() == 1, "exactly one waiter woke from addr");
    expect(addr2 == 0, "requeued waiter did not wake addr2 (futex value untouched)");

    // Wake the requeued waiter from the new address.
    r = guestfutex::invoke(&addr2, 1 /*FUTEX_WAKE*/, 1, nullptr, UINT32_MAX);
    expect(r == 1, "FUTEX_WAKE on target address wakes the requeued waiter");
    a.join();
    b.join();
    expect(wokenA.load() + wokenB.load() == 2, "both waiters finished");

    // REQUEUE(3) ignores the expected check entirely.
    std::thread c(waiter, &addr, &arrivedA, &wokenA);
    // a and b together arrived 2 times (a on arrivedA, b on arrivedB); wait
    // for c's arrival to make 3. Poll-sleep instead of yield-spinning.
    while (arrivedA.load() + arrivedB.load() < 3) usleep(200);
    usleep(2000);
    r = guestfutex::requeue(&addr, 3, 0x12345678, &addr2, 0, 5);
    expect(r == 1, "REQUEUE without wake requeues 1 (returns 1)");
    r = guestfutex::invoke(&addr2, 1, 1, nullptr, UINT32_MAX);
    expect(r == 1, "requeued waiter wakes on target");
    c.join();

    printf(failures ? "RESULT: %d failure(s)\n" : "RESULT: all passed\n", failures);
    return failures ? 1 : 0;
}
