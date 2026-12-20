// Functional and concurrency tests for FixedCapacityLockingQueue.hpp.
// Build: clang++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread FixedCapacityLockingQueue_test.cpp -o fclq_test

#include "FixedCapacityLockingQueue.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <set>
#include <thread>
#include <vector>

using muse2::util::FixedCapacityLockingQueue;
using muse2::util::QueueStatus;
using namespace std::chrono_literals;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

void testBasicPushPop() {
    FixedCapacityLockingQueue<int> q(3);
    check(q.capacity() == 3, "capacity");
    check(q.empty(), "starts empty");
    check(q.size() == 0, "starts size 0");

    check(q.push(1) == QueueStatus::OK, "push 1");
    check(q.push(2) == QueueStatus::OK, "push 2");
    check(q.push(3) == QueueStatus::OK, "push 3 (fills queue)");
    check(q.size() == 3, "size after filling");
    check(q.unsafeSize() == 3, "unsafeSize after filling");

    int out = 0;
    check(q.pop(out) == QueueStatus::OK && out == 1, "pop returns FIFO order: 1");
    check(q.pop(out) == QueueStatus::OK && out == 2, "pop returns FIFO order: 2");
    check(q.pop(out) == QueueStatus::OK && out == 3, "pop returns FIFO order: 3");
    check(q.empty(), "empty after draining");
}

void testNonPositiveTimeoutIsNonBlockingEmpty() {
    FixedCapacityLockingQueue<int> q(2);
    int out = 0;
    // Non-positive timeout: must return immediately without blocking.
    check(q.pop(out, 0ms) == QueueStatus::EMPTY, "zero timeout on empty queue returns EMPTY immediately");
    check(q.pop(out, -5ms) == QueueStatus::EMPTY, "negative timeout on empty queue returns EMPTY immediately");

    q.push(42);
    check(q.pop(out, 0ms) == QueueStatus::OK && out == 42, "zero timeout still returns an available item");
}

void testPositiveTimeoutTimesOut() {
    FixedCapacityLockingQueue<int> q(2);
    int out = 0;
    const auto start = std::chrono::steady_clock::now();
    const auto status = q.pop(out, 50ms);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    check(status == QueueStatus::TIMEOUT, "positive timeout on empty queue returns TIMEOUT");
    check(elapsed >= 40ms, "timeout waited roughly the requested duration");
}

void testPositiveTimeoutSucceedsWhenItemArrives() {
    FixedCapacityLockingQueue<int> q(2);
    std::thread producer([&q] {
        std::this_thread::sleep_for(20ms);
        q.push(7);
    });
    int out = 0;
    check(q.pop(out, 2s) == QueueStatus::OK && out == 7, "pop with timeout succeeds once an item arrives");
    producer.join();
}

