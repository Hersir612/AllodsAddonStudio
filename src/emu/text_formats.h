#pragma once

#include <optional>
#include <unordered_map>

#include <QString>

namespace aoui::model {
class Widget;
}

// The text formats a running addon has replaced.
//
// A TextView normally draws the markup in its FormatFileRef, a file on disk.
// TextViewSafe:SetFormat hands it markup directly ("<h1>...</h1>") -- the same
// language, no file -- and the docs are blunt about it ("изменение формата не
// рекомендуется"), but ModernUI reaches for it in Fonts.lua and ClassBar.lua,
// and MSBT's animations rebuild a scrolling line's format outright. So the run
// keeps the override beside the widget, the same way it keeps the text a script
// wrote and the colour it painted, and the renderer asks for it before it opens
// any file.
namespace aoui::emu {

class TextFormats {
public:
    void set(const model::Widget& widget, QString markup) {
        formats_.insert_or_assign(&widget, std::move(markup));
    }

    // Absent = no run has touched this widget's format, so its FormatFileRef
    // stands. An empty string is a real answer -- an addon that sets the format
    // to nothing wants nothing drawn.
    [[nodiscard]] std::optional<QString> value(const model::Widget& widget) const {
        const auto it = formats_.find(&widget);
        return it == formats_.end() ? std::nullopt : std::optional{it->second};
    }

private:
    // Keyed by address: the widgets live in the sandbox arena for the whole run
    // (nothing is freed there, see GraphSnapshot's lifetime contract).
    std::unordered_map<const model::Widget*, QString> formats_;
};

} // namespace aoui::emu
