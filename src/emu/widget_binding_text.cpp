// The text sections of the widget surface, split out of widget_binding.cpp
// along its own seams: the value store (SetVal and friends), the caret section
// and everything that shares it, the text container's lines, the text view's
// three drawing flags and the edit box's scrollbar. The registration tables
// stay in widget_binding.cpp and reach these through widget_binding_parts.h,
// so everything a table names is defined outside the anonymous namespace, and
// the specializations the tables take the address of are explicitly
// instantiated at the bottom of this file.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <QString>
#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/dnd.h"
#include "emu/host_common.h"
#include "emu/indexing.h"
#include "emu/layer_colors.h"
#include "emu/layer_textures.h"
#include "emu/sandbox_layout.h"
#include "emu/text_formats.h"
#include "emu/text_values.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/widget_binding.h"
#include "emu/widget_binding_parts.h"
#include "emu/wstring.h"
#include "model/blend_effect.h"
#include "model/value_types.h"
#include "model/textures.h"
#include "model/widget.h"
#include "model/widget_enums.h"
#include "model/widget_layer.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "render/button_state.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/text.h"

namespace aoui::emu {

bool acceptsLayerTexture(const model::WidgetLayer* layer, const model::UITexture* texture) {
    const auto* tiled = dynamic_cast<const model::WidgetLayerTiledTexture*>(layer);
    if (tiled == nullptr)
        return true;
    if (texture == nullptr)
        return false;
    const auto& layout = tiled->Layout;
    const auto width = texture->realWidth.value_or(texture->width.value_or(0));
    const auto height = texture->realHeight.value_or(texture->height.value_or(0));
    return width > 0 && height > 0 &&
           std::int64_t{layout.LeftX} + layout.MiddleX + layout.RightX <= width &&
           std::int64_t{layout.TopY} + layout.MiddleY + layout.BottomY <= height;
}

} // namespace aoui::emu

