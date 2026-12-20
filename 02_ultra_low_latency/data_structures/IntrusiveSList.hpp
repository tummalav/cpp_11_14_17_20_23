//
// IntrusiveSList: singly-linked intrusive list of elements of type T.
//
// T must publicly inherit from IntrusiveSList<T>::Hooks, e.g.:
//
//   class PriceLevel : public IntrusiveSList<PriceLevel>::Hooks {
//       ...
//   };
//   IntrusiveSList<PriceLevel> levels;
//   levels.pushFront(&level);
//
// Unlike IntrusiveList.hpp (doubly linked), nodes carry only a `_next`
// pointer, so there is no isLinked() check and no O(1) unlink given just a
// node reference -- a singly-linked list has no predecessor pointer to fix
// up. Instead, every mutating operation (unlink/insertBefore/insertAfter)
// takes an Iterator, which holds the address of the pointer that points at
// the "current" node (either `&m_head` or `&prevNode->_next`, a `T**`).
// Holding that address -- rather than the node pointer itself -- is what
// makes unlink() and insertBefore() O(1) without a predecessor pointer: the
// iterator *is* effectively "the previous link". This also means iteration
// is forward-only and there is no end() sentinel; traverse with
// `operator bool()`:
//
//   for (auto it = levels.begin(); it; ++it) { use(*it); }
//
// lowerBound() scans while `pred(node, val)` is true and returns an Iterator
// at the first position where it is false (or at the end-of-list slot, whose
// pointee is nullptr, if pred never returns false). That iterator can be
// passed to insertBefore() to keep the list ordered by whatever `pred`
// encodes, e.g. `pred = [](const T& n, Key k){ return n.key < k; }` keeps the
// list sorted ascending by key -- a natural fit for a sorted free list or an
// order-book price-level chain.
//
// RECONSTRUCTED from a heavily garbled OCR/screen-capture transcription
// (IDE sidebar text, version numbers, and stray UI chrome were interleaved
// with the source and had to be discarded). Items marked ASSUMPTION were
// illegible or absent in the capture and were inferred from context, or
// added for parity/safety with IntrusiveList.hpp.
//
#pragma once

#include <cassert>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace muse2::util {

template <typename T>
class IntrusiveSList {
public:
    // Forward-declared so Hooks can friend them below; defined after Hooks.
    class Iterator;
    class ConstIterator;

    // Mixin base: T must publicly inherit from IntrusiveSList<T>::Hooks.
    struct Hooks {
        Hooks() = default;
        Hooks(const Hooks&) = delete;
        Hooks(Hooks&&) = delete;
        Hooks& operator=(const Hooks&) = delete;
        Hooks& operator=(Hooks&&) = delete;
        ~Hooks() = default;

    private:
        mutable T* _next = nullptr;

        friend class IntrusiveSList;
        friend class Iterator;
        friend class ConstIterator;
    };

    // Holds the address of the pointer that points at the current node:
    // &m_head while at the first position, or &prevNode->_next otherwise.
    // Dereferencing twice (**it) yields the node; *m_slot == nullptr marks
    // the position past the last node (there is no separate end()).
    class Iterator {
    public:
        Iterator() = default;

        Iterator& operator++() noexcept {
            m_slot = &(*m_slot)->_next;
            return *this;
        }
        Iterator operator++(int) noexcept {
            auto ret = *this;
            ++(*this);
            return ret;
        }

        [[nodiscard]] T& operator*() const noexcept { return **m_slot; }
        [[nodiscard]] T* operator->() const noexcept { return *m_slot; }

        /** @return true if this position holds a node (i.e. is not past the last element). */
        [[nodiscard]] explicit operator bool() const noexcept { return *m_slot != nullptr; }

        [[nodiscard]] bool operator==(const Iterator& o) const noexcept { return *m_slot == *o.m_slot; }
        [[nodiscard]] bool operator!=(const Iterator& o) const noexcept { return !(*this == o); }

    private:
        explicit Iterator(T** slot) noexcept : m_slot(slot) {}

        T** m_slot = nullptr;

        friend class IntrusiveSList;
        friend class ConstIterator;
    };

    class ConstIterator {
    public:
        ConstIterator() = default;
        // NOLINTNEXTLINE (google-explicit-constructor)
        ConstIterator(const Iterator& it) noexcept : m_slot(it.m_slot) {}

        ConstIterator& operator++() noexcept {
            m_slot = &(*m_slot)->_next;
            return *this;
        }
        ConstIterator operator++(int) noexcept {
            auto ret = *this;
            ++(*this);
            return ret;
        }

        [[nodiscard]] const T& operator*() const noexcept { return **m_slot; }
        [[nodiscard]] const T* operator->() const noexcept { return *m_slot; }

        [[nodiscard]] explicit operator bool() const noexcept { return *m_slot != nullptr; }

        [[nodiscard]] bool operator==(const ConstIterator& o) const noexcept { return *m_slot == *o.m_slot; }
        [[nodiscard]] bool operator!=(const ConstIterator& o) const noexcept { return !(*this == o); }

