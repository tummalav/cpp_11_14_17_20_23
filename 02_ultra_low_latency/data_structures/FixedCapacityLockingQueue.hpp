//
// FixedCapacityLockingQueue: bounded, blocking, multi-producer/multi-consumer
// queue with a graceful shutdown mechanism.
//
// Unlike the lock-free structures elsewhere in this directory (BinRingBuffer,
// BinDisruptor, ...), this one is a conventional mutex + condition-variable
// queue: producers block in push() while the queue is full, consumers block
// in pop() while it is empty, and shutdown() wakes everyone up so a drained
// pipeline can terminate cleanly instead of blocking forever. Reach for this
// when ease of reasoning matters more than minimizing latency (e.g. a
// cross-thread control/command queue), and for the lock-free structures when
// the hot path does.
//
// RECONSTRUCTED from a garbled OCR/screen-capture transcription (IDE sidebar
// text and UI chrome were interleaved with the source and had to be
// discarded). The original stored elements in `boost::circular_buffer<T>`;
// that dependency is not used by any other component in this directory, so
// it is replaced below with a small internal placement-new ring buffer (the
// same storage technique `ConcurrentAddOnlyArray.hpp` uses), marked
// ASSUMPTION. Other items marked ASSUMPTION were illegible/ambiguous in the
// capture.
//
#pragma once

#include <atomic>
#include <cassert>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <new>
#include <utility>

namespace muse2::util {

enum class QueueStatus {
    OK,
    EMPTY,
    TIMEOUT,
    SHUTDOWN,
};

template <typename T>
class FixedCapacityLockingQueue {
public:
    FixedCapacityLockingQueue() = default;
    explicit FixedCapacityLockingQueue(std::size_t capacity) : m_queue(capacity) {}

    ~FixedCapacityLockingQueue() = default;

    FixedCapacityLockingQueue(const FixedCapacityLockingQueue&) = delete;
    FixedCapacityLockingQueue& operator=(const FixedCapacityLockingQueue&) = delete;

    // Not thread-safe with respect to concurrent push()/pop() on either queue:
    // only move a queue that no other thread is currently operating on.
    FixedCapacityLockingQueue(FixedCapacityLockingQueue&& o) noexcept : m_queue(std::move(o.m_queue)) {}
    FixedCapacityLockingQueue& operator=(FixedCapacityLockingQueue&& o) noexcept {
        if (this != &o) {
            m_queue = std::move(o.m_queue);
        }
        return *this;
    }

    [[nodiscard]] std::size_t capacity() const noexcept { return m_queue.capacity(); }

    [[nodiscard]] std::size_t size() const {
        const std::unique_lock<std::mutex> lock(m_mutex);
        return m_queue.size();
    }

    /** @brief Size without locking: racy under concurrent use; for diagnostics/metrics only. */
    [[nodiscard]] std::size_t unsafeSize() const noexcept { return m_queue.size(); }

    [[nodiscard]] bool empty() const {
        const std::unique_lock<std::mutex> lock(m_mutex);
        return m_queue.empty();
    }

    /** @brief Blocks while full. @return OK once pushed, or SHUTDOWN if shutdown() is called while waiting. */
    QueueStatus push(const T& t) { return pushImpl(t); }
    QueueStatus push(T&& t) { return pushImpl(std::move(t)); }

    /** @brief Blocks while empty. @return OK with *t set, or SHUTDOWN if shutdown() is called while waiting. */
    QueueStatus pop(T& t) {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (true) {
            if (!m_queue.empty()) {
                t = std::move(m_queue.front());
                m_queue.pop_front();
                m_cvNonFull.notify_one();
                return QueueStatus::OK;
            }
            if (m_shutdownRequested.test(std::memory_order_acquire)) {
                return QueueStatus::SHUTDOWN;
            }
            m_cvNonEmpty.wait(lock);
        }
    }

    /**
     * @brief Like pop(T&), but bounded by timeout.
     * @param timeout A non-positive duration means "check once, don't wait": returns EMPTY immediately
     *                if nothing is available. A positive duration waits up to that long, returning
     *                TIMEOUT if nothing arrived in time.
     */
    template <class TRep, class TPeriod>
    QueueStatus pop(T& t, const std::chrono::duration<TRep, TPeriod>& timeout) {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (true) {
            if (!m_queue.empty()) {
                t = std::move(m_queue.front());
                m_queue.pop_front();
                m_cvNonFull.notify_one();
                return QueueStatus::OK;
            }
            if (m_shutdownRequested.test(std::memory_order_acquire)) {
                return QueueStatus::SHUTDOWN;
            }
            if (timeout.count() > 0) {
                if (m_cvNonEmpty.wait_for(lock, timeout) == std::cv_status::timeout) {
                    return QueueStatus::TIMEOUT;
                }
                // Spurious or real wakeup: loop back and re-check the queue/shutdown flag.
            } else {
                return QueueStatus::EMPTY;
            }
        }
    }

    /**
     * @brief Non-blocking: pops the front element only if pred(front) is true.
     * @return OK if popped into t; SHUTDOWN if shutdown() was called; EMPTY otherwise -- which covers
     *         both "the queue is empty" and "the front element did not satisfy pred" (the two are not
     *         distinguishable from the return value alone; this mirrors the captured source).
     */
    template <typename TUnaryPred>
    QueueStatus nonBlockingPopIf(T& t, TUnaryPred&& pred) {
        const std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_queue.empty()) {
            if (std::forward<TUnaryPred>(pred)(std::as_const(m_queue.front()))) {
                t = std::move(m_queue.front());
                m_queue.pop_front();
                m_cvNonFull.notify_one();
                return QueueStatus::OK;
            }
            return QueueStatus::EMPTY;
        }
        if (m_shutdownRequested.test(std::memory_order_acquire)) {
            return QueueStatus::SHUTDOWN;
        }
        return QueueStatus::EMPTY;
    }

