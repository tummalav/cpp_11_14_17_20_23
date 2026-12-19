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
    BinLVC lvc;
    lvc.setCapacity(sizeof(Quote), 3);
    check(lvc.getKeyCount() == 3, "key count");
    check(lvc.getElementSize() == static_cast<BinLVC::ElementSize>(sizeof(Quote)), "element size");

    Quote out{};
    check(!lvc.hasValue(0), "empty key has no value");
    check(!lvc.read(0, &out), "read of never-written key returns false");

    Quote q1{1, ~std::uint64_t{1}};
    lvc.write(0, &q1);
    check(lvc.hasValue(0), "written key has value");
    check(lvc.read(0, &out) && out.seq == 1 && out.check == ~std::uint64_t{1}, "read back first value");

    Quote q2{2, ~std::uint64_t{2}};
    lvc.write(0, &q2);  // overwrite keeps only the latest
    check(lvc.read(0, &out) && out.seq == 2, "latest value wins");

    // Keys are independent.
    check(!lvc.hasValue(1) && !lvc.hasValue(2), "other keys untouched");
    Quote q3{30, ~std::uint64_t{30}};
    lvc.write(2, &q3);
    check(lvc.read(2, &out) && out.seq == 30, "key 2 value");
    check(lvc.read(0, &out) && out.seq == 2, "key 0 unaffected by key 2");
    check(!lvc.read(1, &out), "key 1 still empty");

    // Repeated reads are stable and non-destructive.
    for (int i = 0; i < 100; ++i) {
        check(lvc.read(0, &out) && out.seq == 2, "repeated read stable");
    }
}

void testWideRecord() {
    BinLVC lvc;
    lvc.setCapacity(sizeof(Wide), 2);
    Wide w{};
    w.seq = 7;
    for (auto& f : w.fill) f = 7;
    lvc.write(1, &w);

    Wide out{};
    check(lvc.read(1, &out), "wide read succeeds");
    bool allEqual = out.seq == 7;
    for (auto f : out.fill) allEqual = allEqual && f == 7;
    check(allEqual, "wide record copied intact");
}

void testConcurrent() {
    // Two keys, each with one writer, plus readers checking consistency and monotonicity.
    constexpr int kKeys = 2;
    constexpr std::uint64_t kWrites = 300'000;
    constexpr int kReaders = 3;

    BinLVC lvc;
    lvc.setCapacity(sizeof(Wide), kKeys);

    std::atomic<bool> torn{false};
    std::atomic<bool> nonMonotonic{false};
    std::atomic<bool> done{false};

    std::vector<std::thread> writers;
    for (int k = 0; k < kKeys; ++k) {
        writers.emplace_back([&lvc, k] {
            Wide w{};
            for (std::uint64_t i = 1; i <= kWrites; ++i) {
                w.seq = i;
                for (auto& f : w.fill) f = i;
                lvc.write(k, &w);
            }
        });
    }

    std::vector<std::thread> readers;
    for (int r = 0; r < kReaders; ++r) {
        readers.emplace_back([&, r] {
            const int key = r % kKeys;
            std::uint64_t last = 0;
            Wide out{};
            while (!done.load(std::memory_order_acquire)) {
                if (!lvc.read(key, &out)) {
                    continue;
                }
                bool ok = true;
                for (auto f : out.fill) ok = ok && f == out.seq;
                if (!ok) torn.store(true);
                if (out.seq < last) nonMonotonic.store(true);
                last = out.seq;
            }
        });
    }

    for (auto& t : writers) t.join();
    done.store(true, std::memory_order_release);
    for (auto& t : readers) t.join();

    check(!torn.load(), "no torn reads under concurrent writes");
    check(!nonMonotonic.load(), "readers see non-decreasing sequence");

    Wide last{};
    for (int k = 0; k < kKeys; ++k) {
        check(lvc.read(k, &last) && last.seq == kWrites, "final value is the last write");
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

