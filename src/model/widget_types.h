#pragma once

#include <optional>
#include <string>
#include <vector>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/fwd.h"
#include "model/ref.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_enums.h"
#include "model/xml.h"

// All concrete Widget subclasses. References to other widgets stay type-erased
// (Ref<T> + forward declaration), so this single header has no ordering hazard
// even where a scrollbar references a slider that references a button.
namespace aoui::model {

class WidgetForm : public Widget {
public:
    AOUI_XDB(WidgetForm)
    std::string reactionContentLoaded;
};

class WidgetPanel : public Widget {
public:
    AOUI_XDB(WidgetPanel)
    std::string reactionContentLoaded;
    std::optional<bool> forceShowCursorWhileActive;
};

class WidgetButton : public Widget {
public:
    AOUI_XDB(WidgetButton)
    std::string TextTag;
    std::vector<WidgetBindSection> pushingBindSections;
    std::vector<WidgetButtonVariant> Variants;
    WidgetTextStyle TextStyle;
    std::optional<bool> useDefaultSounds;
};

class WidgetTextView : public Widget {
public:
    AOUI_XDB(WidgetTextView)
    TextRef FormatFileRef;
    std::vector<WidgetTextTaggedValue> TextValues;
    std::string DefaultTag;
    WidgetTextStyle TextStyle;
    std::optional<float> minWidth;
    std::optional<float> maxWidth;
    std::optional<bool> pickObjectsOnly;
    std::optional<bool> isHtmlEscaping;
};

class WidgetControl3D : public Widget {
public:
    AOUI_XDB(WidgetControl3D)
    std::optional<bool> sceneClearColor;
    WidgetControlReactions3D Reactions3D;
};

class WidgetEditBase : public Widget {
public:
    AOUI_XDB(WidgetEditBase)
    Ref<WidgetLayer> Cursor1Layer;
    Ref<WidgetLayer> Cursor2Layer;
    std::optional<int> CursorWidth;
    std::optional<int> CursorChangeTimeMs;
    std::optional<int> maxSymbolsCount;
    std::optional<bool> canPaste;
    WidgetTextStyle TextStyle;
    std::string globalClassName;
    std::string selectionClassName;
    Ref<WidgetLayer> selectionLayer;
    std::string filterAlias;
    Ref<Widget> placeholder;
    std::string ReactionEsc;
    std::string ReactionChanged;
    std::string reactionPaste;
    std::string reactionFocusChanged;
    std::string reactionCapsLock;
};

class WidgetEditLine : public WidgetEditBase {
public:
    AOUI_XDB(WidgetEditLine)
    std::optional<bool> isPassword;
    std::string ReactionEnter;
    std::string reactionUp;
    std::string reactionDown;
};

class WidgetEditBox : public WidgetEditBase {
public:
    AOUI_XDB(WidgetEditBox)
    Ref<WidgetGlideScrollBar> scrollBar;
};

class WidgetScrollBar : public Widget {
public:
    AOUI_XDB(WidgetScrollBar)
    Ref<WidgetButton> decButton;
    Ref<WidgetButton> incButton;
};

class WidgetGlideScrollBar : public WidgetScrollBar {
public:
    AOUI_XDB(WidgetGlideScrollBar)
    Ref<WidgetGlideSlider> slider;
};

class WidgetDiscreteScrollBar : public WidgetScrollBar {
public:
    AOUI_XDB(WidgetDiscreteScrollBar)
    Ref<WidgetDiscreteSlider> slider;
};

class WidgetSlider : public Widget {
public:
    AOUI_XDB(WidgetSlider)
    Ref<WidgetButton> sliderButton;
    std::optional<WidgetsArrangement> moveArrangement;
    std::string reactionChanged;
};

class WidgetGlideSlider : public WidgetSlider {
public:
    AOUI_XDB(WidgetGlideSlider)
    std::optional<int> discreteStep;
};

class WidgetDiscreteSlider : public WidgetSlider {
public:
    AOUI_XDB(WidgetDiscreteSlider)
    std::optional<int> stepsCount;
};

class WidgetContainer : public Widget {
public:
    AOUI_XDB(WidgetContainer)
    Ref<WidgetPanel> border;
    std::optional<WidgetsArrangement> widgetsArrangement;
    std::optional<int> elementsLimit;
    std::optional<float> elementFixedSize;
};

class WidgetScrollableContainer : public WidgetContainer {
public:
    AOUI_XDB(WidgetScrollableContainer)
    Ref<WidgetGlideScrollBar> scrollBar;
    std::optional<int> elementsInterval;
};

class WidgetTextContainer : public WidgetContainer {
public:
    AOUI_XDB(WidgetTextContainer)
    Ref<WidgetGlideScrollBar> scrollBar;
    TextRef formatFileRef;
    std::string defaultTag;
    std::optional<int> elementsInterval;
    std::optional<bool> pickObjectsOnly;
    std::optional<bool> rotateOnLimit;
};

} // namespace aoui::model
