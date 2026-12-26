//
// Created by Krapa Haritha on 20/12/26.
//
// Rebuilt from the readable fragments of "BinDisruptor .cpp".
// Parts not present in the fragments are marked "NOT IN SOURCE".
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
#include <type_traits>
#include <utility>
#include <vector>

namespace muse2::util {

// NOT IN SOURCE: util::pause() is referenced by the source; defined here inline.
inline void pause() noexcept {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#else
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

// NOT IN SOURCE: deleter for memory obtained from posix_memalign.
struct AlignedFree {
    void operator()(void* p) const noexcept { std::free(p); }
};

/**
 * @brief Binary disruptor.
 */
//NOLINTNEXTLINE (clang-analyzer-optin performance.Padding)
class BinDisruptor {
private:
    using ReaderIndex = int32_t;

public:
    using Index = int64_t;

    using ElementSize = int64_t;

    /**
     * @brief Handle bound to a single reader of the disruptor.
     */
    class ReadHandle {
    public:
        ReadHandle() = default;

        /**
         * @brief Checks whether this handle is associated with a disruptor.
         * @return 'true' if the handle is associated with a disruptor; 'false' otherwise.
         */
        [[nodiscard]] operator bool() const { return isInitialized(); }  //NOLINT(google-explicit-constructor)

        /**
         * @brief Attempts to read from the disruptor. This call does not block.
         * @param func The callback that is called on a disruptor element.
         * @return 'true' if the read succeeded; i.e., an unread element was present in the disruptor.
         */
        template <typename TFunc>
            requires std::is_invocable_v<TFunc, const void*>
        bool read(TFunc&& func) const noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
            return m_disruptorPtr->read(m_readerIndex, std::forward<TFunc>(func));
        }

        /**
         * @brief Attempts to read from the disruptor. This call does not block.
         * @param n Number of items to read (will read as many as possible up to n).
         * @param func The callback that is called on disruptor elements.
         * @return The number of actually read items.
         */
        template <typename TFunc>
            requires std::is_invocable_v<TFunc, const void*>
        std::size_t readMany(const std::size_t n, TFunc&& func) const
            noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
            return m_disruptorPtr->readMany(m_readerIndex, n, std::forward<TFunc>(func));
        }

        /**
         * @brief Allows to look up and optionally remove the next item from the disruptor.
         * This call does not block.
         * @param func The callback that is called on a disruptor element. The callback is expected to return 'true' if
         * the element should be removed from the disruptor; or 'false' otherwise.
         * @return 'true' if unread element was present in the disruptor; 'false' otherwise.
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

        // NOT IN SOURCE: helper for operator bool.
        [[nodiscard]] bool isInitialized() const noexcept { return m_disruptorPtr != nullptr; }

        const BinDisruptor* m_disruptorPtr = nullptr;
        ReaderIndex m_readerIndex = 0;
    };

    BinDisruptor() = default;

    BinDisruptor(const BinDisruptor&) = delete;

    BinDisruptor(BinDisruptor&& o) = delete;

    ~BinDisruptor() = default;

    BinDisruptor& operator=(const BinDisruptor&) = delete;

    BinDisruptor& operator=(BinDisruptor&& o) = delete;

    [[nodiscard]] bool isStarted() const { return m_started; }

    [[nodiscard]] bool isRunning() const { return m_running.load(std::memory_order_acquire); }

    /**
     * @brief Allocates the ring storage. Must be called before start().
     * NOT IN SOURCE: implementation is in BinDisruptor.cpp.
     */
    void setCapacity(ElementSize elementSize, Index capacity);

    /**
     * @brief Adds a new reader to the disruptor and returns a read handle.
     * This call must be made before the disruptor is started.
     * @return A read handle.
     */
    [[nodiscard]] ReadHandle addReader() {
        assert(!isRunning());
        m_readerCursors.push_back(std::make_unique<ReaderCursor>());  // NOT IN SOURCE
        return ReadHandle{this, m_readerCount++};
    }

    /** @brief Starts the disruptor. NOT IN SOURCE: implementation is in BinDisruptor.cpp. */
    void start();

    /**
     * @brief Releases all blocked writers. The disruptor should not be written after this method is called.
     */
    void stop() noexcept { m_running.store(false, std::memory_order_release); }

    /**
     * @brief Returns the capacity of the disruptor. This call is only allowed after the disruptor has been started.
     * @return The capacity of the disruptor.
     */
    [[nodiscard]] Index getCapacity() const {
        assert(isRunning());
        return m_capacity;
    }

    /**
     * @brief Attempts to write to the disruptor. On successful write 'true' is returned.
     * If the disruptor is full or has been stopped the function returns 'false'. This function does not block.
     * @param func The callback that is called on the element to write.
     * @return 'true' on successful write.
     */
    template <typename TFunc>
        requires std::is_nothrow_invocable_v<TFunc, void*>
    bool tryWrite(TFunc&& func) {
        if (!m_running.load(std::memory_order_relaxed)) [[unlikely]] {
            return false;
        }

        Index prevWriterHead = m_writerHead.load(std::memory_order_acquire);
        while (true) {
            // Check if container is not full - that the slowest reader's position
            // is not 'capacity' items behind from the writer's head position.
            const Index bufferEnd = calcMinReadIndex() + m_capacity;
            if (prevWriterHead == bufferEnd) {
                return false;
            }

            // Move writerHead - reserve the next writing slot.
            if (m_writerHead.compare_exchange_weak(prevWriterHead, prevWriterHead + 1,
                                                   std::memory_order_release,
                                                   std::memory_order_acquire)) {
                break;
            }
        }

        // Write the value.
        std::invoke(std::forward<TFunc>(func), getElement(prevWriterHead));

        // Wait all earlier writes to finish.
        while (m_writerTail.load(std::memory_order_acquire) != prevWriterHead) {
            pause();
        }

        // Move writerTail - make the slot readable.
        m_writerTail.store(prevWriterHead + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Attempts to write to the disruptor.
     * If the disruptor is full the function blocks until a slot becomes available or until the disruptor is stopped.
     * @param func The callback that is called on the element to write.
     * @return 'true' on successful write; 'false' if the disruptor is stopped.
     */
    template <typename TFunc>
        requires std::is_nothrow_invocable_v<TFunc, void*>
    bool write(TFunc&& func) {
        if (!m_running.load(std::memory_order_relaxed)) [[unlikely]] {
            return false;
        }

        Index prevWriterHead = m_writerHead.load(std::memory_order_acquire);
        while (true) {
            // Check if container is not full - that the slowest reader's position
            // is not 'capacity' items behind from the writer's head position.
            const Index bufferEnd = calcMinReadIndex() + m_capacity;
            if (prevWriterHead == bufferEnd) {
                if (!m_running.load(std::memory_order_relaxed)) [[unlikely]] {
                    return false;
                }
                prevWriterHead = m_writerHead.load(std::memory_order_acquire);
                continue;
            }

            // Move writerHead - reserve the next writing slot.
            if (m_writerHead.compare_exchange_weak(prevWriterHead, prevWriterHead + 1,
                                                   std::memory_order_release,
                                                   std::memory_order_acquire)) {
                break;
            }
        }

        // Write the value.
        std::invoke(std::forward<TFunc>(func), getElement(prevWriterHead));

        // Wait all earlier writes to finish.
        while (m_writerTail.load(std::memory_order_acquire) != prevWriterHead) {
            pause();
        }

        // Move writerTail - make the slot readable.
        m_writerTail.store(prevWriterHead + 1, std::memory_order_release);
        return true;
    }

private:
    // NOT IN SOURCE: per-reader cursor, padded to its own cache line.
    struct alignas(64) ReaderCursor {
        std::atomic<Index> index{0};
    };

    [[nodiscard]] void* getElement(Index index) const noexcept {
        const auto offset = static_cast<std::size_t>(index % m_capacity) * static_cast<std::size_t>(m_elementSize);
        return m_buffer.get() + offset;
    }

    // NOT IN SOURCE: returns the slowest reader's position; the writer head if there are no readers.
    // Implementation is in BinDisruptor.cpp.
    [[nodiscard]] Index calcMinReadIndex() const noexcept;

    // NOT IN SOURCE: reader-side operations invoked through ReadHandle.
    template <typename TFunc>
    bool read(ReaderIndex readerIndex, TFunc&& func) const noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
        auto& cursor = m_readerCursors[static_cast<std::size_t>(readerIndex)]->index;
        const Index current = cursor.load(std::memory_order_relaxed);
        if (current >= m_writerTail.load(std::memory_order_acquire)) {
            return false;
        }
        std::invoke(std::forward<TFunc>(func), static_cast<const void*>(getElement(current)));
        cursor.store(current + 1, std::memory_order_release);
        return true;
    }

    template <typename TFunc>
    std::size_t readMany(ReaderIndex readerIndex, std::size_t n, TFunc&& func) const
        noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
        auto& cursor = m_readerCursors[static_cast<std::size_t>(readerIndex)]->index;
        const Index current = cursor.load(std::memory_order_relaxed);
        const Index available = m_writerTail.load(std::memory_order_acquire) - current;
        if (available <= 0) {
            return 0;
        }
        const auto count = std::min(n, static_cast<std::size_t>(available));
        for (std::size_t i = 0; i < count; ++i) {
            std::invoke(func, static_cast<const void*>(getElement(current + static_cast<Index>(i))));
        }
        cursor.store(current + static_cast<Index>(count), std::memory_order_release);
        return count;
    }

    template <typename TFunc>
    bool lookup(ReaderIndex readerIndex, TFunc&& func) const noexcept(std::is_nothrow_invocable_r_v<bool, TFunc, const void*>) {
        auto& cursor = m_readerCursors[static_cast<std::size_t>(readerIndex)]->index;
        const Index current = cursor.load(std::memory_order_relaxed);
        if (current >= m_writerTail.load(std::memory_order_acquire)) {
            return false;
        }
        if (std::invoke(std::forward<TFunc>(func), static_cast<const void*>(getElement(current)))) {
            cursor.store(current + 1, std::memory_order_release);
        }
        return true;
    }

    // Writer-side cursors, each on its own cache line (Size: 8, padded to 64; Alignment: 64).
    alignas(64) std::atomic<Index> m_writerHead{0};
    alignas(64) std::atomic<Index> m_writerTail{0};

    ReaderIndex m_readerCount = 0;
    std::vector<std::unique_ptr<ReaderCursor>> m_readerCursors;  // NOT IN SOURCE
    std::unique_ptr<std::byte, AlignedFree> m_buffer;            // NOT IN SOURCE
    Index m_capacity = 0;
    ElementSize m_elementSize = 0;
    bool m_started = false;
    std::atomic<bool> m_running{false};
};

}  // namespace muse2::util

