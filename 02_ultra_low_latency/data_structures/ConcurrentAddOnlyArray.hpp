//
// ConcurrentAddOnlyArray: fixed-capacity, lock-free append-only array.
//
// Any number of threads may append concurrently (emplaceBack/pushBack). Any number
// of threads may read concurrently (get/isReady). Elements never move or get
// removed, so a pointer returned by get() stays valid for the array's lifetime.
//
// Contract:
//   - Capacity is fixed at construction. There is no reallocation and no clear().
//   - Appends that find the array full return std::nullopt and do not block.
//   - Each slot is published with a release store; get() observes it with an acquire load.
//   - Element construction must not throw (static_assert). A throwing constructor
//     would leave its slot permanently unpublished.
//   - Destroy the array only after all appending threads have finished.
//
#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

namespace muse2::util {

template <typename T>
class ConcurrentAddOnlyArray {
    static_assert(std::is_nothrow_destructible_v<T>, "T must be nothrow destructible");

public:
    /** @param capacity Maximum number of elements (> 0). */
    explicit ConcurrentAddOnlyArray(std::size_t capacity)
        : m_storage(new Storage[capacity]),
          m_ready(new std::atomic<bool>[capacity]),
          m_capacity(capacity) {
        for (std::size_t i = 0; i < capacity; ++i) {
            m_ready[i].store(false, std::memory_order_relaxed);
        }
    }

    ~ConcurrentAddOnlyArray() {
        const std::size_t n = size();
        for (std::size_t i = 0; i < n; ++i) {
            if (m_ready[i].load(std::memory_order_acquire)) {
                slotPtr(i)->~T();
            }
        }
    }

    ConcurrentAddOnlyArray(const ConcurrentAddOnlyArray&) = delete;
    ConcurrentAddOnlyArray(ConcurrentAddOnlyArray&&) = delete;
    ConcurrentAddOnlyArray& operator=(const ConcurrentAddOnlyArray&) = delete;
    ConcurrentAddOnlyArray& operator=(ConcurrentAddOnlyArray&&) = delete;

    /**
     * @brief Appends an element constructed in place. Thread-safe; lock-free.
     * @return The index of the new element, or std::nullopt if the array is full.
     */
    template <typename... Args>
    std::optional<std::size_t> emplaceBack(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
        static_assert(std::is_nothrow_constructible_v<T, Args...>, "element construction must not throw");

        const std::size_t index = m_reserved.fetch_add(1, std::memory_order_relaxed);
        if (index >= m_capacity) {
            return std::nullopt;  // full; the reservation counter is only used for indexing
        }
        new (static_cast<void*>(&m_storage[index])) T(std::forward<Args>(args)...);
        m_ready[index].store(true, std::memory_order_release);  // publish
        return index;
    }

    /** @brief Appends a copy. Thread-safe; lock-free. */
    std::optional<std::size_t> pushBack(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
        return emplaceBack(value);
    }

    /**
     * @brief Returns the element at index, or nullptr if the index is out of range or not yet published.
     *        The pointer stays valid until the array is destroyed.
     */
    [[nodiscard]] const T* get(std::size_t index) const noexcept {
        if (index >= m_capacity || !m_ready[index].load(std::memory_order_acquire)) {
            return nullptr;
        }
        return slotPtr(index);
    }

    [[nodiscard]] bool isReady(std::size_t index) const noexcept {
        return index < m_capacity && m_ready[index].load(std::memory_order_acquire);
    }

    /** @return Number of slots reserved so far (may include appends still in progress). */
    [[nodiscard]] std::size_t size() const noexcept {
        const std::size_t reserved = m_reserved.load(std::memory_order_acquire);
        return reserved < m_capacity ? reserved : m_capacity;
    }

    [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity; }

    /**
     * @brief Calls func(index, const T&) for every published element in [0, size()).
     *        Elements still being appended are skipped; call again later to see them.
     */
    template <typename Func>
    void forEachReady(Func&& func) const {
        const std::size_t n = size();
        for (std::size_t i = 0; i < n; ++i) {
            if (const T* item = get(i)) {
                func(i, *item);
            }
        }
    }

private:
    struct Storage {
        alignas(T) std::byte bytes[sizeof(T)];
    };

    T* slotPtr(std::size_t index) const noexcept {
        return std::launder(reinterpret_cast<T*>(const_cast<std::byte*>(m_storage[index].bytes)));
    }

    std::unique_ptr<Storage[]> m_storage;
    std::unique_ptr<std::atomic<bool>[]> m_ready;
    std::size_t m_capacity;
    std::atomic<std::size_t> m_reserved{0};
};

}  // namespace muse2::util

