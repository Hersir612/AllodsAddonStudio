#pragma once

#include <optional>
#include <vector>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/value_types.h"
#include "model/widget_layer.h"
#include "model/xml.h"

namespace aoui::model {

// A frame-animated texture layer.
class WidgetLayerAnimatedTexture : public WidgetLayer {
public:
    AOUI_XDB(WidgetLayerAnimatedTexture)

    int delayMs = 0;
    std::optional<bool> playImmidiatly;
    std::optional<bool> repeatForever;
    std::optional<bool> scaling;
    std::optional<bool> stopLastFrame;
    std::vector<TextureFrame> frames;
};

} // namespace aoui::model
