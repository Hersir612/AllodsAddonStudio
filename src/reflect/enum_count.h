#pragma once

#include <array>
#include <cstddef>
#if defined(__cpp_impl_reflection)
#include <meta>
#endif
#include <type_traits>

// A hand-written name table checked against its enum.
//
// The emulator spells an enum's game-side names in a table next to the enum
// ("ENUM_LFGRole_Tank", ...): the names are the game's, not the identifiers, so
// reflection cannot generate them. What it CAN do is count. A table one row
// short used to compile: the new enumerator simply had no name (enumName()
// answered ""), and a number an addon passed for it was refused as out of
// range, because the table's size was also the range check. With the assert
// below beside each table, adding an enumerator without its row is a compile
// error on the compiler that builds the tree.
namespace aoui::reflect {

// Whether `names` has exactly one row per enumerator of E.
//
// GCC answers by reflection. A compiler without P2996 (clang, which only
// measures this tree) cannot count enumerators at all and answers "yes": the
// guard is the build's, not the linter's.
//
// `tail` is for an enum that ends in enumerators which are not values of the
// thing itself -- a boundary ("everything at or after this is no slot") -- and
// have no name to give: that many are left out of the count. A named type
// rather than a bare number, so the call says what the 1 is.
struct UnnamedTail {
    std::size_t count = 0;
};

template <typename E, std::size_t N>
    requires std::is_enum_v<E>
[[nodiscard]] consteval bool namesCoverEnum(const std::array<const char*, N>& names,
                                            [[maybe_unused]] UnnamedTail tail = {}) noexcept {
#if defined(__cpp_impl_reflection)
    return std::meta::enumerators_of(^^E).size() == names.size() + tail.count;
#else
    return names.size() == N;
#endif
}

namespace detail {
enum class CountProbe : unsigned char { One, Two };
inline constexpr std::array<const char*, 2> kBoth{"one", "two"};
inline constexpr std::array<const char*, 1> kShort{"one"};
} // namespace detail
static_assert(namesCoverEnum<detail::CountProbe>(detail::kBoth));
static_assert(namesCoverEnum<detail::CountProbe>(detail::kShort, UnnamedTail{1}));
#if defined(__cpp_impl_reflection)
static_assert(!namesCoverEnum<detail::CountProbe>(detail::kShort),
              "a table one row short has to be refused -- that is the whole of this header");
#endif

} // namespace aoui::reflect
