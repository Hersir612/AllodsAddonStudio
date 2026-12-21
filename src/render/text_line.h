#pragma once

#include <optional>

#include <QString>

namespace aoui::render {

// A snapshot at insertion time. A WString takes the container's template.
// A ValuedText owns its expanded XHTML, even when it has no markup to draw.
struct TextLine {
    QString text;
    std::optional<QString> markup{};
};

} // namespace aoui::render
