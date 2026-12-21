#pragma once

#include <optional>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/fwd.h"
#include "model/ref.h"
#include "model/value_types.h"
#include "model/widget_enums.h"
#include "model/widget_layer.h"
#include "model/xml.h"

namespace aoui::model {

// A nine-slice tiled-texture layer.
class WidgetLayerTiledTexture : public WidgetLayer {
public:
    AOUI_XDB(WidgetLayerTiledTexture)

    Ref<UITextureItem> textureItem;
    WidgetLayerTiledLayout Layout;
    std::optional<WidgetLayerTiledLayoutType> layoutTypeX;
    std::optional<WidgetLayerTiledLayoutType> layoutTypeY;
};

} // namespace aoui::model
