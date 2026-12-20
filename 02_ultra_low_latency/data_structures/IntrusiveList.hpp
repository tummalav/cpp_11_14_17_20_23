//
// IntrusiveList: intrusive doubly-linked list of elements of type T.
//
// Allows unlinking an element in O(1) (no search needed -- the links live
// inside the element itself). size() is O(n): there is no separate counter,
// which keeps pushFront/pushBack/unlink O(1) and the Hooks footprint small
// (two pointers).
//
// T must publicly inherit from IntrusiveList<T>::Hooks, e.g.:
//
//   class Order : public IntrusiveList<Order>::Hooks {
//       ...
//   };
//   IntrusiveList<Order> orders;
//   orders.pushBack(order);
//
// Hooks is non-copyable and non-movable: copying or moving a linked node
// would silently corrupt the list's links, so that is disabled at compile
// time. A node must be unlink()-ed (or destroyed via ~IntrusiveList) before
// the list that holds it goes away; the list's destructor unlinks every
// remaining element.
//
// RECONSTRUCTED from a partial/corrupted transcription of IntrusiveList.cpp.
// The capture was clipped partway through pushFront()/pushBack(); anything
// after that point (pushBack, popFront, popBack) is marked ASSUMPTION below
// and was designed to mirror pushFront()/unlink() for symmetry. The
// referenced BitSet.hpp was only visible as a filename in the IDE's sidebar
// in the capture -- no content for it was captured, so it has not been
// reconstructed.
//
#pragma once

#include <cassert>
#include <cstddef>
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>

namespace muse2::util {

template <typename T>
class IntrusiveList {
private:
    template <typename TT>
    class IteratorT {
    public:
        using iterator_category = std::bidirectional_iterator_tag;
        using value_type = TT;
        using difference_type = std::ptrdiff_t;
        using pointer = value_type*;
        using reference = value_type&;

        IteratorT() = default;

        reference operator*() const noexcept { return *m_ptr; }
        pointer operator->() const noexcept { return m_ptr; }

        IteratorT& operator++() noexcept {
            m_ptr = m_ptr->_next;
            return *this;
        }
        IteratorT operator++(int) noexcept {
            auto ret = *this;
            m_ptr = m_ptr->_next;
            return ret;
        }
        IteratorT& operator--() noexcept {
            m_ptr = m_ptr ? m_ptr->_prev : m_parent->m_lastPtr;
            return *this;
        }
        IteratorT operator--(int) noexcept {
            auto ret = *this;
            m_ptr = m_ptr ? m_ptr->_prev : m_parent->m_lastPtr;
            return ret;
        }

        bool operator==(const IteratorT& o) const noexcept { return m_ptr == o.m_ptr; }
        bool operator!=(const IteratorT& o) const noexcept { return m_ptr != o.m_ptr; }

    private:
        IteratorT(pointer ptr, const IntrusiveList* parent) noexcept : m_ptr(ptr), m_parent(parent) {}

        pointer m_ptr = nullptr;
        const IntrusiveList* m_parent = nullptr;

        friend class IntrusiveList;
    };

    template <typename TT>
    class ReverseIteratorT {
    public:
        using iterator_category = std::bidirectional_iterator_tag;
        using value_type = TT;
        using difference_type = std::ptrdiff_t;
        using pointer = value_type*;
        using reference = value_type&;

        ReverseIteratorT() = default;

        reference operator*() const noexcept { return *m_ptr; }
        pointer operator->() const noexcept { return m_ptr; }

        ReverseIteratorT& operator++() noexcept {
            m_ptr = m_ptr->_prev;
            return *this;
        }
        ReverseIteratorT operator++(int) noexcept {
            auto ret = *this;
            m_ptr = m_ptr->_prev;
            return ret;
        }
        ReverseIteratorT& operator--() noexcept {
            m_ptr = m_ptr ? m_ptr->_next : m_parent->m_firstPtr;
            return *this;
        }
        ReverseIteratorT operator--(int) noexcept {
            auto ret = *this;
            m_ptr = m_ptr ? m_ptr->_next : m_parent->m_firstPtr;
            return ret;
        }

        bool operator==(const ReverseIteratorT& o) const noexcept { return m_ptr == o.m_ptr; }
        bool operator!=(const ReverseIteratorT& o) const noexcept { return m_ptr != o.m_ptr; }

    private:
        ReverseIteratorT(pointer ptr, const IntrusiveList* parent) noexcept : m_ptr(ptr), m_parent(parent) {}

        pointer m_ptr = nullptr;
        const IntrusiveList* m_parent = nullptr;

        friend class IntrusiveList;
    };

public:
    using size_type = std::size_t;
    using Iterator = IteratorT<T>;
    using ConstIterator = IteratorT<std::add_const_t<T>>;
    using ReverseIterator = ReverseIteratorT<T>;
    using ConstReverseIterator = ReverseIteratorT<std::add_const_t<T>>;

    // Mixin base: T must publicly inherit from IntrusiveList<T>::Hooks.
    class Hooks {
    public:
        Hooks() { setUnlinked(); }
        Hooks(const Hooks&) = delete;
        Hooks(Hooks&&) = delete;
        Hooks& operator=(const Hooks&) = delete;
        Hooks& operator=(Hooks&&) = delete;
        ~Hooks() = default;

        [[nodiscard]] bool isLinked() const noexcept { return _prev != static_cast<const T*>(this); }

    private:
        void setUnlinked() const noexcept {
            // Sentinel: an unlinked node's _prev points at itself, so
            // isLinked() needs no separate boolean flag.
            _prev = const_cast<T*>(static_cast<const T*>(this));  // NOLINT(cppcoreguidelines-pro-type-const-cast)
            _next = nullptr;
        }

