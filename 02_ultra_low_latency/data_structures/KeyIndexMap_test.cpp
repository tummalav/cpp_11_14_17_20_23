// Functional and concurrency tests for KeyIndexMap.hpp.
// Build: clang++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread KeyIndexMap_test.cpp -o keyindexmap_test

#include "KeyIndexMap.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

using muse2::util::KeyIndexMap;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

using Map = KeyIndexMap<std::int32_t, std::int64_t>;

// A small, trivially-destructible key type with a 2-argument constructor, to exercise the
// variadic getIndex(TArgs&&...) overload (which requires sizeof...(TArgs) > 1).
struct Pair {
    std::int32_t a;
    std::int32_t b;
    bool operator==(const Pair& o) const noexcept { return a == o.a && b == o.b; }
};

}  // namespace

namespace std {
template <>
struct hash<Pair> {
    std::size_t operator()(const Pair& p) const noexcept {
        return std::hash<std::int64_t>{}((static_cast<std::int64_t>(p.a) << 32) ^ static_cast<std::uint32_t>(p.b));
    }
};
}  // namespace std

namespace {

// RAII owner for an aligned raw buffer, for tests that exercise the externally-supplied-memory path.
struct AlignedBuffer {
    void* ptr = nullptr;
    std::size_t alignment = 0;

