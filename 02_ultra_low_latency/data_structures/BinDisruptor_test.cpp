// Functional tests for BinDisruptor.hpp.
// Build: clang++ -std=c++2a -Wall -Wextra -Wpedantic -O2 -pthread BinDisruptor_test.cpp -o bin_disruptor_test

#include "BinDisruptor.hpp"

#include <cstdint>
#include <cstdio>
#include <thread>

using muse2::util::BinDisruptor;

int main() {
    // Single-threaded functional checks.
    {
        BinDisruptor d;
        d.setCapacity(sizeof(std::int64_t), 4);
        auto r = d.addReader();
        d.start();
        for (std::int64_t i = 0; i < 4; ++i) {
            if (!d.tryWrite([i](void* p) noexcept { *static_cast<std::int64_t*>(p) = i; })) {
                std::puts("FAIL tryWrite");
                return 1;
            }
        }
        if (d.tryWrite([](void*) noexcept {})) {
            std::puts("FAIL: should be full");
            return 1;
        }
        std::int64_t sum = 0;
        for (int i = 0; i < 4; ++i) {
            if (!r.read([&](const void* p) noexcept { sum += *static_cast<const std::int64_t*>(p); })) {
                std::puts("FAIL read");
                return 1;
            }
        }
        if (sum != 6) {
            std::puts("FAIL sum");
            return 1;
        }
        if (r.read([](const void*) noexcept {})) {
            std::puts("FAIL: should be empty");
            return 1;
        }
        d.stop();
        if (d.write([](void*) noexcept {})) {
            std::puts("FAIL: write after stop");
            return 1;
        }
    }

    // Producer/consumer with blocking write and readMany; checks ordering.
    {
        constexpr std::int64_t kCount = 1'000'000;
        BinDisruptor d;
        d.setCapacity(sizeof(std::int64_t), 1024);
        auto r = d.addReader();
        d.start();
        std::thread producer([&] {
            for (std::int64_t i = 0; i < kCount; ++i) {
                d.write([i](void* p) noexcept { *static_cast<std::int64_t*>(p) = i; });
            }
        });
        std::int64_t expected = 0;
        bool ordered = true;
        while (expected < kCount) {
            const std::size_t got = r.readMany(256, [&](const void* p) {
                if (*static_cast<const std::int64_t*>(p) != expected) {
                    ordered = false;
                }
                ++expected;
            });
            if (got == 0) {
                std::this_thread::yield();
            }
        }
        producer.join();
        if (!ordered) {
            std::puts("FAIL ordering");
            return 1;
        }
        std::puts("PASS producer/consumer ordering with readMany");
    }

    std::puts("PASS single-thread checks");
    return 0;
}

