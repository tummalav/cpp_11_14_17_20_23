//
// FixedPrecisionFloat_test.cpp
//
#include "FixedPrecisionFloat.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <type_traits>

using namespace muse2::util;

namespace {

struct PriceTag {};
struct QtyTag {};

using Price = FixedPrecisionFloat<std::int64_t, 4, PriceTag>;   // 4 decimal digits
using Qty = FixedPrecisionFloat<std::int64_t, 4, QtyTag>;

int failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

template <typename F>
bool throwsInvalidArg(F f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

void testUndefined() {
    Price def;
    CHECK(!def.hasValue());
    CHECK(def.getMantissa() == Price::UNDEFINED_MANTISSA_VALUE);
    CHECK(Price::undefined() == def);
    CHECK(Price::max().hasValue());
    CHECK(Price::min().hasValue());
    CHECK(Price::max().getMantissa() == std::numeric_limits<std::int64_t>::max());
}

void testConstruction() {
    CHECK(Price(FPFFromInt{}, 3).getMantissa() == 30000);
    CHECK(near(Price(FPFFromInt{}, 3), 3.0));

    CHECK(Price(FPFFromDoubleTruncated{}, 1.23456789).getMantissa() == 12345);
    CHECK(Price(FPFFromDoubleTruncated{}, -1.23456).getMantissa() == -12345);

    CHECK(Price(FPFFromDoubleRounded{}, 1.23456).getMantissa() == 12346);
    CHECK(Price(FPFFromDoubleRounded{}, 1.23456, 2).getMantissa() == 12300);  // round to 2 digits first
    CHECK(near(Price(FPFFromDoubleRounded{}, 1.23456, 2), 1.23));

    CHECK(Price(FPFIntRepr{}, 12345).getMantissa() == 12345);
    CHECK(near(Price(FPFIntRepr{}, 12345), 1.2345));
}

void testMantissaExp() {
    CHECK(Price(FPFFromMantissaExp{}, 12345, 4).getMantissa() == 12345);
    CHECK(Price(FPFFromMantissaExp{}, 12345, 2).getMantissa() == 1234500);   // 123.45
    CHECK(Price(FPFFromMantissaExp{}, 12345, 6).getMantissa() == 123);       // 0.012345 -> 0.0123
}

void testInvalidDoubles() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(throwsInvalidArg([&] { Price(FPFFromDoubleTruncated{}, nan); }));
    CHECK(throwsInvalidArg([&] { Price(FPFFromDoubleRounded{}, inf); }));
    CHECK(throwsInvalidArg([&] { Price p; p = -inf; }));
}

void testAssignment() {
    Price p;
    p = 7;
    CHECK(p.getMantissa() == 70000);
    p = 2.5;
    CHECK(near(p, 2.5));
    Price q = p;
    CHECK(q == p);
}

void testArithmetic() {
    Price a(FPFFromDoubleTruncated{}, 1.5);
    Price b(FPFFromDoubleTruncated{}, 2.25);

    CHECK((a + b).getMantissa() == 37500);
    CHECK((a - b).getMantissa() == -7500);
    CHECK(near(a * 2, 3.0));
    CHECK(near(2 * a, 3.0));
    CHECK(near(a / 2, 0.75));
    CHECK(near(-a, -1.5));

    Price c = a;
    c += b;
    CHECK(near(c, 3.75));
    c -= b;
    CHECK(near(c, 1.5));
    c *= 3;
    CHECK(near(c, 4.5));
    c /= 3;
    CHECK(near(c, 1.5));
}

void testComparison() {
    Price a(FPFFromDoubleTruncated{}, 1.5);
    Price b(FPFFromDoubleTruncated{}, 2.25);
    CHECK(a < b);
    CHECK(b > a);
    CHECK(a != b);
    CHECK(a == Price(FPFIntRepr{}, 15000));
}

void testHashAndParse() {
    Price a(FPFFromDoubleTruncated{}, 1.5);
    Price b(FPFIntRepr{}, 15000);
    CHECK(a.hash() == b.hash());

    const char good[] = "3.14159";
    const char bad[] = "abc";
    Price p;
    parse(good, good + std::strlen(good), p);
    CHECK(p.getMantissa() == 31416);
    CHECK(throwsInvalidArg([&] { Price x; parse(bad, bad + std::strlen(bad), x); }));
}

void testDistinctTypes() {
    static_assert(!std::is_same_v<Price, Qty>, "tags must produce distinct types");
    static_assert(std::is_same_v<Price::MantissaType, std::int64_t>);
}

}  // namespace

int main() {
    testUndefined();
    testConstruction();
    testMantissaExp();
    testInvalidDoubles();
    testAssignment();
    testArithmetic();
    testComparison();
    testHashAndParse();
    testDistinctTypes();

    if (failures == 0) {
        std::printf("All FixedPrecisionFloat tests passed.\n");
        return 0;
    }
    std::printf("%d check(s) failed.\n", failures);
    return 1;
}

