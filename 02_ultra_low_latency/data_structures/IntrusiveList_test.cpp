//
// IntrusiveList_test.cpp
//
#include "IntrusiveList.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

using namespace muse2::util;

namespace {

int failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                  \
        }                                                                 \
    } while (0)

struct Order : public IntrusiveList<Order>::Hooks {
    explicit Order(int id_) : id(id_) {}
    int id;
};

std::vector<int> ids(IntrusiveList<Order>& list) {
    std::vector<int> result;
    for (auto& o : list) {
        result.push_back(o.id);
    }
    return result;
}

std::vector<int> ridsConst(const IntrusiveList<Order>& list) {
    std::vector<int> result;
    for (const auto& o : list) {
        result.push_back(o.id);
    }
    return result;
}

void testEmptyList() {
    IntrusiveList<Order> list;
    CHECK(list.empty());
    CHECK(list.size() == 0);
    CHECK(list.begin() == list.end());
    CHECK(list.rbegin() == list.rend());
}

void testPushFrontOrder() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3);
    list.pushFront(a);
    list.pushFront(b);
    list.pushFront(c);
    // pushFront repeatedly -> reverse insertion order
    CHECK(ids(list) == std::vector<int>({3, 2, 1}));
    CHECK(list.size() == 3);
    CHECK(list.front().id == 3);
    CHECK(list.back().id == 1);
    CHECK(a.isLinked() && b.isLinked() && c.isLinked());
}

void testPushBackOrder() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);
    CHECK(ids(list) == std::vector<int>({1, 2, 3}));
    CHECK(list.front().id == 1);
    CHECK(list.back().id == 3);
}

void testMixedPush() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3), d(4);
    list.pushBack(a);
    list.pushFront(b);   // b, a
    list.pushBack(c);    // b, a, c
    list.pushFront(d);   // d, b, a, c
    CHECK(ids(list) == std::vector<int>({4, 2, 1, 3}));
}

void testUnlinkMiddleFrontBack() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3), d(4);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);
    list.pushBack(d);
    CHECK(ids(list) == std::vector<int>({1, 2, 3, 4}));

    list.unlink(b);  // middle
    CHECK(!b.isLinked());
    CHECK(ids(list) == std::vector<int>({1, 3, 4}));

    list.unlink(a);  // front
    CHECK(ids(list) == std::vector<int>({3, 4}));
    CHECK(list.front().id == 3);

    list.unlink(d);  // back
    CHECK(ids(list) == std::vector<int>({3}));
    CHECK(list.back().id == 3);

    list.unlink(c);  // last remaining
    CHECK(list.empty());
    CHECK(list.size() == 0);
}

void testPopFrontBack() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);

    Order* front = list.popFront();
    CHECK(front == &a);
    CHECK(!a.isLinked());
    CHECK(ids(list) == std::vector<int>({2, 3}));

    Order* back = list.popBack();
    CHECK(back == &c);
    CHECK(!c.isLinked());
    CHECK(ids(list) == std::vector<int>({2}));

    CHECK(list.popBack() == &b);
    CHECK(list.empty());
    CHECK(list.popFront() == nullptr);
    CHECK(list.popBack() == nullptr);
}

void testReverseIteration() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);

    std::vector<int> rev;
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
        rev.push_back(it->id);
    }
    CHECK(rev == std::vector<int>({3, 2, 1}));

    std::vector<int> revPostInc;
    for (auto it = list.rbegin(); it != list.rend();) {
        revPostInc.push_back(it->id);
        it++;
    }
    CHECK(revPostInc == std::vector<int>({3, 2, 1}));
}

void testBidirectionalIterator() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);

    auto it = list.end();
    --it;
    CHECK(it->id == 3);
    --it;
    CHECK(it->id == 2);
    ++it;
    CHECK(it->id == 3);

    auto it2 = list.begin();
    it2++;
    CHECK(it2->id == 2);
}

void testConstIteration() {
    IntrusiveList<Order> list;
    Order a(1), b(2);
    list.pushBack(a);
    list.pushBack(b);
    const IntrusiveList<Order>& clist = list;
    CHECK(ridsConst(clist) == std::vector<int>({1, 2}));

    std::vector<int> viaForEachConst;
    clist.forEach([&](const Order& o) { viaForEachConst.push_back(o.id); });
    CHECK(viaForEachConst == std::vector<int>({1, 2}));
}

void testForEach() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);

    std::vector<int> seen;
    list.forEach([&](Order& o) { seen.push_back(o.id); });
    CHECK(seen == std::vector<int>({1, 2, 3}));
}

