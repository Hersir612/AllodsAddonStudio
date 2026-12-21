#include "render/offscreen.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <QColor>
#include <QMatrix4x4>

#include "model/textures.h"
#include "render/canvas_style.h"
#include "render/draw_common.h"
#include "render/draw_pipes.h"
#include "render/draw_runs.h"
#include "render/layout.h"
#include "render/scene_build.h"
#include "render/text.h"
#include "render/texture_image.h"

namespace aoui::render {

OffscreenRenderer::OffscreenRenderer() {
    m_surface.reset(QRhiGles2InitParams::newFallbackSurface());
    QRhiGles2InitParams params;
    params.fallbackSurface = m_surface.get();
    m_rhi.reset(QRhi::create(QRhi::OpenGLES2, &params));
    if (!m_rhi)
        return; // no usable backend/context (e.g. headless GL without a display)

    m_vbuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, kVertexBytes));
    m_vbuf->create();
    m_tiledVbuf.reset(
        m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, kVertexBytes));
    m_tiledVbuf->create();
    m_ubuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, kUboBytes));
    m_ubuf->create();
    m_sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
                                      QRhiSampler::None, QRhiSampler::ClampToEdge,
                                      QRhiSampler::ClampToEdge));
    m_sampler->create();
    m_dummyTex.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    m_dummyTex->create();

    m_srb.reset(m_rhi->newShaderResourceBindings());
    m_srb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
        0, QRhiShaderResourceBinding::VertexStage, m_ubuf.get())});
    m_srb->create();
    m_texSrbTpl.reset(m_rhi->newShaderResourceBindings());
    m_texSrbTpl->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage,
                                                 m_ubuf.get()),
        QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::FragmentStage, m_dummyTex.get(), m_sampler.get()),
    });
    m_texSrbTpl->create();

    m_tex.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(16, 16), 1,
                                  QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    m_tex->create();
    const QRhiTextureRenderTargetDescription rtd({QRhiColorAttachment(m_tex.get())});
    m_rt.reset(m_rhi->newTextureRenderTarget(rtd));
    m_rp.reset(m_rt->newCompatibleRenderPassDescriptor());
    m_rt->setRenderPassDescriptor(m_rp.get());
    m_rt->create();

    // The tex/tiled shaders may be absent from a minimal test qrc; textured
    // fills then fall back to colored quads (those pipelines stay null).
    m_pipelines = makeDrawPipelines({
        .rhi = m_rhi.get(),
        .vert = loadShader(QStringLiteral(":/shaders/shape.vert.qsb")),
        .colorFrag = loadShader(QStringLiteral(":/shaders/color.frag.qsb")),
        .texFrag = loadShader(QStringLiteral(":/shaders/tex.frag.qsb")),
        .colorSrb = m_srb.get(),
        .texSrbTemplate = m_texSrbTpl.get(),
        .renderPass = m_rp.get(),
        .sampleCount = 1,
    });
}

