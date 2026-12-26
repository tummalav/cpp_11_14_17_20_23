// Tests for ConcurrentAddOnlyArray.hpp: single-threaded behaviour, lifetime, copy, and a concurrent run.
// Build: clang++ -std=c++2a -Wall -Wextra -Wpedantic -O2 -pthread ConcurrentAddOnlyArray_test.cpp -o concurrent_add_only_array_test

#include "ConcurrentAddOnlyArray.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

using muse2::ConcurrentAddOnlyArray;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Item {
    std::uint64_t value{0};
    std::uint64_t check{~std::uint64_t{0}};  // always ~value once constructed
    Item() = default;
    explicit Item(std::uint64_t v) noexcept : value(v), check(~v) {}
};

// Counts live instances, to verify construction, replacement, and destruction.
struct Counted {
    static inline std::atomic<int> live{0};
    int payload{0};
    Counted() noexcept { live.fetch_add(1, std::memory_order_relaxed); }
    explicit Counted(int p) noexcept : payload(p) { live.fetch_add(1, std::memory_order_relaxed); }
    Counted(const Counted& o) noexcept : payload(o.payload) { live.fetch_add(1, std::memory_order_relaxed); }
    Counted& operator=(const Counted& o) noexcept = default;
    ~Counted() { live.fetch_sub(1, std::memory_order_relaxed); }
};

void testSingleThreaded() {
    ConcurrentAddOnlyArray<Item, 4> arr;
    check(arr.size() == 0, "starts empty");

    for (std::uint64_t i = 0; i < 4; ++i) {
        check(arr.emplaceBack(i), "emplaceBack succeeds while capacity remains");
    }
    check(arr.size() == 4, "size after filling");
    check(!arr.emplaceBack(99), "emplaceBack on full array returns false");
    check(arr.size() == 4, "size stays at capacity after failed append");

    Item lval(10);
    check(!arr.pushBack(lval), "pushBack(T&) on full array returns false");
    check(!arr.pushBack(Item(11)), "pushBack(T&&) on full array returns false");

    std::size_t visited = 0;
    arr.forEach([&](const Item& item) {
        check(item.check == ~item.value, "element contents");
        check(item.value == visited, "forEach visits in append order");
        ++visited;
    });
    check(visited == 4, "forEach visits all published elements");
}

void testPushBackAndCopy() {
    ConcurrentAddOnlyArray<Item, 8> arr;
    Item a(1);
    Item b(2);
    check(arr.pushBack(a), "pushBack(T&) succeeds");
    check(arr.pushBack(std::move(b)), "pushBack(T&&) succeeds");
    check(arr.size() == 2, "size after two pushes");

    ConcurrentAddOnlyArray<Item, 8> copy(arr);
    check(copy.size() == 2, "copy constructor copies size");
    std::uint64_t sum = 0;
    copy.forEach([&](const Item& item) { sum += item.value; });
    check(sum == 3, "copy constructor copies values");
}

void testLifetime() {
    {
        ConcurrentAddOnlyArray<Counted, 8> arr;
        check(Counted::live.load() == 8, "all slots constructed up front");
        arr.emplaceBack(7);
        check(Counted::live.load() == 8, "emplaceBack replaces a slot without leaking");
        Counted c(42);
        arr.pushBack(c);
        check(Counted::live.load() == 9, "pushBack copies into a slot: 8 slots plus the local");
    }
    check(Counted::live.load() == 0, "destructor destroys every slot");
}

void testConcurrentAppend() {
    constexpr int kProducers = 8;
    constexpr std::uint64_t kPerProducer = 100'000;
    constexpr std::size_t kCapacity = kProducers * kPerProducer;

    auto arr = std::make_unique<ConcurrentAddOnlyArray<Item, kCapacity>>();

    std::vector<std::thread> producers;
    std::atomic<std::uint64_t> failedAppends{0};
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&arr, &failedAppends, p] {
            for (std::uint64_t i = 0; i < kPerProducer; ++i) {
                const std::uint64_t tag = static_cast<std::uint64_t>(p) * kPerProducer + i;
                if (!arr->emplaceBack(tag)) {
                    failedAppends.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    // Concurrent readers: every element they observe must be fully formed.
    std::atomic<bool> done{false};
    std::atomic<bool> torn{false};
    std::vector<std::thread> readers;
    for (int r = 0; r < 3; ++r) {
        readers.emplace_back([&] {
            while (!done.load(std::memory_order_acquire)) {
                arr->forEach([&](const Item& item) {
                    if (item.check != ~item.value) torn.store(true, std::memory_order_relaxed);
                });
            }
        });
    }

    for (auto& t : producers) t.join();
    done.store(true, std::memory_order_release);
    for (auto& t : readers) t.join();

    check(failedAppends.load() == 0, "no append failed while capacity remained");
    check(arr->size() == kCapacity, "size equals total appends");
    check(!torn.load(), "readers never observed a partially built element");

    // Every tag appears exactly once: no lost or duplicated appends.
    std::vector<std::uint8_t> seen(kCapacity, 0);
    arr->forEach([&](const Item& item) {
        if (item.value < kCapacity) seen[item.value] += 1;
    });
    bool exactlyOnce = true;
    for (auto c : seen) exactlyOnce = exactlyOnce && c == 1;
    check(exactlyOnce, "every append present exactly once");
}

void testFullUnderContention() {
    // Capacity smaller than total attempts: exactly capacity succeed, the rest fail cleanly.
    constexpr std::size_t kCapacity = 1000;
    constexpr int kThreads = 6;
    constexpr int kAttemptsEach = 500;

    auto arr = std::make_unique<ConcurrentAddOnlyArray<Item, kCapacity>>();
    std::atomic<std::size_t> successes{0};

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&arr, &successes, t] {
            for (int i = 0; i < kAttemptsEach; ++i) {
                if (arr->emplaceBack(static_cast<std::uint64_t>(t * kAttemptsEach + i))) {
                    successes.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& th : threads) th.join();

    check(successes.load() == kCapacity, "exactly capacity appends succeed under contention");
    check(arr->size() == kCapacity, "size clamps to capacity");
}

}  // namespace

int main() {
    testSingleThreaded();
    testPushBackAndCopy();
    testLifetime();
    testConcurrentAppend();
    testFullUnderContention();

    if (failures == 0) {
        std::puts("PASS all ConcurrentAddOnlyArray tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

