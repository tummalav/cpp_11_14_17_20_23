//
// FixedSizeString: fixed-capacity string for small, constant-width fields --
// e.g. a 2-letter country code or a 4-character exchange code.
//
// The string always occupies exactly TTraits::SIZE bytes (CAPACITY); there is
// no implicit padding or truncation. Construction/assignment from a
// std::string_view of the wrong length throws; construction/assignment from
// a string literal of the wrong length fails to compile (the mismatched
// overload is explicitly deleted), so truncation bugs show up at the call
// site rather than silently corrupting data.
//
// Example: a 2-byte country code.
//
//   struct CountryCodeTraits {
//       static constexpr std::size_t SIZE = 2;
//   };
//   using CountryCode = muse2::util::FixedSizeString<CountryCodeTraits>;
//   CountryCode us = "US";              // exact length: compiles, implicit
//   CountryCode bad = "USA";            // wrong length: fails to compile (deleted overload)
//   CountryCode fromView(std::string_view{"US"});  // checked at runtime; throws if size != 2
//
// RECONSTRUCTED from a garbled OCR/screen-capture transcription (IDE sidebar
// text and UI chrome were interleaved with the source and had to be
// discarded). The original depended on an internal Muse2 framework
// (<Muse2/Util/Exception.hpp>'s THROW_EX macro, <Muse2/Util/Hash.hpp>'s
// hashCombine(), and fmt/{core,ostream}.h for formatting) that is not
// available in this repo; those are replaced below with std::runtime_error,
// std::hash<std::string_view>, and a plain std::ostream operator<<
// respectively. Items marked ASSUMPTION were illegible/ambiguous in the
// capture or are such substitutions.
//
#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <compare>
#include <concepts>
#include <cstddef>
#include <functional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace muse2::util {

template <typename TTraits>
class FixedSizeString {
public:
    // The string's capacity is fixed and always equal to its length.
    static constexpr std::size_t CAPACITY = TTraits::SIZE;
    static_assert(CAPACITY > 0);

    using ArrayType = char[CAPACITY + 1];  // the type of a matching string literal, e.g. "US" for CAPACITY == 2
    using StdArrayType = std::array<char, CAPACITY>;

    constexpr FixedSizeString() noexcept = default;  // all-zero: empty()
    constexpr FixedSizeString(const FixedSizeString&) noexcept = default;
    constexpr FixedSizeString(FixedSizeString&&) noexcept = default;

    // NOLINTNEXTLINE(google-explicit-constructor)
    constexpr FixedSizeString(std::nullptr_t) noexcept {}  // same as default: empty

    /** @brief Checked construction: throws std::runtime_error unless sv.size() == CAPACITY. */
    explicit FixedSizeString(std::string_view sv) { checkedCopy(sv); }

    // Unchecked construction from a matching-length, null-terminated char array (typically a string literal).
    // NOLINTNEXTLINE(google-explicit-constructor)
    constexpr FixedSizeString(const ArrayType& array) noexcept { uncheckedCopy(constructSv(array)); }

    constexpr explicit FixedSizeString(const StdArrayType& array) noexcept { uncheckedCopy(constructSv(array)); }

    // Deleted to avoid silently truncating or reading past a string literal of the wrong length.
    template <std::size_t N>
    constexpr FixedSizeString(const char (&array)[N]) = delete;  // NOLINT(google-explicit-constructor)

    constexpr ~FixedSizeString() = default;

    [[nodiscard]] constexpr char operator[](std::size_t i) const noexcept {
        assert(i < m_data.size());
        return m_data[i];
    }

    constexpr FixedSizeString& operator=(const FixedSizeString&) noexcept = default;
    constexpr FixedSizeString& operator=(FixedSizeString&&) noexcept = default;

    constexpr FixedSizeString& operator=(const ArrayType& array) noexcept {
        uncheckedCopy(constructSv(array));
        return *this;
    }
    constexpr FixedSizeString& operator=(const StdArrayType& array) noexcept {
        uncheckedCopy(constructSv(array));
        return *this;
    }

    // Deleted for the same reason as the matching constructor above.
    template <std::size_t N>
    constexpr FixedSizeString& operator=(const char (&array)[N]) = delete;

