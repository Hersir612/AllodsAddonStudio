#pragma once

#include <optional>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/fwd.h"
#include "model/ref.h"
#include "model/widget_layer.h"
#include "model/xml.h"

namespace aoui::model {

// A WidgetLayer drawing a single texture. Demonstrates the inheritance walk:
// serialization includes the base WidgetLayer (and XdbObject Header) members.
class WidgetLayerSimpleTexture : public WidgetLayer {
public:
    AOUI_XDB(WidgetLayerSimpleTexture)

    std::optional<bool> Scaling;
    Ref<UITextureItem> textureItem;
    Ref<UISingleTexture> textureMask;
};

} // namespace aoui::model
