#pragma once

#include <algorithm>
#include <string_view>
#include <type_traits>

#include "model/ref.h"
#include "model/widget.h"
#include "reflect/annotations.h"
#include "reflect/meta.h"

// Pure widget-graph mutations shared by the editor's commands and its tests --
// no UI, no undo bookkeeping (the caller snapshots for undo). Kept header-only so
// both the app and a test link the same logic.
namespace aoui::app::ops {

// Copy every Widget-base property from `src` to `dst` -- the "paste properties"
// style transfer -- except the fields that make a widget itself: its Name, its
// Children (subtree) and its Header (prototype/identity). Skipped SkipProperty
// members (file/directory) are left alone too. Both objects are taken as the
// Widget base slice, so it works across widget subtypes (the shared fields:
// Placement, layers, Visible/Enabled, fade, sounds, reactions, bindSections...).
// Layer/sound Refs are copied as-is, so the two widgets then share those objects
// -- matching how the widget clipboard shares layers.
//
// The body is reflection syntax, so it sits behind the same parseability gate
// as reflect/ (clang-tidy's parse sees the declaration only).
#if defined(__cpp_impl_reflection)
inline void copyWidgetStyle(const model::Widget& src, model::Widget& dst) {
    reflect::for_each_member(dst, [&]<std::meta::info Mem>(auto& dstMem) {
        if constexpr (!reflect::has_annotation<reflect::SkipProperty, Mem>()) {
            constexpr std::string_view nm = reflect::member_name<Mem>();
            if constexpr (nm != std::string_view{"Name"} &&
                          nm != std::string_view{"Children"} &&
                          nm != std::string_view{"Header"}) {
                dstMem = src.[:Mem:];
            }
        }
    });
}
#else
void copyWidgetStyle(const model::Widget& src, model::Widget& dst);
#endif

// Move `child` out of `oldParent`'s Children and insert it into `newParent`'s at
// `index` (clamped). When both parents are the same, `index` is interpreted in
// the pre-removal coordinate system, so "move to slot i" behaves intuitively.
inline void reparentChild(model::Widget& child, model::Widget& oldParent,
                          model::Widget& newParent, int index) {
    auto& oc = oldParent.Children;
    const auto it = std::ranges::find(oc, static_cast<model::XdbObject*>(&child),
                                      &model::Ref<model::Widget>::target);
    const model::Ref<model::Widget> ref =
        it != oc.end() ? *it : model::Ref<model::Widget>{.target = &child, .href = {}};
    const int removed = it != oc.end() ? static_cast<int>(it - oc.begin()) : -1;
    if (it != oc.end())
        oc.erase(it);
    int insert = index;
    if (&oldParent == &newParent && removed >= 0 && removed < insert)
        --insert; // erasing before the target shifted the insert point down one
    auto& nc = newParent.Children;
    insert = std::clamp(insert, 0, static_cast<int>(nc.size()));
    nc.insert(nc.begin() + insert, ref);
}

} // namespace aoui::app::ops