        mutable T* _prev{nullptr};
        mutable T* _next{nullptr};

        friend class IntrusiveList;
        template <typename TT>
        friend class IteratorT;
        template <typename TT>
        friend class ReverseIteratorT;
    };

    IntrusiveList() = default;

    ~IntrusiveList() noexcept {
        T* ptr = m_firstPtr;
        while (ptr) {
            T* nextPtr = ptr->_next;
            ptr->setUnlinked();
            ptr = nextPtr;
        }
    }

    IntrusiveList(const IntrusiveList&) = delete;
    IntrusiveList(IntrusiveList&& o) noexcept
        : m_firstPtr(std::exchange(o.m_firstPtr, nullptr)), m_lastPtr(std::exchange(o.m_lastPtr, nullptr)) {}

    IntrusiveList& operator=(const IntrusiveList&) = delete;
    IntrusiveList& operator=(IntrusiveList&& o) noexcept {
        if (this != &o) {
            this->~IntrusiveList();
            new (this) IntrusiveList();
            m_firstPtr = std::exchange(o.m_firstPtr, nullptr);
            m_lastPtr = std::exchange(o.m_lastPtr, nullptr);
        }
        return *this;
    }

    [[nodiscard]] bool empty() const noexcept { return m_firstPtr == nullptr; }

    [[nodiscard]] size_type size() const noexcept {
        size_type n = 0;
        for (auto it = cbegin(), endIt = cend(); it != endIt; ++it) {
            ++n;
        }
        return n;
    }

    Iterator begin() noexcept { return Iterator(m_firstPtr, this); }
    Iterator end() noexcept { return Iterator(nullptr, this); }
    ConstIterator begin() const noexcept { return ConstIterator(m_firstPtr, this); }
    ConstIterator end() const noexcept { return ConstIterator(nullptr, this); }
    ConstIterator cbegin() const noexcept { return ConstIterator(m_firstPtr, this); }
    ConstIterator cend() const noexcept { return ConstIterator(nullptr, this); }

    ReverseIterator rbegin() noexcept { return ReverseIterator(m_lastPtr, this); }
    ReverseIterator rend() noexcept { return ReverseIterator(nullptr, this); }
    ConstReverseIterator rbegin() const noexcept { return ConstReverseIterator(m_lastPtr, this); }
    ConstReverseIterator rend() const noexcept { return ConstReverseIterator(nullptr, this); }
    ConstReverseIterator crbegin() const noexcept { return ConstReverseIterator(m_lastPtr, this); }
    ConstReverseIterator crend() const noexcept { return ConstReverseIterator(nullptr, this); }

    T& front() noexcept { return *m_firstPtr; }
    const T& front() const noexcept { return *m_firstPtr; }
    T& back() noexcept { return *m_lastPtr; }
    const T& back() const noexcept { return *m_lastPtr; }

    template <typename TFunc>
    void forEach(TFunc&& func) {
        for (auto it = begin(), endIt = end(); it != endIt; ++it) {
            func(*it);
        }
    }
    template <typename TFunc>
    void forEach(TFunc&& func) const {
        for (auto it = cbegin(), endIt = cend(); it != endIt; ++it) {
            func(*it);
        }
    }

    // Safe to unlink *itr (the element currently visited) from within func.
    template <typename TFunc>
    void rForEach(TFunc&& func) {
        auto endIt = rend();
        for (auto itr = rbegin(); itr != endIt;) {
            auto next = itr;
            ++next;  // save the next iterator in case *itr is unlinked by func
            func(*itr);
            itr = next;
        }
    }

    void unlink(const T& node) noexcept {
        assert(node.isLinked());
        T* prevNodePtr = node._prev;
        T* nextNodePtr = node._next;
        if (prevNodePtr) {
            prevNodePtr->_next = nextNodePtr;
        } else {
            m_firstPtr = nextNodePtr;
        }
        if (nextNodePtr) {
            nextNodePtr->_prev = prevNodePtr;
        } else {
            m_lastPtr = prevNodePtr;
        }
        node.setUnlinked();
    }

    void pushFront(T& node) noexcept {
        assert(!node.isLinked());
        if (m_firstPtr) {
            m_firstPtr->_prev = &node;
        }
        node._prev = nullptr;
        node._next = m_firstPtr;
        m_firstPtr = &node;
        if (m_lastPtr == nullptr) {
            m_lastPtr = &node;
        }
    }

    // ASSUMPTION: the capture was clipped right after pushFront(); pushBack()
    // is the mirror image, reconstructed to match it and unlink().
    void pushBack(T& node) noexcept {
        assert(!node.isLinked());
        if (m_lastPtr) {
            m_lastPtr->_next = &node;
        }
        node._next = nullptr;
        node._prev = m_lastPtr;
        m_lastPtr = &node;
        if (m_firstPtr == nullptr) {
            m_firstPtr = &node;
        }
    }

    // ASSUMPTION: not present in the captured source; provided for symmetry
    // with pushFront()/pushBack() and expressed in terms of unlink().
    T* popFront() noexcept {
        T* node = m_firstPtr;
        if (node) {
            unlink(*node);
        }
        return node;
    }

    // ASSUMPTION: see popFront().
    T* popBack() noexcept {
        T* node = m_lastPtr;
        if (node) {
            unlink(*node);
        }
        return node;
    }

private:
    T* m_firstPtr = nullptr;
    T* m_lastPtr = nullptr;
};

}  // namespace muse2::util

