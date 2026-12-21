#pragma once

#include <format>
#include <string>
#include <string_view>

#include "reflect/meta.h"

// Compile-time-driven structural dump of an aggregate's members. This is the
// first end-to-end exercise of the reflection spine inside the real build; it
// will grow into the generic XDB writer and the property-inspector model.
namespace aoui::reflect {

template <typename T>
std::string describe();

// ---- reflective machinery (body) -------------------------------------------
// (see the parseability contract in reflect/meta.h)
#if defined(__cpp_impl_reflection)

template <typename T>
std::string describe() {
    std::string out = std::format("{}:\n", type_name<T>());
    static constexpr auto members = data_members<T>();
    template for (constexpr auto mem : members) {
        constexpr std::string_view name = meta::identifier_of(mem);
        constexpr std::string_view type = member_type_name<mem>();
        constexpr bool skip = has_annotation<SkipProperty, mem>();
        constexpr bool href = has_annotation<Href, mem>();
        out += std::format("  {:<14} : {:<30}{}{}\n",
                           name, type,
                           skip ? " [skip]" : "",
                           href ? " [href]" : "");
    }
    return out;
}

#endif // __cpp_impl_reflection

} // namespace aoui::reflect
