#pragma once

#include <cstddef>

#include "reflect/fixed_string.h"

// Compile-time annotations that replace the C# System.ComponentModel
// attributes used by the original AOUIEditor to drive both XDB
// (de)serialization and the property grid. Attached through AOUI_ANNOTATE
// (P3394 `[[=...]]` syntax underneath):
//
//     AOUI_ANNOTATE(SkipProperty{})
//     AOUI_ANNOTATE(DisplayName{fixed_string{"(File Name)"}})
//     std::string file;
//
// and queried at compile time via std::meta::annotations_of (see meta.h).
//
// NOTE: an annotation value's reflected type is const-qualified
// (type_of -> `const SkipProperty`), so comparisons must strip const first.

// Annotations matter only to the real GCC -freflection compile (that is where
// std::meta::annotations_of reads them back); tooling that cannot parse the
// P3394 syntax -- clang-tidy 22 -- neither sees them nor needs to, because it
// never evaluates the reflective walkers. GCC defines __cpp_impl_reflection
// under -freflection, so the macro expands to the real attribute exactly when
// the attribute can do its job and vanishes for every other parser, keeping
// the model headers parseable without reflection. One annotation per call:
// spell `[[=A{}, =B{}]]` as `AOUI_ANNOTATE(A{}) AOUI_ANNOTATE(B{})`.
#if defined(__cpp_impl_reflection)
#define AOUI_ANNOTATE(...) [[=__VA_ARGS__]]
#else
#define AOUI_ANNOTATE(...)
#endif

namespace aoui::reflect {

// [SkipProperty] -- excluded from serialization and the inspector.
struct SkipProperty {};

// [Browsable(false)] -- hidden from the property inspector but still
// serialized. Presence-only: attaching the annotation hides the member.
struct Browsable {};

// [ReadOnly(true)] -- shown but not editable in the inspector. Presence-only.
struct ReadOnly {};

// Serialize/deserialize this reference as an `href="..."` attribute
// (XdbObject / TextObject graph links).
struct Href {};

// [FileRef] -- string read from an `href` attribute (e.g. UITexture.binaryFile),
// reference-only, never written back.
struct FileRef {};

// Serialize the members of this aggregate as XML attributes rather than child
// elements (e.g. WidgetVector2 -> <pos x="..." y="..."/>).
struct XmlAttr {};

// A packed "0xaarrggbb" color string: the inspector unpacks it into editable
// A/R/G/B byte components (the C# WidgetLayer.Color <-> A/R/G/B grid fields),
// while serialization still writes the single packed string.
struct ColorRGBA {};

// [DisplayName("...")] -- label shown in the inspector.
template <std::size_t N>
struct DisplayName {
    fixed_string<N> value;
};
template <std::size_t N>
DisplayName(fixed_string<N>) -> DisplayName<N>;

} // namespace aoui::reflect
