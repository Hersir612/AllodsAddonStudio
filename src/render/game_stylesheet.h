#pragma once

#include <QStringView>

#include "render/stylesheet.h"

// The game's own stylesheet: the classes every addon's text can name without
// declaring them -- `header`, `button`, `Neutral`, `tip_red`, `ColorWhite` and
// some three hundred more. A format file uses them as ELEMENT names
// (`<header><tip_red>…`), and without this table a preview knows none of them,
// so the text comes out in the default font and plain white.
//
// The table is the Game.(WidgetCss).xdb the original editor ships with its
// documentation, bundled as a resource the way the standard fonts are.
namespace aoui::render {

// The selector the game starts every text from, before any class is applied.
inline constexpr QStringView kDefaultTextClass = u"default";

// Parsed once. Empty when the resource cannot be read, and then text simply
// draws as it did before the table existed.
[[nodiscard]] const StyleSheet& gameStyleSheet();

// The same reader, for the bytes of any WidgetCss document (the suite hands it
// a small one of its own). Unknown elements are skipped; a malformed document
// yields what was read before the error.
[[nodiscard]] StyleSheet parseWidgetCss(QStringView xml);

} // namespace aoui::render