    private:
        explicit ConstIterator(T* const* slot) noexcept : m_slot(slot) {}

        T* const* m_slot = nullptr;

        friend class IntrusiveSList;
    };

    IntrusiveSList() = default;

    // ASSUMPTION: the capture did not show a destructor. Mirrors
    // IntrusiveList.hpp: clear every remaining node's _next pointer so a
    // stray dangling pointer cannot be followed after the list is gone.
    ~IntrusiveSList() noexcept {
        T* node = m_head;
        while (node != nullptr) {
            T* next = node->_next;
            node->_next = nullptr;
            node = next;
        }
        m_head = nullptr;
    }

    IntrusiveSList(const IntrusiveSList&) = delete;
    IntrusiveSList(IntrusiveSList&& o) noexcept : m_head(std::exchange(o.m_head, nullptr)) {}

    IntrusiveSList& operator=(const IntrusiveSList&) = delete;
    IntrusiveSList& operator=(IntrusiveSList&& o) noexcept {
        if (this != &o) {
            this->~IntrusiveSList();
            m_head = std::exchange(o.m_head, nullptr);
        }
        return *this;
    }

    [[nodiscard]] bool empty() const noexcept { return m_head == nullptr; }

    // ASSUMPTION: not present in the capture; added for parity with
    // IntrusiveList.hpp. O(n): there is no separate counter, to keep
    // pushFront/removeFront/unlink O(1).
    [[nodiscard]] std::size_t size() const noexcept {
        std::size_t n = 0;
        for (const T* p = m_head; p != nullptr; p = p->_next) {
            ++n;
        }
        return n;
    }

    Iterator begin() noexcept { return Iterator(&m_head); }
    ConstIterator begin() const noexcept { return ConstIterator(&m_head); }
    ConstIterator cbegin() const noexcept { return ConstIterator(&m_head); }

    T& front() noexcept {
        assert(!empty());
        return *m_head;
    }
    const T& front() const noexcept {  // ASSUMPTION: const overload added for parity.
        assert(!empty());
        return *m_head;
    }

    void pushFront(T* node) noexcept {
        assert(node != nullptr);
        node->_next = m_head;
        m_head = node;
    }

    /** @brief Removes the head node. Precondition: !empty(). */
    void removeFront() noexcept {
        assert(!empty());
        T* old = m_head;
        m_head = m_head->_next;
        old->_next = nullptr;
    }

    // ASSUMPTION: not present in the capture; a safe variant of removeFront()
    // that returns the removed node (or nullptr if the list was empty),
    // mirroring IntrusiveList::popFront().
    T* popFront() noexcept {
        if (empty()) {
            return nullptr;
        }
        T* node = m_head;
        removeFront();
        return node;
    }

    /**
     * @brief Removes the node at iterator i. Precondition: bool(i) is true (i is not past the last node).
     * @return The removed node.
     */
    static T* unlink(Iterator i) noexcept {
        assert(bool(i));
        T* node = *i.m_slot;
        *i.m_slot = node->_next;
        node->_next = nullptr;
        return node;
    }

    /** @brief Inserts node at position i, before whatever node i currently refers to (possibly none). */
    static void insertBefore(Iterator i, T* node) noexcept {
        assert(node != nullptr);
        T* next = *i.m_slot;
        *i.m_slot = node;
        node->_next = next;
    }

    /** @brief Inserts node immediately after the node at i. Precondition: bool(i) is true. */
    static void insertAfter(Iterator i, T* node) noexcept {
        assert(bool(i));
        assert(node != nullptr);
        T* afterNode = *i.m_slot;
        T* next = afterNode->_next;
        afterNode->_next = node;
        node->_next = next;
    }

    /**
     * @brief Finds the first position where pred(node, val) is false.
     * @param pred Invoked as pred(const T&, const TT&); return true to keep scanning past a node.
     * @return An iterator at that position (possibly the past-the-end slot, for which bool(it) is false).
     */
    template <typename TT, typename Pred>
    Iterator lowerBound(const TT& val, Pred&& pred) {
        T** slot = &m_head;
        while (*slot != nullptr && std::forward<Pred>(pred)(**slot, val)) {
            slot = &(*slot)->_next;
        }
        return Iterator(slot);
    }

    /** @brief As above, and also reports how many nodes were skipped before the returned position. */
    template <typename TT, typename Pred>
    Iterator lowerBound(const TT& val, Pred&& pred, std::size_t& index) {
        T** slot = &m_head;
        std::size_t i = 0;
        while (*slot != nullptr && std::forward<Pred>(pred)(**slot, val)) {
            slot = &(*slot)->_next;
            ++i;
        }
        index = i;
        return Iterator(slot);
    }

    template <typename TFunc>
    void forEach(TFunc&& func) {
        for (T* p = m_head; p != nullptr; p = p->_next) {
            func(*p);
        }
    }
    template <typename TFunc>
    void forEach(TFunc&& func) const {
        for (const T* p = m_head; p != nullptr; p = p->_next) {
            func(*p);
        }
    }

private:
    T* m_head = nullptr;
};

}  // namespace muse2::util

