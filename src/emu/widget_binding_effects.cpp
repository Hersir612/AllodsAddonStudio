// The effects section of the widget surface, split out of widget_binding.cpp
// along its own "---- effects ----" seam: Play*Effect / Play*EffectSequence /
// Finish*Effect plus the text-scale and markup calls the section carries. The
// registration tables stay in widget_binding.cpp and reach these through
// widget_binding_parts.h, so everything a table names is defined outside the
// anonymous namespace, and the specializations the tables (and
// PlayEffectSequencePack) take the address of are explicitly instantiated at
// the bottom of this file.

#include "emu/widget_binding_parts.h"

#include "emu/widget_binding.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <utility>

#include <QString>

#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/dnd.h"
#include "emu/effects.h"
#include "emu/host_common.h"
#include "emu/layer_colors.h"
#include "emu/layer_textures.h"
#include "emu/lua_string.h"
#include "emu/text_formats.h"
#include "emu/valued_text.h"
#include "emu/text_values.h"
#include "render/text.h"
#include "render/turn.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "model/widget_placement.h"

namespace aoui::emu::widgetbinding_detail {

// ---- effects ---------------------------------------------------------------
// PlayFadeEffectSequence( self, { {from, to, ms, algoDesc}, ..., showOnStart =
// .., hideOnFinish = .., sendFinishEvent = .., sendStepEvent = .., cycled = ..,
// eventLabel = .., startOffsetMs = .. } ) -- the sequence table is an array of
// legs plus the named fields of the documented template.

namespace {

[[nodiscard]] bool namedFlag(lua_State* L, int table, const char* name) {
    lua_getfield(L, table, name);
    const bool set = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return set;
}

// A duration a script wrote, in milliseconds. The value is whatever Lua had --
// including a NaN or an infinity, whose conversion to an integer would be
// undefined -- so it is clamped rather than cast blindly. A day is far beyond
// any effect the client itself plays.
[[nodiscard]] std::int64_t durationFrom(double milliseconds) {
    constexpr double kMaxDurationMs = 24.0 * 60.0 * 60.0 * 1000.0;
    if (!(milliseconds > 0.0)) // false for NaN too
        return 0;
    return static_cast<std::int64_t>(std::min(milliseconds, kMaxDurationMs));
}

[[nodiscard]] std::optional<float> numberAt(lua_State* L, int table, int index) {
    lua_rawgeti(L, table, index);
    std::optional<float> out;
    if (lua_isnumber(L, -1) != 0)
        out = base::saturateToFloat(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return out;
}

// "timeMs: number (int) or nil ... в случае nil используется значение 1000."
// Ours read the argument with a default of 0, which the runner then treated as
// "instant" -- so every effect the corpus starts without a duration (and both
// forms in MSBT's animation layer do) finished on the frame it began.
constexpr double kDefaultEffectMs = 1000.0;

// The channels each effect type animates, straight from the documented ET_*
// list: move carries the position pair AND the highPos pair, resize the sizes.
[[nodiscard]] std::span<const std::pair<EffectChannel, const char*>> channelsOf(EffectKind kind) {
    static constexpr std::array kMove{
        std::pair{EffectChannel::PosX, "posX"},
        std::pair{EffectChannel::PosY, "posY"},
        std::pair{EffectChannel::HighPosX, "highPosX"},
        std::pair{EffectChannel::HighPosY, "highPosY"},
    };
    static constexpr std::array kResize{
        std::pair{EffectChannel::SizeX, "sizeX"},
        std::pair{EffectChannel::SizeY, "sizeY"},
    };
    return kind == EffectKind::Move ? std::span<const std::pair<EffectChannel, const char*>>(kMove)
                                    : std::span<const std::pair<EffectChannel, const char*>>(kResize);
}

// "algoDesc: number (int) or table or nil": nil is EA_MONOTONOUS_INCREASE, a
// number is an EA_*, a table carries one in `type`. Compared with the globals,
// because the numbers are whatever the wall (or a host) declared, never ours.
// `index` must be absolute: a table lookup below pushes.
[[nodiscard]] EffectAlgorithm algorithmAt(lua_State* L, int index) {
    const bool described = lua_istable(L, index) != 0;
    if (described)
        lua_getfield(L, index, "type");
    const int at = described ? lua_gettop(L) : index;
    EffectAlgorithm algorithm = EffectAlgorithm::Monotonous;
    if (lua_isnumber(L, at) != 0) {
        const lua_Number value = lua_tonumber(L, at);
        for (const auto& [name, which] :
             {std::pair{"EA_SYMMETRIC_FLASH", EffectAlgorithm::SymmetricFlash},
              std::pair{"EA_ACCELERATED", EffectAlgorithm::Accelerated}}) {
            lua_getglobal(L, name);
            const bool same = lua_isnumber(L, -1) != 0 && lua_tonumber(L, -1) == value;
            lua_pop(L, 1);
            if (same)
                algorithm = which;
        }
    }
    if (described)
        lua_pop(L, 1);
    return algorithm;
}

// The algorithm a sequence leg names, fourth in { start, finish, timeMs, algoDesc }.
[[nodiscard]] EffectAlgorithm legAlgorithm(lua_State* L, int leg) {
    lua_rawgeti(L, leg, 4);
    const EffectAlgorithm algorithm = algorithmAt(L, lua_gettop(L));
    lua_pop(L, 1);
    return algorithm;
}

[[nodiscard]] EffectRunner::NeedEvent asked(bool yes) {
    return yes ? EffectRunner::NeedEvent::Yes : EffectRunner::NeedEvent::No;
}

// A single effect's options: needEvent is the SIXTH argument, after algoDesc.
[[nodiscard]] EffectRunner::PlayOptions singleOptions(lua_State* L) {
    return EffectRunner::PlayOptions{.finishEvent = asked(lua_toboolean(L, 6) != 0)};
}

// A sequence table's named fields, as the PlayEffectSequence template lists
// them. `needEvent` is not one of them -- the single effect's flag -- and the
// client ignores it here; the run says so once rather than honouring a field
// that would do nothing in the game.
[[nodiscard]] EffectRunner::PlayOptions sequenceOptions(lua_State* L, int table) {
    EffectRunner::PlayOptions options{
        .form = EffectRunner::Form::Sequence,
        .show = namedFlag(L, table, "showOnStart") ? EffectRunner::ShowOnStart::Yes
                                                   : EffectRunner::ShowOnStart::No,
        .hide = namedFlag(L, table, "hideOnFinish") ? EffectRunner::HideOnFinish::Yes
                                                    : EffectRunner::HideOnFinish::No,
        .finishEvent = asked(namedFlag(L, table, "sendFinishEvent")),
        .stepEvents = asked(namedFlag(L, table, "sendStepEvent")),
        .cycled = namedFlag(L, table, "cycled") ? EffectRunner::Cycled::Yes
                                                : EffectRunner::Cycled::No};
    // "eventLabel: string or number or nil ... приводится к строке".
    lua_getfield(L, table, "eventLabel");
    options.label = luaTextAt(L, -1); // a number reads as its text, nil as none
    lua_pop(L, 1);
    lua_getfield(L, table, "startOffsetMs");
    if (lua_isnumber(L, -1) != 0)
        options.startOffsetMs = std::max<std::int64_t>(0, int64FromStack(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, table, "needEvent");
    const bool stray = lua_isnil(L, -1) == 0;
    lua_pop(L, 1);
    if (stray && firstSighting(L, QStringLiteral("sequence needEvent")))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::Remark,
                           .subject = QStringLiteral("needEvent"),
                           .text = QStringLiteral(
                               "needEvent is not a field of an effect sequence and the client "
                               "ignores it there; the sequence's own is sendFinishEvent")});
    return options;
}

// Which end of a step a geometry table fills: where the effect starts (From)
// or where it finishes (To).
enum class Endpoint : std::uint8_t { From, To };

// Reads a geometry endpoint ("{ sizeX = 120 }") off the stack into a step.
// A partial table is the documented idiom, and the corpus writes nothing else:
// ModernUI's bars pass { sizeX = target } and leave the rest to the widget.
void readEndpoint(lua_State* L, int index, EffectKind kind, EffectStep& step, Endpoint which) {
    if (lua_istable(L, index) == 0)
        return;
    for (const auto& [channel, key] : channelsOf(kind)) {
        lua_getfield(L, index, key);
        if (lua_isnumber(L, -1) != 0) {
            const auto value = base::saturateToFloat(lua_tonumber(L, -1));
            if (which == Endpoint::To)
                step.at(channel).to = value;
            else
                step.at(channel).from = value;
        }
        lua_pop(L, 1);
    }
}

} // namespace

// PlayEffect( self, start, finish, timeMs, algoDesc, needEvent, ... ) for the
// geometry kinds.
template <EffectKind Kind>
int wPlayGeometryEffect(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    EffectStep step;
    readEndpoint(L, 2, Kind, step, Endpoint::From);
    readEndpoint(L, 3, Kind, step, Endpoint::To);
    step.durationMs = durationFrom(luaL_optnumber(L, 4, kDefaultEffectMs));
    step.algorithm = algorithmAt(L, 5);
    bindingOf(L).effects().play(widget, Kind, {step}, singleOptions(L));
    return 0;
}

// The sequence form: a list of legs, each { start, finish, timeMs }.
template <EffectKind Kind>
int wPlayGeometryEffectSequence(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);

