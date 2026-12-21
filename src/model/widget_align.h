#pragma once

#include <cstdint>

namespace aoui::model {

// Edge anchoring of a widget within its parent (serialized by enumerator name).
enum class WidgetAlign : std::uint8_t {
    WIDGET_ALIGN_LOW,
    WIDGET_ALIGN_HIGH,
    WIDGET_ALIGN_CENTER,
    WIDGET_ALIGN_BOTH,
    WIDGET_ALIGN_LOW_ABS,
};

// How a widget's size is computed.
enum class WidgetSizing : std::uint8_t {
    WIDGET_SIZING_DEFAULT,
    WIDGET_SIZING_CHILDREN,
    WIDGET_SIZING_INTERNAL,
};

} // namespace aoui::model
