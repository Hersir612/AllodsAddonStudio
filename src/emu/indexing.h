#pragma once

#include <concepts>
#include <cstddef>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>

#include "base/narrow_number.h"

// The two shapes an index takes on the addon-facing side of the emulator.
//
// Almost everything in emu/ is the Lua boundary, and an index that arrived from
// an addon's script is untrusted input: it decides nothing but whether the
// answer is a value or a refusal, and it must never be able to walk the editor
// off the end of an array. Both shapes below are total, and both were written
// out by hand in forty-odd files before they lived here -- the name lookup as
// `names[static_cast<std::size_t>(std::to_underlying(value))]`, the element
// lookup as `at < xs.size() ? &xs[at] : nullptr`.
namespace aoui::emu {

// ---- a name table -----------------------------------------------------------

// The name at `at`, or the empty name when the table has no such row.
//
// Total on purpose. The tables are written one entry per enumerator, so a value
// that came through the fixture parser or through a name lookup always has a
// row; but "the table is complete" is a claim about our own data, not one an
// addon may be allowed to test by reading past the end.
[[nodiscard]] constexpr const char* nameAt(std::span<const char* const> names,
                                           std::size_t at) noexcept {
    // subspan().front() rather than names[at]: the same access, and it says
    // that the bound was decided in the condition just before it.
    return at < names.size() ? names.subspan(at).front() : "";
}

// T.10: the enum overload takes the ENUM and not its number -- that is the
// whole point of it, and the concept is what keeps a raw index from slipping in
// and making the underlying-value cast a silent no-op (`nameAt` is the spelling
// for an index). The negative asserts are the proof that it cuts.
template <typename E>
concept NamedEnum = std::is_scoped_enum_v<E>;

static_assert(NamedEnum<std::byte>);
static_assert(!NamedEnum<int>, "a raw index is not a name-carrying enum");
static_assert(!NamedEnum<std::size_t>, "nor is the index type the table is subscripted by");

// The engine name `value` is reported by, looked up in the table written next
// to its enum (kMonthNames beside the months, kLfgRoleNames beside LfgRole).
template <NamedEnum E>
[[nodiscard]] constexpr const char* enumName(std::span<const char* const> names, E value) noexcept {
    return nameAt(names, static_cast<std::size_t>(std::to_underlying(value)));
}

// The enumerator an addon named by its NUMBER (`alignX = WIDGET_ALIGN_CENTER`
// is a number by the time it gets here), or nothing when the enum has no such
// value. `last` is the enum's final enumerator; the enums this serves count
// from zero without gaps, which is what makes one bound enough.
//
// A value that names nothing is refused rather than stored: a cast would keep
// `7` as an alignment no layout branch knows, and `1e300` has no conversion to
// an integer at all. A fraction truncates toward zero, as the plain cast this
// replaces always did.
template <NamedEnum E>
[[nodiscard]] constexpr std::optional<E> enumAt(double number, E last) noexcept {
    const auto pastLast = static_cast<double>(std::to_underlying(last)) + 1.0;
    if (!(number > -1.0 && number < pastLast)) // false for NaN too
        return std::nullopt;
    return static_cast<E>(base::saturateToInteger<std::underlying_type_t<E>>(number));
}

static_assert(enumAt(1.0, std::byte{2}) == std::byte{1});
static_assert(enumAt(2.9, std::byte{2}) == std::byte{2}, "a fraction truncates toward zero");
static_assert(enumAt(-0.5, std::byte{2}) == std::byte{0});
static_assert(!enumAt(3.0, std::byte{2}), "one past the last enumerator names nothing");
static_assert(!enumAt(-1.0, std::byte{2}));
static_assert(!enumAt(1e300, std::byte{2}), "a number no integer holds names nothing");
static_assert(!enumAt(std::numeric_limits<double>::quiet_NaN(), std::byte{2}));

// ---- an element of a world's own storage ------------------------------------

// What `atOrNull` can look into: storage with elements to point at. Contiguity
// is the cut -- a generated range has no address to hand back, and a node-based
// one cannot be reached by an index in constant time.
template <typename R>
concept IndexableRange = std::ranges::contiguous_range<R> && std::ranges::sized_range<R>;

static_assert(IndexableRange<std::span<const int>>);
static_assert(!IndexableRange<int>, "a scalar is not a range");
static_assert(!IndexableRange<decltype(std::views::iota(0, 1))>,
              "a generated range has no storage to point into");

// The element at `at`, or nullptr when there is none -- the emulator's standard
// answer to an index an addon chose. Signed indices are handled as well as
// unsigned ones, because lua_Integer is signed and "-1" is a thing a script can
// write; a negative one is simply no element.
template <IndexableRange R, std::integral I>
[[nodiscard]] constexpr auto* atOrNull(R& range, I at) noexcept {
    return std::cmp_less_equal(0, at) && std::cmp_less(at, std::ranges::size(range))
               ? std::span{range}.subspan(static_cast<std::size_t>(at)).data()
               : nullptr;
}

} // namespace aoui::emu