    AlignedBuffer(std::size_t size, std::size_t align) : alignment(align) {
        ptr = ::operator new(size, std::align_val_t(align));
    }
    ~AlignedBuffer() { ::operator delete(ptr, std::align_val_t(alignment)); }
    AlignedBuffer(const AlignedBuffer&) = delete;
    AlignedBuffer& operator=(const AlignedBuffer&) = delete;
};

void testCalcRequiredMemSize() {
    const std::size_t sizeFor4 = Map::calcRequiredMemSize(4);
    const std::size_t sizeFor8 = Map::calcRequiredMemSize(8);
    check(sizeFor8 - sizeFor4 == 4 * sizeof(std::int64_t), "required size scales linearly with capacity");
    check(Map::REQUIRED_STORAGE_ALIGNMENT >= alignof(std::int64_t), "storage alignment covers the key type");
}

void testInternallyAllocatedBasics() {
    Map map(nullptr, 4);
    check(map.isInitialized(), "internally-allocated map is initialized");
    check(map.getCapacity() == 4, "capacity");
    check(map.getSize() == 0, "starts empty");

    check(!map.hasKey(100), "unknown key: hasKey false");

    const auto i0 = map.getIndex(static_cast<std::int64_t>(100));
    const auto i1 = map.getIndex(static_cast<std::int64_t>(200));
    const auto i2 = map.getIndex(static_cast<std::int64_t>(300));
    check(i0 == 0 && i1 == 1 && i2 == 2, "indices assigned densely in insertion order");
    check(map.getSize() == 3, "size reflects distinct keys inserted");

    check(map.hasKey(100) && map.hasKey(200) && map.hasKey(300), "hasKey true for inserted keys");
    check(map.getKey(0) == 100 && map.getKey(1) == 200 && map.getKey(2) == 300, "getKey returns the original keys in order");

    // Re-inserting an existing key must return the same index, without growing size.
    check(map.getIndex(static_cast<std::int64_t>(200)) == i1, "re-inserting an existing key returns its existing index");
    check(map.getSize() == 3, "size unchanged after re-inserting an existing key");

    check(map.lookupIndex(300) == i2, "lookupIndex finds an existing key");
    bool threw = false;
    try {
        (void)map.lookupIndex(999);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "lookupIndex throws for an unknown key");
}

void testAtCapacityThrows() {
    Map map(nullptr, 2);
    map.getIndex(static_cast<std::int64_t>(1));
    map.getIndex(static_cast<std::int64_t>(2));
    check(map.getSize() == 2, "filled to capacity");

    bool threw = false;
    try {
        map.getIndex(static_cast<std::int64_t>(3));  // a third, distinct key: must throw
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "getIndex throws once capacity distinct keys are present");
    check(map.getSize() == 2, "size unchanged after a failed insert");

    // Re-looking-up an already-present key must still work even when full.
    check(map.getIndex(static_cast<std::int64_t>(1)) == 0, "existing key still resolvable once at capacity");
}

void testVariadicGetIndexConstructsKeyInPlace() {
    KeyIndexMap<std::int32_t, Pair> map(nullptr, 4);
    const auto i0 = map.getIndex(1, 2);  // 2 args: constructs Pair{1, 2} in place
    const auto i1 = map.getIndex(3, 4);
    const auto i0Again = map.getIndex(Pair{1, 2});  // single-arg overload: lookup/dedup
    check(i0 == 0 && i1 == 1, "variadic getIndex assigns dense indices");
    check(i0Again == i0, "variadic-constructed key dedups against the single-key overload");
    check(map.getKey(0) == (Pair{1, 2}) && map.getKey(1) == (Pair{3, 4}), "stored keys match");
}

void testExternalBufferCreateAndAttach() {
    constexpr std::int32_t kCapacity = 4;
    AlignedBuffer buffer(Map::calcRequiredMemSize(kCapacity), Map::REQUIRED_STORAGE_ALIGNMENT);

    Map creator(buffer.ptr, kCapacity);
    creator.getIndex(static_cast<std::int64_t>(10));
    creator.getIndex(static_cast<std::int64_t>(20));

    // Attach a second, independent handle to the same underlying memory.
    Map attached(buffer.ptr);
    check(attached.isInitialized(), "attached handle is initialized");
    check(attached.getCapacity() == kCapacity, "attached handle sees the same capacity");
    check(attached.getSize() == 2, "attached handle sees keys inserted before it attached");
    check(attached.hasKey(10) && attached.hasKey(20), "attached handle's cache picks up pre-existing keys");
    check(attached.lookupIndex(20) == 1, "attached handle resolves indices consistently with the creator");

    // A key inserted through the creator after attach must become visible to the attached
    // handle's cache the next time it looks something up (topOffCache absorbs it).
    const auto i2 = creator.getIndex(static_cast<std::int64_t>(30));
    check(attached.lookupIndex(30) == i2, "attached handle observes keys appended by the creator after attaching");

    // Neither handle owns the externally-supplied buffer, so destruction must not free it;
    // the AlignedBuffer RAII wrapper is the sole owner.
}

void testMoveConstructAndAssign() {
    Map map(nullptr, 4);
    map.getIndex(static_cast<std::int64_t>(1));
    map.getIndex(static_cast<std::int64_t>(2));

    Map moved(std::move(map));
    check(!map.isInitialized(), "moved-from map is no longer initialized");
    check(moved.isInitialized(), "moved-to map is initialized");
    check(moved.getSize() == 2, "moved-to map preserves size");
    check(moved.hasKey(1) && moved.hasKey(2), "moved-to map preserves the key cache");

    Map other(nullptr, 2);
    other.getIndex(static_cast<std::int64_t>(999));
    Map dest(nullptr, 4);
    dest = std::move(other);
    check(!other.isInitialized(), "moved-from (assignment) map is no longer initialized");
    check(dest.getCapacity() == 2, "move-assignment transfers the moved-from map's storage/capacity");
    check(dest.hasKey(999), "move-assignment transfers contents");
}

void testConcurrentGetIndexNoDuplicateIndices() {
    constexpr std::int32_t kDistinctKeys = 100;
    constexpr int kThreads = 8;

    Map map(nullptr, kDistinctKeys);

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&map] {
            // Every thread requests the same set of keys repeatedly; getIndex must dedup
            // consistently across threads under contention.
            for (int round = 0; round < 200; ++round) {
                for (std::int64_t k = 0; k < kDistinctKeys; ++k) {
                    (void)map.getIndex(k);
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }

    check(map.getSize() == kDistinctKeys, "exactly kDistinctKeys entries exist after concurrent insertion");

    // Every index in [0, size) must correspond to a unique key, and every key [0, kDistinctKeys)
    // must resolve back to a consistent index.
    std::set<std::int64_t> seenKeys;
    for (std::int32_t i = 0; i < map.getSize(); ++i) {
        seenKeys.insert(map.getKey(i));
    }
    check(static_cast<std::int32_t>(seenKeys.size()) == kDistinctKeys, "no duplicate keys in the storage array");

    for (std::int64_t k = 0; k < kDistinctKeys; ++k) {
        check(map.getKey(map.lookupIndex(k)) == k, "every key's index resolves back to itself");
    }
}

}  // namespace

int main() {
    testCalcRequiredMemSize();
    testInternallyAllocatedBasics();
    testAtCapacityThrows();
    testVariadicGetIndexConstructsKeyInPlace();
    testExternalBufferCreateAndAttach();
    testMoveConstructAndAssign();
    testConcurrentGetIndexNoDuplicateIndices();

    if (failures == 0) {
        std::puts("PASS all KeyIndexMap tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

