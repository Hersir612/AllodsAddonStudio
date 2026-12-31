#pragma once

#include <optional>

#include <QStringView>

#include "emu/input_journal.h"

namespace aoui::emu {

// Keep capture and dispatch in agreement, even without the stock options UI.
[[nodiscard]] inline std::optional<InputEntry::ControlKey> controlKeyFor(QStringView key) {
    using enum InputEntry::ControlKey;
    if (key == u"Return" || key == u"Enter")
        return Enter;
    if (key == u"Esc")
        return Escape;
    if (key == u"Tab")
        return Tab;
    if (key == u"Shift+Tab")
        return BackTab;
    return std::nullopt;
}

[[nodiscard]] inline bool reservedBindKey(QStringView key) {
    return key == u"/" || controlKeyFor(key).has_value();
}

} // namespace aoui::emu