void testRForEachSafeUnlink() {
    // rForEach must tolerate the visited node being unlinked by func.
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3), d(4), e(5);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);
    list.pushBack(d);
    list.pushBack(e);

    std::vector<int> visited;
    list.rForEach([&](Order& o) {
        visited.push_back(o.id);
        if (o.id % 2 == 0) {
            list.unlink(o);
        }
    });
    // Visited in reverse order 5,4,3,2,1
    CHECK(visited == std::vector<int>({5, 4, 3, 2, 1}));
    // Evens (2, 4) removed, odds remain in original relative order.
    CHECK(ids(list) == std::vector<int>({1, 3, 5}));
}

void testDestructorUnlinksAll() {
    Order a(1), b(2), c(3);
    {
        IntrusiveList<Order> list;
        list.pushBack(a);
        list.pushBack(b);
        list.pushBack(c);
        CHECK(a.isLinked() && b.isLinked() && c.isLinked());
    }
    CHECK(!a.isLinked());
    CHECK(!b.isLinked());
    CHECK(!c.isLinked());
}

void testMoveConstructAndAssign() {
    IntrusiveList<Order> list;
    Order a(1), b(2);
    list.pushBack(a);
    list.pushBack(b);

    IntrusiveList<Order> moved(std::move(list));
    CHECK(list.empty());
    CHECK(ids(moved) == std::vector<int>({1, 2}));
    CHECK(a.isLinked());  // still linked, just owned by `moved` now

    IntrusiveList<Order> other;
    Order c(3);
    other.pushBack(c);
    other = std::move(moved);
    CHECK(moved.empty());
    CHECK(!c.isLinked());  // `other`'s prior contents were unlinked on move-assign
    CHECK(ids(other) == std::vector<int>({1, 2}));
}

void testFreshlyConstructedNodeIsUnlinked() {
    Order a(42);
    CHECK(!a.isLinked());
}

// Hooks is explicitly non-copyable/non-movable: copying or moving a linked
// node would silently corrupt the list's internal links.
void testHooksNotCopyableOrMovable() {
    using Hooks = IntrusiveList<Order>::Hooks;
    static_assert(!std::is_copy_constructible_v<Hooks>, "Hooks must not be copy-constructible");
    static_assert(!std::is_move_constructible_v<Hooks>, "Hooks must not be move-constructible");
    static_assert(!std::is_copy_assignable_v<Hooks>, "Hooks must not be copy-assignable");
    static_assert(!std::is_move_assignable_v<Hooks>, "Hooks must not be move-assignable");
    static_assert(!std::is_copy_constructible_v<Order>, "a type with Hooks as a base must not be copy-constructible");
}

void testConstFrontBack() {
    IntrusiveList<Order> list;
    Order a(1), b(2), c(3);
    list.pushBack(a);
    list.pushBack(b);
    list.pushBack(c);

    const IntrusiveList<Order>& clist = list;
    CHECK(clist.front().id == 1);
    CHECK(clist.back().id == 3);
}

// Cross-check size() and iteration order against a reference std::vector through a
// randomized sequence of pushFront/pushBack/unlink operations.
void testSizeAndOrderUnderMixedOperations() {
    IntrusiveList<Order> list;
    // deque, not vector: Order (via Hooks) is intentionally non-movable, and growing a
    // vector requires relocating existing elements; deque never relocates on growth.
    std::deque<Order> storage;
    for (int i = 0; i < 64; ++i) {
        storage.emplace_back(i);
    }

    std::vector<int> reference;  // logical order, mirrors the list
    std::mt19937 rng(12345);

    for (auto& node : storage) {
        if (rng() % 2 == 0) {
            list.pushFront(node);
            reference.insert(reference.begin(), node.id);
        } else {
            list.pushBack(node);
            reference.push_back(node.id);
        }
    }
    CHECK(list.size() == reference.size());
    CHECK(ids(list) == reference);

    // Unlink roughly a third of the nodes (every third one still linked) and keep
    // the reference vector in sync.
    for (std::size_t i = 0; i < storage.size(); i += 3) {
        list.unlink(storage[i]);
        reference.erase(std::find(reference.begin(), reference.end(), storage[i].id));
    }
    CHECK(list.size() == reference.size());
    CHECK(ids(list) == reference);
}

}  // namespace

int main() {
    testEmptyList();
    testPushFrontOrder();
    testPushBackOrder();
    testMixedPush();
    testUnlinkMiddleFrontBack();
    testPopFrontBack();
    testReverseIteration();
    testBidirectionalIterator();
    testConstIteration();
    testForEach();
    testRForEachSafeUnlink();
    testDestructorUnlinksAll();
    testMoveConstructAndAssign();
    testFreshlyConstructedNodeIsUnlinked();
    testHooksNotCopyableOrMovable();
    testConstFrontBack();
    testSizeAndOrderUnderMixedOperations();

    if (failures == 0) {
        std::printf("All IntrusiveList tests passed.\n");
        return 0;
    }
    std::printf("%d check(s) failed.\n", failures);
    return 1;
}