    std::vector<EffectStep> steps;
    const auto count = static_cast<int>(lua_objlen(L, 2));
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, 2, i);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        const int leg = lua_gettop(L);
        EffectStep step;
        lua_rawgeti(L, leg, 1);
        readEndpoint(L, lua_gettop(L), Kind, step, Endpoint::From);
        lua_pop(L, 1);
        lua_rawgeti(L, leg, 2);
        readEndpoint(L, lua_gettop(L), Kind, step, Endpoint::To);
        lua_pop(L, 1);
        step.durationMs = durationFrom(static_cast<double>(
            numberAt(L, leg, 3).value_or(static_cast<float>(kDefaultEffectMs))));
        step.algorithm = legAlgorithm(L, leg);
        steps.push_back(step);
        lua_pop(L, 1);
    }

    bindingOf(L).effects().play(widget, Kind, std::move(steps), sequenceOptions(L, 2));
    return 0;
}

int wPlayFadeEffectSequence(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);

    std::vector<EffectStep> steps;
    const auto count = static_cast<int>(lua_objlen(L, 2));
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, 2, i);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        const int leg = lua_gettop(L);
        EffectStep step;
        // A leg may leave `from` (or `to`) nil, meaning "carry on from where the
        // widget is"; the runner fills those in from the previous leg, or from
        // the widget itself for the first.
        step.at(EffectChannel::Fade).from = numberAt(L, leg, 1);
        step.at(EffectChannel::Fade).to = numberAt(L, leg, 2);
        if (!step.at(EffectChannel::Fade).from.has_value() &&
            !step.at(EffectChannel::Fade).to.has_value())
            step.at(EffectChannel::Fade).to = widget.fade.value_or(1.0F);
        step.durationMs = durationFrom(static_cast<double>(
            numberAt(L, leg, 3).value_or(static_cast<float>(kDefaultEffectMs))));
        step.algorithm = legAlgorithm(L, leg);
        steps.push_back(step);
        lua_pop(L, 1);
    }

    bindingOf(L).effects().play(widget, EffectKind::Fade, std::move(steps),
                                sequenceOptions(L, 2));
    return 0;
}