    /**
     * @brief Non-destructively inspects the front element without removing it. Blocks like pop(),
     *        with the same timeout semantics, but invokes func(const T&) instead of moving the element out.
     */
    template <class TRep, class TPeriod, typename TFunc>
        requires std::invocable<TFunc, const T&>
    QueueStatus lookupFront(TFunc&& func, const std::chrono::duration<TRep, TPeriod>& timeout) const {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (true) {
            if (!m_queue.empty()) {
                std::forward<TFunc>(func)(std::as_const(m_queue.front()));
                return QueueStatus::OK;
            }
            if (m_shutdownRequested.test(std::memory_order_acquire)) {
                return QueueStatus::SHUTDOWN;
            }
            if (timeout.count() > 0) {
                if (m_cvNonEmpty.wait_for(lock, timeout) == std::cv_status::timeout) {
                    return QueueStatus::TIMEOUT;
                }
            } else {
                return QueueStatus::EMPTY;
            }
        }
    }

    /** @brief Wakes every blocked push()/pop() so they return SHUTDOWN. Idempotent. */
    void shutdown() noexcept {
        m_shutdownRequested.test_and_set(std::memory_order_release);
        {
            // Not strictly required for correctness here (the flag is checked after waking, and the
            // predicate loop re-checks it), but taking the lock avoids a lost-wakeup race where a
            // waiter has just re-checked the (still clear) flag and is about to call wait() when this
            // notify fires.
            const std::unique_lock<std::mutex> lock(m_mutex);
        }
        m_cvNonFull.notify_all();
        m_cvNonEmpty.notify_all();
    }

    [[nodiscard]] bool isShutdownRequested() const noexcept { return m_shutdownRequested.test(std::memory_order_acquire); }

private:
    // ASSUMPTION: internal placement-new ring buffer, replacing the captured boost::circular_buffer<T>
    // (boost is not a dependency of any other component in this directory). Fixed capacity set at
    // construction; a default-constructed Ring has capacity 0 and is therefore always "full" (push is a
    // safe no-op rather than undefined behaviour), matching boost::circular_buffer(0)'s behaviour.
    class Ring {
    public:
        Ring() = default;
        explicit Ring(std::size_t capacity) : m_storage(capacity ? new Storage[capacity] : nullptr), m_capacity(capacity) {}

        ~Ring() { clear(); }

        Ring(const Ring&) = delete;
        Ring& operator=(const Ring&) = delete;

        Ring(Ring&& o) noexcept
            : m_storage(std::move(o.m_storage)), m_capacity(o.m_capacity), m_head(o.m_head), m_count(o.m_count) {
            o.m_capacity = 0;
            o.m_head = 0;
            o.m_count = 0;
        }
        Ring& operator=(Ring&& o) noexcept {
            if (this != &o) {
                clear();
                m_storage = std::move(o.m_storage);
                m_capacity = o.m_capacity;
                m_head = o.m_head;
                m_count = o.m_count;
                o.m_capacity = 0;
                o.m_head = 0;
                o.m_count = 0;
            }
            return *this;
        }

        [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity; }
        [[nodiscard]] std::size_t size() const noexcept { return m_count; }
        [[nodiscard]] bool empty() const noexcept { return m_count == 0; }
        [[nodiscard]] bool full() const noexcept { return m_count == m_capacity; }

        template <typename U>
        void push_back(U&& value) {
            assert(!full());
            if (m_capacity == 0) {
                return;  // always "full"; matches boost::circular_buffer(0) semantics, no UB
            }
            const std::size_t tail = (m_head + m_count) % m_capacity;
            ::new (static_cast<void*>(slot(tail))) T(std::forward<U>(value));
            ++m_count;
        }

        [[nodiscard]] T& front() noexcept {
            assert(!empty());
            return *slot(m_head);
        }
        [[nodiscard]] const T& front() const noexcept {
            assert(!empty());
            return *slot(m_head);
        }

        void pop_front() noexcept {
            assert(!empty());
            slot(m_head)->~T();
            m_head = m_capacity ? (m_head + 1) % m_capacity : 0;
            --m_count;
        }

    private:
        struct Storage {
            alignas(T) std::byte bytes[sizeof(T)];
        };

        [[nodiscard]] T* slot(std::size_t index) const noexcept {
            return std::launder(reinterpret_cast<T*>(const_cast<std::byte*>(m_storage[index].bytes)));
        }

        void clear() noexcept {
            while (!empty()) {
                pop_front();
            }
        }

        std::unique_ptr<Storage[]> m_storage;
        std::size_t m_capacity = 0;
        std::size_t m_head = 0;
        std::size_t m_count = 0;
    };

    template <typename U>
    QueueStatus pushImpl(U&& value) {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (true) {
            if (!m_queue.full()) {
                m_queue.push_back(std::forward<U>(value));
                m_cvNonEmpty.notify_one();
                return QueueStatus::OK;
            }
            if (m_shutdownRequested.test(std::memory_order_acquire)) {
                return QueueStatus::SHUTDOWN;
            }
            m_cvNonFull.wait(lock);
        }
    }

    std::atomic_flag m_shutdownRequested = ATOMIC_FLAG_INIT;
    Ring m_queue;
    mutable std::mutex m_mutex;
    mutable std::condition_variable m_cvNonFull;
    mutable std::condition_variable m_cvNonEmpty;
};

}  // namespace muse2::util

