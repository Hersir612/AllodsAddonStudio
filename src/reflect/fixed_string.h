#pragma once

#include <cstddef>
#include <string_view>

namespace aoui::reflect {

// A structural (NTTP-/annotation-usable) compile-time string.
//
// std::string_view cannot be used as an annotation payload because its members
// are private, so it is not a structural type. This literal wrapper exposes a
// public char array and therefore can travel inside [[=DisplayName{...}]].
// Сырые массивы здесь обязательны: structural-тип шаблонного параметра должен
// быть агрегатом из structural-типов, а конструктор обязан принимать именно
// литерал (см. docs/guideline-exceptions.md#7).
template <std::size_t N>
struct fixed_string {
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
    char data[N]{};

    // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
    constexpr explicit(false) fixed_string(const char (&s)[N]) {
        for (std::size_t i = 0; i < N; ++i)
            data[i] = s[i];
    }

    [[nodiscard]] constexpr std::string_view view() const {
        return {data, N - 1}; // drop the trailing '\0'
    }
};

// The deduction guide names the same array reference the constructor takes
// (см. docs/guideline-exceptions.md#7).
template <std::size_t N>
// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
fixed_string(const char (&)[N]) -> fixed_string<N>;

} // namespace aoui::reflect