    constexpr FixedSizeString& operator=(std::nullptr_t) noexcept {
        clear();
        return *this;
    }

    /** @brief Checked assignment: throws std::runtime_error unless sv.size() == CAPACITY. */
    FixedSizeString& operator=(std::string_view sv) {
        checkedCopy(sv);
        return *this;
    }

    [[nodiscard]] constexpr auto operator<=>(const FixedSizeString&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(std::string_view s) const noexcept { return data() <=> s; }
    [[nodiscard]] constexpr auto operator<=>(const ArrayType& array) const noexcept { return data() <=> constructSv(array); }
    [[nodiscard]] constexpr auto operator<=>(const StdArrayType& array) const noexcept { return data() <=> constructSv(array); }

    [[nodiscard]] constexpr bool operator==(const FixedSizeString& rhs) const noexcept {
        if (empty() && rhs.empty()) {
            return true;
        }
        return std::ranges::equal(m_data, rhs.m_data);
    }
    [[nodiscard]] constexpr bool operator==(std::string_view s) const noexcept { return toString() == s; }
    [[nodiscard]] constexpr bool operator==(const ArrayType& array) const noexcept {
        if (empty()) {
            return false;  // array (a string literal) is never considered empty
        }
        return data() == constructSv(array);
    }
    [[nodiscard]] constexpr bool operator==(const StdArrayType& array) const noexcept {
        if (empty()) {
            return false;
        }
        return data() == constructSv(array);
    }

    // ASSUMPTION: replaces the original's util::hashCombine(), which is not available here.
    [[nodiscard]] constexpr std::size_t hash() const noexcept { return std::hash<std::string_view>{}(toString()); }

    constexpr void clear() noexcept { m_data.fill('\0'); }

    [[nodiscard]] constexpr std::size_t capacity() const noexcept { return m_data.size(); }
    // ASSUMPTION: size() added as a convenience synonym for capacity() (the two always agree by design).
    [[nodiscard]] constexpr std::size_t size() const noexcept { return m_data.size(); }
    [[nodiscard]] constexpr bool empty() const noexcept { return m_data[0] == '\0'; }

    /** @return The logical content: empty if cleared/default-constructed, otherwise all CAPACITY bytes. */
    [[nodiscard]] constexpr std::string_view toString() const noexcept { return empty() ? std::string_view{} : data(); }

    /** @return A view over all CAPACITY bytes, regardless of empty(). */
    [[nodiscard]] constexpr std::string_view data() const noexcept { return {m_data.begin(), m_data.end()}; }

private:
    std::array<char, CAPACITY> m_data{};  // zero-initialized; m_data[0] == '\0' <=> empty()

    template <typename T>
        requires std::same_as<T, ArrayType> || std::same_as<T, StdArrayType>
    static constexpr std::string_view constructSv(const T& array) noexcept {
        return std::string_view(std::begin(array), std::begin(array) + CAPACITY);
    }

    constexpr void uncheckedCopy(std::string_view sv) noexcept {
        std::copy(sv.begin(), sv.begin() + CAPACITY, m_data.begin());
    }

    // Allows only a string that contains exactly CAPACITY characters.
    void checkedCopy(std::string_view sv) {
        if (sv.size() != CAPACITY) {
            // ASSUMPTION: replaces the original's THROW_EX(std::runtime_error, ...) (Muse2 macro, not available here).
            throw std::runtime_error("FixedSizeString: input must have length exactly " + std::to_string(CAPACITY) +
                                      " chars (current length is " + std::to_string(sv.size()) + ")");
        }
        uncheckedCopy(sv);
    }
};

// ASSUMPTION: replaces the original's fmt::formatter<FixedSizeString<TTraits>> specialization (fmt is not a
// dependency of this repo). This plain std::ostream operator<< gives equivalent printing support.
template <typename TTraits>
std::ostream& operator<<(std::ostream& os, const FixedSizeString<TTraits>& s) {
    return os << s.toString();
}

}  // namespace muse2::util

namespace std {
template <typename TTraits>
struct hash<::muse2::util::FixedSizeString<TTraits>> {
    std::size_t operator()(const ::muse2::util::FixedSizeString<TTraits>& fixedSizeString) const noexcept {
        return fixedSizeString.hash();
    }
};
}  // namespace std