QImage OffscreenRenderer::render(const Layout& lay, QSize px, Wireframe wireframe) {
    if (!valid() || px.isEmpty())
        return {};
    const auto pxW = static_cast<float>(px.width());
    const auto pxH = static_cast<float>(px.height());

    if (m_tex->pixelSize() != px) {
        m_tex->setPixelSize(px);
        m_tex->create();
        m_rt->create(); // pick up the new attachment size (RP stays compatible)
    }

    // Fit the content into the output — the same camera as RenderView. A
    // degenerate box (an empty layout) keeps zoom 1 and centres it, as this
    // renderer always did.
    const Rect box = contentBounds(lay, lay.virtualWidth, lay.virtualHeight);
    const Camera cam = box.w > 0 && box.h > 0
                           ? fitCamera(box, pxW, pxH)
                           : Camera{.zoom = 1.0f,
                                    .panX = (pxW - box.w) * 0.5f - box.x,
                                    .panY = (pxH - box.h) * 0.5f - box.y};
    const float zoom = cam.zoom;
    const float panX = cam.panX;
    const float panY = cam.panY;

    QRhiCommandBuffer* cb = nullptr;
    if (m_rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
        return {};
    QRhiResourceUpdateBatch* u = m_rhi->nextResourceUpdateBatch();

    // Last render's one-shot glyph textures are safe to drop now (offscreen
    // frames are synchronous, so the GPU is long done with them).
    for (const auto& t : m_frameTextures)
        m_texSrbs.erase(t.get());
    m_frameTextures.clear();

    // One run list in the widget tree's order, exactly as RenderView::render
    // builds it (render/draw_runs.h): beneath everything the backdrop and the
    // wireframe, then every fill and text as the layout ordered them, and the
    // selection on top.
    FrameVertices frame;
    const float thin = kWireframePx / zoom;
    appendRun(frame.runs, frame.plain, kFloatsPerVertex, DrawPipe::Color, nullptr,
              [&](std::vector<float>& v) {
                  appendQuad(v, 0, 0, lay.virtualWidth, lay.virtualHeight, kBackdropColor);
                  if (wireframe == Wireframe::Hidden)
                      return;
                  for (const auto& o : lay.outlines)
                      appendOutline(v, o, thin, kWireframeColor);
              });

    for (const DrawStep& step : lay.draws.order()) {
        if (const auto* const fs = std::get_if<FillStep>(&step)) {
            const ColoredRect& f = lay.draws.fills().at(fs->index);
            const LayerTexture lt = f.textureOverride ? LayerTexture{.tex = *f.textureOverride}
                                                      : layerTexture(f.layer, /*elapsedMs=*/0);
            appendFillRun(frame, f, f.color, lt, textured() ? textureFor(lt.tex, u) : nullptr);
            continue;
        }
        // Text widgets: resolve against the context, rasterize at output
        // resolution, draw as white-tinted textured quads (one-shot textures).
        if (!textured())
            continue;
        const TextItem& ti = lay.draws.texts().at(std::get<TextStep>(step).index);
        const ResolvedText rt = resolveTextFor(*ti.widget, m_textContext, ti.rect, {});
        if (!rt.valid)
            continue;
        const int wPx = std::clamp(static_cast<int>(std::lround(ti.rect.w * zoom)), 1, 4096);
        const int hPx = std::clamp(static_cast<int>(std::lround(ti.rect.h * zoom)), 1, 4096);
        const QImage img = rasterizeTextImage(rt, wPx, hPx, zoom);
        auto qtex = std::unique_ptr<QRhiTexture>(m_rhi->newTexture(QRhiTexture::RGBA8, img.size()));
        if (!qtex->create())
            continue;
        u->uploadTexture(qtex.get(), img);
        m_texSrbs.emplace(qtex.get(), makeTexSrb(qtex.get()));
        // Tinted by the run's fade, exactly as the window renderer does, so a
        // capture of a faded run matches the canvas.
        appendTextRun(frame, ti, qtex.get());
        m_frameTextures.push_back(std::move(qtex));
    }

    if (lay.selected)
        appendRun(frame.runs, frame.plain, kFloatsPerVertex, DrawPipe::Color, nullptr,
                  [&](std::vector<float>& v) {
                      appendOutline(v, *lay.selected, 2.5f / zoom, QColor(80, 220, 80));
                  });
    const std::vector<float>& verts = frame.plain;
    const std::vector<float>& tiledVerts = frame.tiled;

    QMatrix4x4 mvp = m_rhi->clipSpaceCorrMatrix();
    mvp.ortho(0, pxW, pxH, 0, -1, 1);
    mvp.translate(panX, panY);
    mvp.scale(zoom, zoom);
    u->updateDynamicBuffer(m_ubuf.get(), 0, kUboBytes, mvp.constData());

    // Uploads are clamped to the buffer size; clamp the draw ranges to the
    // same limit -- geometry beyond the buffer is dropped, never read past.
    const quint32 uploadBytes =
        std::min<quint32>(static_cast<quint32>(verts.size() * sizeof(float)), kVertexBytes);
    if (!verts.empty())
        u->updateDynamicBuffer(m_vbuf.get(), 0, uploadBytes, verts.data());
    const quint32 tiledUploadBytes = std::min<quint32>(
        static_cast<quint32>(tiledVerts.size() * sizeof(float)), kVertexBytes);
    if (!tiledVerts.empty())
        u->updateDynamicBuffer(m_tiledVbuf.get(), 0, tiledUploadBytes, tiledVerts.data());
    const auto maxVerts =
        static_cast<quint32>(kVertexBytes / (kFloatsPerVertex * sizeof(float)));
    const auto maxTiledVerts =
        static_cast<quint32>(kVertexBytes / (kTiledFloatsPerVertex * sizeof(float)));

    cb->beginPass(m_rt.get(), kClearColor, {1.0f, 0}, u);
    issueDrawRuns(cb, frame.runs.runs(),
                  {.pipelines = pipelinePointers(m_pipelines),
                   .colorSrb = m_srb.get(),
                   .texSrbs = &m_texSrbs,
                   .vbuf = m_vbuf.get(),
                   .tiledVbuf = m_tiledVbuf.get(),
                   .maxVerts = maxVerts,
                   .maxTiledVerts = maxTiledVerts,
                   .viewport = QRhiViewport(0, 0, pxW, pxH)});

    QRhiReadbackResult rb;
    QRhiResourceUpdateBatch* rbatch = m_rhi->nextResourceUpdateBatch();
    rbatch->readBackTexture(QRhiReadbackDescription(m_tex.get()), &rb);
    cb->endPass(rbatch);
    m_rhi->endOffscreenFrame(); // synchronous: rb.data is ready now

    if (rb.data.isEmpty())
        return {};
    // char -> uchar over the read-back bytes: the byte-type aliasing QImage's
    // own borrowing constructor asks for (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const QImage img(reinterpret_cast<const uchar*>(rb.data.constData()), rb.pixelSize.width(),
                     rb.pixelSize.height(), QImage::Format_RGBA8888);
    // GL reads back bottom-up; flip to QImage's top-left origin.
    if (m_rhi->isYUpInFramebuffer())
        return img.flipped(Qt::Vertical);
    return img.copy(); // detach from rb.data before it is freed
}

QRhiTexture* OffscreenRenderer::textureFor(const model::UITexture* tex,
                                           QRhiResourceUpdateBatch* u) {
    if (tex == nullptr)
        return nullptr;
    if (const auto it = m_textures.find(tex); it != m_textures.end())
        return it->second.get();
    if (m_failed.contains(tex))
        return nullptr;
    const std::optional<QImage> img = loadTextureImage(*tex);
    if (!img) {
        m_failed.insert(tex);
        return nullptr;
    }
    const QImage rgba = img->convertToFormat(QImage::Format_RGBA8888);
    auto qtex = std::unique_ptr<QRhiTexture>(m_rhi->newTexture(QRhiTexture::RGBA8, rgba.size()));
    if (!qtex->create()) {
        m_failed.insert(tex);
        return nullptr;
    }
    u->uploadTexture(qtex.get(), rgba);
    m_texSrbs.emplace(qtex.get(), makeTexSrb(qtex.get()));
    QRhiTexture* raw = qtex.get();
    m_textures.emplace(tex, std::move(qtex));
    return raw;
}

} // namespace aoui::render