namespace aoui::emu::widgetbinding_detail {

// ---- text ------------------------------------------------------------------
// SetVal( self, tag, value ) and friends write into the run's own value store,
// not into the document: the XDB's tagged value is a file reference, with
// nowhere to put a string a script made up.

namespace {
void applyTextValues(const WidgetBinding& binding, const model::Widget& widget,
                     const ValuedTextContents& contents) {
    for (const auto& [tag, value] : contents.values) {
        const auto nested = contents.markup.find(tag);
        binding.textValues().set(widget, tag, value,
                                 nested == contents.markup.end() ? QString{} : nested->second);
    }
    binding.registry().touch();
}
} // namespace

int wSetVal(lua_State* L) {
    const auto contents = readTextValue(L, textArgument(L, 2), 3);
    applyTextValues(bindingOf(L), checkWidget(L, 1), contents);
    return 0;
}

int wClearValues(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    binding.textValues().clear(widget);
    binding.registry().touch();
    return 0;
}

// SetClassVal( self, tag, value ) -- the CSS-class counterpart of SetVal (the
// "rs" tag). The value is kept under its own key so it cannot collide with a
// text tag of the same name; the renderer resolves classes from the addon's
// stylesheets and has no use for it yet, but dropping it silently would make a
// script that only sets classes look like it did nothing.
int wSetClassVal(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    binding.textValues().set(widget, QStringLiteral("rs:") + textArgument(L, 2),
                             textArgument(L, 3));
    binding.registry().touch();
    return 0;
}

// SetTextValues( self, values ) -- the table form of SetVal, one call per key.
int wSetTextValues(lua_State* L) {
    luaL_checktype(L, 2, LUA_TTABLE);
    const auto contents = readTextValues(L, 2);
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    if (!contents.format.isNull()) {
        binding.formats().set(widget, contents.format);
        binding.textValues().setPlain(widget, contents.plain);
    }
    applyTextValues(binding, widget, contents);
    return 0;
}

// ---- the caret ---------------------------------------------------------------
//
// "Допустимые позиции курсора лежат в диапазоне [0..GetPosObjectCount()]", and
// the count is the length of what is in the field -- so the caret can sit one
// past the last character, which is where typing appends.
//
// The stored position is clamped on the way OUT rather than on the way in: the
// text can change under it, and a script that put the caret at the end and then
// shortened the text has not moved the caret, it has shortened the text.

namespace {

[[nodiscard]] QString editTextOf(const WidgetBinding& binding, const model::Widget& field) {
    return binding.textValues().value(field, QStringView{}).value_or(QString());
}

[[nodiscard]] int caretOf(const WidgetBinding& binding, const model::Widget& field) {
    return std::clamp(binding.registry().cursorPos(field), 0,
                      static_cast<int>(editTextOf(binding, field).size()));
}

} // namespace

int wGetPosObjectCount(lua_State* L) {
    const model::Widget& field = checkWidget(L, 1);
    lua_pushinteger(L, static_cast<lua_Integer>(editTextOf(bindingOf(L), field).size()));
    return 1;
}

int wGetCursorPos(lua_State* L) {
    const model::Widget& field = checkWidget(L, 1);
    lua_pushinteger(L, caretOf(bindingOf(L), field));
    return 1;
}

int wSetCursorPos(lua_State* L) {
    const model::Widget& field = checkWidget(L, 1);
    // Refused rather than clamped: an index outside [0..count] names a place in
    // the field that is not there, and the caret stays where it was.
    const int wanted = indexArgument(L, 2);
    const WidgetBinding& binding = bindingOf(L);
    if (wanted >= 0 && wanted <= static_cast<int>(editTextOf(binding, field).size()))
        binding.registry().setCursorPos(field, wanted);
    return 0;
}

// The three edits, all of them through the same store SetText writes, so a
// script that types and a script that assigns are talking about one text.
int wInsertTextAtCursorPos(lua_State* L) {
    const model::Widget& field = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    const QString inserted = textArgument(L, 2);
    if (inserted.isEmpty())
        return 0;
    QString text = editTextOf(binding, field);
    const int caret = caretOf(binding, field);
    text.insert(caret, inserted);
    binding.textValues().set(field, QString(), text);
    // The caret follows what was typed, as it does in the client.
    binding.registry().setCursorPos(field, caret + static_cast<int>(inserted.size()));
    binding.registry().touch();
    return 0;
}

// Backspace takes the character BEFORE the caret and pulls the caret back with
// it; Delete takes the one after and leaves the caret alone. At the ends of the
// text each is nothing to do.

template <Erase Which>
int wEraseAtCursorPos(lua_State* L) {
    const model::Widget& field = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    QString text = editTextOf(binding, field);
    const int caret = caretOf(binding, field);
    const int at = Which == Erase::Before ? caret - 1 : caret;
    if (at < 0 || at >= static_cast<int>(text.size()))
        return 0;
    text.remove(at, 1);
    binding.textValues().set(field, QString(), text);
    if constexpr (Which == Erase::Before)
        binding.registry().setCursorPos(field, at);
    binding.registry().touch();
    return 0;
}

// The two classes the RESOURCE gives a field, as opposed to whatever a script
// has set since: "из ресурсной системы" is the whole distinction, so these read
// the XDB and never the run's own store.
template <std::string model::WidgetEditBase::* Which>
int wGetInitialClass(lua_State* L) {
    const auto& field = dynamic_cast<const model::WidgetEditBase&>(checkWidget(L, 1));
    pushWString(L, QString::fromStdString(field.*Which));
    return 1;
}

// SetSelectionClass( self, className ) -- run state, beside the caret, for the
// reason the caret is: the XDB says how a selection looks to begin with.
int wSetSelectionClass(lua_State* L) {
    const model::Widget& field = checkWidget(L, 1);
    bindingOf(L).registry().setSelectionClass(field, textArgument(L, 2).toStdString());
    return 0;
}

// GetString( self ) -- an edit LINE's text "в виде обычной строки (не WString)".
// The password case is the documented one and not a detail: the docs say a
// password field answers with the visual text, the asterisks, and that reading
// the real one takes a different call altogether. An addon that echoes what it
// read must not echo the password.
int wGetEditString(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const std::optional<QString> text = bindingOf(L).textValues().value(widget, QStringView{});
    QString shown = text.value_or(QString());
    const auto* const line = dynamic_cast<const model::WidgetEditLine*>(&widget);
    if (line != nullptr && line->isPassword.value_or(false))
        shown = QString(shown.size(), QChar(u'*'));
    const QByteArray utf8 = shown.toUtf8();
    lua_pushlstring(L, utf8.constData(), static_cast<std::size_t>(utf8.size()));
    return 1;
}

int wSetMaxSize(lua_State* L) {
    auto& edit = dynamic_cast<model::WidgetEditBase&>(checkWidget(L, 1));
    edit.maxSymbolsCount = std::max(0, intArgument(L, 2));
    return 0;
}

int wGetMaxSize(lua_State* L) {
    const auto& edit = dynamic_cast<const model::WidgetEditBase&>(checkWidget(L, 1));
    lua_pushinteger(L, edit.maxSymbolsCount.value_or(0));
    return 1;
}

// SetGlobalClasses( self, classNames ) -- "оформление для всего EditLine через
// список CSS-классов". The classes are kept, not applied: the run resolves text
// without the addon's stylesheets (see wGetWString for why they stay in the
// editor), so there is nothing here that could change a colour. Keeping them
// under the same reserved prefix SetClassVal uses means a script that styles
// and does nothing else still counts as having written to the widget, instead
// of looking inert.
int wSetGlobalClasses(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    QStringList names;
    for (int at = 1;; ++at) {
        lua_rawgeti(L, 2, at);
        const bool present = lua_isnil(L, -1) == 0;
        if (present)
            names.append(textArgument(L, lua_gettop(L)));
        lua_pop(L, 1);
        if (!present)
            break;
    }
    const WidgetBinding& binding = bindingOf(L);
    binding.textValues().set(widget, QStringLiteral("rs:"), names.join(u' '));
    binding.registry().touch();
    return 0;
}

// GetWString( self ) -- "текстовое содержимое виджета", a TextView's text as a
// WString. What it must answer is what the canvas draws, so it goes through the
// renderer's own resolver rather than reading the value store raw: a TextView
// is a format with placeholders in it, and the string an addon gets back has to
// be the finished line, not one substitution out of it.
//
// The context is the run's, not the editor's: the addon's stylesheet and
// localized strings live in the editor and would drag app/ into emu/. Only
// styling and the localized fallback for an untouched DefaultTag are lost, and
// neither changes the text a script wrote -- which is what everything in the
// corpus reads this back for.
int wGetWString(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const auto* button = dynamic_cast<const model::WidgetButton*>(&widget);
    const auto* view = dynamic_cast<const model::WidgetTextView*>(&widget);
    if (button == nullptr && view == nullptr)
        return luaL_error(L, "GetWString requires a TextView or Button");
    const WidgetBinding& binding = bindingOf(L);
    if (const auto plain = binding.textValues().plainOf(widget)) {
        pushWString(L, *plain);
        return 1;
    }
    render::TextContext ctx;
    ctx.runtimeValue = [&binding](const model::Widget& target, QStringView tag) {
        return binding.textValues().value(target, tag);
    };
    ctx.runtimeFormat = [&binding](const model::Widget& target) {
        return binding.formats().value(target);
    };
    // A button too, not only a TextView. The docs list GetWString under
    // TextViewSafe alone, but a button has a caption and published addons read
    // it back off one -- Universe's dropdown copies the pressed entry's text
    // into its header this way, and it works in the client. Same resolver as
    // the canvas uses for that caption, so the two cannot disagree.
    if (button != nullptr) {
        pushWString(L, render::resolveButtonText(*button, ctx, render::ButtonStateSel::Normal,
                                                 binding.registry().variantOf(*button))
                           .text);
        return 1;
    }
    pushWString(L, render::resolveText(*view, ctx).text);
    return 1;
}

// SetFormat( self, format ) -- the markup itself, not a file: the docs' own
// example is `wtTextView:SetFormat( "<h1>отформатированный текст</h1>" )`. They
// also say plainly that changing a format is not recommended and that needing
// this API probably means something went wrong -- but ModernUI's Fonts.lua and
// ClassBar.lua use it, and MSBT rebuilds a scrolling line's format outright, so
// a run that cannot answer draws the wrong text for the rest of its life.
// SetForegroundTexture( self, texture ) -- the front layer's picture, the same
// shape as SetBackgroundTexture over the other layer. Addons paint action icons
// on the front and the frame on the back, so folding the two together would let
// an icon erase its own border.
int wSetForegroundTexture(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    const auto* picture = textureIdAt(L, 2);
    if (!lua_isnoneornil(L, 2) && !acceptsLayerTexture(render::effectiveFrontLayer(widget), picture))
        return luaL_error(L, "a tiled layer requires a texture large enough for its layout");
    if (lua_isnoneornil(L, 2)) {
        binding.textures().clear(widget, LayerTextures::Layer::Foreground);
    } else if (picture != nullptr) {
        binding.textures().set(widget, LayerTextures::Layer::Foreground, picture);
    } else {
        binding.textures().clear(widget, LayerTextures::Layer::Foreground);
        if (firstSighting(L, QStringLiteral("SetForegroundTexture")))
            logLine(L, LogLine{.level = LogLine::Level::Warning,
                               .kind = LogLine::Kind::StandIn,
                               .subject = QStringLiteral("SetForegroundTexture"),
                               .text = QStringLiteral(
                                   "the emulator has no picture behind this texture id, so the "
                                   "widget is drawn without one")});
    }
    binding.registry().touch();
    return 0;
}

// GetBackgroundTexture( self ) -- "TextureId or nil - текстура фонового слоя
// (при наличии)".
//
// What a RUN painted on, and only that. A widget whose picture comes from its
// own XDB answers nil here rather than a TextureId for it: nil is a documented
// answer ("при наличии"), and the alternative would mean walking the descriptor
// chain (layer -> UITextureItem -> UISingleTexture -> UITexture) to mint an id
// for something no script ever named -- inventing an identity to hand back.
// The caller that matters is the one reading back what it just set.
template <LayerTextures::Layer Which>
int wGetLayerTexture(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const std::optional<const model::UITexture*> painted =
        bindingOf(L).textures().value(widget, Which);
    if (!painted.has_value() || *painted == nullptr)
        return 0; // never painted, or painted over with nothing
    pushTextureId(L, *painted, std::string());
    return 1;
}

// SetValuedText( self, valuedText ) / GetValuedText( self ). A ValuedText is the
// markup AND the values filled into it, so setting one is setting both -- doing
// only the format would leave the previous run's values showing through the new
// text's tags.
int wSetValuedText(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const std::optional<ValuedTextContents> contents = valuedTextAt(L, 2);
    if (!contents.has_value()) {
        luaL_argerror(L, 2, "ValuedText expected");
        return 0;
    }
    const WidgetBinding& binding = bindingOf(L);
    binding.textValues().clear(widget);
    binding.formats().set(widget, contents->format);
    binding.textValues().setPlain(widget, contents->plain);
    applyTextValues(binding, widget, *contents);
    return 0;
}

int wGetValuedText(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const auto* button = dynamic_cast<const model::WidgetButton*>(&widget);
    const auto* view = dynamic_cast<const model::WidgetTextView*>(&widget);
    if (button == nullptr && view == nullptr)
        return luaL_error(L, "GetValuedText requires a TextView or Button");
    const WidgetBinding& binding = bindingOf(L);
    ValuedTextContents contents;
    // The markup a run put on wins over the file's, exactly as the canvas
    // resolves it.
    contents.values = binding.textValues().tagsOf(widget);
    contents.markup = binding.textValues().markupOf(widget);
    contents.plain = binding.textValues().plainOf(widget);
    const auto live = binding.formats().value(widget);
    if (live)
        contents.format = *live;
    if (button != nullptr) {
        const auto caption = render::buttonCaption(*button, render::ButtonStateSel::Normal,
                                                   binding.registry().variantOf(widget));
        if (!live && !caption.format.empty())
            contents.format = render::readTextFile(caption.format.fullPath());
        if (!caption.tag.isEmpty() && !caption.value.empty() &&
            !contents.values.contains(caption.tag))
            contents.values.emplace(caption.tag,
                                    render::readTextFile(caption.value.fullPath()).trimmed());
    } else {
        if (!live)
            if (const auto& format = render::textViewFormat(*view); !format.empty())
                contents.format = render::readTextFile(format.fullPath());
        for (const auto* p : render::prototypeChain(*view)) {
            const auto* source = dynamic_cast<const model::WidgetTextView*>(p);
            if (source == nullptr)
                continue;
            for (const auto& entry : source->TextValues) {
                const QString tag = QString::fromStdString(entry.Tag);
                if (!contents.values.contains(tag))
                    contents.values.emplace(
                        tag, render::readTextFile(entry.TagValueFileRef.fullPath()).trimmed());
            }
        }
    }
    pushValuedTextContents(L, std::move(contents));
    return 1;
}

int wSetFormat(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    binding.formats().set(widget, textArgument(L, 2));
    binding.textValues().setPlain(widget, std::nullopt);
    binding.registry().touch(); // the canvas re-resolves the text next frame
    return 0;
}

// GetRotation( self ) -- "угол поворота текстур (в радианах против часовой
// стрелки)", and the docs give it to every widget class.
//
// The angle a run has turned this widget to, by Rotate or by a rotation
// effect: the number the transform store keeps and the canvas turns the
// widget's BackLayer and FrontLayer textures by. 0 for a widget nobody turned.
int wGetRotation(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    lua_pushnumber(L, static_cast<lua_Number>(bindingOf(L).transforms().rotation(widget)));
    return 1;
}

// Control3DSafe:AddWidget3D( widget, ... ) / RemoveWidget3D( widget ) /
// IsAddedAsWidget3D( widget ) -- hanging a 2D control in the world, over a
// creature's head. Only ever called on a stand-in, because the client's 3D view
// is the client's; the attachment and geometry are remembered (there is
// no camera here to project a point in the world onto the screen), and the
// widget goes on being drawn wherever its own placement puts it.
int wAddWidget3D(lua_State* L) {
    const auto& control = WidgetBinding::checkControl3D(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    const model::Widget& hung = WidgetBinding::check(L, 2);
    if (!binding.registry().addWorldWidget(hung, control))
        return luaL_error(L, "this widget cannot be added to the 3D scene");
    if (firstSighting(L, QStringLiteral("Widget3D")))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = QStringLiteral("Widget3D"),
                           .text = QStringLiteral(
                               "a widget attached to the world is remembered as attached, but "
                               "nothing projects it: there is no 3D view in a run")});
    return 0;
}

