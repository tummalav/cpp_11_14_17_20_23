// Functional tests for Histogram.hpp.
// Build: g++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread Histogram_test.cpp -o histogram_test
#include "Histogram.hpp"

#include <chrono>
#include <cstdio>
#include <type_traits>
#include <utility>

using muse2::util::Histogram;
using Ns = std::chrono::nanoseconds;

static int failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

static void testEmpty() {
    Histogram<Ns> h(4, Ns{10}, Ns{0});
    CHECK(h.empty());
    const auto basic = h.getBasicStats();
    CHECK(basic.sampleCount == 0);
}

static void testBucketLayoutAndOutliers() {
    Histogram<Ns> h(4, Ns{10}, Ns{0});  // covers [0, 40)
    for (long long v : {0LL, 9LL, 10LL, 39LL, 40LL, -1LL}) {
        h.record(Ns{v});
    }
    CHECK(!h.empty());
    const auto r = h.report();
    CHECK(r.sampleCount == 6);
    CHECK(r.outliers == 2);
    CHECK(r.bucketCounts.size() == 4);
    CHECK(r.bucketCounts[0] == 2);
    CHECK(r.bucketCounts[1] == 1);
    CHECK(r.bucketCounts[2] == 0);
    CHECK(r.bucketCounts[3] == 1);
}

static void testBasicStats() {
    Histogram<Ns> h(4, Ns{10}, Ns{0});
    for (long long v : {0LL, 9LL, 10LL, 39LL, 40LL, -1LL}) {
        h.record(Ns{v});
    }
    const auto b = h.getBasicStats();
    CHECK(b.sampleCount == 6);
    CHECK(b.min == Ns{-1});
    CHECK(b.max == Ns{40});
    CHECK(b.avg == Ns{97 / 6});  // sum = 97
}

static void testNegativeBucketSize() {
    Histogram<Ns> h(2, Ns{-10}, Ns{20});  // ASSUMPTION: covers [0, 20)
    h.record(Ns{5});
    h.record(Ns{15});
    h.record(Ns{20});
    const auto r = h.report();
    CHECK(r.bucketCounts.size() == 2);
    CHECK(r.bucketCounts[0] == 1);
    CHECK(r.bucketCounts[1] == 1);
    CHECK(r.outliers == 1);
}

static void testReportResetClears() {
    Histogram<Ns> h(4, Ns{10}, Ns{0});
    h.record(Ns{5});
    h.record(Ns{50});
    const auto first = h.report(true);
    CHECK(first.sampleCount == 2);
    CHECK(first.outliers == 1);
    CHECK(h.empty());
    const auto second = h.report();
    CHECK(second.sampleCount == 0);
    CHECK(second.outliers == 0);
    CHECK(second.bucketCounts[0] == 0);
}

static void testMoveConstruct() {
    Histogram<Ns> a(4, Ns{10}, Ns{0});
    a.record(Ns{12});
    Histogram<Ns> b(std::move(a));
    const auto r = b.report();
    CHECK(r.sampleCount == 1);
    CHECK(r.bucketCounts[1] == 1);
}

static void testNonCopyable() {
    static_assert(!std::is_copy_constructible_v<Histogram<Ns>>);
    static_assert(!std::is_copy_assignable_v<Histogram<Ns>>);
}

int main() {
    testEmpty();
    testBucketLayoutAndOutliers();
    testBasicStats();
    testNegativeBucketSize();
    testReportResetClears();
    testMoveConstruct();
    testNonCopyable();

    if (failures == 0) {
        std::puts("PASS all Histogram tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

