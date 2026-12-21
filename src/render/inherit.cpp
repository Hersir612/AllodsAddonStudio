#include "render/inherit.h"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "model/blend_effect.h"
#include "model/ref.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/button_state.h"

namespace aoui::render {

bool effectiveFlag(const model::Widget& w, std::optional<bool> model::Widget::*field,
                   WhenUnset unset) {
    for (const model::Widget* p : prototypeChain(w))
        if ((p->*field).has_value())
            return *(p->*field);
    return unset == WhenUnset::On;
}

float effectiveFade(const model::Widget& w) {
    for (const model::Widget* p : prototypeChain(w))
        if (p->fade.has_value())
            return std::clamp(*p->fade, 0.0F, 1.0F);
    return 1.0F;
}

const model::WidgetButtonState& buttonStateOf(const model::WidgetButtonVariant& v,
                                              ButtonStateSel sel) {
    switch (sel) {
        case ButtonStateSel::Highlighted: return v.StateHighlighted;
        case ButtonStateSel::Pushed: return v.StatePushed;
        case ButtonStateSel::PushedHighlighted: return v.StatePushedHighlighted;
        case ButtonStateSel::Disabled: return v.StateDisabled;
        default: return v.StateNormal;
    }
}

float effectivePriority(const model::Widget& w) {
    for (const model::Widget* p : prototypeChain(w))
        if (p->Priority.has_value())
            return static_cast<float>(*p->Priority);
    return 0.0f;
}

namespace {
template <typename W>
concept WidgetView = std::same_as<std::remove_const_t<W>, model::Widget>;
static_assert(!WidgetView<model::WidgetLayer>);

template <WidgetView W>
using SlotRef =
    std::conditional_t<std::is_const_v<W>, model::XdbObject* const&, model::XdbObject*&>;

template <WidgetView W>
void visitSlots(W& widget, std::function_ref<void(SlotRef<W>)> visit) {
    const auto field = [&]<std::derived_from<model::Widget> T, std::derived_from<model::Widget> U>(
                           model::Ref<U> T::* member) {
        using View = std::conditional_t<std::is_const_v<W>, const T, T>;
        if (auto* source = dynamic_cast<View*>(&widget))
            visit((source->*member).target);
    };
    field(&model::WidgetContainer::border);
    field(&model::WidgetScrollableContainer::scrollBar);
    field(&model::WidgetTextContainer::scrollBar);
    field(&model::WidgetEditBase::placeholder);
    field(&model::WidgetEditBox::scrollBar);
    field(&model::WidgetScrollBar::incButton);
    field(&model::WidgetScrollBar::decButton);
    field(&model::WidgetGlideScrollBar::slider);
    field(&model::WidgetDiscreteScrollBar::slider);
    field(&model::WidgetSlider::sliderButton);
}
} // namespace

void visitSubObjectSlots(model::Widget& widget, std::function_ref<void(model::XdbObject*&)> visit) {
    visitSlots(widget, visit);
}

namespace detail {
std::vector<const model::Widget*> subObjects(const model::Widget& w) {
    std::vector<const model::Widget*> out;
    visitSlots<const model::Widget>(w, [&](model::XdbObject* const& target) {
        if (const auto* c = dynamic_cast<const model::Widget*>(target))
            out.push_back(c);
    });
    return out;
}

} // namespace detail

const model::WidgetLayer* firstLayerInChain(const model::Widget& w,
                                            model::Ref<model::WidgetLayer> model::Widget::*member) {
    for (const model::Widget* p : prototypeChain(w))
        if (auto* l = detail::layerOf(p->*member))
            return l;
    return nullptr;
}

model::WidgetPlacementXY inheritedPlacement(const model::Widget& w) {
    model::WidgetPlacementXY pl;
    pl.X = detail::mergeAxis<Axis::X>(w);
    pl.Y = detail::mergeAxis<Axis::Y>(w);
    return pl;
}

const model::WidgetPlacementXY* sizingChildrenSource(const model::Widget& widget) {
    for (const auto* p : prototypeChain(widget))
        if (!p->Placement.sizingWidgets.empty() || !p->Placement.sizingWidget.empty())
            return &p->Placement;
    return nullptr;
}

namespace {
// Resolve each sizing reference once per axis. A pending entry breaks a
// malformed cycle; a depth cap also bounds a chain of untrusted XDB files.
template <Axis A>
void resolveSizing(model::WidgetPlacement& axis, const model::Widget& widget, float internal) {
    using enum model::WidgetSizing;
    if (axis.Sizing == WIDGET_SIZING_INTERNAL) {
        axis.Size = detail::limitDynamicSize(axis, internal);
        return;
    }
    if (axis.Sizing != WIDGET_SIZING_CHILDREN)
        return;
    std::unordered_map<const model::Widget*, float> extents;
    const auto sizeOf = [&](this const auto& self, const model::Widget& w,
                            const model::WidgetPlacement& ax, int depth) -> float {
        float size = ax.Size.value_or(0.0F);
        if (ax.Sizing == WIDGET_SIZING_INTERNAL)
            size = internal;
        else if (ax.Sizing == WIDGET_SIZING_CHILDREN) {
            size = 0.0F;
            const auto include = [&](const model::Ref<model::Widget>& ref) {
                const auto* child = dynamic_cast<const model::Widget*>(ref.target);
                if (child == nullptr || depth >= kMaxPrototypeDepth)
                    return;
                auto [it, fresh] = extents.try_emplace(child, 0.0F);
                // References into an unordered_map survive rehash; iterators do not.
                float& extent = it->second;
                if (fresh) {
                    const auto childAxis = detail::mergeAxis<A>(*child);
                    extent = self(*child, childAxis, depth + 1) + childAxis.Pos.value_or(0.0F) +
                             childAxis.HighPos.value_or(0.0F);
                }
                size = std::max(size, extent);
            };
            if (const auto* placement = sizingChildrenSource(w)) {
                if (!placement->sizingWidgets.empty()) {
                    for (const auto& ref : placement->sizingWidgets)
                        include(ref);
                } else
                    include(placement->sizingWidget);
            }
        }
        return detail::limitDynamicSize(ax, size);
    };
    extents.emplace(&widget, 0.0F);
    axis.Size = sizeOf(widget, axis, 0);
}
} // namespace

model::WidgetPlacementXY effectivePlacement(const model::Widget& w) {
    model::WidgetPlacementXY pl;
    pl.X = detail::mergeAxis<Axis::X>(w);
    pl.Y = detail::mergeAxis<Axis::Y>(w);
    resolveSizing<Axis::X>(pl.X, w, kInternalDefaultW);
    resolveSizing<Axis::Y>(pl.Y, w, kInternalDefaultH);
    return pl;
}

model::WidgetTextStyle effectiveTextStyle(const model::Widget& w,
                                          const model::WidgetTextStyle* overrides) {
    using Style = model::WidgetTextStyle;
    Style style = overrides != nullptr ? *overrides : Style{};
    const auto inherit = [&](const Style& src) {
        for (const auto field :
             {&Style::multiline, &Style::wrapText, &Style::showClippedSymbol,
              &Style::showClippedLine, &Style::ellipsis, &Style::allowSpacesInLineBegin})
            if (!(style.*field))
                style.*field = src.*field;
        if (!style.lineSpacing)
            style.lineSpacing = src.lineSpacing;
        if (!style.Align)
            style.Align = src.Align;
        if (!style.blendEffect)
            style.blendEffect = src.blendEffect;
    };
    for (const auto* p : prototypeChain(w)) {
        if (const auto* view = dynamic_cast<const model::WidgetTextView*>(p))
            inherit(view->TextStyle);
        else if (const auto* button = dynamic_cast<const model::WidgetButton*>(p))
            inherit(button->TextStyle);
    }
    // TextStyle.md: defaults are applied on read, never written to the XDB.
    inherit({.multiline = false,
             .wrapText = true,
             .showClippedSymbol = false,
             .showClippedLine = true,
             .lineSpacing = 0.0F,
             .ellipsis = true,
             .allowSpacesInLineBegin = false,
             .Align = model::WidgetTextStyleAlign::ALIGNY_DEFAULT,
             .blendEffect = model::BlendEffectType::BLEND_EFFECT_ALPHABLND});
    return style;
}

const model::WidgetButtonVariant* buttonVariantAt(const model::WidgetButton& button, int index) {
    if (button.Variants.empty())
        return nullptr;
    const bool inRange = index >= 0 && std::cmp_less(index, button.Variants.size());
    // Either the checked index or 0, and the list is non-empty by the guard
    // above; subspan().data() is that address without a subscript.
    return std::span{button.Variants}.subspan(inRange ? static_cast<std::size_t>(index) : 0).data();
}

std::size_t effectiveVariantCount(const model::WidgetButton& button) {
    for (const model::Widget* p : prototypeChain(button))
        if (const auto* bp = dynamic_cast<const model::WidgetButton*>(p);
            bp != nullptr && !bp->Variants.empty())
            return bp->Variants.size();
    return 0;
}

const model::WidgetLayer* effectiveButtonLayer(const model::WidgetButton& b, ButtonStateSel sel,
                                               int variant) {
    for (const model::Widget* p : prototypeChain(b)) {
        const auto* bp = dynamic_cast<const model::WidgetButton*>(p);
        if (bp == nullptr || bp->Variants.empty())
            continue;
        const model::WidgetButtonVariant& var = *buttonVariantAt(*bp, variant);
        const model::WidgetButtonState& st = buttonStateOf(var, sel);
        if (auto* l = detail::layerOf(st.LayerMain))
            return l;
        // The original's fallback chain: PushedHighlighted degrades to Pushed
        // first, then any state degrades to this prototype's Normal.
        if (sel == ButtonStateSel::PushedHighlighted)
            if (auto* l = detail::layerOf(var.StatePushed.LayerMain))
                return l;
        if (auto* l = detail::layerOf(var.StateNormal.LayerMain))
            return l; // fall back to this prototype's Normal before climbing
    }
    return nullptr;
}

const model::WidgetLayer* effectiveButtonHighlight(const model::WidgetButton& b, int variant) {
    for (const model::Widget* p : prototypeChain(b)) {
        const auto* bp = dynamic_cast<const model::WidgetButton*>(p);
        if (bp != nullptr && !bp->Variants.empty())
            if (auto* l = detail::layerOf(buttonVariantAt(*bp, variant)->LayerHighlight))
                return l;
    }
    return nullptr;
}

std::vector<EffectiveChild> effectiveChildren(const model::Widget& w) {
    std::vector<EffectiveChild> out;
    const auto addFrom = [&](const model::Widget& src, bool proto) {
        for (const auto& ref : src.Children)
            if (auto* c = dynamic_cast<const model::Widget*>(ref.target))
                out.push_back({.widget = c, .direct = true, .prototypeChild = proto});
        for (const model::Widget* c : detail::subObjects(src))
            out.push_back({.widget = c, .direct = false, .prototypeChild = proto});
    };
    // w contributes its own (direct) children; every prototype up the chain
    // contributes prototype children.
    bool own = true;
    for (const model::Widget* p : prototypeChain(w)) {
        addFrom(*p, !own);
        own = false;
    }
    std::ranges::stable_sort(out, [](const EffectiveChild& a, const EffectiveChild& b) {
        return effectivePriority(*a.widget) < effectivePriority(*b.widget);
    });
    return out;
}

} // namespace aoui::render
