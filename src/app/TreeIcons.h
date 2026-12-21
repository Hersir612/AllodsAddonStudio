#pragma once

#include <QIcon>

class QString;

namespace aoui::app {

// A drawn, cached 16x16 icon for an XDB type name: a category accent color plus
// a per-category glyph (window, button, texture, ...). Replaces the C# editor's
// per-type image list; used by the object tree. Icons are cached by type name.
[[nodiscard]] QIcon iconForType(const QString& type);

} // namespace aoui::app
