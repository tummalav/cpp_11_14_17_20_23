//
// BinLVC: binary last-value cache.
//
// Holds one fixed-size binary record per key and always exposes the latest one.
// A seqlock per key gives lock-free reads: readers never block the writer and
// always receive a consistent snapshot (they retry if they overlap a write).
//
// Contract:
//   - One writer per key (e.g. one feed handler per instrument). Any number of readers.
//   - setCapacity() must be called before any write/read.
//   - Records are plain-old-data (trivially copyable); they are copied byte-wise.
//
// Note: the byte copy races with concurrent readers by design (seqlock pattern).
// Readers discard torn copies via the sequence check.
//
#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <stdlib.h>  // posix_memalign

namespace muse2::util {

namespace detail {

inline constexpr std::size_t kLvcCacheLine = 64;

struct LvcAlignedFree {
    void operator()(void* p) const noexcept { std::free(p); }
};

inline constexpr std::size_t alignUpLvc(std::size_t value, std::size_t alignment) noexcept {
    return (value + alignment - 1) & ~(alignment - 1);
}

inline void lvcCpuRelax() noexcept {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#else
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

}  // namespace detail

class BinLVC {
public:
    using Index = std::int64_t;
    using ElementSize = std::int64_t;

    BinLVC() = default;
    BinLVC(const BinLVC&) = delete;
    BinLVC(BinLVC&&) = delete;
    BinLVC& operator=(const BinLVC&) = delete;
    BinLVC& operator=(BinLVC&&) = delete;
    ~BinLVC() = default;

    /**
     * @brief Allocates storage for keyCount records of elementSize bytes each.
     *        Every key starts empty (no value). Must be called once, before use.
     */
    void setCapacity(ElementSize elementSize, Index keyCount) {
        assert(elementSize > 0 && keyCount > 0);
        assert(m_keyCount == 0 && "setCapacity() may only be called once");

        const auto size = static_cast<std::size_t>(elementSize);
        const auto count = static_cast<std::size_t>(keyCount);
        const std::size_t stride = detail::alignUpLvc(size, detail::kLvcCacheLine);

        void* mem = nullptr;
        if (posix_memalign(&mem, detail::kLvcCacheLine, stride * count) != 0) {
            throw std::bad_alloc();
        }
        m_data.reset(static_cast<std::byte*>(mem));
        m_seq = std::make_unique<SeqSlot[]>(count);  // each SeqSlot is cache-line aligned
        m_elementSize = elementSize;
        m_stride = stride;
        m_keyCount = keyCount;
    }

    [[nodiscard]] Index getKeyCount() const noexcept { return m_keyCount; }
    [[nodiscard]] ElementSize getElementSize() const noexcept { return m_elementSize; }

    /** @return true if the key has been written at least once. */
    [[nodiscard]] bool hasValue(Index key) const noexcept {
        checkKey(key);
        return m_seq[slotIndex(key)].seq.load(std::memory_order_acquire) != 0;
    }

    /**
     * @brief Publishes a new value for key. Single writer per key.
     * @param src Pointer to elementSize bytes.
     */
    void write(Index key, const void* src) noexcept {
        checkKey(key);
        assert(src != nullptr);
        SeqSlot& slot = m_seq[slotIndex(key)];

        // Only the single writer modifies seq, so a relaxed read of the current value is safe.
        const std::uint64_t s = slot.seq.load(std::memory_order_relaxed);
        slot.seq.store(s + 1, std::memory_order_relaxed);        // odd: write in progress
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(dataPtr(key), src, static_cast<std::size_t>(m_elementSize));
        slot.seq.store(s + 2, std::memory_order_release);        // even: write complete
    }

    /**
     * @brief Copies the latest value for key into dst. Lock-free; retries on overlap with a write.
     * @param dst Destination buffer of at least elementSize bytes.
     * @return false if the key has never been written; true otherwise (dst holds a consistent value).
     */
    [[nodiscard]] bool read(Index key, void* dst) const noexcept {
        checkKey(key);
        assert(dst != nullptr);
        const SeqSlot& slot = m_seq[slotIndex(key)];

        while (true) {
            const std::uint64_t before = slot.seq.load(std::memory_order_acquire);
            if (before == 0) {
                return false;  // never written
            }
            if (before & 1U) {  // write in progress
                detail::lvcCpuRelax();
                continue;
            }
            std::memcpy(dst, dataPtr(key), static_cast<std::size_t>(m_elementSize));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (slot.seq.load(std::memory_order_relaxed) == before) {
                return true;  // no write overlapped the copy
            }
        }
    }

private:
    struct alignas(detail::kLvcCacheLine) SeqSlot {
        std::atomic<std::uint64_t> seq{0};  // 0 = never written; odd = write in progress; even = stable
    };

    void checkKey(Index key) const noexcept {
        assert(m_keyCount > 0 && "setCapacity() not called");
        assert(key >= 0 && key < m_keyCount);
        (void)key;
    }

    [[nodiscard]] std::size_t slotIndex(Index key) const noexcept { return static_cast<std::size_t>(key); }

    [[nodiscard]] std::byte* dataPtr(Index key) const noexcept {
        return m_data.get() + static_cast<std::size_t>(key) * m_stride;
    }

    std::unique_ptr<std::byte, detail::LvcAlignedFree> m_data;
    std::unique_ptr<SeqSlot[]> m_seq;
    ElementSize m_elementSize = 0;
    std::size_t m_stride = 0;
    Index m_keyCount = 0;
};

}  // namespace muse2::util

