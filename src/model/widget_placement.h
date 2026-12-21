#pragma once

#include <optional>
#include <vector>

#include "model/ref.h"
#include "model/widget_align.h"

namespace aoui::model {

class Widget; // sizing references (Ref needs only a forward declaration)

// Size/placement along one axis.
struct WidgetPlacement {
    std::optional<WidgetAlign> Align{};
    std::optional<WidgetSizing> Sizing{};
    std::optional<float> Pos{};
    std::optional<float> HighPos{};
    std::optional<float> Size{};
    std::optional<float> MinSize{};
    std::optional<float> MaxSize{};
};

// Full 2D placement (the Widget.Placement sub-object). Exercises a nested
// aggregate that itself contains nested aggregates and href references.
struct WidgetPlacementXY {
    std::optional<bool> QuantumScale;
    WidgetPlacement X;
    WidgetPlacement Y;
    Ref<Widget> sizingWidget;
    std::vector<Ref<Widget>> sizingWidgets;
};

} // namespace aoui::model
