#pragma once

#if defined(__cpp_impl_reflection)
#include <meta>
#endif

#include <span>
#include <string_view>
#include <type_traits>

#include "reflect/annotations.h"

// Thin wrappers over <meta> (P2996) encoding the idioms that the GCC 16
// implementation actually requires. The hard-won rules:
//
//   * nonstatic_data_members_of() returns a std::vector whose storage cannot
//     live in a `constexpr` variable, so it must be promoted into static
//     storage with std::define_static_array before a `template for` can walk it.
//     At the use site the holding variable must be `static constexpr` (it needs
//     a constant address).
//   * A reflection passed as a function *argument* loses its constexpr-ness;
//     member reflections must travel as NTTP template parameters instead.
//   * An annotation value reflects with a const-qualified type, so identity
//     checks must remove_const() first.
//
// Parseability contract (for the clang-tidy gate): everything needing
// reflection SYNTAX (`^^`, `template for`, `[: :]`, std::meta calls) lives in
// the `#if defined(__cpp_impl_reflection)` block at the bottom as out-of-line
// definitions of the templates declared here. Without reflection the
// declarations alone keep every including TU parseable; tidy never evaluates
// the walkers, so the bodies are never needed.

// The reflective wrappers are consteval under the real compiler. For the
// reflection-free parse the keyword drops away entirely, and both halves of
// that are load-bearing:
//   * consteval cannot stay -- a declared-but-undefined consteval function
//     turns every non-dependent call site (AOUI_XDB's type_identifier<Self>(),
//     model/registry.h) into a hard error: an immediate invocation must be
//     evaluated on the spot;
//   * constexpr cannot replace it either -- constexpr implies inline, and an
//     undefined inline function warns (clang-diagnostic-undefined-inline) at
//     every ODR-use, which poisoned the parse of TUs that only reach reflect
//     THROUGH model/ (LocaleMatrix.cpp was the one that showed it).
// A plain declaration parses everywhere and is never evaluated: tooling does
// not link, and the real build takes the consteval branch.
//
// AOUI_META_CONSTEXPR is the same trick for the one walker that must stay
// callable at run time (for_each_member): `constexpr` is exactly as inline as
// `consteval`, so keeping the keyword on the reflection-free declaration would
// leave the same undefined-inline hole. It drops away with the body.
#if defined(__cpp_impl_reflection)
#define AOUI_META_CONSTEVAL consteval
#define AOUI_META_CONSTEXPR constexpr
#else
#define AOUI_META_CONSTEVAL
#define AOUI_META_CONSTEXPR
#endif

