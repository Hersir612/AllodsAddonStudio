#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

#include "emu/effects.h"
#include "emu/layer_colors.h"
#include "emu/layer_textures.h"
#include "emu/widget_binding.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "render/turn.h"

struct lua_State;

// The private seam between the widget-binding translation units.
//
// widget_binding.cpp grew every widget method the emulator answers, so it is
// split along its own section seams: the core (placement, descriptors, sliders
// and edit boxes, buttons, the registration tables and the WidgetBinding class
// itself) stays in widget_binding.cpp, while the effects, text and container
// sections live in widget_binding_effects.cpp, widget_binding_text.cpp and
// widget_binding_container.cpp. The split is mechanical -- every function kept
// its body; only its linkage changed, because the method tables in the core
// take the address of functions that now live in the other TUs.
//
// Nothing here is public API: only those four TUs include this header. The
// function templates declared below are DEFINED in their home TU and
// explicitly instantiated there for exactly the specializations the tables
// (and PlayEffectSequencePack's lanes) name -- a table entry naming a new
// specialization needs a new explicit instantiation beside the template's
// body, or the build fails at link time.

namespace aoui::emu::widgetbinding_detail {

// ---- shared plumbing (defined in widget_binding.cpp) ------------------------

struct Handle {
    WidgetRegistry::Record* record = nullptr;
};

// The widget objects are placement-new'd into Lua-owned memory and have no
// __gc: collection just frees the block. That is only correct while the
// handle owns nothing, so the compiler holds us to it.
static_assert(std::is_trivially_destructible_v<Handle>);

// The WidgetBinding installed into this Lua state (under its registry key).
[[nodiscard]] WidgetBinding& bindingOf(lua_State* L);

// The Handle at `index`, or null when the value there is not one of our
// widget userdata.
[[nodiscard]] Handle* handleAt(lua_State* L, int index);

// Every method but IsValid goes through this: the client raises on a destroyed
// widget ("Can't get Widget from lua stack"), and an emulator that quietly
// returned nil would hide exactly the bug the author is hunting.
[[nodiscard]] model::Widget& checkWidget(lua_State* L, int index);

// The name a script sees for this widget: the engine's runtime one where it
// has one (a container's scrollbar is __ScrollBar whatever its XDB says), the
// author's otherwise.
[[nodiscard]] std::string_view visibleName(const WidgetRegistry& registry,
                                           const model::Widget& widget);

// ---- widget_binding_effects.cpp ---------------------------------------------
// Play*Effect / Play*EffectSequence / Finish*Effect, and the text-scale and
// markup calls that share the effects section.

template <EffectKind Kind> int wPlayGeometryEffect(lua_State* L);
template <EffectKind Kind> int wPlayGeometryEffectSequence(lua_State* L);
int wPlayFadeEffectSequence(lua_State* L);
int wPlayFadeEffect(lua_State* L);
template <EffectKind Kind, EffectChannel Channel> int wPlayScalarEffect(lua_State* L);
template <EffectKind Kind, EffectChannel Channel> int wPlayScalarEffectSequence(lua_State* L);
// PlayRotation[WithChildren]Effect[Sequence]: the scalar rotation effect, and
// how far the turn reaches (render/turn.h).
template <render::TurnReach Reach> int wPlayRotation(lua_State* L);
template <render::TurnReach Reach> int wPlayRotationSequence(lua_State* L);
int wSetTextScale(lua_State* L);

// Which string carries the markup SetTextAttributes rewrites: a text widget's
// (and a button's) is its FORMAT, an edit field's is the text in it. The full
// story sits with the template's body.
enum class MarkupOf : std::uint8_t { Format, EditText };
template <MarkupOf Which> int wSetTextAttributes(lua_State* L);

int wGetTextScale(lua_State* L);
template <EffectKind Kind> int wFinishEffect(lua_State* L);
int wFinishAllEffects(lua_State* L);

// ---- widget_binding_text.cpp ------------------------------------------------
// The value store (SetVal and friends), the caret and everything else in its
// section, the text container's lines, the text view's drawing flags and the
// edit box's scrollbar.

int wSetVal(lua_State* L);
int wClearValues(lua_State* L);
int wSetClassVal(lua_State* L);
int wSetTextValues(lua_State* L);

int wGetPosObjectCount(lua_State* L);
int wGetCursorPos(lua_State* L);
int wSetCursorPos(lua_State* L);
int wInsertTextAtCursorPos(lua_State* L);

// Backspace erases before the caret, Delete after it -- see wEraseAtCursorPos.
enum class Erase : std::uint8_t { Before, After };
template <Erase Which> int wEraseAtCursorPos(lua_State* L);

template <std::string model::WidgetEditBase::* Which> int wGetInitialClass(lua_State* L);
int wSetSelectionClass(lua_State* L);
int wGetEditString(lua_State* L);
int wSetMaxSize(lua_State* L);
int wGetMaxSize(lua_State* L);
int wSetGlobalClasses(lua_State* L);
int wGetWString(lua_State* L);
int wSetForegroundTexture(lua_State* L);
template <LayerTextures::Layer Which> int wGetLayerTexture(lua_State* L);
int wSetValuedText(lua_State* L);
int wGetValuedText(lua_State* L);
int wSetFormat(lua_State* L);
int wGetRotation(lua_State* L);
int wAddWidget3D(lua_State* L);
int wRemoveWidget3D(lua_State* L);
int wRemoveAllWidget3D(lua_State* L);
int wIsAddedAsWidget3D(lua_State* L);
int wSetWidget3DPos(lua_State* L);
int wSetWidget3DSize(lua_State* L);
int wSetBackgroundTexture(lua_State* L);
int setBackgroundTexture(lua_State* L, const WidgetBinding& binding, const model::Widget& widget);
int wGetId(lua_State* L);
int wSetFade(lua_State* L);
int wSetFocus(lua_State* L);
int wIsFocused(lua_State* L);
int wGetFade(lua_State* L);
int wGetActiveEffectRemainingMs(lua_State* L);

int wPushBackText(lua_State* L);
int wPushFrontText(lua_State* L);
// Which end of the container's line list a push lands on.
enum class ListEnd : std::uint8_t { Back, Front };
template <ListEnd Which> int wPushValuedText(lua_State* L);
int wRemoveAt(lua_State* L);
// What an unset tri-state widget flag reads as -- the prototype default the
// engine falls back to.
enum class WhenUnset : std::uint8_t { Off, On };
template <std::optional<bool> model::Widget::* Field, WhenUnset Default>
int wWidgetFlag(lua_State* L);
template <std::optional<bool> model::Widget::* Field> int wSetWidgetFlag(lua_State* L);
int wGetTabOrder(lua_State* L);
int wSetTabOrder(lua_State* L);
int wGetDefaultTag(lua_State* L);
// The two paint layers of a widget -- the "Background"/"Foreground" halves of
// the call names.
enum class LayerSide : std::uint8_t { Background, Foreground };
template <LayerSide Which> int wHasLayer(lua_State* L);
int wIsVisibleEx(lua_State* L);
int wIsEnabledEx(lua_State* L);
int wHasActiveEffects(lua_State* L);
int wGetContainerOffset(lua_State* L);
int wSetContainerOffset(lua_State* L);
int wPopFront(lua_State* L);
int wPopBack(lua_State* L);
int wGetElementCount(lua_State* L);
int wInsertText(lua_State* L);
int wGetElementLimit(lua_State* L);
int wGetMaxContainerOffset(lua_State* L);

// The two ends of a text container's scroller -- see wIsSliderAt.
enum class SliderEnd : std::uint8_t { Min, Max };
template <SliderEnd Which> int wIsSliderAt(lua_State* L);

int wForceReposition(lua_State* L);
int wGetTextRect(lua_State* L);
int wIsOverflow(lua_State* L);
int wShowScrollbar(lua_State* L);
int wRemoveTextItems(lua_State* L);

// ---- widget_binding_container.cpp -------------------------------------------
// The scrollable container's element list and scrolling, the host lookups and
// the WidgetCore tree walk that share its section, and the background/layer
// surface.

int wScPushBack(lua_State* L);
int wScPushFront(lua_State* L);
int wScInsert(lua_State* L);
int wScAt(lua_State* L);
int wScElementCount(lua_State* L);
int wScElementLimit(lua_State* L);
int wScIsContain(lua_State* L);
int wScRemove(lua_State* L);
int wScRemoveAt(lua_State* L);
int wScPopBack(lua_State* L);
int wScPopFront(lua_State* L);
int wScRemoveItems(lua_State* L);
int wScForceReposition(lua_State* L);
int wScGetContainerOffset(lua_State* L);
int wScSetContainerOffset(lua_State* L);
int wScGetMaxContainerOffset(lua_State* L);
int wScEnsureVisible(lua_State* L);
int wScIsSliderMin(lua_State* L);
int wScMove(lua_State* L);
int wScSwap(lua_State* L);
int wGetTextStyle(lua_State* L);
int wSetWidget3DVisibleUnattached(lua_State* L);
int wSetTextStyle(lua_State* L);
int wScIsSliderMax(lua_State* L);
int hostPosConverterParams(lua_State* L);
int hostGetAddonMainForm(lua_State* L);

// common.GetStateManagedAddons / State{Load,Unload,Reload}ManagedAddon. One
// template for the three verbs, so the rules they share (only a managed addon,
// only from the right state) are written once.
enum class ManagedVerb : std::uint8_t { Load, Unload, Reload };

int hostStateManagedAddons(lua_State* L);
template <ManagedVerb Verb>
int hostStateManagedAddon(lua_State* L);
extern template int hostStateManagedAddon<ManagedVerb::Load>(lua_State*);
extern template int hostStateManagedAddon<ManagedVerb::Unload>(lua_State*);
extern template int hostStateManagedAddon<ManagedVerb::Reload>(lua_State*);
int wGetWidgetCoreTree(lua_State* L);
int wToString(lua_State* L);
int wEquals(lua_State* L);
template <LayerColors::Layer Which> int wSetLayerColor(lua_State* L);
template <LayerColors::Layer Which> int wGetLayerColor(lua_State* L);
int wPlayEffectSequencePack(lua_State* L);
template <LayerColors::Layer Which> int wSetLayerBlendEffect(lua_State* L);
template <LayerColors::Layer Which> int wSetLayerClearMask(lua_State* L);
int wPlayBackground(lua_State* L);
int wRotate(lua_State* L);
int wRotateWithChildren(lua_State* L);
int wGetAddonType(lua_State* L);
int wGetDebugInfo(lua_State* L);
int wIsContentLoaded(lua_State* L);
int wGetActiveChildrenRects(lua_State* L);
int wSetTransparentInput(lua_State* L);

} // namespace aoui::emu::widgetbinding_detail
