#pragma once

#include <optional>
#include <string>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/blend_effect.h"
#include "model/xdb_object.h"
#include "model/xml.h"

namespace aoui::model {

// Base of the texture layers (BackLayer / FrontLayer). Concrete layers add their
// own texture fields; this carries the shared appearance flags. `Color` is the
// packed 0xaarrggbb string exactly as stored in XDB.
class WidgetLayer : public XdbObject {
public:
    AOUI_XDB(WidgetLayer)

    std::optional<bool> flatPlacement;
    std::optional<bool> lazyLoad;
    AOUI_ANNOTATE(::aoui::reflect::ColorRGBA{}) std::string Color;
    std::optional<bool> Grayed;
    std::optional<BlendEffectType> BlendEffect;
};

} // namespace aoui::model
