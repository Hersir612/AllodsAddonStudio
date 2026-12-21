#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <QString>

#include "emu/event_payload.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"

namespace aoui::emu {
namespace {
constexpr int kPaladinSlots = 4;
} // namespace

bool WorldHost::setBarrier(int id, std::int64_t damage, std::int64_t durationMs) {
    if (damage < 0 || durationMs < 0)
        return false;
    auto& world = roster_.settings();
    const auto& klass = avatar().className;
    if (klass == QStringLiteral("WARRIOR")) {
        // A warrior stores one pool. The third argument is its capacity.
        const bool active = world.warriorDamagePoolLimit > 0;
        const auto value = std::min(damage, durationMs);
        if (world.warriorDamagePool == value && world.warriorDamagePoolLimit == durationMs)
            return true;
        world.warriorDamagePool = value;
        world.warriorDamagePoolLimit = durationMs;
        if (durationMs == 0)
            fireEvent("EVENT_AVATAR_WARRIOR_DAMAGE_POOL_REMOVED");
        else if (!active)
            fireEvent("EVENT_AVATAR_WARRIOR_DAMAGE_POOL_ADDED");
        else
            fireEvent("EVENT_AVATAR_WARRIOR_DAMAGE_POOL_CHANGED",
                      EventPayload{}.set("value", value).set("limit", durationMs));
        return true;
    }
    if (id < 1)
        return false;
    if (klass == QStringLiteral("PALADIN")) {
        if (id > kPaladinSlots)
            return false;
        auto& slotsHeld = world.paladinBarriers;
        const auto count = static_cast<std::size_t>(id);
        if (count > slotsHeld.size()) {
            if (durationMs == 0)
                return false;
            slotsHeld.resize(count);
        }
        auto& slot = slotsHeld.at(count - 1);
        const auto value = durationMs == 0 ? 0 : damage;
        if (slot.damage != value || slot.resolveTimeMs != durationMs) {
            slot = {.damage = value, .resolveTimeMs = durationMs};
            fireEvent("EVENT_AVATAR_BARRIERS_CHANGED");
        }
        return true;
    }
    if (klass != QStringLiteral("STALKER"))
        return false;
    auto& wounds = world.stalkerBarriers;
    const auto wound = std::ranges::find(wounds, id, &FixtureStalkerBarrier::internalId);
    const bool empty = wounds.empty();
    if (durationMs == 0) {
        if (wound == wounds.end())
            return false;
        wounds.erase(wound);
    } else if (wound == wounds.end()) {
        wounds.push_back({.damage = damage, .resolveTimeMs = durationMs, .internalId = id});
    } else {
        if (wound->damage == damage && wound->resolveTimeMs == durationMs)
            return true;
        wound->damage = damage;
        wound->resolveTimeMs = durationMs;
    }
    if (empty)
        fireEvent("EVENT_AVATAR_STALKER_DAMAGE_POOL_ADDED");
    else if (wounds.empty())
        fireEvent("EVENT_AVATAR_STALKER_DAMAGE_POOL_REMOVED");
    else
        fireEvent("EVENT_AVATAR_STALKER_DAMAGE_POOL_CHANGED");
    return true;
}

// Split a long step at each deadline so handlers see the same remaining times
// as they would with short frames. Empty paladin slots have no deadline.
std::int64_t WorldHost::barrierInterval(std::int64_t deltaMs) const {
    for (const auto* pool : {&settings().paladinBarriers, &settings().stalkerBarriers})
        for (const auto& barrier : *pool)
            if (barrier.resolveTimeMs > 0)
                deltaMs = std::min(deltaMs, barrier.resolveTimeMs);
    return deltaMs;
}

void WorldHost::tickBarriers(std::int64_t deltaMs) {
    auto& world = roster_.settings();
    bool changed = false;
    for (auto& slot : world.paladinBarriers) {
        if (slot.resolveTimeMs <= 0)
            continue;
        if (slot.resolveTimeMs <= deltaMs) {
            slot = {};
            changed = true;
        } else {
            slot.resolveTimeMs -= deltaMs;
        }
    }
    auto& wounds = world.stalkerBarriers;
    for (auto& wound : wounds)
        if (wound.resolveTimeMs > 0)
            wound.resolveTimeMs -= deltaMs;
    const auto expired =
        std::erase_if(wounds, [](const auto& wound) { return wound.resolveTimeMs <= 0; });
    if (changed)
        fireEvent("EVENT_AVATAR_BARRIERS_CHANGED");
    if (expired != 0)
        fireEvent(wounds.empty() ? "EVENT_AVATAR_STALKER_DAMAGE_POOL_REMOVED"
                                 : "EVENT_AVATAR_STALKER_DAMAGE_POOL_CHANGED");
}

} // namespace aoui::emu
