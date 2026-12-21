#include "render/layout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QColor>
#include <QString>
#include "model/widget.h"
#include "model/widget_placement.h"
#include "model/widget_align.h"
#include "render/inherit.h"
#include "model/widget_types.h"
#include "render/container_arrange.h"
#include "model/widget_enums.h"
#include "model/widget_layer.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_layer_animated.h"
#include "model/value_types.h"
#include "model/fwd.h"
#include "model/blend_effect.h"
#include "render/button_state.h"
#include "render/quad_geometry.h"
#include "render/turn.h"
#include "model/xdb_object.h"

namespace aoui::render {

const model::Widget* pickAt(const std::vector<Pick>& picks, float vx, float vy) {
    for (const Pick& p : picks | std::views::reverse) {
        // A widget clipped away by an ancestor is not on screen, so the cursor
        // cannot reach it either -- the rectangle alone would say otherwise.
        if (p.pickable && !p.locked && containsPoint(p.rect, p.clip, vx, vy))
            return p.widget;
    }
    return nullptr;
}

QColor parseLayerColor(const std::string& hex) {
    if (hex.size() != 10 || !(hex.starts_with("0x") || hex.starts_with("0X")))
        return {255, 255, 255, 255};
    bool ok = false;
    const uint v = QString::fromStdString(hex.substr(2)).toUInt(&ok, 16);
    if (!ok)
        return {255, 255, 255, 255};
    // Masked to a byte, so the narrowing to QColor's int channels cannot lose.
    const auto channel = [v](unsigned shift) { return static_cast<int>((v >> shift) & 0xffU); };
    return {channel(16), channel(8), channel(0), channel(24)};
}

void moveAxis(model::WidgetPlacement& p, float d) {
    using A = model::WidgetAlign;
    switch (p.Align.value_or(A::WIDGET_ALIGN_LOW)) {
        case A::WIDGET_ALIGN_HIGH:
            p.HighPos = p.HighPos.value_or(0.0f) - d;
            break;
        case A::WIDGET_ALIGN_BOTH:
            p.Pos = p.Pos.value_or(0.0f) + d;
            p.HighPos = p.HighPos.value_or(0.0f) - d;
            break;
        default: // LOW, LOW_ABS, CENTER
            p.Pos = p.Pos.value_or(0.0f) + d;
            break;
    }
}

void rebaseAxis(model::WidgetPlacement& p, float absPos, float absSize, float newStart,
                float newEnd, PixelScale scale) {
    using A = model::WidgetAlign;
    switch (p.Align.value_or(A::WIDGET_ALIGN_LOW)) {
        case A::WIDGET_ALIGN_LOW:     p.Pos = absPos - newStart; break;
        case A::WIDGET_ALIGN_LOW_ABS: p.Pos = absPos * scale.pixelsPerUnit; break;
        case A::WIDGET_ALIGN_HIGH:    p.HighPos = newEnd - absPos - absSize; break;
        case A::WIDGET_ALIGN_CENTER:
            // calcAxis: pos = (start+end)/2 - Size/2 + Pos, with Size read as
            // value_or(0) — mirror that exactly.
            p.Pos = absPos - ((newStart + newEnd) * 0.5f - p.Size.value_or(0.0f) * 0.5f);
            break;
        case A::WIDGET_ALIGN_BOTH:
            p.Pos = absPos - newStart;
            p.HighPos = newEnd - (absPos + absSize);
            break;
    }
}

void smartAxis(model::WidgetPlacement& p, float absPos, float absSize, float start, float end,
               PixelScale scale) {
    using A = model::WidgetAlign;
    const A align = p.Align.value_or(A::WIDGET_ALIGN_LOW);
    // A LOW_ABS size is pixels, like its position; every other alignment's is
    // virtual units.
    p.Size = align == A::WIDGET_ALIGN_LOW_ABS ? absSize * scale.pixelsPerUnit : absSize;
    // the positional field(s) the alignment reads
    rebaseAxis(p, absPos, absSize, start, end, scale);
    // ...and the one it does not, filled so a switch of alignment in the editor
    // lands where the widget is. For LOW_ABS that is HighPos, which nothing
    // reads under it -- the card's real units are for «местоположений и
    // размеров», Pos and Size -- so it stays what it is for LOW: virtual units
    // from the parent's high edge.
    switch (align) {
        case A::WIDGET_ALIGN_LOW:
        case A::WIDGET_ALIGN_CENTER:
        case A::WIDGET_ALIGN_LOW_ABS: p.HighPos = end - (absPos + absSize); break;
        case A::WIDGET_ALIGN_HIGH:    p.Pos = absPos - start;               break;
        case A::WIDGET_ALIGN_BOTH:    break; // reads both; rebaseAxis stamped both
    }
}

model::WidgetPlacementXY smartPlacement(model::WidgetPlacementXY declared, const Rect& box,
                                        const Rect& parent, PixelScale scale) {
    smartAxis(declared.X, box.x, box.w, parent.x, parent.x + parent.w, scale);
    smartAxis(declared.Y, box.y, box.h, parent.y, parent.y + parent.h, scale);
    return declared;
}

const Pick* pickReparentTarget(std::span<const Pick> picks, float vx, float vy,
                               const std::unordered_set<const model::Widget*>& exclude) {
    for (const Pick& pk : std::ranges::reverse_view(picks)) {
        if (pk.locked || exclude.contains(pk.widget))
            continue;
        if (vx >= pk.rect.x && vx <= pk.rect.x + pk.rect.w && vy >= pk.rect.y &&
            vy <= pk.rect.y + pk.rect.h)
            return &pk;
    }
    return nullptr;
}

void resizeLowEdge(model::WidgetPlacement& p, float d) {
    using A = model::WidgetAlign;
    const float Pos = p.Pos.value_or(0.0f), Size = p.Size.value_or(0.0f);
    switch (p.Align.value_or(A::WIDGET_ALIGN_LOW)) {
        case A::WIDGET_ALIGN_LOW:
        case A::WIDGET_ALIGN_LOW_ABS: p.Pos = Pos + d; p.Size = Size - d; break;
        case A::WIDGET_ALIGN_HIGH:    p.Size = Size - d;                  break;
        case A::WIDGET_ALIGN_CENTER:  p.Size = Size - d; p.Pos = Pos + d * 0.5f; break;
        case A::WIDGET_ALIGN_BOTH:    p.Pos = Pos + d;                    break;
    }
}

void resizeHighEdge(model::WidgetPlacement& p, float d) {
    using A = model::WidgetAlign;
    const float Pos = p.Pos.value_or(0.0f), HighPos = p.HighPos.value_or(0.0f),
                Size = p.Size.value_or(0.0f);
    switch (p.Align.value_or(A::WIDGET_ALIGN_LOW)) {
        case A::WIDGET_ALIGN_LOW:
        case A::WIDGET_ALIGN_LOW_ABS: p.Size = Size + d;                  break;
        case A::WIDGET_ALIGN_HIGH:    p.HighPos = HighPos - d; p.Size = Size + d; break;
        case A::WIDGET_ALIGN_CENTER:  p.Size = Size + d; p.Pos = Pos + d * 0.5f; break;
        case A::WIDGET_ALIGN_BOTH:    p.HighPos = HighPos - d;            break;
    }
}

AxisResult calcAxis(const model::WidgetPlacement& p, float start, float end, PixelScale scale) {
    using A = model::WidgetAlign;
    const A align = p.Align.value_or(A::WIDGET_ALIGN_LOW);
    const float Pos = p.Pos.value_or(0.0f);
    const float HighPos = p.HighPos.value_or(0.0f);
    const float Size = p.Size.value_or(0.0f);
    AxisResult r;
    switch (align) {
        case A::WIDGET_ALIGN_LOW:
            r = {.pos = start + Pos, .size = Size};
            break;
        case A::WIDGET_ALIGN_HIGH:
            r = {.pos = end - HighPos - Size, .size = Size};
            break;
        case A::WIDGET_ALIGN_BOTH:
            r.pos = start + Pos;
            r.size = detail::limitDynamicSize(p, end - HighPos - r.pos);
            break;
        case A::WIDGET_ALIGN_CENTER:
            r = {.pos = (start + end) * 0.5f - Size * 0.5f + Pos, .size = Size};
            break;
        case A::WIDGET_ALIGN_LOW_ABS:
            // From the screen's edge, not the parent's, and in pixels: one
            // virtual unit is `pixelsPerUnit` of them (PixelScale). Dividing by
            // 1 is exact, so the editor and a run at its starting window lay
            // it out exactly as before.
            r = {.pos = Pos / scale.pixelsPerUnit, .size = Size / scale.pixelsPerUnit};
            break;
    }
    if (r.size < 0) { // avoid negative sizes
        r.pos += r.size;
        r.size = -r.size;
    }
    return r;
}

const model::Widget* containerBorder(const model::Widget& w) {
    for (const model::Widget* step : prototypeChain(w))
        if (const auto* const container = dynamic_cast<const model::WidgetContainer*>(step))
            if (const auto* const border =
                    dynamic_cast<const model::Widget*>(container->border.target))
                return border;
    return nullptr;
}

Rect containerViewport(const model::Widget& container, const Rect& own, PixelScale scale) {
    const model::Widget* const border = containerBorder(container);
    if (border == nullptr)
        return own;
    const model::WidgetPlacementXY pl = effectivePlacement(*border);
    const auto [bx, bw] = calcAxis(pl.X, own.x, own.x + own.w, scale);
    const auto [by, bh] = calcAxis(pl.Y, own.y, own.y + own.h, scale);
    return Rect{.x = bx, .y = by, .w = bw, .h = bh};
}

float elementExtent(const model::Widget& element, const Rect& viewport, GrowthAxis axis,
                    PixelScale scale) {
    const model::WidgetPlacementXY pl = effectivePlacement(element);
    return axis == GrowthAxis::Vertical
               ? calcAxis(pl.Y, viewport.y, viewport.y + viewport.h, scale).size
               : calcAxis(pl.X, viewport.x, viewport.x + viewport.w, scale).size;
}

Rect elementRect(const model::Widget& element, const Rect& viewport,
                 model::WidgetsArrangement arrangement, const ElementSpan& span, float offset,
                 PixelScale scale) {
    const Growth growth = growthOf(arrangement);
    const bool vertical = growth.axis == GrowthAxis::Vertical;
    const float viewportStart = vertical ? viewport.y : viewport.x;
    const float viewportLength = vertical ? viewport.h : viewport.w;
    const float along = growth.direction == GrowthDirection::Forward
                            ? viewportStart + span.start - offset
                            : viewportStart + viewportLength - span.start - span.length + offset;
    const model::WidgetPlacementXY pl = effectivePlacement(element);
    if (vertical) {
        const auto [x, w] = calcAxis(pl.X, viewport.x, viewport.x + viewport.w, scale);
        return Rect{.x = x, .y = along, .w = w, .h = span.length};
    }
    const auto [y, h] = calcAxis(pl.Y, viewport.y, viewport.y + viewport.h, scale);
    return Rect{.x = along, .y = y, .w = span.length, .h = h};
}

bool layerDeclaresTexture(const model::WidgetLayer& layer) {
    if (const auto* s = dynamic_cast<const model::WidgetLayerSimpleTexture*>(&layer))
        return !s->textureItem.empty();
    if (const auto* t = dynamic_cast<const model::WidgetLayerTiledTexture*>(&layer))
        return !t->textureItem.empty();
    if (const auto* a = dynamic_cast<const model::WidgetLayerAnimatedTexture*>(&layer))
        return std::ranges::any_of(a->frames,
                                   [](const model::TextureFrame& f) { return !f.textureItem.empty(); });
    return false; // a plain WidgetLayer carries no texture field at all
}

namespace detail {

void addLayerPtr(const model::WidgetLayer* layer, const Rect& r, Layout& out,
                 const LayerDraw& how) {
    if (layer == nullptr)
        return;
    const std::optional<QColor>& override = how.color;
    const std::optional<const model::UITexture*>& texture = how.texture;
    const std::optional<Rect>& clip = how.clip;
    // A game resource that names neither a texture nor a colour is a slot the
    // running addon fills in (SetBackgroundColor from Lua) -- SampleCommon's
    // EmptyScalingLayer, which the corpus references 176 times. The engine
    // would paint it white until a script says otherwise; the editor shows the
    // state scripts leave behind, and painting 176 widgets white is not it.
    // Addon-local layers are untouched: eighteen of ModernUI's own carry a
    // colour and no texture on purpose. A picture the run put there
    // (SetBackgroundTexture with a spell's or a buff's icon) fills the slot just
    // as a colour does -- this is the slot such icons are most often put in.
    const bool runPutAPicture = texture.has_value() && *texture != nullptr;
    if (layer->isIngame && layer->Color.empty() && !layerDeclaresTexture(*layer) &&
        !override.has_value() && !runPutAPicture)
        return;
    ColoredRect cr{.rect = r,
                   .color = override.value_or(parseLayerColor(layer->Color)),
                   .layer = layer};
    // SetFade / PlayFadeEffect: the run's own opacity, multiplied into what the
    // layer already declares rather than replacing it, so a half-transparent
    // layer inside a half-faded widget ends up a quarter -- as the engine does.
    if (how.fade < 1.0F)
        cr.color.setAlphaF(cr.color.alphaF() * how.fade);
    cr.blend = layer->BlendEffect.value_or(model::BlendEffectType::BLEND_EFFECT_ALPHABLND);
    cr.tone = layer->Grayed.value_or(false) ? Tone::Grayed : Tone::AsDrawn;
    cr.textureOverride = texture;
    // Only a simple texture turns; a turn that is no angle at all (NaN, an
    // infinity) leaves it upright rather than producing no geometry. A subtree
    // turn carries the same layers and no others. Asked only of a layer a run
    // turns at all: the editor lays every layer out, and turns none.
    const bool turns = (how.rotation != 0.0F || how.carried.has_value()) &&
                       dynamic_cast<const model::WidgetLayerSimpleTexture*>(layer) != nullptr;
    if (turns && how.rotation != 0.0F && std::isfinite(how.rotation))
        cr.rotation = how.rotation;
    if (turns)
        cr.carried = how.carried;
    // A quad cut entirely away by an ancestor is not drawn at all rather than
    // drawn empty: the renderers would have to special-case a zero-size rect.
    // A turned one is tested by the box around where it now reaches -- the
    // quad the renderers will draw, from the one function they draw it with.
    const Rect reach = cr.rotation == 0.0F && !cr.carried.has_value()
                           ? r
                           : boundsOf(turnedQuad(r, r, cr.rotation, cr.carried));
    if (clip.has_value() && isEmptyRect(intersect(*clip, reach)))
        return;
    cr.clip = clip;
    out.draws.addFill(cr);
}

void addButtonState(const model::WidgetButton& button, const Rect& r, Layout& out,
                    ButtonStateSel sel, int variant, const LayerDraw& how) {
    Rect lr = r;
    if (const model::WidgetButtonVariant* const var = buttonVariantAt(button, variant);
        var != nullptr &&
        (sel == ButtonStateSel::Pushed || sel == ButtonStateSel::PushedHighlighted)) {
        lr.x += var->PushedOffset.x.value_or(0.0f);
        lr.y += var->PushedOffset.y.value_or(0.0f);
    }
    addLayerPtr(effectiveButtonLayer(button, sel, variant), lr, out, how);
    if (sel == ButtonStateSel::Highlighted || sel == ButtonStateSel::PushedHighlighted)
        addLayerPtr(effectiveButtonHighlight(button, variant), lr, out, how);
}

} // namespace detail

ButtonStateSel buttonVisualState(const model::Widget& w, const Rect& r,
                                 const LayoutOptions& opt) {
    if (!effectiveFlag(w, &model::Widget::Enabled, WhenUnset::On))
        return ButtonStateSel::Disabled;
    if (opt.hoverValid && opt.hoverX > r.x && opt.hoverX < r.x + r.w && opt.hoverY > r.y &&
        opt.hoverY < r.y + r.h)
        return opt.hoverPressed ? ButtonStateSel::PushedHighlighted : ButtonStateSel::Highlighted;
    return opt.buttonState;
}

namespace detail {

void layoutInto(const model::Widget& w, const Rect& parent, Layout& out, const LayoutOptions& opt,
                SubtreeDraw drawn, Lock inheritedLock, std::optional<Rect> clip,
                std::optional<Affine2> carried) {
    // Resolve placement through the prototype chain (+ sizing), then lay it out.
    auto pl = effectivePlacement(w);
    const auto [rx, rw] = calcAxis(pl.X, parent.x, parent.x + parent.w, opt.pixelScale);
    if (pl.Y.Sizing == model::WidgetSizing::WIDGET_SIZING_INTERNAL && opt.run.intrinsicHeight)
        if (const auto height = opt.run.intrinsicHeight(w, rw))
            pl.Y.Size = detail::limitDynamicSize(pl.Y, *height);
    const auto [ry, rh] = calcAxis(pl.Y, parent.y, parent.y + parent.h, opt.pixelScale);
    layoutNode(w, Rect{.x = rx, .y = ry, .w = rw, .h = rh}, parent, out, opt, drawn,
               inheritedLock, clip, carried);
}

std::optional<Rect> clipForChildren(const model::Widget& w, const Rect& r,
                                    const std::optional<Rect>& inherited,
                                    const LayoutOptions& opt) {
    if (opt.clipPolicy == LayoutOptions::ClipPolicy::Ignore)
        return inherited;
    const WhenUnset declaredDefault = opt.clipPolicy == LayoutOptions::ClipPolicy::Documented
                                          ? WhenUnset::On
                                          : WhenUnset::Off;
    if (!effectiveFlag(w, &model::Widget::clipContent, declaredDefault))
        return inherited;
    return inherited.has_value() ? std::optional{intersect(*inherited, r)} : std::optional{r};
}

void layoutNode(const model::Widget& w, const Rect& calculated, const Rect& parent, Layout& out,
                const LayoutOptions& opt, SubtreeDraw drawn, Lock inheritedLock,
                std::optional<Rect> clip, std::optional<Affine2> carried) {
    if (opt.editorHidden != nullptr && opt.editorHidden->contains(&w))
        return; // the tree's eye toggle hides the whole subtree
    const auto positioned = opt.run.position ? opt.run.position(w, calculated)
                                             : std::optional{calculated};
    if (!positioned)
        return;
    const Rect& r = *positioned;
    const bool locked = inheritedLock == Lock::Locked ||
                        (opt.editorLocked != nullptr && opt.editorLocked->contains(&w));
    const model::XdbObject* selected = opt.selected;
    const model::Widget* isolate = opt.isolate;

    // The window this widget's content is cut to: what its ancestors impose,
    // narrowed by its own rectangle when it declares that it clips.
    const std::optional<Rect> childClip = clipForChildren(w, r, clip, opt);

    // How a run has turned this widget (render/turn.h). Its own textures turn
    // in place (Rotate, PlayRotationEffect): `angle`, the path those layers
    // have always taken. A turn of its SUBTREE (RotateWithChildren,
    // PlayRotationWithChildrenEffect) carries this widget's layers and every
    // descendant's round the remembered point, or its centre -- composed under
    // whatever an ancestor's subtree turn already carries. Worked out whether
    // or not this widget draws: its children are laid out either way.
    const Turn turn = opt.run.turn ? opt.run.turn(w) : Turn{};
    const float angle = turn.reach == TurnReach::Widget ? turn.radians : 0.0F;
    std::optional<Affine2> carriedHere = carried;
    if (turn.reach == TurnReach::Subtree && turn.radians != 0.0F && std::isfinite(turn.radians)) {
        // A remembered pivot is a point of the screen, in real pixels (Turn).
        // A pivot that is no point (a box whose arithmetic overflowed) makes no
        // turn, as an angle that is no angle does not.
        const float ppu = opt.pixelScale.pixelsPerUnit;
        const Point pivot = turn.screenPivot.has_value()
                                ? Point{.x = turn.screenPivot->x / ppu,
                                        .y = turn.screenPivot->y / ppu}
                                : centreOf(r);
        if (const Affine2 mine = turnAbout(pivot, turn.radians); isFinite(mine))
            carriedHere = carried.has_value() ? compose(*carried, mine) : mine;
    }

    // Two independent gates, and a widget has to pass both to be drawn.
    //
    // The editor's: in isolate mode only the isolated widget and its descendants
    // are visible; everything outside that subtree still positions its children
    // but draws nothing and can't be picked.
    //
    // The game's: Visible=false, honoured only when the caller asks for it (see
    // VisibilityPolicy). A hidden widget goes quiet exactly the same way -- no
    // outline, no pick, no layer, no text -- and hands `visible` down, so its
    // whole subtree goes with it while everyone keeps their rectangle. The flag
    // is read through the prototype chain, because in the corpus it is as often
    // on the prototype as on the widget.
    //
    // NB `editorHidden` above is a THIRD thing and stays separate: that one
    // returns, dropping the subtree out of the layout entirely (no rectangles,
    // nothing to pick), which is what "I don't want to see this at all" means.
    const bool shown =
        opt.visibilityPolicy == LayoutOptions::VisibilityPolicy::Ignore ||
        (opt.run.shownHere ? opt.run.shownHere(w)
                           : effectiveFlag(w, &model::Widget::Visible, WhenUnset::On));
    const bool visible = (drawn == SubtreeDraw::Allowed || &w == isolate) && shown;
    if (visible) {
        out.outlines.push_back(r);
        // Input passes through TransparentInput / PickChildrenOnly widgets to
        // whatever is behind, so they never capture a hover / click themselves.
        const bool pickable = !effectiveFlag(w, &model::Widget::TransparentInput, WhenUnset::Off) &&
                              !effectiveFlag(w, &model::Widget::PickChildrenOnly, WhenUnset::Off);
        out.picks.push_back(
            {.rect = r, .widget = &w, .pickable = pickable, .locked = locked, .clip = clip});
        if (static_cast<const model::XdbObject*>(&w) == selected) {
            out.selected = r;
            out.selectedParent = parent; // the rect the caller laid this widget into
        }
        // What a run has faded this widget to. Not inherited by the children:
        // the docs say the engine does not propagate it either, and MSBT fades
        // a scrolling line and its icon with two separate calls.
        const float fade = effectiveFade(w);

        // Every widget draws its generic BackLayer (beneath) and FrontLayer
        // (above). A button additionally draws its resolved state layer + hover
        // highlight in between: every button under the cursor previews its live
        // (hover/pushed) state, the rest the globally-selected one. The game
        // draws a button's BackLayer/FrontLayer around its state -- e.g. an
        // AceGUI tab whose whole body is its BackLayer with empty state variants;
        // the original editor skipped these for buttons, leaving such tabs blank.
        const RunHooks& run = opt.run;
        // Rotate / PlayRotationEffect turn the two generic layers' textures
        // about the widget's centre. A turned texture reaches past its widget's
        // corners, and the card says the widget cuts it off unless it says
        // clipContent = false ("для предотвращения обрезания текстур виджет
        // должен иметь флаг clipContent = false") -- the documented default,
        // honoured for this case under any policy that clips at all: it is the
        // widget's OWN texture, not the children ClipPolicy is careful about.
        // A layer a subtree turn carries is cut the same way -- «у базового
        // вращающегося виджета (да и у дочерних) надо сбрасывать clipContent».
        std::optional<Rect> layerClip = clip;
        if ((angle != 0.0F || carriedHere.has_value()) &&
            opt.clipPolicy != LayoutOptions::ClipPolicy::Ignore &&
            effectiveFlag(w, &model::Widget::clipContent, WhenUnset::On))
            layerClip = clip.has_value() ? intersect(*clip, r) : r;
        addLayerPtr(effectiveBackLayer(w), r, out,
                    {.color = run.backgroundColor ? run.backgroundColor(w) : std::nullopt,
                     .fade = fade,
                     .texture = run.backgroundTexture ? run.backgroundTexture(w) : std::nullopt,
                     .clip = layerClip,
                     .rotation = angle,
                     .carried = carriedHere});
        if (const auto* button = dynamic_cast<const model::WidgetButton*>(&w))
            addButtonState(
                *button, r, out, buttonVisualState(w, r, opt),
                run.buttonVariant ? run.buttonVariant(w) : 0,
                {.fade = fade, .clip = layerClip, .rotation = angle, .carried = carriedHere});
        // The text sits on what is beneath it -- a caption on its button's
        // state, a line on its panel -- and under the FrontLayer. An edit box
        // joins the text widgets: what it shows is whatever a run typed into
        // it, so without a run it still draws nothing.
        const bool textView = dynamic_cast<const model::WidgetTextView*>(&w) != nullptr;
        if (textView || dynamic_cast<const model::WidgetTextContainer*>(&w) != nullptr ||
            dynamic_cast<const model::WidgetButton*>(&w) != nullptr ||
            dynamic_cast<const model::WidgetEditBase*>(&w) != nullptr)
            out.draws.addText({.rect = r,
                               .widget = &w,
                               .fade = fade,
                               .scale = textView && run.textScale ? run.textScale(w) : 1.0F,
                               .clip = clip});
        addLayerPtr(effectiveFrontLayer(w), r, out,
                    {.color = run.foregroundColor ? run.foregroundColor(w) : std::nullopt,
                     .fade = fade,
                     .texture = run.foregroundTexture ? run.foregroundTexture(w) : std::nullopt,
                     .clip = layerClip,
                     .rotation = angle,
                     .carried = carriedHere});
    }

    // A running container owns where its elements sit. Everything else under it
    // -- the border, the scrollbar, plain XDB children -- still lays itself out
    // from its own placement, so a container the editor merely shows is
    // untouched by any of this.
    std::vector<std::pair<const model::Widget*, Rect>> arranged;
    Rect window = r;
    if (opt.run.containerState && dynamic_cast<const model::WidgetContainer*>(&w) != nullptr) {
        const RunHooks::ContainerState state = opt.run.containerState(w);
        if (!state.elements.empty()) {
            window = containerViewport(w, r, opt.pixelScale);
            const model::WidgetsArrangement how = effectiveArrangement(w);
            const Growth growth = growthOf(how);
            std::vector<float> extents;
            extents.reserve(state.elements.size());
            for (const model::Widget* element : state.elements)
                extents.push_back(element == nullptr ? 0.0F
                                                     : elementExtent(*element, window, growth.axis,
                                                                     opt.pixelScale));
            const ContainerFlow flow =
                containerFlow(extents, growth.axis == GrowthAxis::Vertical ? window.h : window.w,
                              effectiveElementsInterval(w), fixedExtent(w));
            const float offset = flow.clamp(state.offset);
            arranged.reserve(state.elements.size());
            // ContainerFlow::spans is parallel to the element list by contract,
            // so zip is the pairing the two indices used to stand for.
            for (const auto [element, span] : std::views::zip(state.elements, flow.spans))
                if (element != nullptr)
                    arranged.emplace_back(
                        element, elementRect(*element, window, how, span, offset, opt.pixelScale));
        }
    }

    // Recurse into the resolved children (own + sub-objects + inherited), in
    // Priority order.
    const SubtreeDraw childDrawn = visible ? SubtreeDraw::Allowed : SubtreeDraw::Suppressed;
    const Lock childLock = locked ? Lock::Locked : Lock::Free;
    for (const EffectiveChild& child : effectiveChildren(w)) {
        // Few elements, so a linear scan beats keeping a second index around.
        const auto placed = std::ranges::find(arranged, child.widget,
                                              [](const auto& entry) { return entry.first; });
        if (placed != arranged.end())
            layoutNode(*child.widget, placed->second, window, out, opt, childDrawn, childLock,
                       childClip, carriedHere);
        else
            layoutInto(*child.widget, r, out, opt, childDrawn, childLock, childClip, carriedHere);
    }
}

} // namespace detail

Layout layoutWidget(const model::Widget& root, float virtualWidth, float virtualHeight,
                    const LayoutOptions& opt) {
    Layout out;
    out.virtualWidth = virtualWidth;
    out.virtualHeight = virtualHeight;
    detail::layoutInto(root, Rect{.x = 0, .y = 0, .w = virtualWidth, .h = virtualHeight}, out,
                       opt,
                       opt.isolate == nullptr ? detail::SubtreeDraw::Allowed
                                              : detail::SubtreeDraw::Suppressed);
    return out;
}

std::optional<Rect> textQuad(const TextItem& text) {
    // NaN fails the first test; an infinite factor builds no rectangle.
    if (!(text.scale > 0.0F) || !std::isfinite(text.scale))
        return std::nullopt;
    const Rect& r = text.rect;
    const float w = r.w * text.scale;
    const float h = r.h * text.scale;
    return Rect{.x = r.x + (r.w - w) / 2.0F, .y = r.y + (r.h - h) / 2.0F, .w = w, .h = h};
}

Rect contentBounds(const Layout& lay, float fallbackW, float fallbackH) {
    const Rect canvas{.x = 0, .y = 0, .w = fallbackW, .h = fallbackH};
    if (lay.outlines.empty())
        return canvas;
    const std::size_t start = lay.outlines.size() > 1 ? 1 : 0;
    float x0 = std::numeric_limits<float>::max(), y0 = x0, x1 = -x0, y1 = -x0;
    for (const Rect& r : std::span{lay.outlines}.subspan(start)) {
        x0 = std::min(x0, r.x);
        y0 = std::min(y0, r.y);
        x1 = std::max(x1, r.x + r.w);
        y1 = std::max(y1, r.y + r.h);
    }
    if (x1 <= x0 || y1 <= y0)
        return canvas;
    return Rect{.x = x0, .y = y0, .w = x1 - x0, .h = y1 - y0};
}

Rect fitFrame(const Layout& lay, float screenW, float screenH, FitFrame which) {
    switch (which) {
    case FitFrame::Content:
        return contentBounds(lay, screenW, screenH);
    case FitFrame::WholeScreen:
        break;
    }
    return Rect{.x = 0, .y = 0, .w = screenW, .h = screenH};
}

} // namespace aoui::render
