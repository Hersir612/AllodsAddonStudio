#pragma once

#include <cstdint>

namespace aoui::emu {

enum class SpellInputPolicy : std::uint8_t { Compatible, Strict };
enum class SeamOrigin : std::uint8_t { Other, MouseButton, KeyboardBind, PushingBind };
enum class SpellInputDecision : std::uint8_t { Allowed, RequiresMouse, PvPActivity };

// A decision about the input alone. Passing this check does not imply a
// successful cast: cooldown, resource and target checks still follow.
struct SpellInputCheck {
    SeamOrigin origin = SeamOrigin::Other;
    SpellInputDecision decision = SpellInputDecision::Allowed;
    bool operator==(const SpellInputCheck&) const = default;
};

} // namespace aoui::emu
