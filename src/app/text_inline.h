#pragma once

#include <filesystem>
#include <system_error>
#include <vector>

#include <QString>

#include "model/widget_types.h"

namespace aoui::app::inline_text {

// Inline text editing on the canvas (double-click a WidgetTextView). The only
// unambiguous edit target is a widget-local TextValues entry: its .txt belongs
// to this widget alone. Shared localized strings (textsGroups) and the XHTML
// format file affect other widgets/locales and stay in the Text dock / the
// Locale matrix.

struct Target {
    QString tag;
    std::filesystem::path file; // the tag's .txt, present on disk
};

// Every widget-local tag whose .txt actually exists.
[[nodiscard]] inline std::vector<Target> editTargets(const model::WidgetTextView& tv) {
    std::vector<Target> out;
    for (const auto& v : tv.TextValues) {
        if (v.TagValueFileRef.empty() || v.TagValueFileRef.isIngame)
            continue;
        const std::filesystem::path p = v.TagValueFileRef.fullPath();
        std::error_code ec;
        if (std::filesystem::exists(p, ec))
            out.push_back({.tag = QString::fromStdString(v.Tag), .file = p});
    }
    return out;
}

} // namespace aoui::app::inline_text
