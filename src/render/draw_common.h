#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QColor>
#include <QFile>
#include <QImage>
#include <QString>
#include <rhi/qrhi.h>

#include "model/textures.h"
#include "model/widget_layer_animated.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "render/draw_pipes.h"
#include "render/layout.h"
#include "render/quad_geometry.h"
#include "render/texture_image.h"

// The QRhi drawing vocabulary RenderView (the interactive canvas) and
// OffscreenRenderer (headless captures / pixel tests) share: vertex packing,
// pipeline construction, layer -> texture resolution and texture decode.
// Keeping both renderers on these helpers is what makes an
// offscreen capture match the window pixel-for-pixel.
namespace aoui::render {

constexpr int kFloatsPerVertex = 9; // pos2 + uv2 + color4 + gray1
// Tiled vertex also carries the nine-slice params: + texSize2 + tgtSize2 +
// padding4 + mode2, then gray1. (Passed as attributes -- a fragment-stage
// uniform buffer is not delivered correctly by the QRhi GL backend.)
constexpr int kTiledFloatsPerVertex = 19;

// How much of a quad's colour the shaders drain to grey: all of it for a
// Grayed layer, none otherwise. A per-vertex attribute for the same reason the
// nine-slice params are one, and so a grayed quad still merges into the run of
// its neighbours instead of forcing a pipeline or uniform change.
[[nodiscard]] constexpr float grayOf(Tone tone) {
    return tone == Tone::Grayed ? 1.0F : 0.0F;
}

[[nodiscard]] inline QShader loadShader(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

inline void pushVertex(std::vector<float>& v, float x, float y, float u, float w, const QColor& c,
                       Tone tone = Tone::AsDrawn) {
    v.insert(v.end(),
             {x, y, u, w, static_cast<float>(c.redF()), static_cast<float>(c.greenF()),
              static_cast<float>(c.blueF()), static_cast<float>(c.alphaF()), grayOf(tone)});
}

// A quad as two triangles. The uv sub-rect [u0,v0]..[u1,v1] is sampled for
// textured quads (full [0,1] for a whole texture, a sub-region for a sprite);
// color-only fills ignore uv, so they pass the default zero rect.
inline void appendQuad(std::vector<float>& v, float x, float y, float w, float h, const QColor& c,
                       float u0 = 0.0f, float v0 = 0.0f, float u1 = 0.0f, float v1 = 0.0f,
                       Tone tone = Tone::AsDrawn) {
    pushVertex(v, x, y, u0, v0, c, tone);
    pushVertex(v, x + w, y, u1, v0, c, tone);
    pushVertex(v, x, y + h, u0, v1, c, tone);
    pushVertex(v, x + w, y, u1, v0, c, tone);
    pushVertex(v, x + w, y + h, u1, v1, c, tone);
    pushVertex(v, x, y + h, u0, v1, c, tone);
}

// The same quad, cut to `clip`. The geometry is trimmed on the CPU and the uv
// rect trimmed with it, in the same proportion, so the visible part still
// samples the pixels it would have.
//
// Cutting here rather than with a scissor rectangle is deliberate: both
// renderers merge adjacent quads of one pipeline into one draw call
// (render/draw_runs.h), and a scissor is a property of a draw call --
// honouring it would mean splitting those runs per clip window in both of
// them. A quad is four numbers; a run can be most of the frame.
inline void appendQuadClipped(std::vector<float>& v, const Rect& r, const std::optional<Rect>& clip,
                              const QColor& c, float u0 = 0.0f, float v0 = 0.0f, float u1 = 0.0f,
                              float v1 = 0.0f, Tone tone = Tone::AsDrawn) {
    if (!clip.has_value()) {
        appendQuad(v, r.x, r.y, r.w, r.h, c, u0, v0, u1, v1, tone);
        return;
    }
    const Rect cut = intersect(r, *clip);
    if (isEmptyRect(cut))
        return;
    // Where the cut edges sit inside the original, 0..1 along each axis.
    const float fx0 = r.w > 0.0f ? (cut.x - r.x) / r.w : 0.0f;
    const float fx1 = r.w > 0.0f ? (cut.x + cut.w - r.x) / r.w : 1.0f;
    const float fy0 = r.h > 0.0f ? (cut.y - r.y) / r.h : 0.0f;
    const float fy1 = r.h > 0.0f ? (cut.y + cut.h - r.y) / r.h : 1.0f;
    appendQuad(v, cut.x, cut.y, cut.w, cut.h, c, u0 + (u1 - u0) * fx0, v0 + (v1 - v0) * fy0,
               u0 + (u1 - u0) * fx1, v0 + (v1 - v0) * fy1, tone);
}

// The same quad turned and carried as turnedQuad says (render/quad_geometry.h),
// and cut to `clip`. The cut polygon is fanned into triangles in the one vertex
// format, so a turned layer merges into its pipeline's run like any other quad.
inline void appendTurnedQuad(std::vector<float>& v, const Rect& r, const Rect& pivotBox,
                             float radians, const std::optional<Affine2>& carried,
                             const std::optional<Rect>& clip, const QColor& c, float u0 = 0.0F,
                             float v0 = 0.0F, float u1 = 0.0F, float v1 = 0.0F,
                             Tone tone = Tone::AsDrawn) {
    const std::array<TexPoint, 4> turned =
        turnedQuad(r, pivotBox, radians, carried, u0, v0, u1, v1);
    const std::vector<TexPoint> polygon =
        clip.has_value() ? clippedPolygon(turned, *clip)
                         : std::vector<TexPoint>(turned.begin(), turned.end());
    if (polygon.size() < 3)
        return;
    const TexPoint& hub = polygon.front();
    for (const auto& [b, e] : polygon | std::views::drop(1) | std::views::adjacent<2>) {
        pushVertex(v, hub.x, hub.y, hub.u, hub.v, c, tone);
        pushVertex(v, b.x, b.y, b.u, b.v, c, tone);
        pushVertex(v, e.x, e.y, e.u, e.v, c, tone);
    }
}

inline void appendOutline(std::vector<float>& v, const Rect& r, float t, const QColor& c) {
    appendQuad(v, r.x, r.y, r.w, t, c);
    appendQuad(v, r.x, r.y + r.h - t, r.w, t, c);
    appendQuad(v, r.x, r.y, t, r.h, c);
    appendQuad(v, r.x + r.w - t, r.y, t, r.h, c);
}

// A tiled (nine-slice) quad: pos/uv/color + per-quad params (texture size,
// target size = the rect, padding, mode), repeated on every vertex.
inline void appendTiledQuad(std::vector<float>& v, const Rect& r, const QColor& c, float texW,
                            float texH, float padL, float padT, float padR, float padB, float modeX,
                            float modeY, Tone tone = Tone::AsDrawn) {
    const auto cr = static_cast<float>(c.redF()), cg = static_cast<float>(c.greenF()),
               cb = static_cast<float>(c.blueF()), ca = static_cast<float>(c.alphaF());
    const float gray = grayOf(tone);
    const auto push = [&](float x, float y, float u, float w) {
        v.insert(v.end(), {x, y, u, w, cr, cg, cb, ca, texW, texH, r.w, r.h, padL, padT, padR, padB,
                           modeX, modeY, gray});
    };
    push(r.x, r.y, 0, 0);
    push(r.x + r.w, r.y, 1, 0);
    push(r.x, r.y + r.h, 0, 1);
    push(r.x + r.w, r.y, 1, 0);
    push(r.x + r.w, r.y + r.h, 1, 1);
    push(r.x, r.y + r.h, 0, 1);
}

// A nine-slice cut to `clip`. The trick is that `tgtSize` stays the FULL
// rectangle: the tiled shader computes its corners and its repeat from that
// size (processAxis reads vTgtSize), so trimming it would move the corners and
// re-scale the middle. Only the geometry and the uv fraction shrink, and the
// fragment shader then samples the same nine-slice it always would.
inline void appendTiledQuadClipped(std::vector<float>& v, const Rect& r,
                                   const std::optional<Rect>& clip, const QColor& c, float texW,
                                   float texH, float padL, float padT, float padR, float padB,
                                   float modeX, float modeY, Tone tone = Tone::AsDrawn) {
    const Rect cut = clip.has_value() ? intersect(r, *clip) : r;
    if (isEmptyRect(cut))
        return;
    const auto cr = static_cast<float>(c.redF()), cg = static_cast<float>(c.greenF()),
               cb = static_cast<float>(c.blueF()), ca = static_cast<float>(c.alphaF());
    const float gray = grayOf(tone);
    const float fx0 = r.w > 0.0f ? (cut.x - r.x) / r.w : 0.0f;
    const float fx1 = r.w > 0.0f ? (cut.x + cut.w - r.x) / r.w : 1.0f;
    const float fy0 = r.h > 0.0f ? (cut.y - r.y) / r.h : 0.0f;
    const float fy1 = r.h > 0.0f ? (cut.y + cut.h - r.y) / r.h : 1.0f;
    const auto push = [&](float x, float y, float u, float w) {
        v.insert(v.end(), {x, y, u, w, cr, cg, cb, ca, texW, texH, r.w, r.h, padL, padT, padR, padB,
                           modeX, modeY, gray});
    };
    push(cut.x, cut.y, fx0, fy0);
    push(cut.x + cut.w, cut.y, fx1, fy0);
    push(cut.x, cut.y + cut.h, fx0, fy1);
    push(cut.x + cut.w, cut.y, fx1, fy0);
    push(cut.x + cut.w, cut.y + cut.h, fx1, fy1);
    push(cut.x, cut.y + cut.h, fx0, fy1);
}

// The texture a layer samples plus its UV sub-rect (full 0..1 unless an
// animated frame restricts it to a sprite region). Textureless layers leave
// .tex null and fall back to a colored quad.
struct LayerTexture {
    const model::UITexture* tex = nullptr;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    // Animated frames draw at their native sub-frame size, offset by the frame's
    // centre correction, rather than stretching to fill the widget (mirrors
    // MonoControl.DrawLayer's animated path). When set, the renderer uses this
    // destination (relative to the widget's top-left) verbatim.
    bool nativeDest = false;
    float dstOffX = 0.0f, dstOffY = 0.0f, dstW = 0.0f, dstH = 0.0f;
};

[[nodiscard]] inline LayerTexture layerTexture(const model::WidgetLayer* layer,
                                               qint64 elapsedMs) {
    LayerTexture out;
    if (auto* s = dynamic_cast<const model::WidgetLayerSimpleTexture*>(layer)) {
        out.tex = itemTexture(dynamic_cast<const model::UITextureItem*>(s->textureItem.target));
    } else if (auto* t = dynamic_cast<const model::WidgetLayerTiledTexture*>(layer)) {
        out.tex = itemTexture(dynamic_cast<const model::UITextureItem*>(t->textureItem.target));
    } else if (auto* a = dynamic_cast<const model::WidgetLayerAnimatedTexture*>(layer)) {
        if (a->frames.empty())
            return out;
        std::size_t idx = 0;
        if (a->frames.size() > 1 && a->delayMs > 0)
            idx = static_cast<std::size_t>(elapsedMs / a->delayMs) % a->frames.size();
        // idx is either 0 on a non-empty list (checked above) or a remainder of
        // its size -- the modulo IS the bound, and the subspan says so.
        const model::TextureFrame& fr = std::span{a->frames}.subspan(idx).front();
        out.tex = itemTexture(dynamic_cast<const model::UITextureItem*>(fr.textureItem.target));
        if (out.tex != nullptr && !fr.rects.empty()) {
            const auto& rc = fr.rects.front();
            const float tw = static_cast<float>(out.tex->width.value_or(0));
            const float th = static_cast<float>(out.tex->height.value_or(0));
            if (tw > 0.0f && th > 0.0f && rc.sizeX > 0 && rc.sizeY > 0) {
                out.u0 = static_cast<float>(rc.offsetX) / tw;
                out.v0 = static_cast<float>(rc.offsetY) / th;
                out.u1 = static_cast<float>(rc.offsetX + rc.sizeX) / tw;
                out.v1 = static_cast<float>(rc.offsetY + rc.sizeY) / th;
                out.nativeDest = true;
                out.dstOffX = -rc.centerOffsetX;
                out.dstOffY = -rc.centerOffsetY;
                out.dstW = static_cast<float>(rc.sizeX);
                out.dstH = static_cast<float>(rc.sizeY);
            }
        }
    }
    return out;
}

// The blend state for one BlendMode (render/draw_pipes.h says what each means).
[[nodiscard]] inline QRhiGraphicsPipeline::TargetBlend makeBlend(BlendMode mode) {
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    switch (mode) {
    case BlendMode::Additive:
        blend.srcColor = QRhiGraphicsPipeline::One;
        blend.dstColor = QRhiGraphicsPipeline::One;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::One;
        break;
    case BlendMode::Multiply:
        blend.srcColor = QRhiGraphicsPipeline::DstColor;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        break;
    case BlendMode::Replace:
        blend.srcColor = QRhiGraphicsPipeline::One;
        blend.dstColor = QRhiGraphicsPipeline::Zero;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::Zero;
        break;
    case BlendMode::Over:
        blend.srcColor = QRhiGraphicsPipeline::One;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        break;
    }
    return blend;
}

[[nodiscard]] inline QRhiGraphicsPipeline*
makePipeline(QRhi* rhi, const QShader& vert, const QShader& frag,
             QRhiShaderResourceBindings* srb, QRhiRenderPassDescriptor* rp, int sampleCount,
             BlendMode mode = BlendMode::Over) {
    auto* p = rhi->newGraphicsPipeline();
    p->setSampleCount(sampleCount); // must match the render target's MSAA count
    p->setTargetBlends({makeBlend(mode)});
    p->setShaderStages({{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{kFloatsPerVertex * sizeof(float)}});
    layout.setAttributes({
        {0, 0, QRhiVertexInputAttribute::Float2, 0},
        {0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)},
        {0, 2, QRhiVertexInputAttribute::Float4, 4 * sizeof(float)},
        {0, 3, QRhiVertexInputAttribute::Float, 8 * sizeof(float)},
    });
    p->setVertexInputLayout(layout);
    p->setShaderResourceBindings(srb);
    p->setRenderPassDescriptor(rp);
    if (!p->create())
        qWarning("aoui: graphics pipeline create failed (backend %s, samples %d, blend %d)",
                 rhi->backendName(), sampleCount, static_cast<int>(std::to_underlying(mode)));
    return p;
}

// The nine-slice pipeline: a wider vertex carrying the tiled params as
// attributes, its own shaders, and the same (ubuf + sampler) binding layout as
// the tex pipeline -- so it reuses the per-texture SRBs.
[[nodiscard]] inline QRhiGraphicsPipeline*
makeTiledPipeline(QRhi* rhi, QRhiShaderResourceBindings* srb, QRhiRenderPassDescriptor* rp,
                  int sampleCount, BlendMode mode) {
    auto* p = rhi->newGraphicsPipeline();
    p->setSampleCount(sampleCount);
    p->setTargetBlends({makeBlend(mode)});
    p->setShaderStages({
        {QRhiShaderStage::Vertex, loadShader(QStringLiteral(":/shaders/tex_tiled.vert.qsb"))},
        {QRhiShaderStage::Fragment, loadShader(QStringLiteral(":/shaders/tex_tiled.frag.qsb"))},
    });
    QRhiVertexInputLayout layout;
    layout.setBindings({{kTiledFloatsPerVertex * sizeof(float)}});
    layout.setAttributes({
        {0, 0, QRhiVertexInputAttribute::Float2, 0},
        {0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)},
        {0, 2, QRhiVertexInputAttribute::Float4, 4 * sizeof(float)},
        {0, 3, QRhiVertexInputAttribute::Float2, 8 * sizeof(float)},
        {0, 4, QRhiVertexInputAttribute::Float2, 10 * sizeof(float)},
        {0, 5, QRhiVertexInputAttribute::Float4, 12 * sizeof(float)},
        {0, 6, QRhiVertexInputAttribute::Float2, 16 * sizeof(float)},
        {0, 7, QRhiVertexInputAttribute::Float, 18 * sizeof(float)},
    });
    p->setVertexInputLayout(layout);
    p->setShaderResourceBindings(srb);
    p->setRenderPassDescriptor(rp);
    if (!p->create())
        qWarning("aoui: tiled pipeline create failed (backend %s, samples %d)",
                 rhi->backendName(), sampleCount);
    return p;
}

// The per-texture SRB both renderers hang off their pipelines: the shared MVP
// at binding 0, the texture at 1. This exact block used to be written four
// times (three texture caches in RenderView plus the offscreen renderer).
[[nodiscard]] inline std::unique_ptr<QRhiShaderResourceBindings>
makeTextureSrb(QRhi* rhi, QRhiBuffer* ubuf, QRhiSampler* sampler, QRhiTexture* tex) {
    auto srb = std::unique_ptr<QRhiShaderResourceBindings>(rhi->newShaderResourceBindings());
    srb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, ubuf),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                  tex, sampler),
    });
    srb->create();
    return srb;
}

} // namespace aoui::render
