#pragma once

#include <cstdint>

namespace aoui::model {

// Child layout order in containers/sliders.
enum class WidgetsArrangement : std::uint8_t {
    WIDGETS_ARRANGEMENT_T2B,
    WIDGETS_ARRANGEMENT_L2R,
    WIDGETS_ARRANGEMENT_B2T,
    WIDGETS_ARRANGEMENT_R2L,
};

// Vertical alignment within a text style.
enum class WidgetTextStyleAlign : std::uint8_t {
    ALIGNY_DEFAULT,
    ALIGNY_TOP,
    ALIGNY_MIDDLE,
    ALIGNY_BOTTOM,
};

// Per-axis tiling mode of a tiled-texture layer.
enum class WidgetLayerTiledLayoutType : std::uint8_t {
    WIDGET_LAYER_TILED_LAYOUT_TYPE_TILED,
    WIDGET_LAYER_TILED_LAYOUT_TYPE_SCALED,
};

} // namespace aoui::model
