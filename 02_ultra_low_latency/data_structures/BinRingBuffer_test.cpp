// Functional and concurrency tests for BinRingBuffer.hpp.
// Build: clang++ -std=c++2a -Wall -Wextra -Wpedantic -O2 -pthread BinRingBuffer_test.cpp -o bin_ringbuffer_test

#include "BinRingBuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <thread>

using muse2::util::BinRingBuffer;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// Deliberately not a power-of-two size, to exercise byte-wise copying.
struct Record {
    std::uint64_t seq;
    std::uint64_t check;  // always ~seq
    std::uint64_t pad;
};

void testSingleThreaded() {
    BinRingBuffer rb;
    rb.setCapacity(sizeof(Record), 5);  // rounds up to 8
    check(rb.getCapacity() == 8, "capacity rounded to power of two");
    check(rb.getElementSize() == sizeof(Record), "element size");

    Record out{};
    check(rb.empty(), "new ring is empty");
    check(!rb.tryPop(&out), "pop from empty fails");

    // Fill to capacity.
    for (std::uint64_t i = 0; i < 8; ++i) {
        Record r{i, ~i, 0};
        check(rb.tryPush(&r), "push below capacity succeeds");
    }
    check(rb.size() == 8, "size at capacity");
    Record extra{99, ~std::uint64_t{99}, 0};
    check(!rb.tryPush(&extra), "push when full fails");

    // FIFO order.
    for (std::uint64_t i = 0; i < 8; ++i) {
        check(rb.tryPop(&out) && out.seq == i && out.check == ~i, "FIFO order");
    }
    check(rb.empty(), "empty after draining");

    // Many wrap-arounds with interleaved push/pop.
    std::uint64_t next = 0;
    std::uint64_t expected = 0;
    for (int round = 0; round < 1000; ++round) {
        for (int i = 0; i < 3; ++i) {
            Record r{next, ~next, 0};
            check(rb.tryPush(&r), "push during wrap test");
            ++next;
        }
        for (int i = 0; i < 3; ++i) {
            check(rb.tryPop(&out) && out.seq == expected && out.check == ~expected, "order across wraps");
            ++expected;
        }
    }
    check(rb.empty(), "empty after wrap test");
}

void testMinimumCapacity() {
    BinRingBuffer rb;
    rb.setCapacity(sizeof(Record), 1);
    check(rb.getCapacity() == 1, "capacity 1 stays 1");
    Record r{1, ~std::uint64_t{1}, 0};
    Record out{};
    check(rb.tryPush(&r), "push into 1-slot ring");
    check(!rb.tryPush(&r), "second push into 1-slot ring fails");
    check(rb.tryPop(&out) && out.seq == 1, "pop from 1-slot ring");
}

void testSpscConcurrent() {
    constexpr std::uint64_t kCount = 5'000'000;

    BinRingBuffer rb;
    rb.setCapacity(sizeof(Record), 1024);  // small ring to force many wrap-arounds and full/empty transitions

    bool ordered = true;
    bool intact = true;

    std::thread producer([&rb] {
        for (std::uint64_t i = 0; i < kCount; ++i) {
            Record r{i, ~i, 0};
            while (!rb.tryPush(&r)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&] {
        Record out{};
        for (std::uint64_t i = 0; i < kCount; ++i) {
            while (!rb.tryPop(&out)) {
                std::this_thread::yield();
            }
            if (out.seq != i) ordered = false;
            if (out.check != ~out.seq) intact = false;
        }
    });

    producer.join();
    consumer.join();

    check(ordered, "SPSC: records arrive in order with no loss or duplication");
    check(intact, "SPSC: no corrupted records");
    check(rb.empty(), "SPSC: ring empty after all records consumed");
}

}  // namespace

int main() {
    testSingleThreaded();
    testMinimumCapacity();
    testSpscConcurrent();

    if (failures == 0) {
        std::puts("PASS all BinRingBuffer tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

