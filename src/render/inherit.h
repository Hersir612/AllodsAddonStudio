#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "model/widget.h"
#include "model/widget_layer.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "render/button_state.h"

// Prototype inheritance + sizing + priority resolution -- the port of the C#
// Editor/Item.cs build. A widget that derives from a prototype (Header.Prototype)
// inherits any field it leaves null from up the chain, gains the prototype's
// children, and is drawn at a resolved Priority. Sub-objects referenced from a
// container/scrollbar/slider/edit (border, scrollBar, buttons, slider, ...) are
// surfaced as non-direct children too. Only addon-local prototypes resolve
// (in-game "/"-href prototypes are not loaded).
namespace aoui::render {

// Malformed / hand-edited XDB may have Prototype cycles, so every chain walk
// stops after this many hops (stylesheet.h guards its Parent chain the same
// way). Sane data is far shallower, so behaviour there is unchanged.
inline constexpr int kMaxPrototypeDepth = 64;

// The fixed extent an INTERNAL-sized axis resolves to in the editor -- the C#
// editor's 45x15 placeholder (Item.cs), since measuring real content needs the
// game.
inline constexpr float kInternalDefaultW = 45.0f;
inline constexpr float kInternalDefaultH = 15.0f;

// Which placement axis a helper works on: mergeAxis<Axis::X> reads Placement.X.
enum class Axis : std::uint8_t { X, Y };

// The Widget a prototype reference resolves to (loaded, addon-local), or null.
[[nodiscard]] inline const model::Widget* prototypeOf(const model::Widget& w) {
    return dynamic_cast<const model::Widget*>(w.Header.Prototype.target);
}

namespace detail {
// A cycle-guarded input range over a widget and its prototypes: w, prototypeOf(w),
// ... up to kMaxPrototypeDepth hops (malformed XDB may cycle). This replaces the
// hand-written `for (p=&w; p && depth<kMax; p=prototypeOf(*p),++depth)` loop that
// was copy-pasted across every effective* resolver, so the guard lives once here.
class PrototypeChain {
public:
    explicit PrototypeChain(const model::Widget* start) : m_start(start) {}
    class iterator {
    public:
        iterator(const model::Widget* p, int depth) : m_p(p), m_depth(depth) {}
        [[nodiscard]] const model::Widget* operator*() const { return m_p; }
        iterator& operator++() {
            m_p = prototypeOf(*m_p); // only advanced while != end(), so m_p is non-null
            if (++m_depth >= kMaxPrototypeDepth)
                m_p = nullptr; // stop the walk on a suspected cycle
            return *this;
        }
        [[nodiscard]] bool operator==(const iterator& o) const { return m_p == o.m_p; }
        [[nodiscard]] bool operator!=(const iterator& o) const { return m_p != o.m_p; }

