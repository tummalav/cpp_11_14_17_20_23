// Tests for ConcurrentAddOnlyArray.hpp: single-threaded behaviour, lifetime, and a concurrent run.
// Build: clang++ -std=c++2a -Wall -Wextra -Wpedantic -O2 -pthread ConcurrentAddOnlyArray_test.cpp -o concurrent_add_only_array_test

#include "ConcurrentAddOnlyArray.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

using muse2::util::ConcurrentAddOnlyArray;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Item {
    std::uint64_t value;
    std::uint64_t check;  // always ~value
    Item(std::uint64_t v) noexcept : value(v), check(~v) {}
};

// Counts live instances, to verify the destructor destroys every constructed element.
struct Counted {
    static inline std::atomic<int> live{0};
    int payload;
    explicit Counted(int p) noexcept : payload(p) { live.fetch_add(1, std::memory_order_relaxed); }
    Counted(const Counted& o) noexcept : payload(o.payload) { live.fetch_add(1, std::memory_order_relaxed); }
    ~Counted() { live.fetch_sub(1, std::memory_order_relaxed); }
};

void testSingleThreaded() {
    ConcurrentAddOnlyArray<Item> arr(4);
    check(arr.capacity() == 4, "capacity");
    check(arr.size() == 0, "starts empty");
    check(arr.get(0) == nullptr, "get on empty array returns nullptr");

    for (std::uint64_t i = 0; i < 4; ++i) {
        auto idx = arr.emplaceBack(i);
        check(idx.has_value() && *idx == i, "sequential append returns sequential index");
    }
    check(arr.size() == 4, "size after filling");
    check(!arr.emplaceBack(99).has_value(), "append to full array returns nullopt");
    check(arr.size() == 4, "size stays at capacity after failed append");

    for (std::uint64_t i = 0; i < 4; ++i) {
        const Item* item = arr.get(i);
        check(item != nullptr && item->value == i && item->check == ~i, "element contents");
        check(arr.isReady(i), "published element is ready");
    }
    check(arr.get(4) == nullptr, "get past capacity returns nullptr");

    // Pointers stay stable: no reallocation.
    const Item* first = arr.get(0);
    check(first == arr.get(0), "element address is stable");

    std::size_t visited = 0;
    arr.forEachReady([&](std::size_t idx, const Item& item) {
        check(item.value == idx, "forEachReady passes matching index and value");
        ++visited;
    });
    check(visited == 4, "forEachReady visits all published elements");
}

void testPushBackAndLifetime() {
    {
        ConcurrentAddOnlyArray<Counted> arr(8);
        Counted c(42);
        arr.pushBack(c);
        arr.emplaceBack(7);
        check(Counted::live.load() == 3, "constructed elements are live (plus the local)");
    }  // array destroyed
    check(Counted::live.load() == 0, "destructor destroys every published element");

    // Partially filled array: only constructed elements are destroyed.
    {
        ConcurrentAddOnlyArray<Counted> arr(16);
        for (int i = 0; i < 5; ++i) arr.emplaceBack(i);
    }
    check(Counted::live.load() == 0, "partially filled array cleaned up");
}

void testConcurrentAppend() {
    constexpr int kProducers = 8;
    constexpr std::uint64_t kPerProducer = 100'000;
    constexpr std::size_t kCapacity = kProducers * kPerProducer;

    ConcurrentAddOnlyArray<Item> arr(kCapacity);

    std::vector<std::thread> producers;
    std::atomic<std::uint64_t> failedAppends{0};
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&arr, &failedAppends, p] {
            for (std::uint64_t i = 0; i < kPerProducer; ++i) {
                const std::uint64_t tag = static_cast<std::uint64_t>(p) * kPerProducer + i;
                if (!arr.emplaceBack(tag).has_value()) {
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
                arr.forEachReady([&](std::size_t, const Item& item) {
                    if (item.check != ~item.value) torn.store(true, std::memory_order_relaxed);
                });
            }
        });
    }

    for (auto& t : producers) t.join();
    done.store(true, std::memory_order_release);
    for (auto& t : readers) t.join();

    check(failedAppends.load() == 0, "no append failed while capacity remained");
    check(arr.size() == kCapacity, "size equals total appends");
    check(!torn.load(), "readers never observed a partially built element");

    // Every tag appears exactly once: no lost or duplicated appends.
    std::vector<std::uint8_t> seen(kCapacity, 0);
    bool allReady = true;
    for (std::size_t i = 0; i < kCapacity; ++i) {
        const Item* item = arr.get(i);
        if (item == nullptr) {
            allReady = false;
            continue;
        }
        if (item->value < kCapacity) {
            seen[item->value] += 1;
        }
    }
    check(allReady, "all slots published");
    bool exactlyOnce = true;
    for (auto c : seen) exactlyOnce = exactlyOnce && c == 1;
    check(exactlyOnce, "every append present exactly once");
}

void testFullUnderContention() {
    // Capacity smaller than total attempts: exactly capacity succeed, the rest fail cleanly.
    constexpr std::size_t kCapacity = 1000;
    constexpr int kThreads = 6;
    constexpr int kAttemptsEach = 500;

    ConcurrentAddOnlyArray<Item> arr(kCapacity);
    std::atomic<std::size_t> successes{0};

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&arr, &successes, t] {
            for (int i = 0; i < kAttemptsEach; ++i) {
                if (arr.emplaceBack(static_cast<std::uint64_t>(t * kAttemptsEach + i)).has_value()) {
                    successes.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& th : threads) th.join();

    check(successes.load() == kCapacity, "exactly capacity appends succeed under contention");
    check(arr.size() == kCapacity, "size clamps to capacity");
}

}  // namespace

int main() {
    testSingleThreaded();
    testPushBackAndLifetime();
    testConcurrentAppend();
    testFullUnderContention();

    if (failures == 0) {
        std::puts("PASS all ConcurrentAddOnlyArray tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

