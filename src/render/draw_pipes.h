#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include "model/blend_effect.h"

class QRhiGraphicsPipeline;

// The vocabulary of pipelines both renderers draw through, free of QRhi itself:
// which kinds of quad there are, which ways they blend, and the one pipeline per
// pair. Kept apart from draw_runs.h so RenderView's header can own a set of
// pipelines without pulling in Qt's private RHI headers.
namespace aoui::render {

// How a pipeline combines with what is already drawn.
//
// The docs give the five BLEND_EFFECT values names and no formulas ("способ
// наложения текстур"), so the two that are not over/additive are read by their
// names, on the premultiplied colour every shader here writes:
//   MULTIPLY -- the source scales what is beneath it: result = src*dst plus
//               whatever the source's transparency lets through, so a fully
//               transparent texel leaves the destination alone;
//   REPLACE  -- the source is written as is, alpha included, whatever was
//               beneath.
// HIGHLIGHT has no documented difference from ADD and is drawn as it.
enum class BlendMode : std::uint8_t {
    Over,     // premultiplied over-blend: One / OneMinusSrcAlpha
    Additive, // ADD / HIGHLIGHT layers: One / One — the source is just added
    Multiply, // MULTIPLY layers: DstColor / OneMinusSrcAlpha
    Replace,  // REPLACE layers: One / Zero
};
inline constexpr std::size_t kBlendModeCount = 4;
static_assert(std::to_underlying(BlendMode::Replace) + 1U == kBlendModeCount);

// The pipeline a layer's BlendEffect draws through.
[[nodiscard]] constexpr BlendMode blendModeFor(model::BlendEffectType effect) {
    switch (effect) {
    case model::BlendEffectType::BLEND_EFFECT_ADD:
    case model::BlendEffectType::BLEND_EFFECT_HIGHLIGHT:
        return BlendMode::Additive;
    case model::BlendEffectType::BLEND_EFFECT_MULTIPLY:
        return BlendMode::Multiply;
    case model::BlendEffectType::BLEND_EFFECT_REPLACE:
        return BlendMode::Replace;
    case model::BlendEffectType::BLEND_EFFECT_ALPHABLND:
        break;
    }
    return BlendMode::Over;
}

// What a quad is: a flat colour, a texture, or a nine-slice.
enum class QuadKind : std::uint8_t { Flat, Textured, NineSlice };
inline constexpr std::size_t kQuadKindCount = 3;
static_assert(std::to_underlying(QuadKind::NineSlice) + 1U == kQuadKindCount);

// The pipelines a fill or text can go through: every kind of quad in every
// blend mode, laid out kind-major so the pipe IS the pair (see pipeFor).
enum class DrawPipe : std::uint8_t {
    Color,
    ColorAdd,
    ColorMul,
    ColorRep,
    Tex,
    TexAdd,
    TexMul,
    TexRep,
    Tiled,
    TiledAdd,
    TiledMul,
    TiledRep,
};
inline constexpr std::size_t kDrawPipeCount = kQuadKindCount * kBlendModeCount;
static_assert(std::to_underlying(DrawPipe::TiledRep) + 1U == kDrawPipeCount,
              "DrawTargets::pipelines is indexed by DrawPipe");

[[nodiscard]] constexpr DrawPipe pipeFor(QuadKind kind, BlendMode blend) {
    return static_cast<DrawPipe>(std::to_underlying(kind) * kBlendModeCount +
                                 std::to_underlying(blend));
}
[[nodiscard]] constexpr QuadKind kindOf(DrawPipe pipe) {
    return static_cast<QuadKind>(std::to_underlying(pipe) / kBlendModeCount);
}
[[nodiscard]] constexpr BlendMode blendOf(DrawPipe pipe) {
    return static_cast<BlendMode>(std::to_underlying(pipe) % kBlendModeCount);
}
// The names above and the arithmetic agree -- checked, not assumed.
static_assert(pipeFor(QuadKind::Flat, BlendMode::Over) == DrawPipe::Color);
static_assert(pipeFor(QuadKind::Textured, BlendMode::Multiply) == DrawPipe::TexMul);
static_assert(pipeFor(QuadKind::NineSlice, BlendMode::Replace) == DrawPipe::TiledRep);
static_assert(kindOf(DrawPipe::TiledAdd) == QuadKind::NineSlice);
static_assert(blendOf(DrawPipe::ColorRep) == BlendMode::Replace);

// Whether the pipe reads the nine-slice vertex buffer (the wider layout).
[[nodiscard]] constexpr bool drawsFromTiledBuffer(DrawPipe pipe) {
    return kindOf(pipe) == QuadKind::NineSlice;
}

// Whether the pipe samples a texture (and so needs its SRB).
[[nodiscard]] constexpr bool samplesTexture(DrawPipe pipe) {
    return kindOf(pipe) != QuadKind::Flat;
}

// Every pipeline a renderer draws with, one per DrawPipe. Both renderers own
// one of these and build it the same way (draw_runs.h::makeDrawPipelines),
// which is what keeps a new blend mode from reaching one of them and not the
// other. The owner defines its destructor where QRhiGraphicsPipeline is
// complete.
using DrawPipelines = std::array<std::unique_ptr<QRhiGraphicsPipeline>, kDrawPipeCount>;

} // namespace aoui::render
