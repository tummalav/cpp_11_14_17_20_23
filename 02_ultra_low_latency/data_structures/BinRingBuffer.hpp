//
// BinRingBuffer: multiple writers, multiple readers, bounded, non-blocking
// ring buffer with binary semantic.
//
// Reconstructed from source pasted into this file (originally scrambled by an
// OCR/screenshot paste). Logic, member names, and order are preserved as given;
// only formatting and obvious OCR typos (e.g. "vint32_t" -> std::int32_t,
// smart quotes, broken identifiers) were corrected.
//
// NOTE: "ShmemTypes.hpp" is an external dependency not included in the pasted
// source. It must declare the placement tag types used below:
//   Local, SharedNew, SharedResume, SharedAttach
//
#pragma once

#include "ShmemTypes.hpp"

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace muse2::util {

/**
 * @brief Multiple writers, multiple readers, bounded, non-blocking ring buffer
 *        with binary semantic.
 */
class BinRingBuffer {
public:
    enum class ReadStatus {
        OK,
        NO_DATA,
        TOO_SLOW
    };

    using Cookie = std::int64_t;

    static std::int32_t calcRingBufSize(std::int32_t objSize, std::int32_t capacity) {
        return sizeof(Ring) + objSize * capacity;
    }

    BinRingBuffer() noexcept;
    BinRingBuffer(Local, std::int32_t objSize, std::int32_t capacity) noexcept;
    BinRingBuffer(SharedNew, void* buf, std::int32_t objSize, std::int32_t capacity) noexcept;
    BinRingBuffer(SharedResume, void* buf, std::int32_t objSize, std::int32_t capacity);
    BinRingBuffer(SharedAttach, void* buf) noexcept;
    BinRingBuffer(const BinRingBuffer&) = delete;
    BinRingBuffer(BinRingBuffer&&) noexcept;
    ~BinRingBuffer() noexcept { cleanup(); }

    BinRingBuffer& operator=(const BinRingBuffer& o) = delete;
    BinRingBuffer& operator=(BinRingBuffer&& o) noexcept;

    [[nodiscard]] bool isInitialized() const noexcept { return m_ringPtr != nullptr; }
    [[nodiscard]] std::int32_t getObjSize() const noexcept { return m_objSize; }
    [[nodiscard]] std::int32_t getCapacity() const noexcept { return m_capacity; }
    [[nodiscard]] void* getBuffer() noexcept { return static_cast<void*>(m_ringPtr); }

    void push(const void* valPtr) noexcept {
        assert(isInitialized());
        std::int64_t seq =
            __atomic_fetch_add(&(m_ringPtr->tail), /*val=*/1, /*memorder=*/__ATOMIC_RELAXED) + m_capacity;
        std::memcpy(/*dest=*/m_ringPtr->buf + (seq % m_capacity) * m_objSize, valPtr, m_objSize);
        std::int64_t prevSeq;
        do {
            prevSeq = seq - 1;
        } while (!__atomic_compare_exchange(/*ptr=*/&m_ringPtr->head, &prevSeq, /*desired=*/&seq,
                                             /*weak=*/false, /*success_memorder=*/__ATOMIC_RELEASE,
                                             /*failure_memorder=*/__ATOMIC_RELAXED));
    }

    // TODO: copyIn must not throw
    template <typename TFunc>
    void push(const TFunc& copyIn) noexcept {
        static_assert(noexcept(copyIn(static_cast<void*>(m_ringPtr->buf))));
        assert(isInitialized());
        std::int64_t seq =
            __atomic_fetch_add(&(m_ringPtr->tail), /*val=*/1, /*memorder=*/__ATOMIC_RELAXED) + m_capacity;
        copyIn(static_cast<void*>(m_ringPtr->buf + (seq % m_capacity) * m_objSize));
        std::int64_t prevSeq;
        do {
            prevSeq = seq - 1;
        } while (!__atomic_compare_exchange(/*ptr=*/&m_ringPtr->head, &prevSeq, /*desired=*/&seq,
                                             /*weak=*/false, /*success_memorder=*/__ATOMIC_RELEASE,
                                             /*failure_memorder=*/__ATOMIC_RELAXED));
    }

    [[nodiscard]] Cookie startRead() const noexcept {
        assert(isInitialized());
        return m_ringPtr->head;
    }

    [[nodiscard]] ReadStatus read(void* buf, Cookie& cookie) const noexcept {
        assert(isInitialized());
        const std::int64_t expSeq = cookie + 1;
        const std::int64_t head = __atomic_load_n(&m_ringPtr->head, /*memorder=*/__ATOMIC_ACQUIRE);
        if (expSeq > head) {
            return ReadStatus::NO_DATA;
        }
        std::memcpy(buf, /*src=*/m_ringPtr->buf + (expSeq % m_capacity) * m_objSize, m_objSize);
        if (__atomic_load_n(&m_ringPtr->tail, /*memorder=*/__ATOMIC_ACQUIRE) <= expSeq) {
            cookie = expSeq;
            return ReadStatus::OK;
        }
        cookie = head;
        return ReadStatus::TOO_SLOW;
    }

    template <typename TFunc>
    ReadStatus read(Cookie& cookie, const TFunc& copyOut) const noexcept(noexcept(copyOut(nullptr))) {
        assert(isInitialized());
        const std::int64_t expSeq = cookie + 1;
        const std::int64_t head = __atomic_load_n(&m_ringPtr->head, /*memorder=*/__ATOMIC_ACQUIRE);
        if (expSeq > head) {
            return ReadStatus::NO_DATA;
        }
        copyOut(static_cast<const void*>(m_ringPtr->buf + (expSeq % m_capacity) * m_objSize));
        if (__atomic_load_n(&m_ringPtr->tail, /*memorder=*/__ATOMIC_ACQUIRE) <= expSeq) {
            cookie = expSeq;
            return ReadStatus::OK;
        }
        cookie = head - 1;
        return ReadStatus::TOO_SLOW;
    }

private:
    struct Ring {
        std::int32_t objSize;
        std::int32_t capacity;
        std::int64_t head;
        std::int64_t tail;
        char buf[];
    };

    Ring* m_ringPtr = nullptr;
    std::int32_t m_objSize;
    std::int32_t m_capacity;
    bool m_isMyBuffer;

    void initRingBuf(std::int32_t objSize, std::int32_t capacity) noexcept;
    void cleanup() noexcept;

public:
    static constexpr auto REQUIRED_STORAGE_ALIGNMENT = alignof(Ring);
};

}  // namespace muse2::util

