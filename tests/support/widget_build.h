#pragma once

#include <optional>

#include "model/widget_placement.h"
#include "model/widget_types.h"

namespace aoui::testsupport {

// LOW alignment with an explicit position and size: the widget lands exactly
// where the numbers say, relative to its parent. Three suites used to spell
// this out identically.
[[nodiscard]] inline model::WidgetPlacement axis(float pos, float size) {
    return model::WidgetPlacement{.Align = model::WidgetAlign::WIDGET_ALIGN_LOW,
                                  .Sizing = std::nullopt,
                                  .Pos = pos,
                                  .HighPos = std::nullopt,
                                  .Size = size};
}

} // namespace aoui::testsupport
