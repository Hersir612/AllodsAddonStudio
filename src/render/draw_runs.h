#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rhi/qrhi.h>

#include <QColor>
#include <QSize>

#include "model/widget_enums.h"
#include "model/widget_layer_tiled.h"
#include "render/draw_common.h"
#include "render/draw_pipes.h"
#include "render/layout.h"
#include "render/scene_build.h"

// The one draw sequence both renderers issue. A frame is a list of runs, each a
// range of vertices drawn with one pipeline (and, for a textured one, one
// texture), in the order they were appended -- which is the widget tree's.
//
// It replaces a fixed pass per pipeline (all flat quads, then all textures and
// text, then all nine-slices), which is cheaper and wrong: every nine-slice
// ended up over every icon and every label, and TetraMeter -- built on tinted
// nine-slices -- lost its captions, icons and white text under them. Adjacent
// quads that share a pipeline and texture still merge into one call, so the
// batching survives wherever it does not reorder anything.
namespace aoui::render {

inline constexpr quint32 kVertsPerTriangle = 3;

// The shaders and bindings a DrawPipelines is built from. The textured
// fragment shader may be absent from a minimal test qrc; the textured and
// nine-slice pipes are then left null, and issueDrawRuns skips their runs.
struct PipelineSources {
    QRhi* rhi = nullptr;
    QShader vert;
    QShader colorFrag;
    QShader texFrag;
    QRhiShaderResourceBindings* colorSrb = nullptr;
    QRhiShaderResourceBindings* texSrbTemplate = nullptr;
    QRhiRenderPassDescriptor* renderPass = nullptr;
    int sampleCount = 1;
};

[[nodiscard]] inline DrawPipelines makeDrawPipelines(const PipelineSources& from) {
    DrawPipelines out;
    for (std::size_t at = 0; at < kDrawPipeCount; ++at) {
        const auto pipe = static_cast<DrawPipe>(at);
        const BlendMode blend = blendOf(pipe);
        QRhiGraphicsPipeline* made = nullptr;
        switch (kindOf(pipe)) {
        case QuadKind::Flat:
            made = makePipeline(from.rhi, from.vert, from.colorFrag, from.colorSrb, from.renderPass,
                                from.sampleCount, blend);
            break;
        case QuadKind::Textured:
            if (from.texFrag.isValid())
                made = makePipeline(from.rhi, from.vert, from.texFrag, from.texSrbTemplate,
                                    from.renderPass, from.sampleCount, blend);
            break;
        case QuadKind::NineSlice:
            if (from.texFrag.isValid())
                made = makeTiledPipeline(from.rhi, from.texSrbTemplate, from.renderPass,
                                         from.sampleCount, blend);
            break;
        }
        out.at(at).reset(made);
    }
    return out;
}

// The borrowed view DrawTargets wants.
[[nodiscard]] inline std::array<QRhiGraphicsPipeline*, kDrawPipeCount>
pipelinePointers(const DrawPipelines& pipelines) {
    std::array<QRhiGraphicsPipeline*, kDrawPipeCount> out{};
    std::ranges::transform(pipelines, out.begin(),
                           [](const std::unique_ptr<QRhiGraphicsPipeline>& p) { return p.get(); });
    return out;
}

struct DrawRun {
    DrawPipe pipe = DrawPipe::Color;
    QRhiTexture* tex = nullptr; // null for the flat pipes
    quint32 first = 0;          // first vertex, in the buffer the pipe reads
    quint32 count = 0;
};

class DrawRuns {
public:
    // Record `count` vertices starting at `first`. They join the previous run
    // when they continue it -- same pipe, same texture, adjacent in the buffer;
    // otherwise they open a new one. An empty range (a quad clipped away)
    // records nothing.
    void add(DrawPipe pipe, QRhiTexture* tex, quint32 first, quint32 count) {
        if (count == 0)
            return;
        if (!m_runs.empty()) {
            DrawRun& last = m_runs.back();
            if (last.pipe == pipe && last.tex == tex && last.first + last.count == first) {
                last.count += count;
                return;
            }
        }
        m_runs.push_back({.pipe = pipe, .tex = tex, .first = first, .count = count});
    }