int wRemoveWidget3D(lua_State* L) {
    auto& registry = bindingOf(L).registry();
    const auto& widget = checkWidget(L, 2);
    if (registry.belongsTo3D(widget, WidgetBinding::checkControl3D(L, 1)))
        registry.removeWorldWidget(widget);
    return 0;
}

int wRemoveAllWidget3D(lua_State* L) {
    bindingOf(L).registry().removeWorldWidgetsOf(WidgetBinding::checkControl3D(L, 1));
    return 0;
}

int wIsAddedAsWidget3D(lua_State* L) {
    lua_pushboolean(L, bindingOf(L).registry().belongsTo3D(checkWidget(L, 2),
                                                           WidgetBinding::checkControl3D(L, 1))
                           ? 1
                           : 0);
    return 1;
}

int wSetWidget3DVisibleUnattached(lua_State* L) {
    auto& registry = bindingOf(L).registry();
    const auto& widget = checkWidget(L, 2);
    if (!registry.belongsTo3D(widget, WidgetBinding::checkControl3D(L, 1)))
        return luaL_error(L, "widget does not belong to this 3D control");
    luaL_checktype(L, 3, LUA_TBOOLEAN);
    registry.showUnattached(widget, lua_toboolean(L, 3) != 0);
    return 0;
}

