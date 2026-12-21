#pragma once

#include <array>
#include <string_view>

namespace aoui::app {

// The widget types offered by quick-add (Edit ▸ Add Widget, Ctrl+Return) and,
// prefixed with WidgetForm, by the Create Widget File dialog — one source of
// truth for both lists. WidgetForm is dialog-only: quick-add stamps a small
// fixed placement and a grey placeholder layer, which make no sense for a form.
inline constexpr std::array<std::string_view, 12> kQuickAddWidgetTypes = {
    "WidgetPanel",
    "WidgetButton",
    "WidgetTextView",
    "WidgetControl3D",
    "WidgetEditLine",
    "WidgetEditBox",
    "WidgetTextContainer",
    "WidgetScrollableContainer",
    "WidgetDiscreteScrollBar",
    "WidgetGlideScrollBar",
    "WidgetDiscreteSlider",
    "WidgetGlideSlider",
};

} // namespace aoui::app
