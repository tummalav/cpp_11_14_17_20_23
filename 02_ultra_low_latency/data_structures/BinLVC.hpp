//
// Created by Krapa Haritha on 20/12/26.
//
// Rebuilt from the readable fragments of "BinLVC.cpp" (repo root).
// Parts not present in the fragments are marked "NOT IN SOURCE".
//
#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <new>
#include <tuple>
#include <type_traits>
#include <utility>

namespace muse2::util {

// NOT IN SOURCE: placement tags (ShmemTypes.hpp is not present).
struct Local {};
struct SharedNew {};

// NOT IN SOURCE: helpers for util::isOdd and util::fastRoundUpToMultipleof referenced by the source.
namespace detail {

inline constexpr bool isOdd(std::uint32_t value) noexcept { return (value & 1U) != 0; }

inline constexpr std::size_t alignUp(std::size_t value, std::size_t alignment) noexcept {
    return (value + alignment - 1) & ~(alignment - 1);
}

}  // namespace detail

/**
 * @brief One writer multiple reader binary LVC.
 * @tparam OBJ_ALIGNMENT Alignment of the object bytes in each element.
 */
template <std::size_t OBJ_ALIGNMENT = 1>
class BinLVC {
public:
    using Index = std::int32_t;

    using SeqNo = std::int64_t;

private:
    struct Element {
        std::atomic<SeqNo> seqNo{0};

        // Seqlock word: odd while locked, even otherwise.
        std::atomic<std::uint32_t> lsec{0};

        std::atomic<bool> filled{false};

        // NOLINTNEXTLINE(readability-identifier-naming)
        [[nodiscard]] bool is_locked() const noexcept { return detail::isOdd(lsec.load(std::memory_order_acquire)); }

        // NOLINTNEXTLINE(readability-identifier-naming)
        [[nodiscard]] bool try_lock() noexcept {
            auto expectedValue = lsec.load(std::memory_order_acquire);
            if (detail::isOdd(expectedValue)) {
                expectedValue += 1;
            }
            const auto desiredValue = expectedValue + 1;
            return lsec.compare_exchange_strong(expectedValue, desiredValue, std::memory_order_release,
                                                std::memory_order_relaxed);
        }

        // NOLINTNEXTLINE(readability-identifier-naming)
        void lock() noexcept {
            auto expectedValue = lsec.load(std::memory_order_acquire);
            if (detail::isOdd(expectedValue)) {
                expectedValue += 1;
            }
            auto desiredValue = expectedValue + 1;
            while (!lsec.compare_exchange_weak(expectedValue, desiredValue, std::memory_order_release,
                                               std::memory_order_relaxed)) {
                if (detail::isOdd(expectedValue)) {
                    expectedValue += 1;
                }
                desiredValue = expectedValue + 1;
            }
        }

        void unlock() noexcept {
            [[maybe_unused]] const auto lastValue = lsec.fetch_add(1, std::memory_order_release);
            assert(detail::isOdd(lastValue));
        }

        [[nodiscard]] bool isFilled() const noexcept { return filled.load(std::memory_order_acquire); }

        void setFilled(bool value) noexcept { filled.exchange(value, std::memory_order_release); }

        [[nodiscard]] SeqNo getSeqNo() const noexcept { return seqNo.load(std::memory_order_acquire); }

        SeqNo incrementSeqNo() noexcept { return seqNo.fetch_add(1, std::memory_order_release) + 1; }

        // Object bytes start at a fixed offset after the header (see kObjOffset in BinLVC).
        [[nodiscard]] std::byte* objMem() noexcept {
            return reinterpret_cast<std::byte*>(this) + kObjOffset;
        }

        [[nodiscard]] const std::byte* objMem() const noexcept {
            return reinterpret_cast<const std::byte*>(this) + kObjOffset;
        }