void testBlockingPushUnblockedByPop() {
    FixedCapacityLockingQueue<int> q(1);
    check(q.push(1) == QueueStatus::OK, "fill the single slot");

    std::atomic<bool> pushReturned{false};
    std::thread producer([&] {
        check(q.push(2) == QueueStatus::OK, "blocked push eventually succeeds");
        pushReturned.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(20ms);
    check(!pushReturned.load(std::memory_order_acquire), "push is still blocked while queue is full");

    int out = 0;
    check(q.pop(out) == QueueStatus::OK && out == 1, "pop frees a slot");
    producer.join();
    check(pushReturned.load(std::memory_order_acquire), "push unblocked after pop");

    check(q.pop(out) == QueueStatus::OK && out == 2, "the blocked push's value is now in the queue");
}

void testShutdownUnblocksPushAndPop() {
    FixedCapacityLockingQueue<int> q(1);
    check(q.push(1) == QueueStatus::OK, "fill the single slot");

    std::atomic<QueueStatus> pushStatus{QueueStatus::OK};
    std::atomic<QueueStatus> popStatus{QueueStatus::OK};
    std::atomic<bool> pushDone{false};
    std::atomic<bool> popDone{false};

    // Blocked push: queue is full.
    std::thread producer([&] {
        pushStatus.store(q.push(2), std::memory_order_relaxed);
        pushDone.store(true, std::memory_order_release);
    });

    FixedCapacityLockingQueue<int> emptyQ(1);
    // Blocked pop on a *different*, empty queue.
    std::thread consumer([&] {
        int out = 0;
        popStatus.store(emptyQ.pop(out), std::memory_order_relaxed);
        popDone.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(20ms);
    check(!pushDone.load(std::memory_order_acquire), "producer still blocked before shutdown");
    check(!popDone.load(std::memory_order_acquire), "consumer still blocked before shutdown");

    q.shutdown();
    emptyQ.shutdown();

    producer.join();
    consumer.join();

    check(pushStatus.load() == QueueStatus::SHUTDOWN, "blocked push returns SHUTDOWN after shutdown()");
    check(popStatus.load() == QueueStatus::SHUTDOWN, "blocked pop returns SHUTDOWN after shutdown()");
    check(q.isShutdownRequested(), "isShutdownRequested() reflects shutdown()");
}

void testNonBlockingPopIf() {
    FixedCapacityLockingQueue<int> q(4);
    int out = -1;
    check(q.nonBlockingPopIf(out, [](const int&) { return true; }) == QueueStatus::EMPTY,
          "nonBlockingPopIf on empty queue returns EMPTY");

    q.push(10);
    check(q.nonBlockingPopIf(out, [](const int& v) { return v == 99; }) == QueueStatus::EMPTY,
          "nonBlockingPopIf leaves the item when the predicate is false");
    check(q.size() == 1, "item not removed when predicate is false");

    check(q.nonBlockingPopIf(out, [](const int& v) { return v == 10; }) == QueueStatus::OK && out == 10,
          "nonBlockingPopIf removes the item when the predicate is true");
    check(q.empty(), "item removed after a matching nonBlockingPopIf");
}

void testLookupFrontDoesNotRemove() {
    FixedCapacityLockingQueue<int> q(4);
    int out = 0;
    // Non-positive timeout on empty queue: EMPTY, no block.
    check(q.lookupFront([](const int&) {}, 0ms) == QueueStatus::EMPTY, "lookupFront on empty queue returns EMPTY");

    q.push(5);
    int seen = -1;
    check(q.lookupFront([&](const int& v) { seen = v; }, 0ms) == QueueStatus::OK && seen == 5,
          "lookupFront observes the front element");
    check(q.size() == 1, "lookupFront does not remove the element");
    check(q.pop(out) == QueueStatus::OK && out == 5, "element is still poppable after lookupFront");
}

void testMoveConstructAndAssign() {
    FixedCapacityLockingQueue<int> q(2);
    q.push(1);
    q.push(2);

    FixedCapacityLockingQueue<int> moved(std::move(q));
    check(moved.capacity() == 2, "moved-to queue has the original capacity");
    int out = 0;
    check(moved.pop(out) == QueueStatus::OK && out == 1, "moved-to queue preserves contents (1)");
    check(moved.pop(out) == QueueStatus::OK && out == 2, "moved-to queue preserves contents (2)");

    FixedCapacityLockingQueue<int> other(5);
    other.push(100);
    FixedCapacityLockingQueue<int> dest(3);
    dest = std::move(other);
    check(dest.capacity() == 5, "move-assignment transfers capacity");
    check(dest.pop(out) == QueueStatus::OK && out == 100, "move-assignment transfers contents");
}

void testMpscStressAllItemsReceivedExactlyOnce() {
    constexpr int kProducers = 4;
    constexpr int kPerProducer = 20'000;
    constexpr int kTotal = kProducers * kPerProducer;

    FixedCapacityLockingQueue<int> q(256);

    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&q, p] {
            for (int i = 0; i < kPerProducer; ++i) {
                const int tag = p * kPerProducer + i;
                while (q.push(tag) == QueueStatus::EMPTY) {
                    // push() never returns EMPTY; this branch exists only to keep intent explicit.
                }
            }
        });
    }

    std::vector<int> received;
    received.reserve(kTotal);
    std::thread consumer([&] {
        int out = 0;
        while (static_cast<int>(received.size()) < kTotal) {
            if (q.pop(out, 1s) == QueueStatus::OK) {
                received.push_back(out);
            }
        }
    });

    for (auto& t : producers) {
        t.join();
    }
    consumer.join();

    check(static_cast<int>(received.size()) == kTotal, "consumer received every produced item");
    std::set<int> uniq(received.begin(), received.end());
    check(static_cast<int>(uniq.size()) == kTotal, "no item was lost or duplicated");
}

}  // namespace

int main() {
    testBasicPushPop();
    testNonPositiveTimeoutIsNonBlockingEmpty();
    testPositiveTimeoutTimesOut();
    testPositiveTimeoutSucceedsWhenItemArrives();
    testBlockingPushUnblockedByPop();
    testShutdownUnblocksPushAndPop();
    testNonBlockingPopIf();
    testLookupFrontDoesNotRemove();
    testMoveConstructAndAssign();
    testMpscStressAllItemsReceivedExactlyOnce();

    if (failures == 0) {
        std::puts("PASS all FixedCapacityLockingQueue tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

