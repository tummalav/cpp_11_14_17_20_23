//
// KeyIndexMap: append-only, shared-memory-friendly map from TKey to a dense,
// stable TIndex.
//
// The canonical data -- the ordered list of keys and the current count -- is
// stored in a single raw memory block (either caller-supplied, e.g. a shared
// memory segment, or internally heap-allocated). Any number of processes or
// threads can attach read/write handles to the same block via the two
// constructors below; each handle additionally keeps a process-local
// std::unordered_map<TKey, TIndex> as an acceleration cache for fast lookups
// (topOffCache() lazily absorbs keys appended since the cache was last
// updated -- including ones appended by a different handle/process).
//
// Typical use: interning small, frequently-repeated keys (e.g. instrument
// symbols) to small dense integers suitable as array indices elsewhere
// (parallel arrays of prices/positions/etc. indexed by TIndex), with the
// key->index assignment itself shareable across processes.
//
// Contract:
//   - TIndex must be an integral type, and std::atomic<TIndex> must be
//     always-lock-free (required to publish `size` safely across processes).
//   - TKey must be trivially destructible: keys are placement-new-constructed
//     into the storage block but are never explicitly destroyed -- cleanup()
//     only frees the block itself. (Plain integers, enums, and types like
//     FixedSizeString.hpp in this directory all qualify.)
//   - Keys are append-only: once assigned, a key's index never changes, and
//     indices are handed out densely starting at 0. There is no way to
//     remove a key.
//   - calcRequiredMemSize(capacity) bytes, aligned to REQUIRED_STORAGE_ALIGNMENT,
//     must be provided (or will be internally allocated) up front; getIndex()
//     throws once `capacity` distinct keys have been assigned.
//
// RECONSTRUCTED from a garbled OCR/screen-capture transcription (IDE sidebar
// text and UI chrome were interleaved with the source and had to be
// discarded). The original used raw __atomic_* compiler builtins directly on
// a plain TIndex `size` field; this is replaced with std::atomic<TIndex> plus
// the same static_assert(...::is_always_lock_free) guard already used by
// ShmemLVC.hpp/ShmemRingBuffer.hpp in this directory for exactly the same
// reason (a plain-builtin and a lock-free std::atomic of the same integral
// type have the same object representation, so this is a like-for-like,
// more portable substitution). The flexible-array-member `TKey keys[]` at
// the end of Storage (a non-standard but extremely common C/C++ extension)
// is replaced with explicit pointer arithmetic (keysPtr()) for the same
// reason. Storage's alignment, which the capture didn't fully show, is
// widened to max(alignof(TIndex), alignof(TKey)) so the keys array that
// immediately follows the header is itself correctly aligned. Other items
// marked ASSUMPTION were illegible/ambiguous in the capture.
//
#pragma once