// Keep world-space geometry on the attachment. Screen-space layout stays
// independent until the emulator has a camera for projection.
namespace {
// Geometry reads can run a Lua __index that removes, destroys or re-homes
// the widget. Resolve both handles after the last such read.
[[nodiscard]] const model::Widget& attachedWidget(lua_State* L) {
    const auto& control = WidgetBinding::checkControl3D(L, 1);
    const auto& widget = checkWidget(L, 2);
    if (!bindingOf(L).registry().belongsTo3D(widget, control))
        luaL_error(L, "widget does not belong to this 3D control");
    return widget;
}

[[nodiscard]] double geometryField(lua_State* L, const char* field, int index) {
    // Older scripts pass the components separately.
    if (lua_istable(L, 3) == 0)
        return luaL_checknumber(L, index);
    lua_getfield(L, 3, field);
    const double value = luaL_checknumber(L, -1);
    lua_pop(L, 1);
    return value;
}
} // namespace

int wSetWidget3DPos(lua_State* L) {
    const WidgetRegistry::WorldWidget::Position point{.x = geometryField(L, "posX", 3),
                                                      .y = geometryField(L, "posY", 4),
                                                      .z = geometryField(L, "posZ", 5)};
    bindingOf(L).registry().setWorldPosition(attachedWidget(L), point);
    return 0;
}

