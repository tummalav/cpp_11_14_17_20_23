//
// IntrusiveSList_test.cpp
//
#include "IntrusiveSList.hpp"

#include <cstdio>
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

struct PriceLevel : public IntrusiveSList<PriceLevel>::Hooks {
    explicit PriceLevel(int price_) : price(price_) {}
    int price;
};

std::vector<int> prices(IntrusiveSList<PriceLevel>& list) {
    std::vector<int> result;
    for (auto it = list.begin(); it; ++it) {
        result.push_back(it->price);
    }
    return result;
}

std::vector<int> pricesConst(const IntrusiveSList<PriceLevel>& list) {
    std::vector<int> result;
    for (auto it = list.begin(); it; ++it) {
        result.push_back(it->price);
    }
    return result;
}

void testEmptyList() {
    IntrusiveSList<PriceLevel> list;
    CHECK(list.empty());
    CHECK(list.size() == 0);
    CHECK(!list.begin());
}

void testPushFrontOrder() {
    IntrusiveSList<PriceLevel> list;
    PriceLevel a(1), b(2), c(3);
    list.pushFront(&a);
    list.pushFront(&b);
    list.pushFront(&c);
    // pushFront repeatedly -> reverse insertion order
    CHECK(prices(list) == std::vector<int>({3, 2, 1}));
    CHECK(list.size() == 3);
    CHECK(list.front().price == 3);
}

void testRemoveFrontAndPopFront() {
    IntrusiveSList<PriceLevel> list;
    PriceLevel a(1), b(2), c(3);
    list.pushFront(&c);
    list.pushFront(&b);
    list.pushFront(&a);
    CHECK(prices(list) == std::vector<int>({1, 2, 3}));

    list.removeFront();
    CHECK(prices(list) == std::vector<int>({2, 3}));

    PriceLevel* popped = list.popFront();
    CHECK(popped == &b);
    CHECK(prices(list) == std::vector<int>({3}));

    popped = list.popFront();
    CHECK(popped == &c);
    CHECK(list.empty());

    CHECK(list.popFront() == nullptr);  // safe on empty list
}

void testUnlinkViaIterator() {
    IntrusiveSList<PriceLevel> list;
    PriceLevel a(1), b(2), c(3), d(4);
    list.pushFront(&d);
    list.pushFront(&c);
    list.pushFront(&b);
    list.pushFront(&a);
    CHECK(prices(list) == std::vector<int>({1, 2, 3, 4}));

    // Unlink the head via iterator.
    {
        auto it = list.begin();
        auto* removed = IntrusiveSList<PriceLevel>::unlink(it);
        CHECK(removed == &a);
    }
    CHECK(prices(list) == std::vector<int>({2, 3, 4}));

    // Unlink a middle node: advance the iterator to just before it.
    {
        auto it = list.begin();
        ++it;  // now at 'c' (the middle node)
        auto* removed = IntrusiveSList<PriceLevel>::unlink(it);
        CHECK(removed == &c);
    }
    CHECK(prices(list) == std::vector<int>({2, 4}));

    // Unlink the last remaining-via-advance node.
    {
        auto it = list.begin();
        ++it;  // at 'd', the tail
        auto* removed = IntrusiveSList<PriceLevel>::unlink(it);
        CHECK(removed == &d);
    }
    CHECK(prices(list) == std::vector<int>({2}));
}

void testInsertBeforeAndAfter() {
    IntrusiveSList<PriceLevel> list;
    PriceLevel a(1), b(3);
    list.pushFront(&b);
    list.pushFront(&a);
    CHECK(prices(list) == std::vector<int>({1, 3}));

    // insertBefore at begin(): new head.
    PriceLevel zero(0);
    IntrusiveSList<PriceLevel>::insertBefore(list.begin(), &zero);
    CHECK(prices(list) == std::vector<int>({0, 1, 3}));

    // insertBefore at the past-the-end slot (reached by advancing to it): append.
    PriceLevel four(4);
    auto it = list.begin();
    ++it;
    ++it;
    ++it;              // now past the last node; bool(it) is false
    CHECK(!it);
    IntrusiveSList<PriceLevel>::insertBefore(it, &four);
    CHECK(prices(list) == std::vector<int>({0, 1, 3, 4}));

    // insertAfter the node holding '1': insert '2' between 1 and 3.
    PriceLevel two(2);
    auto at1 = list.begin();
    ++at1;  // points at '1'
    IntrusiveSList<PriceLevel>::insertAfter(at1, &two);
    CHECK(prices(list) == std::vector<int>({0, 1, 2, 3, 4}));
}