    private:
        const model::Widget* m_p;
        int m_depth;
    };
    [[nodiscard]] iterator begin() const { return {m_start, 0}; }
    [[nodiscard]] iterator end() const { return {nullptr, 0}; }

private:
    const model::Widget* m_start;
};
} // namespace detail

// Iterate a widget then its prototype chain (cycle-guarded); the spine every
// prototype-inheritance resolver walks.
[[nodiscard]] inline detail::PrototypeChain prototypeChain(const model::Widget& w) {
    return detail::PrototypeChain(&w);
}

// First set value of an optional<bool> flag up the prototype chain, else what `unset` says.
// Used for the input/visibility flags (Visible / TransparentInput /
// PickChildrenOnly) which a widget may leave to its prototype.
// What an unset flag means is the FLAG's own property (an unset Visible is
// visible, an unset TransparentInput is not transparent), so the call names it
// instead of passing a bare `true` nobody can read without the signature.
enum class WhenUnset : std::uint8_t { Off, On };

[[nodiscard]] bool effectiveFlag(const model::Widget& w,
                                 std::optional<bool> model::Widget::*field, WhenUnset unset);

// How opaque a widget is: 1.0 fully opaque, 0.0 invisible, resolved down the
// prototype chain like the flags above. The docs are explicit that this does
// NOT reach the children ("В данный момент она не распространяется на дочерние
// контролы"), which is why nothing here recurses -- and why MSBT fades a
// scrolling line and its icon with two separate calls.
[[nodiscard]] float effectiveFade(const model::Widget& w);

// The WidgetButtonState a variant shows for the selected preview state.
const model::WidgetButtonState& buttonStateOf(const model::WidgetButtonVariant& v,
                                              ButtonStateSel sel);

// First non-null Priority up the prototype chain, else 0 (C# item.priority).
[[nodiscard]] float effectivePriority(const model::Widget& w);

namespace detail {

inline const model::WidgetLayer* layerOf(const model::Ref<model::WidgetLayer>& ref) {
    return dynamic_cast<const model::WidgetLayer*>(ref.target);
}

// One placement axis, merged field-by-field down the prototype chain (own value
// wins; missing fields inherit). Mirrors CollectPlacement.
template <Axis A>
model::WidgetPlacement mergeAxis(const model::Widget& w) {
    model::WidgetPlacement out;
    for (const model::Widget* p : prototypeChain(w)) {
        const model::WidgetPlacement& src = A == Axis::X ? p->Placement.X : p->Placement.Y;
        if (!out.Align) out.Align = src.Align;
        if (!out.Sizing) out.Sizing = src.Sizing;
        if (!out.Pos) out.Pos = src.Pos;
        if (!out.HighPos) out.HighPos = src.HighPos;
        if (!out.Size) out.Size = src.Size;
        if (!out.MinSize)
            out.MinSize = src.MinSize;
        if (!out.MaxSize)
            out.MaxSize = src.MaxSize;
    }
    return out;
}

[[nodiscard]] inline float limitDynamicSize(const model::WidgetPlacement& axis, float size) {
    if (axis.Sizing.value_or(model::WidgetSizing::WIDGET_SIZING_DEFAULT) ==
        model::WidgetSizing::WIDGET_SIZING_DEFAULT)
        return size;
    if (axis.MaxSize && std::isfinite(*axis.MaxSize))
        size = std::min(size, *axis.MaxSize);
    if (axis.MinSize && std::isfinite(*axis.MinSize))
        size = std::max(size, *axis.MinSize);
    return size;
}

// The widgets a container/scrollbar/slider/edit references through its own
// (non-Children) properties -- surfaced as non-direct children. AddChildren.
[[nodiscard]] std::vector<const model::Widget*> subObjects(const model::Widget& w);

} // namespace detail

// The same structural slots used by effectiveChildren, writable on the
// sandbox copy so each instance gets its own border, scrollbar, buttons, etc.
void visitSubObjectSlots(model::Widget& widget, std::function_ref<void(model::XdbObject*&)> visit);

// The first set value of a Ref<WidgetLayer> member (BackLayer / FrontLayer) up
// the prototype chain, else null.
[[nodiscard]] const model::WidgetLayer* firstLayerInChain(
    const model::Widget& w, model::Ref<model::WidgetLayer> model::Widget::*member);

// Resolved (own ?? prototype) BackLayer / FrontLayer; null if none up the chain.
[[nodiscard]] inline const model::WidgetLayer* effectiveBackLayer(const model::Widget& w) {
    return firstLayerInChain(w, &model::Widget::BackLayer);
}
[[nodiscard]] inline const model::WidgetLayer* effectiveFrontLayer(const model::Widget& w) {
    return firstLayerInChain(w, &model::Widget::FrontLayer);
}

// The placement a widget declares, merged down the prototype chain but with no
// sizing resolution applied: what a script reads back through
// GetPlacementPlain, where the editor's INTERNAL-size placeholder would be a
// number the game never reports.
[[nodiscard]] model::WidgetPlacementXY inheritedPlacement(const model::Widget& w);

// The fully-resolved placement: merged down the chain, with sizing applied.
[[nodiscard]] model::WidgetPlacementXY effectivePlacement(const model::Widget& w);

// The first resource in the chain that supplies the sizing children. Legacy
// single references still participate when previewing an older document.
[[nodiscard]] const model::WidgetPlacementXY* sizingChildrenSource(const model::Widget& widget);

// Instance overrides are not part of the resource or a new instance's descriptor.
[[nodiscard]] model::WidgetTextStyle
effectiveTextStyle(const model::Widget& w, const model::WidgetTextStyle* overrides = nullptr);

// The variant a button shows: `index` where the declaring prototype has one,
// else its first. Buttons with several variants are switched from script
// (SetVariant), so the index travels in from the caller rather than being
// assumed to be zero.
[[nodiscard]] const model::WidgetButtonVariant* buttonVariantAt(
    const model::WidgetButton& button, int index);

// How many variants a button effectively has: its own if it declares any, else
// the first prototype down the chain that does -- the same rule every other
// variant lookup here follows.
//
// It matters because in the corpus a button that HAS variants usually declares
// none of them: a checkbox is one prototype with a ticked and an unticked
// variant, referenced by a dozen widgets that carry nothing but a name. Asking
// the widget itself makes every one of them look like it has no variants at
// all, and SetVariant(1) on a checkbox then fails as "out of range".
[[nodiscard]] std::size_t effectiveVariantCount(const model::WidgetButton& button);

// A button's resolved state layer (own ?? prototype, walking the chain) for the
// previewed state, and its highlight overlay.
[[nodiscard]] const model::WidgetLayer* effectiveButtonLayer(const model::WidgetButton& b,
                                                             ButtonStateSel sel,
                                                             int variant = 0);
[[nodiscard]] const model::WidgetLayer* effectiveButtonHighlight(const model::WidgetButton& b,
                                                                 int variant = 0);

// A child surfaced under a widget: from Children (direct) or a sub-object /
// inherited property (non-direct); prototypeChild if sourced from a prototype.
struct EffectiveChild {
    const model::Widget* widget = nullptr;
    bool direct = true;
    bool prototypeChild = false;
};

// Own children + sub-objects, then the same up the prototype chain, sorted by
// resolved Priority (stable, so equal priorities keep declaration order).
[[nodiscard]] std::vector<EffectiveChild> effectiveChildren(const model::Widget& w);

} // namespace aoui::render
