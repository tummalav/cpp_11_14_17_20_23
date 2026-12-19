//
// BinRingBuffer: bounded lock-free SPSC ring buffer of fixed-size binary records.
//
// Contract:
//   - Exactly one producer thread calls tryPush(); exactly one consumer thread calls tryPop().
//   - Never blocks, never allocates after setCapacity(). Suitable for hot paths.
//   - Records are copied byte-wise (trivially copyable data).
//
// Design:
//   - Capacity is rounded up to a power of two so indexing is a mask.
//   - head (producer) and tail (consumer) live on separate cache lines.
//   - Each side caches the other side's index and only reloads it when the
//     cached value says the buffer looks full/empty.
//   - Acquire/release ordering on head/tail publishes the copied bytes.
//
#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace muse2::util {

class BinRingBuffer {
public:
    using ElementSize = std::size_t;

    static constexpr std::size_t kCacheLine = 64;

    BinRingBuffer() = default;
    BinRingBuffer(const BinRingBuffer&) = delete;
    BinRingBuffer(BinRingBuffer&&) = delete;
    BinRingBuffer& operator=(const BinRingBuffer&) = delete;
    BinRingBuffer& operator=(BinRingBuffer&&) = delete;
    ~BinRingBuffer() = default;

    /**
     * @brief Allocates the ring. Must be called once, before use.
     * @param elementSize Bytes per record (> 0).
     * @param minCapacity Minimum number of records; rounded up to a power of two (> 0).
     */
    void setCapacity(ElementSize elementSize, std::size_t minCapacity) {
        assert(elementSize > 0 && minCapacity > 0);
        assert(m_capacity == 0 && "setCapacity() may only be called once");

        std::size_t cap = 1;
        while (cap < minCapacity) {
            cap <<= 1U;
        }
        m_buffer = std::make_unique<std::byte[]>(cap * elementSize);
        m_elementSize = elementSize;
        m_capacity = cap;
        m_mask = cap - 1;
    }

    [[nodiscard]] std::size_t getCapacity() const noexcept { return m_capacity; }
    [[nodiscard]] ElementSize getElementSize() const noexcept { return m_elementSize; }

    /**
     * @brief Producer: copies one record into the ring. Does not block.
     * @param src elementSize bytes.
     * @return false if the ring is full.
     */
    [[nodiscard]] bool tryPush(const void* src) noexcept {
        assert(m_capacity > 0 && src != nullptr);
        const std::size_t head = m_head.load(std::memory_order_relaxed);  // only producer writes head
        if (head - m_cachedTail == m_capacity) {
            m_cachedTail = m_tail.load(std::memory_order_acquire);
            if (head - m_cachedTail == m_capacity) {
                return false;
            }
        }
        std::memcpy(slot(head), src, m_elementSize);
        m_head.store(head + 1, std::memory_order_release);  // publish the record
        return true;
    }

    /**
     * @brief Consumer: copies the oldest record out and removes it. Does not block.
     * @param dst Destination of elementSize bytes.
     * @return false if the ring is empty.
     */
    [[nodiscard]] bool tryPop(void* dst) noexcept {
        assert(m_capacity > 0 && dst != nullptr);
        const std::size_t tail = m_tail.load(std::memory_order_relaxed);  // only consumer writes tail
        if (tail == m_cachedHead) {
            m_cachedHead = m_head.load(std::memory_order_acquire);
            if (tail == m_cachedHead) {
                return false;
            }
        }
        std::memcpy(dst, slot(tail), m_elementSize);
        m_tail.store(tail + 1, std::memory_order_release);  // free the slot
        return true;
    }

    /** @return Number of records currently stored. Exact when called from the producer or consumer. */
    [[nodiscard]] std::size_t size() const noexcept {
        const std::size_t head = m_head.load(std::memory_order_acquire);
        const std::size_t tail = m_tail.load(std::memory_order_acquire);
        return head - tail;
    }

    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

private:
    [[nodiscard]] std::byte* slot(std::size_t index) noexcept {
        return m_buffer.get() + (index & m_mask) * m_elementSize;
    }

    // Producer-side line: head plus the producer's cached copy of tail.
    alignas(kCacheLine) std::atomic<std::size_t> m_head{0};
    std::size_t m_cachedTail = 0;

    // Consumer-side line: tail plus the consumer's cached copy of head.
    alignas(kCacheLine) std::atomic<std::size_t> m_tail{0};
    std::size_t m_cachedHead = 0;

    // Read-mostly configuration.
    std::unique_ptr<std::byte[]> m_buffer;
    ElementSize m_elementSize = 0;
    std::size_t m_capacity = 0;
    std::size_t m_mask = 0;
};

}  // namespace muse2::util