// PlayFadeEffect( self, from, to, ms ) -- the single-leg form.
int wPlayFadeEffect(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    EffectStep step;
    if (lua_isnumber(L, 2) != 0)
        step.at(EffectChannel::Fade).from = base::saturateToFloat(lua_tonumber(L, 2));
    if (lua_isnumber(L, 3) != 0)
        step.at(EffectChannel::Fade).to = base::saturateToFloat(lua_tonumber(L, 3));
    if (!step.at(EffectChannel::Fade).from.has_value() &&
        !step.at(EffectChannel::Fade).to.has_value())
        step.at(EffectChannel::Fade).to = widget.fade.value_or(1.0F);
    step.durationMs = durationFrom(luaL_optnumber(L, 4, kDefaultEffectMs));
    step.algorithm = algorithmAt(L, 5);
    bindingOf(L).effects().play(widget, EffectKind::Fade, {step}, singleOptions(L));
    return 0;
}

namespace {

// The single-number effects: ET_TEXTURE_ROTATION (radians, counter-clockwise)
// and ET_TEXT_SCALE (a factor, 1.0 unscaled). Same shape as the fade -- one
// channel, from and to, a duration -- so one template covers both, and the
// value the run keeps is the one the store answers with rather than a field of
// the document.
// Where a scalar channel stands right now, for the leg a script left open.
// `if constexpr`, because the channel is a template argument: the branch not
// taken is not even compiled, and the two Play forms below cannot drift apart
// by copying the same ternary twice.
template <EffectChannel Channel>
[[nodiscard]] float currentScalar(const WidgetBinding& binding, const model::Widget& widget) {
    static_assert(Channel == EffectChannel::Rotation || Channel == EffectChannel::TextScale,
                  "only the two single-number channels live outside the document");
    if constexpr (Channel == EffectChannel::Rotation)
        return binding.transforms().rotation(widget);
    else
        return binding.transforms().textScale(widget);
}

} // namespace

