#pragma once

#include <type_traits>

namespace aoui::reflect {

// Detect class-template specializations (std::optional<T>, std::vector<T>,
// model::Ref<T>, ...) without touching reflection -- ordinary partial
// specialization is enough and keeps the dispatch in if constexpr readable.
template <typename T, template <typename...> class Tmpl>
struct is_specialization : std::false_type {};

template <template <typename...> class Tmpl, typename... Args>
struct is_specialization<Tmpl<Args...>, Tmpl> : std::true_type {};

template <typename T, template <typename...> class Tmpl>
inline constexpr bool is_specialization_v = is_specialization<T, Tmpl>::value;

} // namespace aoui::reflect