#include "SpinMutex.hpp"

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace muse2::util {

template <typename TIndex, typename TKey>
class KeyIndexMap {
    static_assert(std::numeric_limits<TIndex>::is_integer, "TIndex must be an integral type");
    static_assert(std::is_trivially_destructible_v<TKey>,
                  "TKey must be trivially destructible: keys are never explicitly destroyed, only freed");

public:
    static std::size_t calcRequiredMemSize(TIndex capacity) noexcept {
        return sizeof(Storage) + static_cast<std::size_t>(capacity) * sizeof(TKey);
    }

    KeyIndexMap() = default;  // unattached: isInitialized() is false

    /**
     * @brief Initializes a new key index.
     * @param mem Buffer to store the key index; must be at least calcRequiredMemSize(capacity) bytes
     *            and aligned to REQUIRED_STORAGE_ALIGNMENT. If nullptr, a buffer is allocated
     *            internally (and freed by the destructor).
     * @param capacity Maximum number of distinct keys this map can hold.
     */
    KeyIndexMap(void* mem, TIndex capacity) noexcept {
        if (mem != nullptr) {
            m_storagePtr = static_cast<Storage*>(mem);
            m_ownStorage = false;
        } else {
            m_storagePtr = static_cast<Storage*>(::operator new(calcRequiredMemSize(capacity)));
            m_ownStorage = true;
        }
        m_storagePtr->capacity = capacity;
        m_storagePtr->size.store(0, std::memory_order_release);
    }

    /**
     * @brief Attaches to a buffer already initialized by the two-argument constructor above
     *        (on this or another process/thread, with that initialization already visible here).
     * @param mem Previously initialized buffer (must not be nullptr).
     */
    explicit KeyIndexMap(void* mem) noexcept : m_storagePtr(static_cast<Storage*>(mem)), m_ownStorage(false) {
        assert(mem != nullptr);
    }

    ~KeyIndexMap() noexcept { cleanup(); }

    KeyIndexMap(const KeyIndexMap&) = delete;
    KeyIndexMap& operator=(const KeyIndexMap&) = delete;

    // Not thread-safe with respect to concurrent use of either map: only move a map that no other
    // thread is currently operating on.
    KeyIndexMap(KeyIndexMap&& o) noexcept
        : m_storagePtr(o.m_storagePtr), m_ownStorage(o.m_ownStorage), m_keyIndexMap(std::move(o.m_keyIndexMap)) {
        o.m_storagePtr = nullptr;
    }
    KeyIndexMap& operator=(KeyIndexMap&& o) noexcept {
        if (this != &o) {
            cleanup();
            m_storagePtr = o.m_storagePtr;
            m_ownStorage = o.m_ownStorage;
            m_keyIndexMap = std::move(o.m_keyIndexMap);
            o.m_storagePtr = nullptr;
        }
        return *this;
    }

    [[nodiscard]] bool isInitialized() const noexcept { return m_storagePtr != nullptr; }

    [[nodiscard]] TIndex getCapacity() const noexcept {
        assert(m_storagePtr != nullptr);
        return m_storagePtr->capacity;
    }

    [[nodiscard]] TIndex getSize() const noexcept {
        assert(m_storagePtr != nullptr);
        return m_storagePtr->size.load(std::memory_order_acquire);
    }

    /** @brief Returns the key at index. Precondition: index < getSize(). */
    [[nodiscard]] const TKey& getKey(TIndex index) const noexcept {
        assert(m_storagePtr != nullptr);
        assert(index < m_storagePtr->size.load(std::memory_order_acquire));
        return keysPtr()[index];
    }

    [[nodiscard]] bool hasKey(const TKey& key) const {
        assert(m_storagePtr != nullptr);
        const std::scoped_lock lock(m_mapMutex);  // TODO: use rw mutex?
        topOffCache();
        return m_keyIndexMap.find(key) != m_keyIndexMap.end();
    }

    /** @brief Returns the index for key, assigning (and appending) a new one if key is not yet known. */
    TIndex getIndex(const TKey& key) {
        assert(m_storagePtr != nullptr);
        const std::scoped_lock lock(m_mapMutex);  // TODO: use rw mutex?
        const TIndex size = topOffCache();
        if (const auto itr = m_keyIndexMap.find(key); itr != m_keyIndexMap.end()) {
            return itr->second;
        }
        if (size >= m_storagePtr->capacity) {
            throw std::runtime_error("KeyIndexMap: at capacity.");
        }
        m_keyIndexMap.emplace(key, size);
        ::new (static_cast<void*>(keysPtr() + size)) TKey(key);
        m_storagePtr->size.fetch_add(1, std::memory_order_release);
        return size;
    }

    /** @brief As above, but constructs the key in place from multiple constructor arguments. */
    template <typename... TArgs>
    std::enable_if_t<(sizeof...(TArgs) > 1), TIndex> getIndex(TArgs&&... args) {
        return getIndex(TKey(std::forward<TArgs>(args)...));
    }

    /** @brief Returns the index for key. @throws std::runtime_error if key is not already present. */
    [[nodiscard]] TIndex lookupIndex(const TKey& key) const {
        assert(m_storagePtr != nullptr);
        const std::scoped_lock lock(m_mapMutex);  // TODO: use rw mutex?
        topOffCache();
        if (const auto itr = m_keyIndexMap.find(key); itr != m_keyIndexMap.end()) {
            return itr->second;
        }
        throw std::runtime_error("KeyIndexMap: no such key.");
    }

private:
    // alignas: widened to also cover TKey's alignment (not just TIndex's), so that keysPtr() --
    // which starts immediately after this header -- is correctly aligned for TKey.
    struct alignas(alignof(TIndex) > alignof(TKey) ? alignof(TIndex) : alignof(TKey)) Storage {
        TIndex capacity;        // set once at construction; not synchronized (see class-level contract)
        std::atomic<TIndex> size;  // number of keys appended so far; published with release/acquire
        // TKey keys[capacity] begins immediately after this struct; see keysPtr().
    };
    static_assert(std::atomic<TIndex>::is_always_lock_free,
                  "TIndex must be lock-free atomic to be usable across processes");

    [[nodiscard]] TKey* keysPtr() const noexcept {
        return reinterpret_cast<TKey*>(reinterpret_cast<std::byte*>(m_storagePtr) + sizeof(Storage));
    }

    // Absorbs keys appended (by any handle) since the cache was last updated. Caller must hold m_mapMutex.
    TIndex topOffCache() const noexcept {
        const TIndex size = m_storagePtr->size.load(std::memory_order_acquire);
        const TKey* keys = keysPtr();
        for (TIndex i = static_cast<TIndex>(m_keyIndexMap.size()); i < size; ++i) {
            m_keyIndexMap.emplace(keys[i], i);
        }
        return size;
    }

    void cleanup() noexcept {
        if (m_storagePtr != nullptr && m_ownStorage) {
            ::operator delete(m_storagePtr);
        }
        m_storagePtr = nullptr;
    }

    Storage* m_storagePtr = nullptr;
    bool m_ownStorage = false;
    mutable std::unordered_map<TKey, TIndex> m_keyIndexMap;
    mutable SpinMutex m_mapMutex;

public:
    static constexpr std::size_t REQUIRED_STORAGE_ALIGNMENT = alignof(Storage);
};

}  // namespace muse2::util

