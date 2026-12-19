//
// FixedPrecisionFloat: decimal fixed-point number stored as an integer mantissa.
//
// value = mantissa / 10^EXP. EXP is the number of decimal digits kept after the point.
//
// RECONSTRUCTED from a partial transcription of FixedPrecisionFloat.cpp.
// Items marked ASSUMPTION were not present in the source and must be verified
// against the original implementation.
//
#pragma once

#include <cassert>
#include <cmath>
#include <compare>
#include <concepts>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace muse2::util {

// ASSUMPTION: Misc.hpp is not available; pow10 is a local constexpr helper.
template <std::integral T>
constexpr T pow10(int n) noexcept {
    T result = 1;
    for (int i = 0; i < n; ++i) {
        result = static_cast<T>(result * 10);
    }
    return result;
}

using FPFExp = std::int8_t;

// Constructor tags.
struct FPFIntRepr {};                 // construct from the raw mantissa
struct FPFFromDoubleTruncated {};     // from double, truncated towards zero to EXP digits
struct FPFFromDoubleRounded {};       // from double, rounded to EXP (or a coarser) digits
struct FPFFromInt {};                 // from an integer value
struct FPFFromMantissaExp {};         // from mantissa with its own exponent

template <std::integral TMantissa, FPFExp EXP, typename TTag = void>
class FixedPrecisionFloat {
    static_assert(std::numeric_limits<TMantissa>::digits10 > EXP, "EXP must leave room in the mantissa");

public:
    using MantissaType = TMantissa;

    static constexpr FPFExp EXPONENT = EXP;
    static constexpr MantissaType DIVISOR = pow10<MantissaType>(EXP);
    static constexpr double MULTIPLIER = 1.0 / static_cast<double>(DIVISOR);

    // Sentinel mantissa meaning "no value".
    static constexpr MantissaType UNDEFINED_MANTISSA_VALUE = std::numeric_limits<MantissaType>::min();
    static constexpr MantissaType MAX_MANTISSA_VALUE = std::numeric_limits<MantissaType>::max();
    static constexpr MantissaType MIN_MANTISSA_VALUE = static_cast<MantissaType>(std::numeric_limits<MantissaType>::min() + 1);

    // ASSUMPTION: the original defines these as static const members; they are
    // provided here as functions to keep the header self-contained.
    static constexpr FixedPrecisionFloat undefined() noexcept { return FixedPrecisionFloat(FPFIntRepr{}, UNDEFINED_MANTISSA_VALUE); }
    static constexpr FixedPrecisionFloat max() noexcept { return FixedPrecisionFloat(FPFIntRepr{}, MAX_MANTISSA_VALUE); }
    static constexpr FixedPrecisionFloat min() noexcept { return FixedPrecisionFloat(FPFIntRepr{}, MIN_MANTISSA_VALUE); }

    constexpr FixedPrecisionFloat() noexcept : m_mantissa(UNDEFINED_MANTISSA_VALUE) {}

    constexpr FixedPrecisionFloat(FPFIntRepr, MantissaType mantissa) noexcept : m_mantissa(mantissa) {}

    FixedPrecisionFloat(FPFFromDoubleTruncated, double p)
        : m_mantissa(static_cast<MantissaType>(checked(p) * DIVISOR)) {}

    // Rounds to roundingExp decimal digits, then expresses the result with EXP digits.
    FixedPrecisionFloat(FPFFromDoubleRounded, double p, FPFExp roundingExp) : m_mantissa(0) {
        checkDoubleValidity(p);
        if (EXP > roundingExp) {
            const auto rounded = static_cast<MantissaType>(std::nearbyint(p * static_cast<double>(pow10<MantissaType>(roundingExp))));
            m_mantissa = static_cast<MantissaType>(rounded * pow10<MantissaType>(EXP - roundingExp));
        } else {
            m_mantissa = static_cast<MantissaType>(std::nearbyint(p * static_cast<double>(DIVISOR)));
        }
    }

    FixedPrecisionFloat(FPFFromDoubleRounded, double p) : FixedPrecisionFloat(FPFFromDoubleRounded{}, p, EXP) {}

