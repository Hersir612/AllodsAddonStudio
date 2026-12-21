#pragma once

#include <cstdint>

namespace aoui::model {

// Layer blend mode; serialized by enumerator name in XDB. Mirrors the C#
// BlendEffectType (ResourceSystem/Widgets/BlendEffectType.cs) value-for-value so
// a layer using any of them round-trips losslessly. Enums (de)serialize by
// identifier, so the declaration order is cosmetic (combo ordering) -- it is kept
// identical to the C# enum anyway.
enum class BlendEffectType : std::uint8_t {
    BLEND_EFFECT_ALPHABLND,
    BLEND_EFFECT_HIGHLIGHT,
    BLEND_EFFECT_ADD,
    BLEND_EFFECT_MULTIPLY,
    BLEND_EFFECT_REPLACE,
};

// Which pipeline each of these draws through is the renderer's business:
// render/draw_pipes.h::blendModeFor. (The C# original drew only ADD/HIGHLIGHT
// additively and everything else, MULTIPLY and REPLACE included, as ordinary
// alpha -- MonoControl.cs, BlendState.Additive vs BlendState.AlphaBlend.)

} // namespace aoui::model
