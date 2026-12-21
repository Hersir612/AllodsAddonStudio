#pragma once

#include <cmath>
#include <concepts>
#include <cstdint>
#include <limits>
#include <numeric> // IWYU pragma: keep -- std::saturating_add/_mul, see addSaturating
#include <type_traits>

// Narrowing a floating-point value that came from OUTSIDE the editor into an
// integer.
//
// `static_cast<T>(d)` is undefined behaviour whenever the truncated value does
// not fit T -- and NaN never fits anything ([conv.fpint]/1). Everything an
// addon, a plugin, a JSON-RPC client or a settings file hands us is one keyword
// away from `math.huge`, `1e300` or `0/0`, so the cast cannot stand at the
// boundary: on x86-64 it folds every one of them onto INT64_MIN, which is a
// perfectly usable number that then travels on into the world state (a guild
// balance of -9.2e18) or inverts a decision (`std::max(delay, 0)` on INT64_MIN
// is 0, so "postpone forever" becomes "run now").
//
// In base/ rather than next to any one boundary: the emulator's Lua hosts, the
// MCP server's schema check and the breakpoint file all read untrusted numbers,
// and a second copy of this reasoning is a second chance to get it wrong.
namespace aoui::base {

// What a number may be narrowed INTO. `bool` is excluded on purpose: saturating
// into it says nothing (every non-zero magnitude is the same `true`), and a
// caller who wants a truth value wants a comparison, not a narrowing.
template <typename T>
concept NarrowTarget = std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool>;

static_assert(!NarrowTarget<double>, "the target of a narrowing is not a floating type");
static_assert(!NarrowTarget<bool>, "a magnitude does not narrow into a truth value");
static_assert(NarrowTarget<std::int64_t> && NarrowTarget<int>);

// Counts reported to Qt use int even when the file range uses size_t.
template <NarrowTarget T, NarrowTarget U>
[[nodiscard]] constexpr T castSaturating(U value) noexcept {
    // почему NOLINT: clang ещё не относит std::saturating_cast к <numeric>
    // libstdc++ 16 (см. docs/guideline-exceptions.md#9).
    // NOLINTNEXTLINE(misc-include-cleaner)
    return std::saturating_cast<T>(value);
}

// `value` as a T, saturating at T's own range instead of wrapping or trapping.
// NaN answers 0 -- it names no magnitude at all, and every caller here treats 0
// as "nothing was asked for" (an absent field, a zero delay, an empty sum).
//
// The bounds are compared in `double`: converting T's limits the other way is
// exact for every type up to 2^53 and rounds AWAY from the range for the wider
// ones (INT64_MAX becomes 2^63), so a value that survives both comparisons is
// representable by construction.
template <NarrowTarget T>
[[nodiscard]] constexpr T saturateToInteger(double value) noexcept {
    if (std::isnan(value))
        return T{0};
    constexpr auto lowest = static_cast<double>(std::numeric_limits<T>::min());
    constexpr auto highest = static_cast<double>(std::numeric_limits<T>::max());
    if (value <= lowest)
        return std::numeric_limits<T>::min();
    if (value >= highest)
        return std::numeric_limits<T>::max();
    return static_cast<T>(value);
}

// A double narrowed to float without the undefined case. A FINITE value past
// float's range has no conversion at all ([conv.double]: "otherwise, the
// behavior is undefined") -- it is not "infinity", however x86 happens to round
// it -- so it saturates to the largest float of its sign. NaN and the two
// infinities are values a float has, and carry over as themselves: whether
// they are acceptable is the caller's question (an angle refuses them, a scale
// clamps them). Comparisons only, for the reason representsExactInteger gives.
[[nodiscard]] constexpr float saturateToFloat(double value) noexcept {
    constexpr auto highest = static_cast<double>(std::numeric_limits<float>::max());
    constexpr double infinity = std::numeric_limits<double>::infinity();
    if (value > highest && value < infinity)
        return std::numeric_limits<float>::max();
    if (value < -highest && value > -infinity)
        return std::numeric_limits<float>::lowest();
    return static_cast<float>(value);
}

// `a + b` and `a * b`, saturating at T's range instead of overflowing -- signed
// overflow is undefined behaviour just as the narrowing above is, and the two
// travel together: a saturated value is a huge one, and the next thing the code
// does with it is usually add it to a clock or to a balance.
//
// The arithmetic is the standard's (C++26 <numeric>, std::saturating_add and
// std::saturating_mul). The two names stay as this project's spelling of it for
// one reason: clang's include map does not know yet which header provides those
// functions, and one suppression here is better than one at every call.
template <NarrowTarget T>
[[nodiscard]] constexpr T addSaturating(T a, T b) noexcept {
    // почему NOLINT: символ есть в <numeric> libstdc++ 16, clang его туда ещё
    // не относит (см. docs/guideline-exceptions.md#9).
    // NOLINTNEXTLINE(misc-include-cleaner)
    return std::saturating_add(a, b);
}

template <NarrowTarget T>
[[nodiscard]] constexpr T mulSaturating(T a, T b) noexcept {
    // почему NOLINT: то же, что строкой выше (см. docs/guideline-exceptions.md#9).
    // NOLINTNEXTLINE(misc-include-cleaner)
    return std::saturating_mul(a, b);
}

static_assert(addSaturating<std::int64_t>(std::numeric_limits<std::int64_t>::max(), 1) ==
              std::numeric_limits<std::int64_t>::max());
static_assert(addSaturating<std::int64_t>(std::numeric_limits<std::int64_t>::min(), -1) ==
              std::numeric_limits<std::int64_t>::min());
static_assert(mulSaturating<std::int64_t>(std::numeric_limits<std::int64_t>::max(), 5) ==
              std::numeric_limits<std::int64_t>::max());
static_assert(mulSaturating<int>(-7, 6) == -42);

// Whether `value` is a whole number that a double carries EXACTLY -- the test a
// validator wants before it accepts a JSON number as an integer, and the test a
// formatter wants before it prints one in hex. Beyond 2^53 consecutive integers
// are no longer distinguishable in a double, so "1e300 is a whole number" is
// true and useless: it names a value no integer field can hold.
[[nodiscard]] constexpr bool representsExactInteger(double value) noexcept {
    constexpr double kExactIntegerLimit = 9007199254740992.0; // 2^53
    // Comparisons rather than <cmath>: NaN fails every one of them and both
    // infinities fail the bound, so this line decides "finite and in range"
    // on its own -- and it stays constant-evaluable on BOTH compilers. GCC
    // constant-folds std::trunc/std::fabs, clang does not, and the clang-tidy
    // gate reads this header too (it rejected the <cmath> spelling outright).
    if (!(value >= -kExactIntegerLimit && value <= kExactIntegerLimit))
        return false;
    // The bound above is what makes this cast safe: 2^53 is far inside int64.
    return static_cast<double>(static_cast<std::int64_t>(value)) == value;
}

} // namespace aoui::base