namespace aoui::reflect {

#if defined(__cpp_impl_reflection)
namespace meta = std::meta;
#else
// Parse-only stand-in so the signatures spelling `meta::info` (including every
// `template <meta::info Mem>` NTTP the walkers use) survive without <meta>.
// Structural and empty, so it is NTTP-usable; never ODR-used -- every body that
// touches a real reflection value is gated out above.
namespace meta {
struct info {};
} // namespace meta
#endif

// T.10: the reflective walkers constrain their type parameters, so a misuse is
// named at the call site instead of surfacing from inside a `template for`.
// Each concept provably CUTS — the negative static_asserts are the proof; a
// concept that accepts everything is decoration.
template <typename T>
concept ReflectableClass = std::is_class_v<T>;

static_assert(ReflectableClass<std::string_view>);
static_assert(!ReflectableClass<int>, "a scalar has no data members to walk");
static_assert(!ReflectableClass<int*>, "nor does a pointer to one");
static_assert(!ReflectableClass<int&>, "a reference is not an object type");

// What identifier_of can name: a class or an enum (fundamental types have no
// identifier of their own).
template <typename T>
concept NamedType = ReflectableClass<T> || std::is_enum_v<T>;

static_assert(!NamedType<int>, "fundamental types have no identifier_of");
static_assert(!NamedType<void>, "neither does void");

// All non-static data members of T, in declaration order, in static storage.
// Use as: `static constexpr auto ms = data_members<T>();`
template <ReflectableClass T>
AOUI_META_CONSTEVAL std::span<meta::info const> data_members();

// True if member `Mem` carries an annotation whose (cv-stripped) type is `A`.
template <ReflectableClass A, meta::info Mem>
AOUI_META_CONSTEVAL bool has_annotation();

// Human-readable spelling of a type, in static storage. Deliberately
// unconstrained: display_string_of names ANY type, scalars included, and a
// concept that accepts everything would be decoration.
template <typename T>
AOUI_META_CONSTEVAL std::string_view type_name();

// Unqualified type identifier (the XDB root tag / element name), e.g. "Widget".
template <NamedType T>
AOUI_META_CONSTEVAL std::string_view type_identifier();

// Runtime test "is T the type `name`, or derived from it?" -- walks T's base
// chain reflectively. T must be complete (instantiated from its own TU, where
// the AOUI_XDB macro lives), so this works even though Ref<T> keeps T erased.
template <ReflectableClass T>
[[nodiscard]] bool type_is_a(std::string_view name);

// Member identifier of a reflected data member, in static storage.
template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_name();

// Reference to a base subobject of `obj` matching its const-ness.
template <typename T, typename Base>
using like_ref = std::conditional_t<
    std::is_const_v<std::remove_reference_t<T>>, Base const&, Base&>;

// Visit every non-static data member of obj's type, base classes first and in
// declaration order, calling `f.template operator()<Mem>(memberLvalue)`. This
// is the spine the XDB (de)serializer and the inspector model walk.
//
// Reflections cannot cross a function-argument boundary as constants, so the
// member reflection rides as the NTTP `Mem` while its value rides as a normal
// reference argument. `F` stays a naked typename on purpose: its contract is
// "callable as f.template operator()<Mem>(value)" for a member reflection Mem,
// and spelling that as a concept needs a Mem to test with — there is none at
// this point. Recorded in the guideline-exceptions registry.
template <typename T, typename F>
    requires ReflectableClass<std::remove_cvref_t<T>>
AOUI_META_CONSTEXPR void for_each_member(T&& obj, F&& f);

// Human-readable type spelling of a member's type, in static storage.
// (type_of() is only valid on entities that have a type, e.g. data members.)
template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_type_name();

// Unqualified identifier of the class a member is declared in -- for a base
// field surfacing in a derived object (Widget::Name on a WidgetButton) this is
// the base ("Widget"), which is how the Allods docs key their field tables.
template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_owner_name();

// ---- reflective machinery (bodies) -----------------------------------------
// Everything below needs reflection syntax; see the parseability contract at
// the top of the file.
#if defined(__cpp_impl_reflection)

template <ReflectableClass T>
AOUI_META_CONSTEVAL std::span<meta::info const> data_members() {
    return std::define_static_array(
        meta::nonstatic_data_members_of(^^T, meta::access_context::current()));
}

template <ReflectableClass A, meta::info Mem>
AOUI_META_CONSTEVAL bool has_annotation() {
    template for (constexpr auto a : std::define_static_array(meta::annotations_of(Mem))) {
        if (meta::remove_const(meta::type_of(a)) == ^^A)
            return true;
    }
    return false;
}

template <typename T>
AOUI_META_CONSTEVAL std::string_view type_name() {
    return std::define_static_string(meta::display_string_of(^^T));
}

template <NamedType T>
AOUI_META_CONSTEVAL std::string_view type_identifier() {
    return std::define_static_string(meta::identifier_of(^^T));
}

template <ReflectableClass T>
[[nodiscard]] bool type_is_a(std::string_view name) {
    if (std::string_view{type_identifier<T>()} == name)
        return true;
    template for (constexpr auto base : std::define_static_array(
                      meta::bases_of(^^T, meta::access_context::current()))) {
        using Base = [: meta::type_of(base) :];
        if (type_is_a<Base>(name))
            return true;
    }
    return false;
}

template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_name() {
    return std::define_static_string(meta::identifier_of(Mem));
}

template <typename T, typename F>
    requires ReflectableClass<std::remove_cvref_t<T>>
AOUI_META_CONSTEXPR void for_each_member(T&& obj, F&& f) {
    using Obj = std::remove_cvref_t<T>;

    template for (constexpr auto base : std::define_static_array(
                      meta::bases_of(^^Obj, meta::access_context::current()))) {
        using Base = [: meta::type_of(base) :];
        for_each_member(static_cast<like_ref<T, Base>>(obj), f);
    }

    template for (constexpr auto mem : std::define_static_array(
                      meta::nonstatic_data_members_of(^^Obj, meta::access_context::current()))) {
        f.template operator()<mem>(obj.[:mem:]);
    }
}

template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_type_name() {
    return std::define_static_string(meta::display_string_of(meta::type_of(Mem)));
}

template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_owner_name() {
    return std::define_static_string(meta::identifier_of(meta::parent_of(Mem)));
}

#endif // __cpp_impl_reflection

} // namespace aoui::reflect
