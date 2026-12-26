//
// Created by Krapa Haritha on 20/12/26.
//
// Add only array-based container, safe for multi-threaded usage.
// Rebuilt from the readable fragments of ConcurrentAddOnlyArray.cpp.
//
#pragma once

#include "SpinMutex.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <new>
#include <utility>

namespace muse2 {

/**
 * @brief Add only array-based container, safe for multi-threaded usage.
 *
 * Elements are appended under m_insertMutex and become visible to readers when
 * m_size is published with release ordering. Readers load m_size with acquire
 * ordering and only touch indices below that value.
 *
 * T must be default constructible: all SIZE slots are constructed up front by
 * std::array, and emplaceBack() replaces a slot by destroying and placement-new
 * constructing it.
 */
template <typename T, std::size_t SIZE>
class ConcurrentAddOnlyArray {
public:
    ConcurrentAddOnlyArray() = default;

    ConcurrentAddOnlyArray(const ConcurrentAddOnlyArray& rhs) {
        rhs.forEach([this](const T& val) {
            m_storage[m_size.fetch_add(1, std::memory_order_relaxed)] = val;
        });
    }

    ConcurrentAddOnlyArray(ConcurrentAddOnlyArray&& rhs) noexcept = delete;
    ConcurrentAddOnlyArray& operator=(ConcurrentAddOnlyArray&& rhs) noexcept = delete;
    ConcurrentAddOnlyArray& operator=(const ConcurrentAddOnlyArray& rhs) = delete;

    ~ConcurrentAddOnlyArray() = default;

    /// Appends by move. Returns false if there is no capacity left.
    bool pushBack(T&& val) {
        std::unique_lock<decltype(m_insertMutex)> lock(m_insertMutex);

        const auto size = m_size.load(std::memory_order_acquire);
        if (m_storage.size() <= size) {
            return false;  // could not insert: no capacity
        }

        m_storage[size] = std::move(val);
        m_size.fetch_add(1, std::memory_order_release);
        return true;
    }

    /// Appends by copy. Returns false if there is no capacity left.
    bool pushBack(T& val) {
        std::unique_lock<decltype(m_insertMutex)> lock(m_insertMutex);

        const auto size = m_size.load(std::memory_order_acquire);
        if (m_storage.size() <= size) {
            return false;  // could not insert: no capacity
        }

        m_storage[size] = val;
        m_size.fetch_add(1, std::memory_order_release);
        return true;
    }

    /// Constructs a new element in place. Returns false if there is no capacity left.
    // NOT IN SOURCE: the lock and capacity check are assumed to match pushBack().
    template <typename... Args>
    bool emplaceBack(Args&&... args) {
        std::unique_lock<decltype(m_insertMutex)> lock(m_insertMutex);

        const auto size = m_size.load(std::memory_order_acquire);
        if (m_storage.size() <= size) {
            return false;  // could not insert: no capacity
        }

        m_storage[size].~T();
        new (&m_storage[size]) T(std::forward<Args>(args)...);
        m_size.fetch_add(1, std::memory_order_release);
        return true;
    }

    // NOT IN SOURCE: accessor for the published element count.
    [[nodiscard]] std::size_t size() const noexcept { return m_size.load(std::memory_order_acquire); }

    template <typename Func>
    void forEach(Func&& func) const {
        const auto size = m_size.load(std::memory_order_acquire);
        for (std::size_t i = 0; i < size; ++i) {
            func(m_storage[i]);
        }
    }

    template <typename Func>
    void forEach(Func&& func) {
        const auto size = m_size.load(std::memory_order_acquire);
        for (std::size_t i = 0; i < size; ++i) {
            func(m_storage[i]);
        }
    }

private:
    std::array<T, SIZE> m_storage;
    util::SpinMutex m_insertMutex;
    std::atomic<std::size_t> m_size{0};
};

}  // namespace muse2

