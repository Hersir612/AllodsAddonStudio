#pragma once

#include <optional>
#include <string>
#include <vector>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/fwd.h"
#include "model/ref.h"
#include "model/value_types.h"
#include "model/widget_placement.h"
#include "model/xdb_object.h"
#include "model/xml.h"

namespace aoui::model {

// Base widget. References to children, layers, masks and sounds are type-erased
// href links into the object graph; nested value members serialize inline.
class Widget : public XdbObject {
public:
    AOUI_XDB(Widget)

    std::string Name;
    std::optional<int> Priority;
    std::vector<Ref<Widget>> Children;
    Ref<WidgetLayer> BackLayer;
    Ref<WidgetLayer> FrontLayer;
    Ref<UISingleTexture> textureMask;
    Ref<UISingleTexture> pickMask;
    WidgetPlacementXY Placement;
    std::optional<bool> Visible;
    std::optional<bool> Enabled;
    std::optional<int> TabOrder;
    std::vector<WidgetBindSection> bindSections;
    std::optional<bool> TransparentInput;
    std::optional<bool> PickChildrenOnly;
    std::optional<bool> IgnoreDblClick;
    std::optional<float> fade;
    std::optional<bool> clipContent;
    std::string reactionOnPointing;
    std::string forceReactionOnPointing;
    std::string reactionWheelUp;
    std::string reactionWheelDown;
    std::optional<bool> forceWheel;
    Ref<WidgetSoundBase> soundShow;
    Ref<WidgetSoundBase> soundHide;
};

} // namespace aoui::model
