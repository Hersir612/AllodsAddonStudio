#pragma once

#include <optional>

#include "reflect/annotations.h"

namespace aoui::model {

namespace ar = aoui::reflect;

// 2D vector serialized as XML attributes: <Field x="..." y="..."/>.
struct WidgetVector2 {
    AOUI_ANNOTATE(ar::XmlAttr{}) std::optional<float> x;
    AOUI_ANNOTATE(ar::XmlAttr{}) std::optional<float> y;
};

} // namespace aoui::model
