// Functional and concurrency tests for BinLVC.hpp.
// Build: clang++ -std=c++2a -Wall -Wextra -Wpedantic -O2 -pthread BinLVC_test.cpp -o bin_lvc_test

#include "BinLVC.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using muse2::util::BinLVC;
using muse2::util::Local;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Quote {
    std::uint64_t seq;
    std::uint64_t check;  // always ~seq
};

// Large record: every field equals seq, so a torn copy is detectable.
struct Wide {
    std::uint64_t seq;
    std::uint64_t fill[30];
};

void testSingleThreaded() {
    BinLVC<> lvc(Local{}, 3, static_cast<std::int32_t>(sizeof(Quote)));

    auto r0 = lvc.getReadHandle(0);
    auto w0 = lvc.getWriteHandle(0);
    Quote out{};

    check(!r0.isFilled(), "empty key is not filled");
    check(!std::get<0>(r0.read([&](const void* p) noexcept { std::memcpy(&out, p, sizeof out); })),
          "read of never-written key reports not filled");

    Quote q1{1, ~std::uint64_t{1}};
    w0.write([&q1](void* p) noexcept { std::memcpy(p, &q1, sizeof q1); });
    check(r0.isFilled(), "written key is filled");
    auto [ok1, seq1] = r0.read([&](const void* p) noexcept { std::memcpy(&out, p, sizeof out); });
    check(ok1 && seq1 == 1 && out.seq == 1 && out.check == ~std::uint64_t{1}, "read back first value");

    Quote q2{2, ~std::uint64_t{2}};
    w0.write([&q2](void* p) noexcept { std::memcpy(p, &q2, sizeof q2); });
    auto [ok2, seq2] = r0.read([&](const void* p) noexcept { std::memcpy(&out, p, sizeof out); });
    check(ok2 && seq2 == 2 && out.seq == 2, "latest value wins");

    // Keys are independent.
    check(!lvc.getReadHandle(1).isFilled() && !lvc.getReadHandle(2).isFilled(), "other keys untouched");

    // Locking.
    auto w1 = lvc.getWriteHandle(1);
    check(w1.try_lock(), "try_lock on unlocked key succeeds");
    check(w1.is_locked(), "key reports locked");
    check(!w1.try_lock(), "try_lock on locked key fails");
    w1.unlock();
    check(!w1.is_locked(), "key unlocked");

    // Clear.
    w0.clear();
    check(!r0.isFilled(), "clear removes filled flag");
}

void testWideRecord() {
    BinLVC<> lvc(Local{}, 2, static_cast<std::int32_t>(sizeof(Wide)));
    Wide w{};
    w.seq = 7;
    for (auto& f : w.fill) f = 7;
    lvc.getWriteHandle(1).write([&w](void* p) noexcept { std::memcpy(p, &w, sizeof w); });

    Wide out{};
    auto [ok, seq] = lvc.getReadHandle(1).read([&](const void* p) noexcept { std::memcpy(&out, p, sizeof out); });
    check(ok, "wide read succeeds");
    bool allEqual = out.seq == 7;
    for (auto f : out.fill) allEqual = allEqual && f == 7;
    check(allEqual, "wide record copied intact");
}

void testConcurrent() {
    // Two keys, each with one writer, plus readers checking consistency and monotonicity.
    constexpr int kKeys = 2;
    constexpr std::uint64_t kWrites = 300'000;
    constexpr int kReaders = 3;

    BinLVC<> lvc(Local{}, kKeys, static_cast<std::int32_t>(sizeof(Wide)));

    std::atomic<bool> torn{false};
    std::atomic<bool> nonMonotonic{false};
    std::atomic<bool> done{false};

    std::vector<std::thread> writers;
    for (int k = 0; k < kKeys; ++k) {
        writers.emplace_back([&lvc, k] {
            auto handle = lvc.getWriteHandle(k);
            Wide w{};
            for (std::uint64_t i = 1; i <= kWrites; ++i) {
                w.seq = i;
                for (auto& f : w.fill) f = i;
                handle.write([&w](void* p) noexcept { std::memcpy(p, &w, sizeof w); });
            }
        });
    }

    std::vector<std::thread> readers;
    for (int r = 0; r < kReaders; ++r) {
        readers.emplace_back([&, r] {
            auto handle = lvc.getReadHandle(r % kKeys);
            std::uint64_t last = 0;
            Wide out{};
            while (!done.load(std::memory_order_acquire)) {
                auto [ok, seq] = handle.read([&](const void* p) noexcept { std::memcpy(&out, p, sizeof out); });
                if (!ok) {
                    continue;
                }
                bool consistent = true;
                for (auto f : out.fill) consistent = consistent && f == out.seq;
                if (!consistent) torn.store(true);
                if (static_cast<std::uint64_t>(seq) < last) nonMonotonic.store(true);
                last = static_cast<std::uint64_t>(seq);
            }
        });
    }

    for (auto& t : writers) t.join();
    done.store(true, std::memory_order_release);
    for (auto& t : readers) t.join();

    check(!torn.load(), "no torn reads under concurrent writes");
    check(!nonMonotonic.load(), "readers see non-decreasing sequence");

    for (int k = 0; k < kKeys; ++k) {
        Wide last{};
        auto [ok, seq] = lvc.getReadHandle(k).read([&](const void* p) noexcept { std::memcpy(&last, p, sizeof last); });
        check(ok && last.seq == kWrites, "final value is the last write");
    }
}

}  // namespace

int main() {
    testSingleThreaded();
    testWideRecord();
    testConcurrent();

    if (failures == 0) {
        std::puts("PASS all BinLVC tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