    constexpr FixedPrecisionFloat(FPFFromInt, MantissaType num) noexcept
        : m_mantissa(static_cast<MantissaType>(num * DIVISOR)) {}

    // Value = mantissa * 10^-exp, re-expressed with EXP digits (truncating when exp > EXP).
    explicit constexpr FixedPrecisionFloat(FPFFromMantissaExp, MantissaType mantissa, FPFExp exp) noexcept
        : m_mantissa(0) {
        if (EXP == exp) {
            m_mantissa = mantissa;
        } else if (EXP > exp) {
            m_mantissa = static_cast<MantissaType>(mantissa * pow10<MantissaType>(EXP - exp));
        } else {
            m_mantissa = static_cast<MantissaType>(mantissa / pow10<MantissaType>(exp - EXP));
        }
    }

    constexpr FixedPrecisionFloat(const FixedPrecisionFloat&) noexcept = default;
    constexpr FixedPrecisionFloat(FixedPrecisionFloat&&) noexcept = default;
    constexpr FixedPrecisionFloat& operator=(const FixedPrecisionFloat&) noexcept = default;
    constexpr FixedPrecisionFloat& operator=(FixedPrecisionFloat&&) noexcept = default;
    ~FixedPrecisionFloat() = default;

    template <typename T>
        requires std::is_arithmetic_v<T>
    constexpr FixedPrecisionFloat& operator=(T rhs) {
        if constexpr (std::is_floating_point_v<T>) {
            checkDoubleValidity(static_cast<double>(rhs));
            m_mantissa = static_cast<MantissaType>(rhs * DIVISOR);
        } else {
            m_mantissa = static_cast<MantissaType>(rhs * DIVISOR);
        }
        return *this;
    }

    // NOLINTNEXTLINE (google-explicit-constructor)
    [[nodiscard]] constexpr operator double() const noexcept {
        assert(hasValue());
        return static_cast<double>(m_mantissa) * MULTIPLIER;
    }

    [[nodiscard]] constexpr MantissaType getMantissa() const noexcept { return m_mantissa; }
    [[nodiscard]] constexpr bool hasValue() const noexcept { return m_mantissa != UNDEFINED_MANTISSA_VALUE; }

    constexpr auto operator<=>(const FixedPrecisionFloat&) const noexcept = default;

    [[nodiscard]] std::size_t hash() const noexcept { return std::hash<MantissaType>{}(m_mantissa); }

    constexpr FixedPrecisionFloat& operator+=(const FixedPrecisionFloat& rhs) noexcept {
        assert(hasValue() && rhs.hasValue());
        m_mantissa += rhs.m_mantissa;
        return *this;
    }
    constexpr FixedPrecisionFloat& operator-=(const FixedPrecisionFloat& rhs) noexcept {
        assert(hasValue() && rhs.hasValue());
        m_mantissa -= rhs.m_mantissa;
        return *this;
    }

    template <typename T>
        requires std::is_arithmetic_v<T>
    constexpr FixedPrecisionFloat& operator*=(T rhs) noexcept {
        assert(hasValue());
        m_mantissa = static_cast<MantissaType>(m_mantissa * rhs);
        return *this;
    }
    template <typename T>
        requires std::is_arithmetic_v<T>
    constexpr FixedPrecisionFloat& operator/=(T rhs) noexcept {
        assert(hasValue());
        assert(rhs != 0);
        m_mantissa = static_cast<MantissaType>(m_mantissa / rhs);
        return *this;
    }

private:
    MantissaType m_mantissa;

    static constexpr double checked(double p) {
        checkDoubleValidity(p);
        return p;
    }

    static constexpr void checkDoubleValidity(double p) {
        if (!std::isfinite(p)) [[unlikely]] {
            throw std::invalid_argument("Invalid double value: " + std::to_string(p));
        }
    }
};

// ---- Binary operators ------------------------------------------------------