int wSetWidget3DSize(lua_State* L) {
    const WidgetRegistry::WorldWidget::Size size{.x = geometryField(L, "sizeX", 3),
                                                 .y = geometryField(L, "sizeY", 4)};
    bindingOf(L).registry().setWorldSize(attachedWidget(L), size);
    return 0;
}

// SetBackgroundTexture( self, texture ) -- "Меняет текстуру для фонового слоя".
// The corpus fills icon slots with it (buffs, spells, portraits) and clears
// them with nil just as often: ModernUI drops a cloned BuffSlot's icon and
// paints a flat colour instead, which without this looked like the icon was
// still there.
//
// A texture id we cannot resolve is NOT treated as "leave it alone": the addon
// asked for a different picture, and showing the old one would be a lie the
// author cannot see through. It clears and says so once. The game's own icons
// (spellLib.GetIcon, a buff's texture, an item's icon) resolve only when the
// fixture names the picture's href AND the run has the game's resources; with
// either missing they land here.
int wSetBackgroundTexture(lua_State* L) {
    return setBackgroundTexture(L, bindingOf(L), checkWidget(L, 1));
}

int setBackgroundTexture(lua_State* L, const WidgetBinding& binding, const model::Widget& widget) {
    const auto* picture = textureIdAt(L, 2);
    if (!lua_isnoneornil(L, 2) && !acceptsLayerTexture(render::effectiveBackLayer(widget), picture))
        return luaL_error(L, "a tiled layer requires a texture large enough for its layout");
    if (lua_isnoneornil(L, 2)) {
        binding.textures().clear(widget);
    } else if (picture != nullptr) {
        // A picture out of the addon's own texture group (in the graph the run
        // copied) or one of the game's icons (held by whoever gave the run its
        // resolver): either outlives the run, so the canvas can draw it.
        binding.textures().set(widget, picture);
    } else {
        binding.textures().clear(widget);
        if (firstSighting(L, QStringLiteral("SetBackgroundTexture")))
            logLine(L, LogLine{.level = LogLine::Level::Warning,
                               .kind = LogLine::Kind::StandIn,
                               .subject = QStringLiteral("SetBackgroundTexture"),
                               .text = QStringLiteral(
                                   "the emulator has no picture behind this texture id, so the "
                                   "widget is drawn without one")});
    }
    binding.registry().touch();
    return 0;
}

// GetId( self ) -- "уникальный числовой идентификатор виджета… номер созданного
// виджета". A number, unlike GetInstanceId's opaque handle, and addons do
// arithmetic on it: LibDnD builds its own drag ids as
// `wt:GetId() * DND_CONTAINER_STEP + DND_GENERIC_WIDGET_USER`, which is a
// silent "arithmetic on a nil value" when the method is missing.
int wGetId(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const WidgetRegistry::Record& record = bindingOf(L).registry().recordFor(widget);
    lua_pushinteger(L, static_cast<lua_Integer>(record.id));
    return 1;
}

// SetFade( self, fade ) -- "степень прозрачности от 0.0 до 1.0, где 1.0 - это
// полностью непрозрачный", and the docs add that it does not reach the
// children. A value from a script is untrusted, so it is clamped rather than
// trusted into the renderer.
int wSetFade(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const double fade = luaL_checknumber(L, 2);
    widget.fade = std::isnan(fade) ? 1.0F : std::clamp(base::saturateToFloat(fade), 0.0F, 1.0F);
    bindingOf(L).registry().touch();
    return 0;
}

// SetFocus( self, focus ) -- "установить/снять фокус с контрола". One widget
// holds it at a time, as the keyboard does, and the run remembers which: an
// addon that opens an edit box focuses it and then asks whether it still has
// the focus before deciding to close on Escape. Nothing draws a caret here, so
// this is bookkeeping the addon can read back rather than a visual change.
int wSetFocus(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    WidgetBinding& binding = bindingOf(L);
    if (lua_toboolean(L, 2) != 0)
        binding.setFocused(&widget);
    // "Снять фокус с контрола" -- from THIS one: a field that does not hold the
    // focus has none to give up, and clearing it anyway took the keyboard away
    // from whichever field did.
    else if (binding.focused() == &widget)
        binding.setFocused(nullptr);
    return 0;
}

int wIsFocused(lua_State* L) {
    lua_pushboolean(L, bindingOf(L).focused() == &checkWidget(L, 1) ? 1 : 0);
    return 1;
}

