#pragma once

#include <optional>
#include <string>
#include <vector>

#include "model/blend_effect.h"
#include "model/fwd.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "model/widget_enums.h"
#include "model/widget_vector2.h"

// Plain (non-XdbObject) value classes that serialize inline as nested elements.
// They may carry Ref<T> links (type-erased, so forward declarations suffice) and
// TextRef links. Declaration order respects nesting.
namespace aoui::model {

struct WidgetBindSection {
    std::string bindSection;
    std::vector<std::string> bindedReactions;
};

struct WidgetTextStyle {
    std::optional<bool> multiline{};
    std::optional<bool> wrapText{};
    std::optional<bool> showClippedSymbol{};
    std::optional<bool> showClippedLine{};
    std::optional<float> lineSpacing{};
    std::optional<bool> ellipsis{};
    std::optional<bool> allowSpacesInLineBegin{};
    std::optional<WidgetTextStyleAlign> Align{};
    std::optional<BlendEffectType> blendEffect{};
};

struct WidgetControlReactions3D {
    std::string leftMouseDblClick;
    std::string leftMouseDown;
    std::string leftMouseUp;
    std::string pointingChanged;
    std::string rightMouseDblClick;
    std::string rightMouseDown;
    std::string rightMouseUp;
    std::string selfMousePosChanged;
};

struct WidgetTextTaggedValue {
    std::string Tag;
    TextRef TagValueFileRef;
};

struct WidgetButtonState {
    Ref<WidgetLayer> LayerMain;
    TextRef FormatFileRef;
};

struct WidgetButtonVariant {
    TextRef TextFileRef{};
    Ref<WidgetLayer> LayerHighlight{};
    WidgetVector2 PushedOffset{};
    WidgetButtonState StateNormal{};
    WidgetButtonState StatePushed{};
    WidgetButtonState StateHighlighted{};
    WidgetButtonState StatePushedHighlighted{};
    WidgetButtonState StateDisabled{};
    std::string Reaction{};
    std::string ReactionRightClick{};
    std::string reactionWheelClick{};
    std::string reactionDblClick{};
    std::optional<bool> ReactionOnUp{};
    Ref<WidgetSoundBase> soundOver{};
    Ref<WidgetSoundBase> soundPress{};
};

// Nine-slice tiled layout (non-nullable ints, always serialized).
struct WidgetLayerTiledLayout {
    int LeftX = 0;
    int MiddleX = 0;
    int RightX = 0;
    int TopY = 0;
    int MiddleY = 0;
    int BottomY = 0;
};

struct FrameRect {
    float centerOffsetX = 0.0f;
    float centerOffsetY = 0.0f;
    int offsetX = 0;
    int offsetY = 0;
    int sizeX = 0;
    int sizeY = 0;
};

struct TextureFrame {
    Ref<UITextureItem> textureItem;
    std::vector<FrameRect> rects;
};

struct Sound2D {
    std::string name;
    Ref<FMODProject> project;
};

struct WidgetCssSelectorItem {
    std::string Key;
    std::string Value;
};

struct WidgetCssSelector {
    std::string Name;
    std::string Comment;
    std::vector<WidgetCssSelectorItem> Items;
};

struct UITextResource {
    std::string name{};
    TextRef resource{};
};

struct UITextureResource {
    std::string name{};
    Ref<UITextureItem> textureItem{};
};

struct UISoundResource {
    std::string name;
    Sound2D resource;
};

struct UIVisObjectResource {
    std::string name;
    Ref<VisObjectTemplate> resource;
};

struct UIDecalObjectResource {
    std::string name;
    Ref<DecalTemplate> resource;
};

struct UIWidgetResource {
    std::string name;
    Ref<Widget> widget;
};

struct UIRelatedTextsGroup {
    std::string groupName;
    Ref<UIRelatedTexts> texts;
};

struct UIRelatedTexturesGroup {
    std::string groupName;
    Ref<UIRelatedTextures> textures;
};

struct UIRelatedSoundsGroup {
    std::string groupName;
    Ref<UIRelatedSounds> sounds;
};

struct UIRelatedWidgetsGroup {
    std::string groupName;
    Ref<UIRelatedWidgets> widgets;
};

} // namespace aoui::model
