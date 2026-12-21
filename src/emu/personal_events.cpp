#include "emu/personal_events.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <variant>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/world_ids.h"
#include "emu/world_roster.h"
#include "emu/world_ships.h"

namespace aoui::emu {
namespace {

// CommonEnablePersonalEvent.md, in its order. oUF-Allods carries the same list
// in Lua and calls it "the closed set"; a mismatch between the two would show up
// as an addon claiming something the emulator refuses.
constexpr std::array kPersonalEvents{
    "EVENT_UNIT_HEAL_RECEIVED",   "EVENT_DEVICE_HEAL_RECEIVED",  "EVENT_MANA_RECEIVED",
    "EVENT_OBJECT_MANA_CHANGED",  "EVENT_UNIT_DAMAGE_RECEIVED",  "EVENT_DEVICE_DAMAGE_RECEIVED",
    "EVENT_OBJECT_BUFFS_CHANGED", "EVENT_OBJECT_BUFF_ADDED",     "EVENT_OBJECT_BUFF_REMOVED",
    "EVENT_OBJECT_BUFF_CHANGED",  "EVENT_OBJECT_HEALTH_CHANGED",
};

} // namespace

bool PersonalEvents::isPersonal(const std::string& event) {
    return std::ranges::contains(kPersonalEvents, event);
}

PersonalEvents::ClaimResult PersonalEvents::claim(const EventBus& owner, const std::string& event,
                                                   int id) {
    auto& owners = claims_[Pair{event, id}];
    const auto found = owners.find(&owner);
    if (found != owners.end() && found->second >= kMaxPerAddon)
        return ClaimResult::OverAddonLimit;
    int count = 0;
    for (const auto& entry : owners)
        count += entry.second;
    if (count >= kMaxGlobal)
        return ClaimResult::OverGlobalLimit;
    ++owners[&owner];
    ++total_;
    return ClaimResult::Ok;
}

void PersonalEvents::release(const EventBus& owner, const std::string& event, int id) {
    const auto pair = claims_.find(Pair{event, id});
    if (pair == claims_.end())
        return;
    auto& owners = pair->second;
    const auto found = owners.find(&owner);
    if (found == owners.end())
        return;
    --total_;
    if (--found->second == 0)
        owners.erase(found);
    if (owners.empty())
        claims_.erase(pair);
}

void PersonalEvents::setBaseline(SlotId avatar, std::optional<SlotId> target) {
    baseline_.clear();
    baseline_.insert(avatar);
    if (target.has_value())
        baseline_.insert(*target);
}

QString PersonalEvents::nameOf(CombatTarget target) const {
    if (const auto* device = std::get_if<ShipDeviceRef>(&target))
        return QStringLiteral("ship %1 device %2").arg(device->ship).arg(device->device);
    const auto unit = std::get<SlotId>(target);
    const WorldRoster::UnitSlot* const slot = roster_ != nullptr ? roster_->find(unit) : nullptr;
    return slot != nullptr ? slot->unit.name : QStringLiteral("#%1").arg(index(unit));
}

QString PersonalEvents::identityOf(CombatTarget target) {
    if (const auto* device = std::get_if<ShipDeviceRef>(&target))
        return QStringLiteral("device:%1:%2:%3")
            .arg(device->ship)
            .arg(device->device)
            .arg(device->generation);
    return QStringLiteral("unit:%1").arg(index(std::get<SlotId>(target)));
}

bool PersonalEvents::delivers(lua_State* L, const std::string& event,
                               const EventPayload& payload) const {
    const auto subject = payload.subject();
    if (!subject || !isPersonal(event))
        return true;
    const auto claimed = [&](CombatTarget target) {
        if (const auto* creature = std::get_if<SlotId>(&target)) {
            if (baseline_.contains(*creature))
                return true;
            pushObjectId(L, *creature);
        } else {
            pushShipDeviceId(L, std::get<ShipDeviceRef>(target));
        }
        const int id = intFromStack(L, -1);
        lua_pop(L, 1);
        return claims_.contains(Pair{event, id});
    };
    const auto claimedIfKnown = [&](std::optional<SlotId> unit) { return unit && claimed(*unit); };
    return claimed(*subject) || claimedIfKnown(payload.source()) ||
           claimedIfKnown(payload.sourceOwner()) || claimedIfKnown(payload.targetOwner());
}

} // namespace aoui::emu
