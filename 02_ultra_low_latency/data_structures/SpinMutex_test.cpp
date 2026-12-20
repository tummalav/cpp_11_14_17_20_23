// Functional and concurrency tests for SpinMutex.hpp.
// Build: clang++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread SpinMutex_test.cpp -o spinmutex_test

#include "SpinMutex.hpp"

#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

using muse2::util::SpinMutex;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

void testBasicLockUnlock() {
    SpinMutex m;
    check(m.try_lock(), "try_lock succeeds when unlocked");
    check(!m.try_lock(), "try_lock fails when already locked");
    m.unlock();
    check(m.try_lock(), "try_lock succeeds again after unlock");
    m.unlock();
}

void testWorksWithScopedLock() {
    SpinMutex m;
    {
        const std::scoped_lock lock(m);
        check(!m.try_lock(), "mutex is held while scoped_lock is alive");
    }
    check(m.try_lock(), "mutex released after scoped_lock destructs");
    m.unlock();
}

void testWorksWithLockGuard() {
    SpinMutex m;
    {
        const std::lock_guard<SpinMutex> lock(m);
        check(!m.try_lock(), "mutex is held while lock_guard is alive");
    }
    check(m.try_lock(), "mutex released after lock_guard destructs");
    m.unlock();
}

void testMutualExclusionUnderContention() {
    SpinMutex m;
    long counter = 0;  // not atomic: correctness here depends entirely on the mutex
    constexpr int kThreads = 8;
    constexpr int kIncrementsPerThread = 50'000;

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < kIncrementsPerThread; ++i) {
                const std::scoped_lock lock(m);
                ++counter;
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }

    check(counter == static_cast<long>(kThreads) * kIncrementsPerThread,
          "every increment was mutually exclusive: final count matches expected total");
}

}  // namespace

int main() {
    testBasicLockUnlock();
    testWorksWithScopedLock();
    testWorksWithLockGuard();
    testMutualExclusionUnderContention();

    if (failures == 0) {
        std::puts("PASS all SpinMutex tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