template <std::integral TMantissa, FPFExp EXP, typename TTag>
[[nodiscard]] constexpr FixedPrecisionFloat<TMantissa, EXP, TTag> operator+(
    const FixedPrecisionFloat<TMantissa, EXP, TTag>& lhs, const FixedPrecisionFloat<TMantissa, EXP, TTag>& rhs) noexcept {
    assert(lhs.hasValue() && rhs.hasValue());
    return FixedPrecisionFloat<TMantissa, EXP, TTag>(FPFIntRepr{}, static_cast<TMantissa>(lhs.getMantissa() + rhs.getMantissa()));
}

template <std::integral TMantissa, FPFExp EXP, typename TTag>
[[nodiscard]] constexpr FixedPrecisionFloat<TMantissa, EXP, TTag> operator-(
    const FixedPrecisionFloat<TMantissa, EXP, TTag>& lhs, const FixedPrecisionFloat<TMantissa, EXP, TTag>& rhs) noexcept {
    assert(lhs.hasValue() && rhs.hasValue());
    return FixedPrecisionFloat<TMantissa, EXP, TTag>(FPFIntRepr{}, static_cast<TMantissa>(lhs.getMantissa() - rhs.getMantissa()));
}

template <std::integral TMantissa, FPFExp EXP, typename TTag, typename TRHS>
    requires std::is_arithmetic_v<TRHS>
[[nodiscard]] constexpr FixedPrecisionFloat<TMantissa, EXP, TTag> operator*(
    const FixedPrecisionFloat<TMantissa, EXP, TTag>& lhs, TRHS rhs) noexcept {
    assert(lhs.hasValue());
    return FixedPrecisionFloat<TMantissa, EXP, TTag>(FPFIntRepr{}, static_cast<TMantissa>(lhs.getMantissa() * rhs));
}

template <std::integral TMantissa, FPFExp EXP, typename TTag, typename TLHS>
    requires std::is_arithmetic_v<TLHS>
[[nodiscard]] constexpr FixedPrecisionFloat<TMantissa, EXP, TTag> operator*(
    TLHS lhs, const FixedPrecisionFloat<TMantissa, EXP, TTag>& rhs) noexcept {
    assert(rhs.hasValue());
    return FixedPrecisionFloat<TMantissa, EXP, TTag>(FPFIntRepr{}, static_cast<TMantissa>(rhs.getMantissa() * lhs));
}

template <std::integral TMantissa, FPFExp EXP, typename TTag, typename TRHS>
    requires std::is_arithmetic_v<TRHS>
[[nodiscard]] constexpr FixedPrecisionFloat<TMantissa, EXP, TTag> operator/(
    const FixedPrecisionFloat<TMantissa, EXP, TTag>& lhs, TRHS rhs) noexcept {
    assert(lhs.hasValue());
    assert(rhs != 0);
    return FixedPrecisionFloat<TMantissa, EXP, TTag>(FPFIntRepr{}, static_cast<TMantissa>(lhs.getMantissa() / rhs));
}

template <std::integral TMantissa, FPFExp EXP, typename TTag>
    requires std::is_signed_v<TMantissa>
[[nodiscard]] constexpr FixedPrecisionFloat<TMantissa, EXP, TTag> operator-(
    const FixedPrecisionFloat<TMantissa, EXP, TTag>& value) noexcept {
    assert(value.hasValue());
    return FixedPrecisionFloat<TMantissa, EXP, TTag>(FPFIntRepr{}, static_cast<TMantissa>(-value.getMantissa()));
}

// Parses a decimal string (e.g. "3.14159") and rounds it to EXP digits.
// ASSUMPTION: the original parse() semantics are not fully readable; this is a best-effort version.
template <std::integral TMantissa, FPFExp EXP, typename TTag>
void parse(const char* first, const char* last, FixedPrecisionFloat<TMantissa, EXP, TTag>& val) {
    const std::string text(first, last);
    char* end = nullptr;
    const double d = std::strtod(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size()) {
        throw std::invalid_argument("Invalid decimal string: " + text);
    }
    val = FixedPrecisionFloat<TMantissa, EXP, TTag>(FPFFromDoubleRounded{}, d);
}

}  // namespace muse2::util

