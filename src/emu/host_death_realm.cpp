#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include <QString>

#include "emu/event_payload.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_map.h"
#include "emu/world_npc.h"
#include "emu/world_roster.h"

namespace aoui::emu {
namespace {

[[nodiscard]] RespawnPoint returnLocation(const WorldHost& world) {
    const auto& home = world.settings();
    if (home.respawnPoint)
        return *home.respawnPoint;
    const auto& me = world.avatar();
    RespawnPoint result{.x = me.posX, .y = me.posY, .z = me.posZ};
    auto nearest = std::numeric_limits<double>::infinity();
    const auto& map = home.mapSysName.isEmpty() ? me.zonesMap : home.mapSysName;
    for (const auto* slot : world.roster().live()) {
        const auto& unit = slot->unit;
        if (unit.dead || unit.player || (!unit.zonesMap.isEmpty() && unit.zonesMap != map))
            continue;
        const auto index = world.npc().interactorNamed(unit.name);
        if (!index || world.npc().interactors().at(*index).vendorType != VendorType::Myrrh)
            continue;
        const auto distance =
            std::hypot(unit.posX - me.posX, unit.posY - me.posY, unit.posZ - me.posZ);
        if (distance < nearest) {
            nearest = distance;
            result = {.x = unit.posX, .y = unit.posY, .z = unit.posZ};
        }
    }
    return result;
}

} // namespace

void WorldHost::enterDeathRealm() {
    returnPoint_ = returnLocation(*this);
    auto& zone = static_cast<FixtureZone&>(roster_.settings());
    homeZone_ = std::exchange(zone, FixtureZone{});
    zone.zonePvPType = ZonePvPType::Graveyard;
    zone.zoneName = zone.mapName = QStringLiteral("Чистилище");
    zone.sysZoneName = zone.mapSysName = QStringLiteral("DeathRealm");
    // There is no client interface map for this realm. Retain the catalogue
    // and its ids, but never project the avatar onto the previous texture.
    maps_.setCurrent({});
    auto& me = avatar();
    homeZonesMap_ = std::exchange(me.zonesMap, QString{});
    me.posX = me.posY = me.posZ = 0;
    stopTalking();
    FixtureUnit master;
    master.name = QStringLiteral("Служитель Света");
    master.usable = true;
    master.player = false;
    master.aggressive = false;
    master.posX = 2;
    npc_.enterDeathRealm(master.name);
    soulMaster_ = roster_.add(std::move(master), Role::Mob);
    setTargetSlot(soulMaster_, TargetInput::AlreadyRecorded);
    announceZoneChange(homeZone_);
}

void WorldHost::leaveDeathRealm() {
    stopTalking();
    npc_.leaveDeathRealm();
    auto& zone = static_cast<FixtureZone&>(roster_.settings());
    const auto previous = std::exchange(zone, std::move(homeZone_));
    maps_.setCurrent(zone.mapSysName);
    auto& me = avatar();
    me.zonesMap = std::move(homeZonesMap_);
    me.posX = returnPoint_.x;
    me.posY = returnPoint_.y;
    me.posZ = returnPoint_.z;
    if (soulMaster_) {
        roster_.remove(*soulMaster_);
        if (targetSlot() == soulMaster_)
            setTargetSlot(std::nullopt, TargetInput::AlreadyRecorded);
    }
    announceZoneChange(previous);
    soulMaster_.reset();
}

void WorldHost::announceZoneChange(const FixtureZone& previous) {
    refreshContextActions();
    ObjectList nearby;
    for (const auto* slot : roster_.live())
        if (slot->id != roster_.avatarId() && slot->id != soulMaster_)
            nearby.units.push_back(slot->id);
    ObjectList master;
    if (soulMaster_)
        master.units.push_back(*soulMaster_);
    if (death_.inRealm())
        std::swap(nearby, master);
    bus_.fire("EVENT_UNITS_CHANGED",
              EventPayload{}.set("spawned", std::move(nearby)).set("despawned", std::move(master)));
    bus_.fire("EVENT_AVATAR_MAP_CHANGED");
    bus_.fire("EVENT_AVATAR_MAP_INFO_AVAILABLE");
    bus_.fire("EVENT_AVATAR_CLIENT_ZONE_CHANGED");
    bus_.fire("EVENT_AVATAR_ZONE_CHANGED");
    if (previous.zonePvPType != settings().zonePvPType)
        bus_.fire("EVENT_UNIT_ZONE_PVP_TYPE_CHANGED",
                  EventPayload{}
                      .about(roster_.avatarId())
                      .set("unitId", ObjectRef{.unit = roster_.avatarId()}));
    const auto home =
        maps_.mapNamed(death_.inRealm() ? previous.mapSysName : settings().mapSysName);
    if (home && !maps_.maps().at(*home).modifiers.empty())
        bus_.fire("EVENT_AVATAR_MAP_MODIFIERS_CHANGED");
}

} // namespace aoui::emu