        template <typename TFunc>
            requires std::is_invocable_v<TFunc, const void*>
        std::tuple<bool, SeqNo> read(const TFunc& copyFunc) const noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
            std::uint32_t r1 = 0;
            std::uint32_t r2 = 0;
            SeqNo seqNoReturn = 0;
            bool filledReturn = false;
            do {
                do {
                    r1 = lsec.load(std::memory_order_acquire);
                } while (detail::isOdd(r1));
                seqNoReturn = seqNo.load(std::memory_order_acquire);
                filledReturn = filled.load(std::memory_order_acquire);
                if (filledReturn) {
                    copyFunc(static_cast<const void*>(objMem()));
                }
                std::atomic_thread_fence(std::memory_order_acquire);  // NOT IN SOURCE
                r2 = lsec.load(std::memory_order_relaxed);             // NOT IN SOURCE
            } while (r1 != r2);  // NOT IN SOURCE: retry if a write overlapped the copy
            return {filledReturn, seqNoReturn};
        }

        // NOT IN SOURCE: body. Locks, copies the value, marks filled and bumps the sequence number.
        template <typename TFunc>
            requires std::is_nothrow_invocable_v<TFunc, void*>
        SeqNo write(const TFunc& func) noexcept {
            lock();
            std::invoke(func, static_cast<void*>(objMem()));
            setFilled(true);
            const SeqNo seq = incrementSeqNo();
            unlock();
            return seq;
        }

        // NOT IN SOURCE: body. Locks, marks not filled and bumps the sequence number.
        SeqNo clear() noexcept {
            lock();
            setFilled(false);
            const SeqNo seq = incrementSeqNo();
            unlock();
            return seq;
        }
    };

    // Byte offset of the object within an element.
    static constexpr std::size_t kObjOffset = detail::alignUp(sizeof(Element), OBJ_ALIGNMENT);

    struct Storage {
        Index capacity;
        std::int32_t objSize;
        alignas(Element) std::byte elementsMem[1];  // elements follow; sized at allocation
    };

public:
    static constexpr std::size_t REQUIRED_STORAGE_ALIGNMENT = alignof(Storage);

    static constexpr std::size_t calcElementSize(std::int32_t objSize) noexcept {
        return detail::alignUp(kObjOffset + static_cast<std::size_t>(objSize), alignof(Element));
    }

    static std::size_t calcRequiredMemSize(Index capacity, std::int32_t maxObjSize) noexcept {
        return detail::alignUp(offsetof(Storage, elementsMem) +
                                   calcElementSize(maxObjSize) * static_cast<std::size_t>(capacity),
                               alignof(Storage));
    }

    class ReadHandle {
    public:
        ReadHandle() = default;

        ReadHandle(const ReadHandle&) = default;

        ReadHandle(ReadHandle&&) noexcept = default;

        ~ReadHandle() = default;

        ReadHandle& operator=(const ReadHandle&) = default;

        ReadHandle& operator=(ReadHandle&&) noexcept = default;

        [[nodiscard]] operator bool() const { return m_elemPtr != nullptr; }  // NOLINT (google-explicit-constructor)

        template <typename TFunc>
            requires std::is_invocable_v<TFunc, const void*>
        std::tuple<bool, SeqNo> read(const TFunc& copyFunc) const noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
            return m_elemPtr->read(copyFunc);
        }

        // NOLINTNEXTLINE(readability-identifier-naming)
        [[nodiscard]] bool is_locked() const noexcept { return m_elemPtr->is_locked(); }

        [[nodiscard]] bool isFilled() const noexcept { return m_elemPtr->isFilled(); }

        [[nodiscard]] SeqNo getSeqNo() const noexcept { return m_elemPtr->getSeqNo(); }

    protected:
        explicit ReadHandle(const Element* elemPtr) : m_elemPtr(elemPtr) {}

        const Element* m_elemPtr = nullptr;

