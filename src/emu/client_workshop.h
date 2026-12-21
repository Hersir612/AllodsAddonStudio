#pragma once

#include <QString>

#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {

inline void placeWorkshopWidget(model::Widget* widget, float left, float top, float width,
                                float height) {
    if (!widget)
        return;
    using enum model::WidgetAlign;
    widget->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = left, .Size = width};
    widget->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = top, .Size = height};
}

[[nodiscard]] inline QString workshopCaption(const QString& text) {
    return QStringLiteral("<body alignx='center' aligny='middle' color='0xff40230f'>%1</body>")
        .arg(text.toHtmlEscaped());
}

} // namespace aoui::emu
