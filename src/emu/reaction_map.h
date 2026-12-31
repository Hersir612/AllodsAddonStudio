#pragma once

#include <concepts>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <string_view>
#include <vector>

#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "render/inherit.h"

// Which reaction name a widget fires for a given input. The names have been in
// the XDB all along -- Widget::reactionOnPointing, WidgetButtonVariant::Reaction,
// bindSections -- and were inert until now; the emulator is their first
// consumer. Resolution walks the prototype chain the way the renderer does for
// layers and placement, so a widget that inherits its variant from a prototype
// still answers clicks.
namespace aoui::emu {

enum class ReactionTrigger : std::uint8_t {
    Click, // left click on the button's variant
    MiddleClick,
    RightClick,  // right click on it
    DoubleClick, // double click on it
    Pointing,    // the cursor entering or leaving the widget
    WheelUp,
    WheelDown,
    Bind, // a keyboard bind section routed to the widget
    // The edit fields' own (WidgetEditBase / WidgetEditLine): "нажатие Enter",
    // "нажатие Esc", "в поле ввода изменилось значение", "изменился фокус
    // (поле реакции active = true - появился, false - исчез)".
    Enter,
    Escape,
    Changed,
    FocusChanged,
};

namespace detail {

// The first non-empty value of `field` down the prototype chain. The chain
// iterator is cycle-guarded, so malformed XDB cannot loop here.
[[nodiscard]] inline std::string_view inheritedString(const model::Widget& widget,
                                                      std::string model::Widget::* field) {
    for (const model::Widget* step : render::prototypeChain(widget))
        if (!(step->*field).empty())
            return step->*field;
    return {};
}

// The variant a click resolves against: `index` into the first prototype down
// the chain that declares any. Out of range falls back to the first one, so a
// stale SetVariant cannot make a button unclickable.
[[nodiscard]] inline const model::WidgetButtonVariant* variantOf(const model::Widget& widget,
                                                                 int index) {
    for (const model::Widget* step : render::prototypeChain(widget)) {
        const auto* const button = dynamic_cast<const model::WidgetButton*>(step);
        if (button == nullptr || button->Variants.empty())
            continue;
        const bool inRange = index >= 0 && std::cmp_less(index, button->Variants.size());
        const std::span variants{button->Variants};
        return &variants.subspan(inRange ? static_cast<std::size_t>(index) : 0).front();
    }
    return nullptr;
}

// The same walk for a field only an edit class declares: the first prototype
// down the chain that IS one and has it set.
template <std::derived_from<model::Widget> Edit>
[[nodiscard]] std::string_view inheritedEditString(const model::Widget& widget,
                                                   std::string Edit::* field) {
    for (const model::Widget* step : render::prototypeChain(widget))
        if (const auto* const edit = dynamic_cast<const Edit*>(step);
            edit != nullptr && !(edit->*field).empty())
            return edit->*field;
    return {};
}
static_assert(!std::derived_from<model::WidgetButtonVariant, model::Widget>,
              "a variant is not a widget: its reactions are read through variantOf");

} // namespace detail

// The reaction `widget` declares for `trigger`, or empty when it declares none.
// `variantIndex` picks the button variant to read the click reactions from (the
// run passes what SetVariant selected). Bind reactions are a list rather than a
// single name, so they are not answered here -- see bindReactionsOf.
[[nodiscard]] inline std::string_view reactionFor(const model::Widget& widget,
                                                  ReactionTrigger trigger,
                                                  int variantIndex = 0) {
    switch (trigger) {
        case ReactionTrigger::Pointing: {
            // forceReactionOnPointing is the same notification, asked for even
            // where the widget does not take clicks, so it wins when both are set.
            const std::string_view forced =
                detail::inheritedString(widget, &model::Widget::forceReactionOnPointing);
            return forced.empty()
                       ? detail::inheritedString(widget, &model::Widget::reactionOnPointing)
                       : forced;
        }
        case ReactionTrigger::WheelUp:
            return detail::inheritedString(widget, &model::Widget::reactionWheelUp);
        case ReactionTrigger::WheelDown:
            return detail::inheritedString(widget, &model::Widget::reactionWheelDown);
        case ReactionTrigger::Click:
        case ReactionTrigger::MiddleClick:
        case ReactionTrigger::RightClick:
        case ReactionTrigger::DoubleClick: {
            const model::WidgetButtonVariant* const variant =
                detail::variantOf(widget, variantIndex);
            if (variant == nullptr)
                return {};
            if (trigger == ReactionTrigger::Click)
                return variant->Reaction;
            if (trigger == ReactionTrigger::MiddleClick)
                return variant->reactionWheelClick;
            return trigger == ReactionTrigger::RightClick ? variant->ReactionRightClick
                                                          : variant->reactionDblClick;
        }
        case ReactionTrigger::Bind: return {};
        case ReactionTrigger::Enter:
            return detail::inheritedEditString(widget, &model::WidgetEditLine::ReactionEnter);
        case ReactionTrigger::Escape:
            return detail::inheritedEditString(widget, &model::WidgetEditBase::ReactionEsc);
        case ReactionTrigger::Changed:
            return detail::inheritedEditString(widget, &model::WidgetEditBase::ReactionChanged);
        case ReactionTrigger::FocusChanged:
            return detail::inheritedEditString(widget,
                                               &model::WidgetEditBase::reactionFocusChanged);
    }
    return {};
}

// Whether the cursor entering `widget` should be reported even when the widget
// takes no clicks -- the whole point of forceReactionOnPointing.
[[nodiscard]] inline bool pointingIgnoresPicking(const model::Widget& widget) {
    return !detail::inheritedString(widget, &model::Widget::forceReactionOnPointing).empty();
}

enum class BindDelivery : std::uint8_t { Direct, PushButton };

// Name of the command, distinct from the current button variant's reaction.
struct BindReaction {
    std::string section;
    std::string reaction;
    BindDelivery delivery = BindDelivery::Direct;
};

// Inherit declarations without adding a second invocation for a command
// repeated by both instance and prototype.
[[nodiscard]] inline std::vector<BindReaction> bindReactionsOf(const model::Widget& widget) {
    std::vector<BindReaction> out;
    std::set<std::tuple<std::string_view, std::string_view, BindDelivery>> seen;
    const auto append = [&](const std::vector<model::WidgetBindSection>& sections,
                            BindDelivery delivery) {
        for (const auto& section : sections)
            for (const std::string& reaction : section.bindedReactions)
                if (!reaction.empty() && seen.emplace(section.bindSection, reaction, delivery).second)
                    out.push_back(BindReaction{.section = section.bindSection,
                                               .reaction = reaction,
                                               .delivery = delivery});
    };
    for (const model::Widget* step : render::prototypeChain(widget)) {
        append(step->bindSections, BindDelivery::Direct);
        if (const auto* button = dynamic_cast<const model::WidgetButton*>(step))
            append(button->pushingBindSections, BindDelivery::PushButton);
    }
    return out;
}

// One reaction the graph declares, with the widget that owns it.
struct DeclaredReaction {
    const model::Widget* widget = nullptr;
    ReactionTrigger trigger = ReactionTrigger::Click;
    std::string name{};
    std::string section{}; // Bind only: the bind section the reaction sits in
    std::string bindName{};
    BindDelivery delivery = BindDelivery::Direct;
};

// Every reaction declared under `root`, in tree order. This is what the
// emulator dock lists with an "invoke" button beside each entry, and what
// answers "does this addon react to anything at all?" without running it.
[[nodiscard]] inline std::vector<DeclaredReaction> declaredReactions(const model::Widget& root) {
    std::vector<DeclaredReaction> out;
    const auto collect = [&out](this const auto& self, const model::Widget& widget) -> void {
        for (const ReactionTrigger trigger :
             {ReactionTrigger::Click, ReactionTrigger::MiddleClick, ReactionTrigger::RightClick,
              ReactionTrigger::DoubleClick, ReactionTrigger::Pointing, ReactionTrigger::WheelUp,
              ReactionTrigger::WheelDown, ReactionTrigger::Enter, ReactionTrigger::Escape,
              ReactionTrigger::Changed, ReactionTrigger::FocusChanged})
            if (const std::string_view name = reactionFor(widget, trigger); !name.empty())
                out.push_back(DeclaredReaction{
                    .widget = &widget, .trigger = trigger, .name = std::string(name)});
        for (const BindReaction& bind : bindReactionsOf(widget)) {
            const auto name = bind.delivery == BindDelivery::Direct
                                  ? bind.reaction
                                  : std::string(reactionFor(widget, ReactionTrigger::Click));
            out.push_back(DeclaredReaction{.widget = &widget,
                                           .trigger = ReactionTrigger::Bind,
                                           .name = name,
                                           .section = bind.section,
                                           .bindName = bind.reaction,
                                           .delivery = bind.delivery});
        }
        for (const render::EffectiveChild& child : render::effectiveChildren(widget))
            self(*child.widget);
    };
    collect(root);
    return out;
}

} // namespace aoui::emu
