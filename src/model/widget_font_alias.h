#pragma once

#include <optional>
#include <string>
#include <vector>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/text_ref.h"
#include "model/xdb_object.h"
#include "model/xml.h"

namespace aoui::model {

// One row of the font-alias table: a CSS fontname, the .txt list of system-font
// fallbacks, an optional embedded TTF, and the style flags.
struct WidgetFontAliasItem {
    std::string alias;
    TextRef systemFontsFileName;
    TextRef fontFileName;
    std::optional<bool> bold;
    std::optional<bool> italic;
};

// The game's font-alias table (Fonts/FontAlias.(WidgetFontAlias).xdb).
class WidgetFontAlias : public XdbObject {
public:
    AOUI_XDB(WidgetFontAlias)

    std::vector<WidgetFontAliasItem> Aliases;
};

} // namespace aoui::model
