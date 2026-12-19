//
// Created by Krapa Haritha on 20/12/26.
//
// RECONSTRUCTED from a partial transcription of BinDisruptor.hpp.
// Items marked ASSUMPTION were not present in the source and must be verified
// against the original implementation.
//
#pragma once

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <new>
#include <stdlib.h>  // posix_memalign
#include <type_traits>
#include <utility>
#include <vector>

namespace muse2::util {

// ASSUMPTION: util::pause() is defined in Misc.hpp/Sys.hpp in the original; a local version is used here.
inline void pause() noexcept {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#else
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

// ASSUMPTION: AlignedAllocator.hpp is replaced by posix_memalign + free.
struct AlignedFree {
    void operator()(void* p) const noexcept { std::free(p); }
};

/**
 * @brief Binary disruptor: a bounded, multi-producer, multi-reader ring buffer
 *        of fixed-size binary elements.
 *
 * Writers claim slots with a CAS on m_writerHead and publish them in order via
 * m_writerTail. Each reader owns a cache-line-aligned cursor. Writers are
 * blocked when the slowest reader is 'capacity' items behind.
 */
//NOLINTNEXTLINE (clang-analyzer-optin performance.Padding)
class BinDisruptor {
private:
    using ReaderIndex = int32_t;

public:
    using Index = int64_t;
    using ElementSize = int64_t;

    /**
     * @brief Handle bound to one reader of the disruptor.
     */
    class ReadHandle {
    public:
        ReadHandle() = default;

        /** @return true if the handle is associated with a disruptor. */
        [[nodiscard]] explicit operator bool() const { return isInitialized(); }

        /**
         * @brief Attempts to read (and consume) one element. Does not block.
         * @param func Callback invoked with a pointer to the element.
         * @return true if an unread element was present.
         */
        template <typename TFunc>
            requires std::is_invocable_v<TFunc, const void*>
        bool read(TFunc&& func) const noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
            return m_disruptorPtr->read(m_readerIndex, std::forward<TFunc>(func));
        }

        /**
         * @brief Attempts to read (and consume) up to n elements. Does not block.
         * @param n    Maximum number of items to read.
         * @param func Callback invoked for each element.
         * @return The number of items actually read.
         */
        template <typename TFunc>
            requires std::is_invocable_v<TFunc, const void*>
        std::size_t readMany(std::size_t n, TFunc&& func) const
            noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
            return m_disruptorPtr->readMany(m_readerIndex, n, std::forward<TFunc>(func));
        }

        /**
         * @brief Looks up the next element and optionally removes it.
         * @param func Callback returning true to consume the element, false to keep it.
         * @return true if an unread element was present.
         */
        template <typename TFunc>
            requires std::is_invocable_r_v<bool, TFunc, const void*>
        bool lookup(TFunc&& func) const noexcept(std::is_nothrow_invocable_r_v<bool, TFunc, const void*>) {
            return m_disruptorPtr->lookup(m_readerIndex, std::forward<TFunc>(func));
        }

    private:
        friend class BinDisruptor;

        ReadHandle(const BinDisruptor* disruptorPtr, ReaderIndex readerIndex)
            : m_disruptorPtr(disruptorPtr), m_readerIndex(readerIndex) {}

        [[nodiscard]] bool isInitialized() const noexcept { return m_disruptorPtr != nullptr; }

        const BinDisruptor* m_disruptorPtr = nullptr;
        ReaderIndex m_readerIndex = 0;
    };

    BinDisruptor() = default;
    BinDisruptor(const BinDisruptor&) = delete;
    BinDisruptor(BinDisruptor&&) = delete;
    BinDisruptor& operator=(const BinDisruptor&) = delete;
    BinDisruptor& operator=(BinDisruptor&&) = delete;
    ~BinDisruptor() = default;

    [[nodiscard]] bool isStarted() const { return m_started; }

    [[nodiscard]] bool isRunning() const { return m_running.load(std::memory_order_acquire); }

    /**
     * @brief Allocates the ring buffer. Must be called before start().
     * ASSUMPTION: elements are stored back-to-back with stride == elementSize.
     */
    void setCapacity(ElementSize elementSize, Index capacity) {
        assert(!isRunning());
        assert(elementSize > 0 && capacity > 0);
        const auto bytes = static_cast<std::size_t>(elementSize) * static_cast<std::size_t>(capacity);
        void* mem = nullptr;
        if (posix_memalign(&mem, kCacheLine, bytes) != 0) {
            throw std::bad_alloc();
        }
        m_buffer.reset(static_cast<std::byte*>(mem));
        m_elementSize = elementSize;
        m_capacity = capacity;
    }

    /**
     * @brief Adds a new reader and returns a read handle.
     * Must be called before the disruptor is started.
     */
    [[nodiscard]] ReadHandle addReader() {
        assert(!isRunning());
        m_readers.push_back(std::make_unique<ReaderSlot>());
        return ReadHandle{this, static_cast<ReaderIndex>(m_readers.size() - 1)};
    }

    /** @brief Starts the disruptor. ASSUMPTION: at least one reader is expected. */
    void start() {
        assert(!m_started);
        assert(m_capacity > 0);
        m_started = true;
        m_running.store(true, std::memory_order_release);
    }

    /** @brief Releases all blocked writers. The disruptor should not be written after this. */
    void stop() noexcept { m_running.store(false, std::memory_order_release); }

    /** @return The capacity in elements. Only valid after start(). */
    [[nodiscard]] Index getCapacity() const {
        assert(isRunning());
        return m_capacity;
    }