        friend class BinLVC;
    };

    class WriteHandle {
    public:
        WriteHandle() = default;

        WriteHandle(const WriteHandle&) = default;

        WriteHandle(WriteHandle&&) noexcept = default;

        ~WriteHandle() = default;

        WriteHandle& operator=(const WriteHandle&) = default;

        WriteHandle& operator=(WriteHandle&&) noexcept = default;

        [[nodiscard]] operator bool() const { return m_elemPtr != nullptr; }  // NOLINT (google-explicit-constructor)

        // NOLINTNEXTLINE(readability-identifier-naming)
        [[nodiscard]] bool is_locked() const { return m_elemPtr->is_locked(); }

        // NOLINTNEXTLINE(readability-identifier-naming)
        [[nodiscard]] bool try_lock() { return m_elemPtr->try_lock(); }

        // NOLINTNEXTLINE(readability-identifier-naming)
        void lock() noexcept { m_elemPtr->lock(); }

        void unlock() noexcept { m_elemPtr->unlock(); }

        void* getObjMem() noexcept { return m_elemPtr->objMem(); }

        const void* getObjMem() const noexcept { return m_elemPtr->objMem(); }

        template <typename TFunc>
            requires std::is_invocable_v<TFunc, const void*>
        std::tuple<bool, SeqNo> read(const TFunc& copyFunc) const noexcept(std::is_nothrow_invocable_v<TFunc, const void*>) {
            return m_elemPtr->read(copyFunc);
        }

        SeqNo clear() noexcept { return m_elemPtr->clear(); }

        template <typename TFunc>
            requires std::is_nothrow_invocable_v<TFunc, void*>
        SeqNo write(const TFunc& func) noexcept {
            return m_elemPtr->write(func);
        }

        [[nodiscard]] bool isFilled() const noexcept { return m_elemPtr->isFilled(); }

        void setFilled(bool filled) noexcept { m_elemPtr->setFilled(filled); }

        [[nodiscard]] SeqNo getSeqNo() const noexcept { return m_elemPtr->getSeqNo(); }

        SeqNo incrementSeqNo() noexcept { return m_elemPtr->incrementSeqNo(); }

    protected:
        explicit WriteHandle(Element* elemPtr) : m_elemPtr(elemPtr) {}

        Element* m_elemPtr = nullptr;

        friend class BinLVC;
    };

    BinLVC() = default;

    // Allocates storage owned by this object.
    BinLVC(Local, Index capacity, std::int32_t maxObjSize) noexcept : m_elemSize(calcElementSize(maxObjSize)) {
        assert(capacity > 0);
        assert(maxObjSize > 0);
        m_storagePtr = static_cast<Storage*>(
            ::operator new(calcRequiredMemSize(capacity, maxObjSize), std::align_val_t{alignof(Storage)}));
        m_ownStorage = true;
        initializeStorage(capacity, maxObjSize);
    }

    // Uses caller-provided memory (e.g. shared memory). Not freed by this object.
    BinLVC(SharedNew, void* mem, Index capacity, std::int32_t maxObjSize) noexcept
        : m_elemSize(calcElementSize(maxObjSize)) {
        assert(mem);
        assert(capacity > 0);
        assert(maxObjSize > 0);
        m_storagePtr = static_cast<Storage*>(mem);
        m_ownStorage = false;
        initializeStorage(capacity, maxObjSize);
    }

    BinLVC(const BinLVC&) = delete;

    BinLVC(BinLVC&&) = delete;

    BinLVC& operator=(const BinLVC&) = delete;

    BinLVC& operator=(BinLVC&&) = delete;

    // NOT IN SOURCE: release owned storage.
    ~BinLVC() {
        if (m_ownStorage && m_storagePtr != nullptr) {
            ::operator delete(m_storagePtr, std::align_val_t{alignof(Storage)});
        }
    }

    // NOT IN SOURCE: handle access by key index.
    [[nodiscard]] WriteHandle getWriteHandle(Index index) noexcept {
        assert(index >= 0 && index < m_storagePtr->capacity);
        return WriteHandle(elementAt(index));
    }

    [[nodiscard]] ReadHandle getReadHandle(Index index) const noexcept {
        assert(index >= 0 && index < m_storagePtr->capacity);
        return ReadHandle(elementAt(index));
    }

private:
    // NOT IN SOURCE: placement-constructs the elements in the storage.
    void initializeStorage(Index capacity, std::int32_t maxObjSize) noexcept {
        m_storagePtr->capacity = capacity;
        m_storagePtr->objSize = maxObjSize;
        for (Index i = 0; i < capacity; ++i) {
            new (elementAt(i)) Element{};
        }
    }

    // NOT IN SOURCE: address of element i.
    [[nodiscard]] Element* elementAt(Index index) const noexcept {
        auto* base = reinterpret_cast<std::byte*>(m_storagePtr) + offsetof(Storage, elementsMem);
        return reinterpret_cast<Element*>(base + static_cast<std::size_t>(index) * m_elemSize);
    }

    Storage* m_storagePtr = nullptr;
    std::size_t m_elemSize = 0;
    bool m_ownStorage = false;
};

}  // namespace muse2::util