void testLowerBoundSortedInsert() {
    // Keep the list sorted ascending by price using lowerBound + insertBefore.
    IntrusiveSList<PriceLevel> list;
    auto pred = [](const PriceLevel& node, int val) { return node.price < val; };

    PriceLevel levels[] = {PriceLevel(5), PriceLevel(1), PriceLevel(3), PriceLevel(4), PriceLevel(2)};
    for (auto& lvl : levels) {
        auto it = list.lowerBound(lvl.price, pred);
        IntrusiveSList<PriceLevel>::insertBefore(it, &lvl);
    }
    CHECK(prices(list) == std::vector<int>({1, 2, 3, 4, 5}));

    // lowerBound finds the exact node when it exists.
    auto found = list.lowerBound(3, pred);
    CHECK(bool(found) && found->price == 3);

    // lowerBound past the largest element reaches the end-of-list slot.
    auto past = list.lowerBound(100, pred);
    CHECK(!past);

    // index-reporting overload.
    std::size_t idx = 999;
    auto withIndex = list.lowerBound(4, pred, idx);
    CHECK(bool(withIndex) && withIndex->price == 4);
    CHECK(idx == 3);  // 1, 2, 3 were skipped
}

void testForEach() {
    IntrusiveSList<PriceLevel> list;
    PriceLevel a(1), b(2), c(3);
    list.pushFront(&c);
    list.pushFront(&b);
    list.pushFront(&a);

    std::vector<int> seen;
    list.forEach([&](PriceLevel& p) { seen.push_back(p.price); });
    CHECK(seen == std::vector<int>({1, 2, 3}));

    const IntrusiveSList<PriceLevel>& clist = list;
    CHECK(pricesConst(clist) == std::vector<int>({1, 2, 3}));
    std::vector<int> seenConst;
    clist.forEach([&](const PriceLevel& p) { seenConst.push_back(p.price); });
    CHECK(seenConst == std::vector<int>({1, 2, 3}));
}

void testDestructorClearsNextPointers() {
    PriceLevel a(1), b(2);
    {
        IntrusiveSList<PriceLevel> list;
        list.pushFront(&b);
        list.pushFront(&a);
    }  // list destroyed: every node's _next must be reset to nullptr

    // Re-use the nodes in a fresh list; if _next were left dangling this would corrupt it.
    IntrusiveSList<PriceLevel> list2;
    list2.pushFront(&b);
    list2.pushFront(&a);
    CHECK(prices(list2) == std::vector<int>({1, 2}));
}

void testMoveConstructAndAssign() {
    IntrusiveSList<PriceLevel> list;
    PriceLevel a(1), b(2);
    list.pushFront(&b);
    list.pushFront(&a);

    IntrusiveSList<PriceLevel> moved(std::move(list));
    CHECK(list.empty());
    CHECK(prices(moved) == std::vector<int>({1, 2}));

    IntrusiveSList<PriceLevel> other;
    PriceLevel c(3);
    other.pushFront(&c);
    other = std::move(moved);
    CHECK(moved.empty());
    CHECK(prices(other) == std::vector<int>({1, 2}));
}

}  // namespace

int main() {
    testEmptyList();
    testPushFrontOrder();
    testRemoveFrontAndPopFront();
    testUnlinkViaIterator();
    testInsertBeforeAndAfter();
    testLowerBoundSortedInsert();
    testForEach();
    testDestructorClearsNextPointers();
    testMoveConstructAndAssign();

    if (failures == 0) {
        std::printf("All IntrusiveSList tests passed.\n");
        return 0;
    }
    std::printf("%d check(s) failed.\n", failures);
    return 1;
}