    [[nodiscard]] std::span<const DrawRun> runs() const { return m_runs; }

private:
    std::vector<DrawRun> m_runs;
};

// Whatever appends vertices to a buffer: a callable taking that buffer.
template <typename F>
concept VertexAppender = std::invocable<F&, std::vector<float>&>;
static_assert(!VertexAppender<int>);
static_assert(!VertexAppender<void (*)(int)>);

// Append through `append` into `buffer` (`floatsPerVertex` wide) and record
// what it produced as a run. The appenders clip on the CPU, so a quad cut away
// entirely produces no vertices and no run.
template <VertexAppender Append>
void appendRun(DrawRuns& runs, std::vector<float>& buffer, std::size_t floatsPerVertex,
               DrawPipe pipe, QRhiTexture* tex, Append&& append) {
    const auto first = static_cast<quint32>(buffer.size() / floatsPerVertex);
    std::forward<Append>(append)(buffer);
    const auto end = static_cast<quint32>(buffer.size() / floatsPerVertex);
    runs.add(pipe, tex, first, end - first);
}

// The vertex buffers a frame fills: flat and textured quads in one layout,
// nine-slices in the wider one (their params ride as per-vertex attributes; a
// fragment-stage uniform buffer is not delivered by the QRhi GL backend).
struct FrameVertices {
    std::vector<float> plain;
    std::vector<float> tiled;
    DrawRuns runs;
};

[[nodiscard]] constexpr float
nineSliceMode(const std::optional<model::WidgetLayerTiledLayoutType>& mode) {
    return mode.value_or(model::WidgetLayerTiledLayoutType::WIDGET_LAYER_TILED_LAYOUT_TYPE_TILED) ==
                   model::WidgetLayerTiledLayoutType::WIDGET_LAYER_TILED_LAYOUT_TYPE_SCALED
               ? 1.0F
               : 0.0F;
}

// One layer fill as a run, in `color` (the renderer's final say: x-ray or
// not). `tex` is the texture the renderer resolved for `lt`; null draws the
// flat quad the game draws for a missing texture.
inline void appendFillRun(FrameVertices& frame, const ColoredRect& fill, const QColor& color,
                          const LayerTexture& lt, QRhiTexture* tex) {
    const BlendMode blend = blendModeFor(fill.blend);
    // A turned layer (Rotate, PlayRotationEffect) or one a subtree turn
    // carries: only simple textures ever turn -- the layout sets neither on a
    // nine-slice -- so this is the flat and the plain textured quad.
    const bool turned = fill.rotation != 0.0F || fill.carried.has_value();
    if (tex == nullptr) {
        appendRun(frame.runs, frame.plain, kFloatsPerVertex, pipeFor(QuadKind::Flat, blend),
                  nullptr, [&](std::vector<float>& v) {
                      if (turned)
                          appendTurnedQuad(v, fill.rect, fill.rect, fill.rotation, fill.carried,
                                           fill.clip, color, 0.0F, 0.0F, 0.0F, 0.0F, fill.tone);
                      else
                          appendQuadClipped(v, fill.rect, fill.clip, color, 0.0F, 0.0F, 0.0F,
                                            0.0F, fill.tone);
                  });
        return;
    }
    if (const auto* const nine = dynamic_cast<const model::WidgetLayerTiledTexture*>(fill.layer)) {
        const QSize ts = tex->pixelSize();
        const auto& lo = nine->Layout;
        const NineSliceCaps caps{.left = static_cast<float>(lo.LeftX),
                                 .top = static_cast<float>(lo.TopY),
                                 .right = static_cast<float>(lo.RightX),
                                 .bottom = static_cast<float>(lo.BottomY),
                                 .middleX = sliceMiddle(lo.MiddleX),
                                 .middleY = sliceMiddle(lo.MiddleY)};
        // A layout with no middle draws its caps only (render/quad_geometry.h):
        // each window is the whole nine-slice seen through that piece, cut by
        // the ancestors' clip as the whole one would be.
        const NineSliceWindows windows = nineSliceWindows(fill.rect, caps);
        appendRun(frame.runs, frame.tiled, kTiledFloatsPerVertex,
                  pipeFor(QuadKind::NineSlice, blend), tex, [&](std::vector<float>& v) {
                      for (const Rect& window : windows) {
                          const Rect seen =
                              fill.clip.has_value() ? intersect(window, *fill.clip) : window;
                          if (isEmptyRect(seen))
                              continue;
                          appendTiledQuadClipped(
                              v, fill.rect, seen, color, static_cast<float>(ts.width()),
                              static_cast<float>(ts.height()), caps.left, caps.top, caps.right,
                              caps.bottom, nineSliceMode(nine->layoutTypeX),
                              nineSliceMode(nine->layoutTypeY), fill.tone);
                      }
                  });
        return;
    }
    const TexturedDest td = textureDestAndUv(fill.rect, lt, fill.layer, tex->pixelSize());
    appendRun(frame.runs, frame.plain, kFloatsPerVertex, pipeFor(QuadKind::Textured, blend), tex,
              [&](std::vector<float>& v) {
                  if (turned)
                      appendTurnedQuad(v, td.dst, fill.rect, fill.rotation, fill.carried, fill.clip,
                                       color, td.u0, td.v0, td.u1, td.v1, fill.tone);
                  else
                      appendQuadClipped(v, td.dst, fill.clip, color, td.u0, td.v0, td.u1, td.v1,
                                        fill.tone);
              });
}

// A text's rasterized glyphs as a run: a white-tinted quad over the widget, so
// the glyphs keep their own colours, faded by the run's opacity -- which is how
// SetFade reaches the text as well -- and scaled about the widget's centre by
// the run's text scale (textQuad). Clipped by the ancestors' window only, as
// the unscaled text is: the widget's own box never cut its text here, and
// scaling does not start doing so (unverified against the client).
inline void appendTextRun(FrameVertices& frame, const TextItem& text, QRhiTexture* glyphs) {
    const std::optional<Rect> quad = textQuad(text);
    if (!quad)
        return; // scaled to nothing
    QColor tint(255, 255, 255);
    tint.setAlphaF(text.fade);
    appendRun(frame.runs, frame.plain, kFloatsPerVertex, DrawPipe::Tex, glyphs,
              [&](std::vector<float>& v) {
                  appendQuadClipped(v, *quad, text.clip, tint, 0.0F, 0.0F, 1.0F, 1.0F);
              });
}

using TexSrbMap = std::unordered_map<QRhiTexture*, std::unique_ptr<QRhiShaderResourceBindings>>;

// What a pass needs to issue the runs. The pipelines are indexed by DrawPipe;
// a null one (the tex shaders are absent from a minimal test qrc) drops its
// runs, as the per-pipeline passes did.
struct DrawTargets {
    std::array<QRhiGraphicsPipeline*, kDrawPipeCount> pipelines{};
    QRhiShaderResourceBindings* colorSrb = nullptr;
    const TexSrbMap* texSrbs = nullptr;
    QRhiBuffer* vbuf = nullptr;
    QRhiBuffer* tiledVbuf = nullptr;
    // The uploads are clamped to the buffer size; the draws are clamped to the
    // same limit -- geometry beyond the buffer is dropped, never read past it.
    quint32 maxVerts = 0;
    quint32 maxTiledVerts = 0;
    QRhiViewport viewport;
};

// Issue every run, in order, inside an open pass.
inline void issueDrawRuns(QRhiCommandBuffer* cb, std::span<const DrawRun> runs,
                          const DrawTargets& targets) {
    const QRhiCommandBuffer::VertexInput plain(targets.vbuf, 0);
    const QRhiCommandBuffer::VertexInput tiled(targets.tiledVbuf, 0);
    const QRhiGraphicsPipeline* bound = nullptr;
    for (const DrawRun& run : runs) {
        QRhiGraphicsPipeline* pipeline = targets.pipelines.at(std::to_underlying(run.pipe));
        if (pipeline == nullptr)
            continue;
        const quint32 limit =
            drawsFromTiledBuffer(run.pipe) ? targets.maxTiledVerts : targets.maxVerts;
        if (run.first >= limit)
            continue; // past the clamped upload
        QRhiShaderResourceBindings* srb = targets.colorSrb;
        if (samplesTexture(run.pipe)) {
            if (targets.texSrbs == nullptr)
                continue;
            const auto it = targets.texSrbs->find(run.tex);
            if (it == targets.texSrbs->end())
                continue; // no SRB (texture dropped) -> skip rather than fault
            srb = it->second.get();
        }
        if (pipeline != bound) {
            // QRhi contract: setViewport is only valid AFTER setGraphicsPipeline.
            // The GL state machine forgave a viewport set before the first bind,
            // but the command-list backends (Vulkan / D3D12) rasterize nothing.
            cb->setGraphicsPipeline(pipeline);
            cb->setViewport(targets.viewport);
            bound = pipeline;
        }
        cb->setShaderResources(srb);
        cb->setVertexInput(0, 1, drawsFromTiledBuffer(run.pipe) ? &tiled : &plain);
        // Whole triangles only: a run cut by the clamp must not end mid-one.
        const quint32 count =
            std::min(run.count, limit - run.first) / kVertsPerTriangle * kVertsPerTriangle;
        if (count > 0)
            cb->draw(count, 1, run.first);
    }
}

} // namespace aoui::render