template <EffectKind Kind, EffectChannel Channel>
int wPlayScalarEffect(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    const float current = currentScalar<Channel>(binding, widget);
    EffectStep step;
    if (lua_isnumber(L, 2) != 0)
        step.at(Channel).from = base::saturateToFloat(lua_tonumber(L, 2));
    if (lua_isnumber(L, 3) != 0)
        step.at(Channel).to = base::saturateToFloat(lua_tonumber(L, 3));
    if (!step.at(Channel).from.has_value() && !step.at(Channel).to.has_value())
        step.at(Channel).to = current;
    step.durationMs = durationFrom(luaL_optnumber(L, 4, kDefaultEffectMs));
    // ( self, start, finish, timeMs, algoDesc, needEvent, eventReceivers ): the
    // flag is the SIXTH argument, after the easing description -- reading the
    // fifth would take the easing for the flag and never send the event.
    step.algorithm = algorithmAt(L, 5);
    binding.effects().play(widget, Kind, {step}, singleOptions(L));
    return 0;
}

// ...and their sequence forms, which take the legs as a table of {from,to,ms}.
template <EffectKind Kind, EffectChannel Channel>
int wPlayScalarEffectSequence(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    const WidgetBinding& binding = bindingOf(L);
    const float current = currentScalar<Channel>(binding, widget);

    std::vector<EffectStep> steps;
    const auto count = static_cast<int>(lua_objlen(L, 2));
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, 2, i);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        const int leg = lua_gettop(L);
        EffectStep step;
        step.at(Channel).from = numberAt(L, leg, 1);
        step.at(Channel).to = numberAt(L, leg, 2);
        if (!step.at(Channel).from.has_value() && !step.at(Channel).to.has_value())
            step.at(Channel).to = current;
        step.durationMs = durationFrom(static_cast<double>(
            numberAt(L, leg, 3).value_or(static_cast<float>(kDefaultEffectMs))));
        step.algorithm = legAlgorithm(L, leg);
        steps.push_back(step);
        lua_pop(L, 1);
    }
    binding.effects().play(widget, Kind, std::move(steps), sequenceOptions(L, 2));
    return 0;
}

// PlayRotationEffect and PlayRotationWithChildrenEffect are one effect on one
// channel; the second «применяется не только к целевому виджету, но и
// рекурсивно к его детям» -- a subtree turn, about the widget's centre as it is
// laid out while it plays (the card remembers no point for the effect). Set
// only once the effect is playing: a sequence with no legs plays nothing, and a
// call that plays nothing has no say in how far the turn reaches.
namespace {
template <render::TurnReach Reach>
void reachIfPlaying(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    if (binding.effects().isPlaying(widget, EffectKind::Rotation))
        binding.transforms().setReach(widget, Reach, std::nullopt);
}
} // namespace

template <render::TurnReach Reach>
int wPlayRotation(lua_State* L) {
    const int results = wPlayScalarEffect<EffectKind::Rotation, EffectChannel::Rotation>(L);
    reachIfPlaying<Reach>(L);
    return results;
}

template <render::TurnReach Reach>
int wPlayRotationSequence(lua_State* L) {
    const int results = wPlayScalarEffectSequence<EffectKind::Rotation, EffectChannel::Rotation>(L);
    reachIfPlaying<Reach>(L);
    return results;
}

// SetTextScale( self, scale ) -- "коэффициент масштабирования >= 0.0 или nil
// для возвращения текста в исходное состояние", so nil is not "zero".
int wSetTextScale(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    if (lua_isnumber(L, 2) == 0) {
        binding.transforms().setTextScale(widget, std::nullopt);
        return 0;
    }
    // The effect channel's guard, for the same reason: NaN or an infinity
    // would become a scale the addon reads back and the canvas cannot draw.
    const float scale = base::saturateToFloat(lua_tonumber(L, 2));
    if (std::isfinite(scale))
        binding.transforms().setTextScale(widget, std::max(0.0F, scale));
    return 0;
}

// SetTextAttributes( isRTag, tagName, tagAttributes ).
//
// All THREE cards that name it -- TextViewSafe, ButtonSafe, EditLineSafe -- say
// the same sentence and nothing else: "параметры, возвращаемые значения,
// механизм работы, рекомендации и ограничения полностью идентичны
// SetTagAttributes". So it is that call, and one implementation serves all of
// them (valued_text.h::rewriteTagAttributes).
//
// This used to be a stand-in that logged "per-span font, colour and size are
// accepted and not drawn" -- a description of a DIFFERENT function. The cards
// do not describe a style setter; they describe an edit to the markup's own
// tags, which is a string transformation a run can do exactly.
//
// What differs between the classes is only which string carries the markup: a
// text widget's is its FORMAT, an edit field's is the text in it.

