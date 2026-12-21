#pragma once

#include <optional>

#include <QKeyEvent>
#include <QKeySequence>

#include "emu/input_journal.h"

// Which keys of the canvas mean something to a run, and what.
//
// Kept apart from RenderView, which cannot be built into a suite without the
// whole of QRhi, so that the one part of Play-mode input with real decisions in
// it -- Shift+Tab is BackTab, Return and the keypad's Enter are one key -- can
// be held by a test.
namespace aoui::app {

// Enter, Esc, Tab and Shift+Tab: what a field, the Esc manager and the tab ring
// answer. Everything else is text, an editing key, or not the run's.
[[nodiscard]] inline std::optional<emu::InputEntry::ControlKey> controlKeyOf(const QKeyEvent& event) {
    switch (event.key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter: return emu::InputEntry::ControlKey::Enter;
        case Qt::Key_Escape: return emu::InputEntry::ControlKey::Escape;
        case Qt::Key_Tab:
            return (event.modifiers() & Qt::ShiftModifier) != 0
                       ? emu::InputEntry::ControlKey::BackTab
                       : emu::InputEntry::ControlKey::Tab;
        // What Qt sends for Shift+Tab on most platforms.
        case Qt::Key_Backtab: return emu::InputEntry::ControlKey::BackTab;
        default: return std::nullopt;
    }
}

[[nodiscard]] inline QString playKeyOf(const QKeyEvent& event) {
    if (const auto control = controlKeyOf(event)) {
        using enum emu::InputEntry::ControlKey;
        switch (*control) {
            case Enter: return QStringLiteral("Return");
            case Escape: return QStringLiteral("Esc");
            case Tab: return QStringLiteral("Tab");
            case BackTab: return QStringLiteral("Shift+Tab");
        }
    }
    auto key = static_cast<Qt::Key>(event.key());
    if (key == Qt::Key_unknown || key == Qt::Key_Shift || key == Qt::Key_Control ||
        key == Qt::Key_Alt || key == Qt::Key_AltGr || key == Qt::Key_Meta)
        return {};
    const auto modifiers = event.modifiers() & ~Qt::KeypadModifier;
    // Qt can report the layout's letter on Linux. Preserve the typed text
    // separately, and identify the physical keys of the standard RU layout.
    constexpr QStringView russian = u"ЙЦУКЕНГШЩЗХЪФЫВАПРОЛДЖЭЯЧСМИТЬБЮЁ";
    constexpr QStringView latin = u"QWERTYUIOP[]ASDFGHJKL;'ZXCVBNM,.`";
    if (event.key() == u'Ё' || (event.key() >= u'А' && event.key() <= u'Я')) {
        const auto position = russian.indexOf(QChar(static_cast<char16_t>(event.key())));
        if (position >= 0)
            key = static_cast<Qt::Key>(latin.at(position).unicode());
    }
    return QKeySequence(QKeyCombination(modifiers, key)).toString(QKeySequence::PortableText);
}

} // namespace aoui::app
