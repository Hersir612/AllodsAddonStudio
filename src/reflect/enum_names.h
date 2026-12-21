#pragma once

#include <array>
#include <cstddef>
#if defined(__cpp_impl_reflection)
#include <meta>
#endif
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

// Reflective enum <-> string conversion. Allods XDB stores enums by their
// identifier (e.g. BLEND_EFFECT_ALPHABLND), so this replaces the per-enum
// Enum.TryParse / ToString boilerplate with a single generic pair driven by
// enumerators_of().
//
// Declarations first, reflective bodies under __cpp_impl_reflection below, so
// tooling that cannot parse reflection (clang-tidy) still parses every
// including TU (see the parseability contract in reflect/meta.h).
namespace aoui::reflect {

template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] constexpr std::string_view enum_to_name(E value);

// All enumerator identifiers of E, in declaration order (for pickers/combos),
// backed by static storage -- no per-call allocation.
template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] std::span<const std::string_view> enum_names();

template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] constexpr std::optional<E> enum_from_name(std::string_view name);

// ---- reflective machinery (bodies) -----------------------------------------
#if defined(__cpp_impl_reflection)

namespace meta = std::meta;

template <typename E>
    requires std::is_enum_v<E>
constexpr std::string_view enum_to_name(E value) {
    template for (constexpr auto e : std::define_static_array(meta::enumerators_of(^^E))) {
        if ([:e:] == value)
            return meta::identifier_of(e);
    }
    return {};
}

template <typename E>
    requires std::is_enum_v<E>
std::span<const std::string_view> enum_names() {
    static constexpr auto names = [] {
        std::array<std::string_view, meta::enumerators_of(^^E).size()> out{};
        std::size_t i = 0;
        template for (constexpr auto e : std::define_static_array(meta::enumerators_of(^^E)))
            out[i++] = std::define_static_string(meta::identifier_of(e));
        return out;
    }();
    return names;
}

template <typename E>
    requires std::is_enum_v<E>
constexpr std::optional<E> enum_from_name(std::string_view name) {
    template for (constexpr auto e : std::define_static_array(meta::enumerators_of(^^E))) {
        if (std::string_view{meta::identifier_of(e)} == name)
            return [:e:];
    }
    return std::nullopt;
}

#endif // __cpp_impl_reflection

} // namespace aoui::reflect