    /**
     * @brief Attempts to write one element. Does not block.
     * @return true on successful write; false if full or stopped.
     */
    template <typename TFunc>
        requires std::is_nothrow_invocable_v<TFunc, void*>
    bool tryWrite(TFunc&& func) {
        if (!m_running.load(std::memory_order_acquire)) {
            return false;
        }

        Index prevWriterHead = m_writerHead.load(std::memory_order_acquire);
        while (true) {
            // Full if the writer head is 'capacity' ahead of the slowest reader.
            const Index bufferEnd = calcMinReadIndex() + m_capacity;
            if (prevWriterHead >= bufferEnd) {
                return false;
            }
            // Reserve the next slot. On failure, prevWriterHead is refreshed and we retry.
            if (m_writerHead.compare_exchange_weak(prevWriterHead, prevWriterHead + 1,
                                                   std::memory_order_acq_rel,
                                                   std::memory_order_acquire)) {
                break;
            }
        }

        std::invoke(std::forward<TFunc>(func), getElement(prevWriterHead));

        // Wait for earlier writers to publish, then publish this slot.
        while (m_writerTail.load(std::memory_order_acquire) != prevWriterHead) {
            pause();
        }
        m_writerTail.store(prevWriterHead + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Writes one element. Blocks while the disruptor is full.
     * @return true on successful write; false if the disruptor is stopped.
     */
    template <typename TFunc>
        requires std::is_nothrow_invocable_v<TFunc, void*>
    bool write(TFunc&& func) {
        Index prevWriterHead = m_writerHead.load(std::memory_order_acquire);
        while (true) {
            if (!m_running.load(std::memory_order_acquire)) {
                return false;
            }
            const Index bufferEnd = calcMinReadIndex() + m_capacity;
            if (prevWriterHead < bufferEnd) {
                if (m_writerHead.compare_exchange_weak(prevWriterHead, prevWriterHead + 1,
                                                       std::memory_order_acq_rel,
                                                       std::memory_order_acquire)) {
                    break;
                }
            } else {
                pause();
                prevWriterHead = m_writerHead.load(std::memory_order_acquire);
            }
        }

        std::invoke(std::forward<TFunc>(func), getElement(prevWriterHead));

        while (m_writerTail.load(std::memory_order_acquire) != prevWriterHead) {
            pause();
        }
        m_writerTail.store(prevWriterHead + 1, std::memory_order_release);
        return true;
    }

private:
    static constexpr std::size_t kCacheLine = 64;

    struct alignas(kCacheLine) ReaderSlot {
        std::atomic<Index> index{0};
    };

    [[nodiscard]] std::size_t offset(Index index) const noexcept {
        return static_cast<std::size_t>(index % m_capacity) * static_cast<std::size_t>(m_elementSize);
    }

    [[nodiscard]] void* getElement(Index index) noexcept { return m_buffer.get() + offset(index); }

    [[nodiscard]] const void* getElement(Index index) const noexcept { return m_buffer.get() + offset(index); }

    // Position of the slowest reader; the writer head if there are no readers.
    [[nodiscard]] Index calcMinReadIndex() const noexcept {
        if (m_readers.empty()) {
            return m_writerHead.load(std::memory_order_acquire);
        }
        Index minIndex = m_readers.front()->index.load(std::memory_order_acquire);
        for (const auto& reader : m_readers) {
            minIndex = std::min(minIndex, reader->index.load(std::memory_order_acquire));
        }
        return minIndex;
    }

    // Reader-side operations, invoked through ReadHandle.

    template <typename TFunc>
    bool read(ReaderIndex readerIndex, TFunc&& func) const noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
        auto& slot = *m_readers[static_cast<std::size_t>(readerIndex)];
        const Index current = slot.index.load(std::memory_order_relaxed);
        if (current >= m_writerTail.load(std::memory_order_acquire)) {
            return false;
        }
        std::invoke(std::forward<TFunc>(func), getElement(current));
        slot.index.store(current + 1, std::memory_order_release);
        return true;
    }

    template <typename TFunc>
    std::size_t readMany(ReaderIndex readerIndex, std::size_t n, TFunc&& func) const
        noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
        auto& slot = *m_readers[static_cast<std::size_t>(readerIndex)];
        const Index current = slot.index.load(std::memory_order_relaxed);
        const Index available = m_writerTail.load(std::memory_order_acquire) - current;
        if (available <= 0) {
            return 0;
        }
        const auto count = std::min(n, static_cast<std::size_t>(available));
        for (std::size_t i = 0; i < count; ++i) {
            std::invoke(func, getElement(current + static_cast<Index>(i)));
        }
        slot.index.store(current + static_cast<Index>(count), std::memory_order_release);
        return count;
    }

    template <typename TFunc>
    bool lookup(ReaderIndex readerIndex, TFunc&& func) const noexcept(std::is_nothrow_invocable_r_v<bool, TFunc, const void*>) {
        auto& slot = *m_readers[static_cast<std::size_t>(readerIndex)];
        const Index current = slot.index.load(std::memory_order_relaxed);
        if (current >= m_writerTail.load(std::memory_order_acquire)) {
            return false;
        }
        if (std::invoke(std::forward<TFunc>(func), getElement(current))) {
            slot.index.store(current + 1, std::memory_order_release);
        }
        return true;
    }

    // Writer-side cursors on separate cache lines to avoid false sharing.
    alignas(kCacheLine) std::atomic<Index> m_writerHead{0};
    alignas(kCacheLine) std::atomic<Index> m_writerTail{0};

    std::vector<std::unique_ptr<ReaderSlot>> m_readers;
    std::unique_ptr<std::byte, AlignedFree> m_buffer;
    Index m_capacity = 0;
    ElementSize m_elementSize = 0;
    bool m_started = false;
    std::atomic<bool> m_running{false};
};

}  // namespace muse2::util

