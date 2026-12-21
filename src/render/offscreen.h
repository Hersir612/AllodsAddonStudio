#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rhi/qrhi.h>

#include <QColor>
#include <QImage>
#include <QMatrix4x4>
#include <QOffscreenSurface>
#include <QSize>

#include "model/blend_effect.h"
#include "model/widget_types.h"
#include "render/canvas_style.h"
#include "render/draw_common.h"
#include "render/draw_pipes.h"
#include "render/layout.h"
#include "render/scene_build.h"
#include "render/text.h"

// Render a Layout to a QImage with a pure offscreen QRhi -- no window, no
// swapchain, no QRhiWidget: the window-independent counterpart of RenderView,
// drawing textures, nine-slice, additive blends and (given a TextContext) text
// through the same draw_common vocabulary, so a capture matches the canvas.
// Useful for pixel-asserting render tests, File ▸ Export Canvas as PNG and the
// --screenshot CLI.
//
// It still needs a working QRhi backend: where Vulkan or surfaceless-EGL is
// available this runs fully headless; a plain OpenGL context, however, requires
// a display, so on such hosts run under Xvfb. `valid()` is false when no backend
// could be created -- callers should skip rather than fail.
namespace aoui::render {

class OffscreenRenderer {
public:
    OffscreenRenderer();

    [[nodiscard]] bool valid() const {
        return m_rhi != nullptr && pipeline(DrawPipe::Color) != nullptr;
    }
    [[nodiscard]] bool textured() const { return pipeline(DrawPipe::Tex) != nullptr; }

    // Addon CSS + localized strings + font table; text widgets draw when set.
    void setTextContext(TextContext context) { m_textContext = std::move(context); }

    // Render `lay` to a `px`-sized QImage (fit-to-content, like RenderView).
    // Returns a null image if invalid or the readback fails. `wireframe` is the
    // editor's outline round every widget: a capture of the document as the
    // editor shows it has it, a picture of what the game would draw does not.
    [[nodiscard]] QImage render(const Layout& lay, QSize px,
                                Wireframe wireframe = Wireframe::Shown);

private:
    static constexpr quint32 kUboBytes = 16 * sizeof(float); // one mat4 (the MVP)

    [[nodiscard]] std::unique_ptr<QRhiShaderResourceBindings> makeTexSrb(QRhiTexture* tex) {
        return makeTextureSrb(m_rhi.get(), m_ubuf.get(), m_sampler.get(), tex);
    }

    // Decode + upload a layer texture once; cached across renders.
    QRhiTexture* textureFor(const model::UITexture* tex, QRhiResourceUpdateBatch* u);

    [[nodiscard]] const QRhiGraphicsPipeline* pipeline(DrawPipe pipe) const {
        return m_pipelines.at(std::to_underlying(pipe)).get();
    }

    std::unique_ptr<QOffscreenSurface> m_surface;
    std::unique_ptr<QRhi> m_rhi;
    std::unique_ptr<QRhiBuffer> m_vbuf;
    std::unique_ptr<QRhiBuffer> m_tiledVbuf;
    std::unique_ptr<QRhiBuffer> m_ubuf;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiTexture> m_dummyTex;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb;
    std::unique_ptr<QRhiShaderResourceBindings> m_texSrbTpl;
    std::unique_ptr<QRhiTexture> m_tex;
    std::unique_ptr<QRhiTextureRenderTarget> m_rt;
    std::unique_ptr<QRhiRenderPassDescriptor> m_rp;
    DrawPipelines m_pipelines;

    TextContext m_textContext;
    std::unordered_map<const model::UITexture*, std::unique_ptr<QRhiTexture>> m_textures;
    std::unordered_map<QRhiTexture*, std::unique_ptr<QRhiShaderResourceBindings>> m_texSrbs;
    std::unordered_set<const model::UITexture*> m_failed;
    std::vector<std::unique_ptr<QRhiTexture>> m_frameTextures; // one-shot glyph textures
};

} // namespace aoui::render
