//
// FixedSizeString_test.cpp
//
#include "FixedSizeString.hpp"

#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_set>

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

struct CountryCodeTraits {
    static constexpr std::size_t SIZE = 2;
};
using CountryCode = FixedSizeString<CountryCodeTraits>;

struct ExchangeCodeTraits {
    static constexpr std::size_t SIZE = 4;
};
using ExchangeCode = FixedSizeString<ExchangeCodeTraits>;

void testDefaultAndNullptr() {
    CountryCode a;
    CHECK(a.empty());
    CHECK(a.capacity() == 2);
    CHECK(a.size() == 2);
    CHECK(a.toString() == std::string_view{});

    CountryCode b(nullptr);
    CHECK(b.empty());
    CHECK(a == b);

    a = "US";
    CHECK(!a.empty());
    a = nullptr;
    CHECK(a.empty());
}

void testConstructFromLiteralExactLength() {
    CountryCode us = "US";  // implicit: exact-length literal
    CHECK(!us.empty());
    CHECK(us.toString() == "US");
    CHECK(us[0] == 'U' && us[1] == 'S');
    CHECK(us.data().size() == 2);
}

void testConstructFromWrongLengthLiteralFailsToCompile() {
    // "USA" has type char[4]; CountryCode::CAPACITY+1 == 3, so this overload is deleted.
    static_assert(!std::is_constructible_v<CountryCode, decltype("USA")>,
                  "construction from a mismatched-length literal must fail to compile");
    static_assert(std::is_constructible_v<CountryCode, decltype("US")>,
                  "construction from an exact-length literal must compile");
}

void testConstructFromStdArray() {
    CountryCode::StdArrayType arr{'H', 'K'};
    CountryCode hk(arr);
    CHECK(hk.toString() == "HK");
}

void testCheckedConstructionFromStringView() {
    CountryCode sg(std::string_view{"SG"});
    CHECK(sg.toString() == "SG");

    bool threw = false;
    try {
        CountryCode bad(std::string_view{"TOO_LONG"});
        (void)bad;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        CountryCode bad2(std::string_view{"X"});
        (void)bad2;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void testCheckedAssignmentFromStringView() {
    CountryCode c;
    c = std::string_view{"JP"};
    CHECK(c.toString() == "JP");

    bool threw = false;
    try {
        c = std::string_view{"TOOLONG"};
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    // Failed assignment must not have modified the previous value.
    CHECK(c.toString() == "JP");
}

void testAssignmentFromLiteralAndStdArray() {
    CountryCode c;
    c = "AU";
    CHECK(c.toString() == "AU");

    CountryCode::StdArrayType arr{'N', 'Z'};
    c = arr;
    CHECK(c.toString() == "NZ");

    static_assert(!std::is_assignable_v<CountryCode&, decltype("AUS")>,
                  "assignment from a mismatched-length literal must fail to compile");
}

void testEquality() {
    CountryCode us1 = "US";
    CountryCode us2 = "US";
    CountryCode gb = "GB";
    CountryCode empty1;
    CountryCode empty2;

    CHECK(us1 == us2);
    CHECK(!(us1 == gb));
    CHECK(empty1 == empty2);
    CHECK(!(us1 == empty1));

    CHECK(us1 == std::string_view{"US"});
    CHECK(!(us1 == std::string_view{"GB"}));

    CHECK(us1 == CountryCode::ArrayType{"US"});
    CHECK(!(empty1 == CountryCode::ArrayType{"US"}));  // empty never equals a non-empty literal

    CountryCode::StdArrayType arr{'U', 'S'};
    CHECK(us1 == arr);
}

void testOrdering() {
    CountryCode a = "AA";
    CountryCode b = "AB";
    CountryCode c = "AA";

    CHECK(a < b);
    CHECK(b > a);
    CHECK(a == c);
    CHECK((a <=> b) < 0);
    CHECK((a <=> std::string_view{"AB"}) < 0);
}

void testHash() {
    CountryCode a = "US";
    CountryCode b = "US";
    CountryCode c = "GB";
    CHECK(a.hash() == b.hash());

    std::unordered_set<CountryCode> set;
    set.insert(a);
    set.insert(c);
    CHECK(set.count(b) == 1);  // std::hash<CountryCode> + operator== work together
    CHECK(set.size() == 2);
}

void testOstream() {
    ExchangeCode ex = "NYSE";
    std::ostringstream oss;
    oss << ex;
    CHECK(oss.str() == "NYSE");

    ExchangeCode empty;
    std::ostringstream oss2;
    oss2 << empty;
    CHECK(oss2.str().empty());
}

void testClearAndDataVsToString() {
    ExchangeCode ex = "ASX ";  // 4 chars, including a trailing space: still "non-empty" by design
    CHECK(!ex.empty());
    CHECK(ex.data().size() == 4);

    ex.clear();
    CHECK(ex.empty());
    CHECK(ex.toString().empty());
    CHECK(ex.data().size() == 4);  // data() always spans the full buffer, even when cleared
}

void testCopyAndMove() {
    CountryCode a = "US";
    CountryCode b = a;  // copy
    CHECK(b == a);

    CountryCode c = std::move(b);
    CHECK(c == a);

    CountryCode d;
    d = a;
    CHECK(d == a);
}

}  // namespace

int main() {
    testDefaultAndNullptr();
    testConstructFromLiteralExactLength();
    testConstructFromWrongLengthLiteralFailsToCompile();
    testConstructFromStdArray();
    testCheckedConstructionFromStringView();
    testCheckedAssignmentFromStringView();
    testAssignmentFromLiteralAndStdArray();
    testEquality();
    testOrdering();
    testHash();
    testOstream();
    testClearAndDataVsToString();
    testCopyAndMove();

    if (failures == 0) {
        std::printf("All FixedSizeString tests passed.\n");
        return 0;
    }
    std::printf("%d check(s) failed.\n", failures);
    return 1;
}