int wGetFade(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(checkWidget(L, 1).fade.value_or(1.0F)));
    return 1;
}

// ---- text container --------------------------------------------------------

int wPushBackText(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    binding.textValues().pushBack(widget, textArgument(L, 2));
    binding.registry().touch();
    return 0;
}

// The rest of the widget surface. Every one of these reads or writes state the
// run already keeps; nothing here invents a model.

int wPushFrontText(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    binding.textValues().pushFront(widget, textArgument(L, 2));
    binding.registry().touch();
    return 0;
}

// A ValuedText pushed into a container is its resolved line: the container has
// one format and the lines are its content, so what goes in is the finished text.
template <ListEnd Which>
int wPushValuedText(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const std::optional<ValuedTextContents> contents = valuedTextAt(L, 2);
    if (!contents.has_value()) {
        luaL_argerror(L, 2, "ValuedText expected");
        return 0;
    }
    const WidgetBinding& binding = bindingOf(L);
    QString line = contents->format;
    for (const auto& [tag, value] : contents->values)
        line.replace(QStringLiteral("<r name=\"%1\"/>").arg(tag), value);
    if constexpr (Which == ListEnd::Front)
        binding.textValues().pushFront(widget, line);
    else
        binding.textValues().pushBack(widget, line);
    binding.registry().touch();
    return 0;
}

int wRemoveAt(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).textValues().removeAt(widget, indexArgument(L, 2));
    bindingOf(L).registry().touch();
    return 0;
}

// The three-state flags of the document, answered as the engine answers them:
// an unset optional inherits from the prototype, and the effective value is what
// a script sees.
template <std::optional<bool> model::Widget::* Field, WhenUnset Default>
int wWidgetFlag(lua_State* L) {
    constexpr auto fallback =
        Default == WhenUnset::On ? render::WhenUnset::On : render::WhenUnset::Off;
    lua_pushboolean(L, render::effectiveFlag(checkWidget(L, 1), Field, fallback) ? 1 : 0);
    return 1;
}

template <std::optional<bool> model::Widget::* Field>
int wSetWidgetFlag(lua_State* L) {
    checkWidget(L, 1).*Field = lua_toboolean(L, 2) != 0;
    bindingOf(L).registry().touch();
    return 0;
}

int wGetTabOrder(lua_State* L) {
    lua_pushinteger(L, checkWidget(L, 1).TabOrder.value_or(0));
    return 1;
}

int wSetTabOrder(lua_State* L) {
    checkWidget(L, 1).TabOrder = indexArgument(L, 2);
    return 0;
}

int wGetDefaultTag(lua_State* L) {
    if (const auto* const view = dynamic_cast<const model::WidgetTextView*>(&checkWidget(L, 1)))
        pushWString(L, QString::fromStdString(view->DefaultTag));
    else
        pushWString(L, QString());
    return 1;
}

// HasBackground / HasForeground -- whether the widget has that layer at all,
// which is what an addon asks before painting one.
template <LayerSide Which>
int wHasLayer(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const model::WidgetLayer* const layer = Which == LayerSide::Foreground
                                                ? render::effectiveFrontLayer(widget)
                                                : render::effectiveBackLayer(widget);
    lua_pushboolean(L, layer != nullptr ? 1 : 0);
    return 1;
}

// IsVisibleEx / IsEnabledEx -- "Ex" is the TRANSITIVE question: a widget inside
// a hidden parent is not visible however its own flag reads, and that is the
// difference an addon checks before bothering to update something.
int wIsVisibleEx(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    lua_pushboolean(L, bindingOf(L).layout().isShown(widget) ? 1 : 0);
    return 1;
}

int wIsEnabledEx(lua_State* L) {
    const model::Widget* step = &checkWidget(L, 1);
    bool enabled = true;
    const WidgetRegistry& registry = bindingOf(L).registry();
    while (step != nullptr && enabled) {
        enabled = step->Enabled.value_or(true);
        const WidgetRegistry::Record* const record = registry.find(*step);
        step = record == nullptr ? nullptr : record->parent;
    }
    lua_pushboolean(L, enabled ? 1 : 0);
    return 1;
}

// The container's scroll position, which the registry already tracks because
// the canvas needs it to lay elements out.
int wGetContainerOffset(lua_State* L) {
    lua_pushnumber(
        L, static_cast<lua_Number>(bindingOf(L).registry().requestedOffset(checkWidget(L, 1))));
    return 1;
}

int wSetContainerOffset(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).registry().setRequestedOffset(widget, base::saturateToFloat(luaL_checknumber(L, 2)));
    return 0;
}

int wPopFront(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).textValues().popFront(widget);
    bindingOf(L).registry().touch();
    return 0;
}

int wPopBack(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).textValues().popBack(widget);
    bindingOf(L).registry().touch();
    return 0;
}

int wGetElementCount(lua_State* L) {
    lua_pushinteger(L, bindingOf(L).textValues().lineCount(checkWidget(L, 1)));
    return 1;
}

// InsertText( position, text ) -- "вставка в заданную позицию контейнера
// строки или ValuedText (зависит от входного параметра)". Both forms end up as
// the finished line, for the reason PushBackValuedText already gives: a
// container has ONE format and the lines are its content.
int wInsertText(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    binding.textValues().insertLine(widget, indexArgument(L, 2), textArgument(L, 3));
    binding.registry().touch();
    return 0;
}

