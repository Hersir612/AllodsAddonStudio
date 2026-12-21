#pragma once

// Forward declarations of the XDB resource classes used only as Ref<T> targets.
// Because Ref is type-erased, a forward declaration is all a header needs to
// declare a reference member, which keeps the model free of include cycles.
namespace aoui::model {

class Widget;
class WidgetLayer;
class WidgetSoundBase;
class WidgetButton;
class WidgetGlideSlider;
class WidgetDiscreteSlider;
class WidgetGlideScrollBar;
class WidgetPanel;
class UITexture;
class UITextureItem;
class UISingleTexture;
class UITextureElement;
class WidgetCss;
class FMODProject;
class DecalTemplate;
class VisObjectTemplate;
class UIRelatedTexts;
class UIRelatedTextures;
class UIRelatedSounds;
class UIRelatedVisObjects;
class UIRelatedDecalObjects;
class UIRelatedWidgets;
class WidgetForm;

} // namespace aoui::model