template <MarkupOf Which>
int wSetTextAttributes(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    QString before;
    if constexpr (Which == MarkupOf::EditText) {
        before = binding.textValues().value(widget, QStringView{}).value_or(QString());
    } else if (const std::optional<QString> written = binding.formats().value(widget)) {
        before = *written;
    } else if (const auto* const view = dynamic_cast<const model::WidgetTextView*>(&widget)) {
        // Nothing has replaced the format yet, so the markup is still the one
        // the resource carries -- and editing it means taking it over, which is
        // what SetFormat does too.
        before = render::readTextFile(view->FormatFileRef.fullPath());
    }
    const QString after = rewriteTagAttributes(L, before, 2);
    if (after == before)
        return 0; // "если искомый тег не будет найден, то функция не возымеет эффекта"
    if constexpr (Which == MarkupOf::EditText)
        binding.textValues().set(widget, QString(), after);
    else
        binding.formats().set(widget, after);
    binding.registry().touch();
    return 0;
}

int wGetTextScale(lua_State* L) {
    lua_pushnumber(L,
                   static_cast<lua_Number>(bindingOf(L).transforms().textScale(checkWidget(L, 1))));
    return 1;
}

// FinishEffect( self, finalPosition, sendEvent ). Both default to false, and
// the first one matters: ours used to jump to the end unconditionally, which is
// the opposite of what "оставить виджет в том состоянии в котором он находится"
// asks for -- and MSBT calls exactly the default form to stop a fade in place.
template <EffectKind Kind>
int wFinishEffect(lua_State* L) {
    bindingOf(L).effects().finish(checkWidget(L, 1), Kind,
                                  lua_toboolean(L, 2) != 0
                                      ? EffectRunner::FinalPosition::JumpToEnd
                                      : EffectRunner::FinalPosition::LeaveWhereItIs,
                                  lua_toboolean(L, 3) != 0 ? EffectRunner::SendEvent::Yes
                                                           : EffectRunner::SendEvent::No);
    return 0;
}

int wFinishAllEffects(lua_State* L) {
    bindingOf(L).effects().finishAll(checkWidget(L, 1),
                                     lua_toboolean(L, 2) != 0
                                         ? EffectRunner::FinalPosition::JumpToEnd
                                         : EffectRunner::FinalPosition::LeaveWhereItIs,
                                     lua_toboolean(L, 3) != 0 ? EffectRunner::SendEvent::Yes
                                                              : EffectRunner::SendEvent::No);
    return 0;
}

// The specializations the registration tables in widget_binding.cpp and the
// lanes of PlayEffectSequencePack (widget_binding_container.cpp) take the
// address of. The template bodies live only in this TU, so each one is
// stamped out here; a table entry naming a new specialization needs a line
// beside these.
template int wPlayGeometryEffect<EffectKind::Move>(lua_State*);
template int wPlayGeometryEffect<EffectKind::Resize>(lua_State*);
template int wPlayGeometryEffectSequence<EffectKind::Move>(lua_State*);
template int wPlayGeometryEffectSequence<EffectKind::Resize>(lua_State*);
template int wPlayScalarEffect<EffectKind::Rotation, EffectChannel::Rotation>(lua_State*);
template int wPlayScalarEffect<EffectKind::TextScale, EffectChannel::TextScale>(lua_State*);
template int wPlayScalarEffectSequence<EffectKind::Rotation, EffectChannel::Rotation>(lua_State*);
template int wPlayScalarEffectSequence<EffectKind::TextScale, EffectChannel::TextScale>(lua_State*);
template int wPlayRotation<render::TurnReach::Widget>(lua_State*);
template int wPlayRotation<render::TurnReach::Subtree>(lua_State*);
template int wPlayRotationSequence<render::TurnReach::Widget>(lua_State*);
template int wPlayRotationSequence<render::TurnReach::Subtree>(lua_State*);
template int wSetTextAttributes<MarkupOf::Format>(lua_State*);
template int wSetTextAttributes<MarkupOf::EditText>(lua_State*);
template int wFinishEffect<EffectKind::Fade>(lua_State*);
template int wFinishEffect<EffectKind::Move>(lua_State*);
template int wFinishEffect<EffectKind::Resize>(lua_State*);
template int wFinishEffect<EffectKind::Rotation>(lua_State*);
template int wFinishEffect<EffectKind::TextScale>(lua_State*);

} // namespace aoui::emu::widgetbinding_detail