// "Максимальное количество элементов в контейнере."
//
// The client's own ceiling, not a fixture's: a text container holds a fixed
// number of lines and drops the oldest past it. Named here rather than left as
// a magic number, and the same for every container because the client's is.
constexpr lua_Integer kTextContainerElementLimit = 1000;

int wGetElementLimit(lua_State* L) {
    static_cast<void>(checkWidget(L, 1));
    lua_pushinteger(L, kTextContainerElementLimit);
    return 1;
}

// "Максимальное значение на которое может быть прокручен контейнер", and the
// two ends of the scroller.
//
// All three go through SandboxLayout::containerGeometry, which is the one place
// that turns an element list into lengths -- so the container's scroll methods
// and the canvas can never disagree about where the content is. Its
// ContainerFlow::maxOffset already words the case these cards care about:
// "content shorter than the window does not scroll at all, which is also the
// case where the client reports both slider ends true".
int wGetMaxContainerOffset(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const std::optional<SandboxLayout::ContainerGeometry> geometry =
        bindingOf(L).layout().containerGeometry(widget);
    lua_pushnumber(L, geometry.has_value()
                          ? static_cast<lua_Number>(geometry->flow.maxOffset())
                          : 0.0);
    return 1;
}

// "Если контейнер не скроллируется, то всегда true" -- which falls out of the
// arithmetic rather than needing a case of its own: a container that scrolls
// nowhere has a maximum of zero, so the offset is at both ends at once.

template <SliderEnd Which>
int wIsSliderAt(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const std::optional<SandboxLayout::ContainerGeometry> geometry =
        bindingOf(L).layout().containerGeometry(widget);
    if (!geometry.has_value()) {
        lua_pushboolean(L, 1); // not laid out is not scrollable
        return 1;
    }
    // The CLAMPED offset, not the requested one: a script that asked to scroll
    // past the end is at the end, and the client answers about the scroller.
    lua_pushboolean(L, (Which == SliderEnd::Min ? geometry->offset <= 0.0F
                                                : geometry->offset >= geometry->flow.maxOffset())
                           ? 1
                           : 0);
    return 1;
}

// ForceReposition( self, force ) -- "вызывает немедленную репозицию контейнера.
// По умолчанию репозиция выполняется 1 раз в конце кадра если была
// запланирована."
//
// A run lays out on demand rather than once a frame, so what "immediately"
// means here is that the layout is asked to redo itself now. `force` decides
// whether to do it when nothing was scheduled, and a run has no schedule to
// consult -- so it does it either way, which is the stricter of the two.
int wForceReposition(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    static_cast<void>(widget);
    bindingOf(L).registry().touch();
    return 0;
}

namespace {
[[nodiscard]] const model::Widget& checkStyledWidget(lua_State* L) {
    const auto& widget = checkWidget(L, 1);
    if (dynamic_cast<const model::WidgetTextView*>(&widget) == nullptr &&
        dynamic_cast<const model::WidgetButton*>(&widget) == nullptr)
        luaL_argerror(L, 1, "TextViewSafe or ButtonSafe expected");
    return widget;
}
struct StyleFlag {
    const char* name{};
    std::optional<bool> model::WidgetTextStyle::* field{};
};
using Style = model::WidgetTextStyle;
constexpr auto kStyleFlags = std::to_array<StyleFlag>({
    {.name = "multiline", .field = &Style::multiline},
    {.name = "wrapText", .field = &Style::wrapText},
    {.name = "showClippedSymbol", .field = &Style::showClippedSymbol},
    {.name = "showClippedLine", .field = &Style::showClippedLine},
    {.name = "ellipsis", .field = &Style::ellipsis},
    {.name = "allowSpacesInLineBegin", .field = &Style::allowSpacesInLineBegin},
});
} // namespace

