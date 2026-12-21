#pragma once

#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_roster.h"

namespace aoui::emu {

[[nodiscard]] inline const FixtureBuff* findBuff(const WorldRoster& roster, BuffRef ref) {
    const auto* bearer = roster.find(ref.unit);
    return bearer ? bearer->buff(ref.buff) : nullptr;
}

// Ships in the emulator carry no buff instances. Owned followers share the player's permission.
[[nodiscard]] inline bool canDetachPlayerBuff(const WorldRoster& roster, BuffRef ref) {
    const auto* bearer = roster.find(ref.unit);
    const auto* buff = bearer ? bearer->buff(ref.buff) : nullptr;
    return buff != nullptr && buff->positive && buff->removable &&
           (ref.unit == roster.avatarId() || bearer->owner == roster.avatarId());
}

inline void detachPlayerBuff(WorldHost& world, BuffRef ref) {
    if (canDetachPlayerBuff(world.roster(), ref))
        world.removeBuff(ref.unit, ref.buff);
}

} // namespace aoui::emu
