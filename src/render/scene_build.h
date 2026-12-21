#pragma once

#include <algorithm>

#include <QSize>

#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "render/draw_common.h"
#include "render/layout.h"
#include "render/text.h"

// Scene-level pieces both renderers assemble identically. RenderView and
// OffscreenRenderer keep their own frame loops — the window one weaves in
// hover, X-Ray, editor overlays and caches that a capture must not have — but
// what a textured layer's destination IS, and which resolver a text widget
// gets, must never disagree between the canvas and a capture of it. Both used
// to be verbatim copies; the copies had already begun to drift textually.
namespace aoui::render {

struct TexturedDest {
    Rect dst{};
    float u0 = 0.0F, v0 = 0.0F, u1 = 1.0F, v1 = 1.0F;
};

// Destination rectangle + UV window of a textured (non-tiled) layer.
// The default (Scaling != true) is NOT to stretch: the game draws a
// simple-texture layer at its native pixel size, top-left aligned, clamped
// to — and cropping the texture to — the widget bounds (MonoControl.DrawLayer's
// Math.Min path). Only Scaling == true stretches the whole texture across the
// widget. Animated frames carry their own native destination (lt.nativeDest).
[[nodiscard]] inline TexturedDest textureDestAndUv(const Rect& widgetRect, const LayerTexture& lt,
                                                   const model::WidgetLayer* layer, QSize texPx) {
    TexturedDest out{.dst = widgetRect, .u0 = lt.u0, .v0 = lt.v0, .u1 = lt.u1, .v1 = lt.v1};
    if (lt.nativeDest) {
        out.dst = {.x = widgetRect.x + lt.dstOffX,
                   .y = widgetRect.y + lt.dstOffY,
                   .w = lt.dstW,
                   .h = lt.dstH};
    } else if (const auto* simple = dynamic_cast<const model::WidgetLayerSimpleTexture*>(layer);
               simple != nullptr && !simple->Scaling.value_or(false)) {
        const auto tw = static_cast<float>(texPx.width());
        const auto th = static_cast<float>(texPx.height());
        const float dw = std::min(tw, widgetRect.w);
        const float dh = std::min(th, widgetRect.h);
        out.dst = {.x = widgetRect.x, .y = widgetRect.y, .w = dw, .h = dh};
        out.u0 = 0.0F;
        out.v0 = 0.0F;
        out.u1 = tw > 0.0F ? dw / tw : 1.0F;
        out.v1 = th > 0.0F ? dh / th : 1.0F;
    }
    return out;
}

// The one dispatch from a text-bearing widget to its resolver. `opt` feeds the
// button-state highlight; the offscreen capture passes {} (no live cursor).
[[nodiscard]] inline ResolvedText resolveTextFor(const model::Widget& widget,
                                                 const TextContext& context, const Rect& rect,
                                                 const LayoutOptions& opt) {
    if (const auto* tv = dynamic_cast<const model::WidgetTextView*>(&widget))
        return resolveText(*tv, context,
                           opt.run.styleOverride ? opt.run.styleOverride(widget) : nullptr);
    if (const auto* c = dynamic_cast<const model::WidgetTextContainer*>(&widget))
        return resolveContainerText(*c, context);
    if (const auto* btn = dynamic_cast<const model::WidgetButton*>(&widget))
        return resolveButtonText(*btn, context, buttonVisualState(widget, rect, opt),
                                 opt.run.buttonVariant ? opt.run.buttonVariant(widget) : 0,
                                 opt.run.styleOverride ? opt.run.styleOverride(widget) : nullptr);
    if (const auto* edit = dynamic_cast<const model::WidgetEditBase*>(&widget))
        return resolveEditText(*edit, context);
    return {};
}

} // namespace aoui::render