int wGetTextStyle(lua_State* L) {
    const auto& widget = checkStyledWidget(L);
    const auto style =
        render::effectiveTextStyle(widget, bindingOf(L).registry().styleOverride(widget));
    lua_newtable(L);
    for (const auto& [key, field] : kStyleFlags) {
        lua_pushboolean(L, *(style.*field) ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, static_cast<lua_Number>(*style.lineSpacing));
    lua_setfield(L, -2, "lineSpacing");
    lua_pushinteger(L, std::to_underlying(*style.Align));
    lua_setfield(L, -2, "Align");
    lua_pushinteger(L, std::to_underlying(*style.blendEffect));
    lua_setfield(L, -2, "blendEffect");
    return 1;
}

int wSetTextStyle(lua_State* L) {
    luaL_checktype(L, 2, LUA_TTABLE);
    const auto& widget = checkStyledWidget(L);
    auto& registry = bindingOf(L).registry();
    const auto* previous = registry.styleOverride(widget);
    auto style = previous != nullptr ? *previous : Style{};
    for (const auto& flag : kStyleFlags) {
        lua_getfield(L, 2, flag.name);
        if (!lua_isnil(L, -1)) {
            if (!lua_isboolean(L, -1))
                return luaL_error(L, "%s must be a boolean", flag.name);
            style.*flag.field = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
    }
    lua_getfield(L, 2, "lineSpacing");
    if (!lua_isnil(L, -1)) {
        if (lua_type(L, -1) != LUA_TNUMBER || !std::isfinite(lua_tonumber(L, -1)))
            return luaL_error(L, "lineSpacing must be a finite number");
        style.lineSpacing = base::saturateToFloat(lua_tonumber(L, -1));
    }
    lua_pop(L, 1);
    const auto readEnum = [&]<NamedEnum E>(const char* field, std::optional<E>& out, E last) {
        lua_getfield(L, 2, field);
        if (!lua_isnil(L, -1)) {
            const auto value =
                lua_type(L, -1) == LUA_TNUMBER ? enumAt(lua_tonumber(L, -1), last) : std::nullopt;
            if (!value)
                luaL_error(L, "invalid text style %s", field);
            out = value;
        }
        lua_pop(L, 1);
    };
    readEnum("Align", style.Align, model::WidgetTextStyleAlign::ALIGNY_BOTTOM);
    readEnum("blendEffect", style.blendEffect, model::BlendEffectType::BLEND_EFFECT_REPLACE);
    registry.setStyleOverride(widget, style);
    return 0;
}

// GetTextRect() -- "границы области в которую вписан отрисованный текст. Для
// того что бы значение было валидно текст предварительно должен быть отрисован
// в предыдущем кадре."
//
// Only a completed frame can publish new bounds.
int wGetTextRect(lua_State* L) {
    const auto& widget = checkWidget(L, 1);
    const auto box = bindingOf(L).previousTextBounds(widget);
    for (const auto value : {box.x(), box.y(), box.width(), box.height()})
        lua_pushinteger(L, base::saturateToInteger<lua_Integer>(std::round(value)));
    return 4;
}

int wIsOverflow(lua_State* L) {
    const auto* field = dynamic_cast<const model::WidgetEditBase*>(&checkWidget(L, 1));
    if (!field)
        return luaL_argerror(L, 1, "expected an edit widget");
    const auto& binding = bindingOf(L);
    const auto rect = binding.layout().rectOf(*field).value_or(render::Rect{});
    render::TextContext context;
    context.runtimeValue = [&binding](const model::Widget& widget, QStringView tag) {
        return binding.textValues().value(widget, tag);
    };
    const auto metrics = render::measureText(render::resolveEditText(*field, context),
                                             {double{rect.w}, double{rect.h}},
                                             binding.layout().geometry().pixelsPerUnit());
    lua_pushboolean(L, (metrics.clippedWidth || metrics.clippedHeight) ? 1 : 0);
    return 1;
}

// ShowScrollbar( show ) -- "для отображения скроллбара также требуется, что бы
// скроллбар был прописан в ресурсном файле": a box without one has nothing to
// show, and the call is not an instruction to grow one.
int wShowScrollbar(lua_State* L) {
    const auto& box = dynamic_cast<model::WidgetEditBox&>(checkWidget(L, 1));
    auto* const bar = dynamic_cast<model::Widget*>(box.scrollBar.target);
    if (bar == nullptr)
        return 0;
    bar->Visible = lua_toboolean(L, 2) != 0;
    bindingOf(L).registry().touch();
    return 0;
}

// "Удаление всех элементов из контейнера". The scrollable container has its own
// RemoveItems (it hands widgets back to their owners); a text container's
// elements are its lines, and dropping them is the whole operation.
int wRemoveTextItems(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).textValues().clearLines(widget);
    bindingOf(L).registry().touch();
    return 0;
}

// The specializations the registration tables in widget_binding.cpp take the
// address of. The template bodies live only in this TU, so each one is
// stamped out here; a table entry naming a new specialization needs a line
// beside these.
template int wEraseAtCursorPos<Erase::Before>(lua_State*);
template int wEraseAtCursorPos<Erase::After>(lua_State*);
template int wGetInitialClass<&model::WidgetEditBase::globalClassName>(lua_State*);
template int wGetInitialClass<&model::WidgetEditBase::selectionClassName>(lua_State*);
template int wGetLayerTexture<LayerTextures::Layer::Background>(lua_State*);
template int wGetLayerTexture<LayerTextures::Layer::Foreground>(lua_State*);
template int wPushValuedText<ListEnd::Back>(lua_State*);
template int wPushValuedText<ListEnd::Front>(lua_State*);
template int wWidgetFlag<&model::Widget::PickChildrenOnly, WhenUnset::Off>(lua_State*);
template int wWidgetFlag<&model::Widget::TransparentInput, WhenUnset::Off>(lua_State*);
template int wWidgetFlag<&model::Widget::clipContent, WhenUnset::On>(lua_State*);
template int wSetWidgetFlag<&model::Widget::PickChildrenOnly>(lua_State*);
template int wSetWidgetFlag<&model::Widget::clipContent>(lua_State*);
template int wHasLayer<LayerSide::Background>(lua_State*);
template int wHasLayer<LayerSide::Foreground>(lua_State*);
template int wIsSliderAt<SliderEnd::Min>(lua_State*);
template int wIsSliderAt<SliderEnd::Max>(lua_State*);

} // namespace aoui::emu::widgetbinding_detail
