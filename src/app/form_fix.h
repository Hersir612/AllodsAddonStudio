#pragma once

#include "app/validator.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_placement.h"

// Diagnose and repair the MainForm footguns an addon author must avoid for a
// child widget to work in-game (see [[reference_allods_widget_gotchas]] rules):
// a zero-size form hides its children, and the input/visibility flags decide
// whether they render and receive clicks. A prototype insert never touches these,
// so the editor offers to fix them on the spot. UI-free so it is unit-testable.
namespace aoui::app {

struct FormFixes {
    bool alignX = false;  // X axis collapsed -> stretch to parent (WIDGET_ALIGN_BOTH)
    bool alignY = false;  // Y axis collapsed -> stretch to parent (WIDGET_ALIGN_BOTH)
    bool visible = false; // Visible=false -> true
    bool input = false;   // TransparentInput=true -> false
    bool pick = false;    // PickChildrenOnly not true -> true
    [[nodiscard]] bool any() const { return alignX || alignY || visible || input || pick; }
};

[[nodiscard]] inline FormFixes diagnoseForm(const model::Widget& form) {
    namespace vd = validate::detail;
    FormFixes f;
    const bool sized =
        !form.Placement.sizingWidget.empty() || !form.Placement.sizingWidgets.empty();
    // An axis explicitly anchored LOW/HIGH/CENTER with no Size collapses to zero.
    const auto collapses = [&](const model::WidgetPlacement& a) {
        return a.Align.has_value() && *a.Align != model::WidgetAlign::WIDGET_ALIGN_BOTH && !sized &&
               a.Size.value_or(0.0f) <= 0.0f;
    };
    f.alignX = collapses(form.Placement.X);
    f.alignY = collapses(form.Placement.Y);
    f.visible = !render::effectiveFlag(form, &model::Widget::Visible, render::WhenUnset::On);
    if (vd::hasInteractiveDescendant(form)) { // input flags only bite with clickable children
        f.input = render::effectiveFlag(form, &model::Widget::TransparentInput, render::WhenUnset::Off);
        f.pick = !render::effectiveFlag(form, &model::Widget::PickChildrenOnly, render::WhenUnset::Off);
    }
    return f;
}

inline void applyFormFixes(model::Widget& form, const FormFixes& f) {
    if (f.alignX)
        form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    if (f.alignY)
        form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    if (f.visible)
        form.Visible = true;
    if (f.input)
        form.TransparentInput = false;
    if (f.pick)
        form.PickChildrenOnly = true;
}

} // namespace aoui::app
