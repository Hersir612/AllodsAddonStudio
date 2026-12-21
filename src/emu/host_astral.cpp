#include "emu/host_astral.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <utility>

#include <QString>
#include <QStringList>
#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_quests.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_astral.h"
#include "emu/world_ids.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/world_ships.h"
#include "emu/world_social.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] const FixtureAstral& astralOf(lua_State* L) { return worldOf(L).ships().astral(); }

void pushAstralResource(lua_State* L, ResourceKind kind, const QString& sysName) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName, ResourceInfo{.name = sysName, .sysName = sysName}));
}

// Which sector the argument at `at` names.
//
// TWO id types are accepted, because two of the readers say so outright:
// "sectorId: ObjectId or AstralSectorId". A caller that has walked the map
// holds the object; one that got a sector out of the Dominion ladder holds the
// resource. Refusing either would make one of those callers wrong.
[[nodiscard]] std::optional<std::size_t> sectorArgument(lua_State* L, int at) {
    if (const std::optional<std::size_t> object = objectIdAstralAt(L, at, AstralList::Sector))
        return object;
    const ResourceInfo* const resource = resourceIdAt(L, at, ResourceKind::AstralSector);
    return resource == nullptr ? std::nullopt : worldOf(L).ships().sectorNamed(resource->sysName);
}

[[nodiscard]] const FixtureAstralSector* sectorAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = sectorArgument(L, at);
    const FixtureAstral& astral = astralOf(L);
    return which.has_value() ? atOrNull(astral.sectors, *which) : nullptr;
}

[[nodiscard]] const FixtureAstralPoi* poiAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = objectIdAstralAt(L, at, AstralList::Poi);
    const FixtureAstral& astral = astralOf(L);
    return which.has_value() ? atOrNull(astral.pois, *which) : nullptr;
}

// A list of sector ids by resource name, skipping any the map does not hold: a
// fixture that names a neighbour it never described has one fewer edge, not an
// id pointing nowhere.
void pushSectorsNamed(lua_State* L, const QStringList& names, int first) {
    const ShipWorld& ships = worldOf(L).ships();
    lua_newtable(L);
    int at = first;
    for (const QString& name : names) {
        const std::optional<std::size_t> which = ships.sectorNamed(name);
        if (!which.has_value())
            continue;
        pushAstralId(L, AstralList::Sector, *which);
        lua_rawseti(L, -2, at++);
    }
}

// ---- where the ship is ------------------------------------------------------

int astralIsInHub(lua_State* L) {
    lua_pushboolean(L, astralOf(L).inHub ? 1 : 0);
    return 1;
}

int astralGetHubRadius(lua_State* L) {
    lua_pushnumber(L, astralOf(L).hubRadius);
    return 1;
}

// "GamePosition or nil - центр хаба ... если игрок в астральном хабе".
int astralGetHubCenter(lua_State* L) {
    const FixtureAstral& astral = astralOf(L);
    if (!astral.inHub)
        return 0;
    pushGamePosition(L, astral.hubX, astral.hubY, astral.hubZ);
    return 1;
}

// "Возвращает правильное значение только для дружественных игроков. Для
// остальных возвращает 0." -- so the argument is not decoration: the avatar and
// anyone on its friend list answer the run's unlock, and a stranger answers
// zero. This ignored its argument before and answered the avatar's level for
// everybody.
int astralGetPlayerUnlockLevel(lua_State* L) {
    const WorldHost& world = worldOf(L);
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    // Nobody named is the avatar itself: every caller in the docs' examples
    // asks without an argument, and the card's own example does too.
    bool friendly = !unit.has_value() || *unit == world.roster().avatarId();
    if (!friendly)
        if (const auto* const slot = world.roster().find(*unit))
            friendly = world.social().find(SocialList::Friends, slot->unit.name).has_value();
    lua_pushinteger(L, friendly ? astralOf(L).playerUnlockLevel : 0);
    return 1;
}

int astralGetCurrentSector(lua_State* L) {
    const FixtureAstral& astral = astralOf(L);
    const std::optional<std::size_t> which = worldOf(L).ships().sectorNamed(astral.sector);
    if (!astral.inSector || !which.has_value())
        return 0;
    pushAstralId(L, AstralList::Sector, *which);
    return 1;
}

// ---- the sectors ------------------------------------------------------------

// "regionId" is answered by the deprecated reader only: GetSectorInfo's card
// does not list it, and answering a field a card does not name is as wrong as
// dropping one it does.
enum class SectorReader : std::uint8_t { Current, Deprecated };

template <SectorReader Which>
int astralGetSectorInfo(lua_State* L) {
    const std::optional<std::size_t> found = sectorArgument(L, 1);
    const FixtureAstralSector* const sector = sectorAt(L, 1);
    if (sector == nullptr)
        return 0;
    lua_newtable(L);
    pushAstralId(L, AstralList::Sector, *found);
    lua_setfield(L, -2, "id");
    if (sector->addon.has_value()) {
        pushAstralId(L, AstralList::Addon, *sector->addon);
        lua_setfield(L, -2, "addonId");
    }
    pushWString(L, sector->name);
    lua_setfield(L, -2, "name");
    // "description: ValuedText or nil" -- and a sector nobody wrote prose about
    // answers nothing rather than an empty text.
    if (!sector->description.isEmpty()) {
        pushPlainValuedText(L, sector->description);
        lua_setfield(L, -2, "description");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"techLevel", sector->techLevel},
             {"requiredUnlock", sector->requiredUnlock},
             {"ticketsCount", sector->ticketsCount},
             {"maxServerProgress", sector->maxServerProgress},
             {"number", sector->number}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"x", sector->x}, {"y", sector->y}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"astrolabeVisible", sector->astrolabeVisible},
             {"mapVisible", sector->mapVisible},
             {"allowChoiceLoot", sector->allowChoiceLoot}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    if constexpr (Which == SectorReader::Current) {
        // "quality: number (enum ITEM_QUALITY_...)" -- the item-quality family,
        // reused for sectors, and already declared by the item installer.
        lua_pushinteger(L, sector->quality);
        lua_setfield(L, -2, "quality");
    } else {
        // "regionId: AstralRegionId или nil - nil если нет информации". This run
        // has no regions, and the docs make absent the answer for that.
    }
    return 1;
}

int astralGetSectorEdges(lua_State* L) {
    const FixtureAstralSector* const sector = sectorAt(L, 1);
    if (sector == nullptr) {
        lua_newtable(L);
        return 1;
    }
    pushSectorsNamed(L, sector->edges, 1);
    return 1;
}

// "table of QuestId - список идентификаторов заданий, связанных с данным
// сектором" -- and only a quest the book holds is one this run can describe,
// which is why the book is asked first.
int astralGetSectorRelatedQuests(lua_State* L) {
    const FixtureAstralSector* const sector = sectorAt(L, 1);
    lua_newtable(L);
    if (sector == nullptr)
        return 1;
    const QuestWorld& book = worldOf(L).quests();
    int at = 1;
    for (const QString& name : sector->relatedQuests) {
        std::optional<std::size_t> held;
        for (std::size_t quest = 0; quest < book.count(); ++quest)
            if (book.at(quest)->sysName == name)
                held = quest;
        if (held.has_value())
            pushQuestId(L, *held);
        else
            pushAstralResource(L, ResourceKind::Quest, name);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "unlockLevel ... isAvailable" -- what the astrolabe wants for this sector and
// whether it will go.
int astralGetSectorAstrolabeInfo(lua_State* L) {
    const FixtureAstralSector* const sector = sectorAt(L, 1);
    if (sector == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, sector->unlockLevel);
    lua_setfield(L, -2, "unlockLevel");
    lua_pushboolean(L, sector->jumpAvailable ? 1 : 0);
    lua_setfield(L, -2, "isAvailable");
    return 1;
}

// "max(sectorAvatarLevel, sectorAstralLevel) <= playerAstralUnlock" -- the
// group form differs only in whose unlock counts, and this run has one unlock
// for everybody, so the two answer alike and say so here rather than twice.
int astralIsSectorKnown(lua_State* L) {
    const FixtureAstralSector* const sector = sectorAt(L, 2);
    if (sector == nullptr)
        return 0;
    lua_pushboolean(L, sector->requiredUnlock <= astralOf(L).playerUnlockLevel ? 1 : 0);
    return 1;
}

// ---- the points of interest -------------------------------------------------

// Every point on the map, and every point of one sector. One walker, because
// the second is the first with a filter and two loops would be two chances to
// index from the wrong number.
enum class PoiScope : std::uint8_t { Everywhere, OneSector };

template <PoiScope Scope>
int astralGetPOIs(lua_State* L) {
    const FixtureAstral& astral = astralOf(L);
    const FixtureAstralSector* const sector =
        Scope == PoiScope::OneSector ? sectorAt(L, 1) : nullptr;
    lua_newtable(L);
    if constexpr (Scope == PoiScope::OneSector)
        if (sector == nullptr)
            return 1;
    int at = 1;
    for (const auto& [poi, one] : std::views::enumerate(astral.pois)) {
        if (sector != nullptr && one.sector != sector->sysName)
            continue;
        pushAstralId(L, AstralList::Poi, static_cast<std::size_t>(poi));
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int astralGetPOIInfo(lua_State* L) {
    const std::optional<std::size_t> found = objectIdAstralAt(L, 1, AstralList::Poi);
    const FixtureAstralPoi* const poi = poiAt(L, 1);
    if (poi == nullptr)
        return 0;
    const std::optional<std::size_t> sector = worldOf(L).ships().sectorNamed(poi->sector);
    lua_newtable(L);
    pushAstralId(L, AstralList::Poi, *found);
    lua_setfield(L, -2, "id");
    if (sector.has_value()) {
        pushAstralId(L, AstralList::Sector, *sector);
        lua_setfield(L, -2, "sectorId");
    }
    // "name / description: WString or nil" -- an unnamed point is a real state
    // here: the client shows a marker with no label for one.
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"name", &poi->name}, {"description", &poi->description}}) {
        if (text->isEmpty())
            continue;
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"visibleOnMap", poi->visibleOnMap}, {"canJump", poi->canJump}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    if (!poi->imageSysName.isEmpty()) {
        pushTextureId(L, nullptr, poi->imageSysName.toStdString());
        lua_setfield(L, -2, "texture");
    }
    return 1;
}

int astralGetPOITradeInfo(lua_State* L) {
    const FixtureAstralPoi* const poi = poiAt(L, 1);
    if (poi == nullptr || !poi->trades)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"prodPrice", poi->prodPrice},
             {"rawPrice", poi->rawPrice},
             {"prodStockpile", poi->prodStockpile},
             {"rawStockpile", poi->rawStockpile},
             {"maxProdStockpile", poi->maxProdStockpile},
             {"maxRawStockpile", poi->maxRawStockpile}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int astralGetSectorDirectPOI(lua_State* L) {
    const FixtureAstralSector* const sector = sectorAt(L, 1);
    if (sector == nullptr)
        return 0;
    const std::optional<std::size_t> poi = worldOf(L).ships().poiNamed(sector->directPoi);
    if (!poi.has_value())
        return 0;
    pushAstralId(L, AstralList::Poi, *poi);
    return 1;
}

// ---- the astrolabe ----------------------------------------------------------

// "если эта информация доступна и астролябию может использовать главный игрок".
int astralGetAstrolabeInfo(lua_State* L) {
    const FixtureAstrolabe& astrolabe = astralOf(L).astrolabe;
    if (astrolabe.jumpSpell.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [key, spell] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"jumpSpellId", &astrolabe.jumpSpell},
             {"chargedJumpSpellId", &astrolabe.chargedJumpSpell}}) {
        if (spell->isEmpty())
            continue;
        pushAstralResource(L, ResourceKind::Spell, *spell);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "таблица, индексированная [1..] ... techLevel ... sectors" -- the sectors the
// astrolabe will go to, GROUPED BY the level they sit on. Built by walking the
// sectors once and putting each into its level's group, so a level with nothing
// on it never appears -- the client shows a row per level it can offer.
int astralGetAstrolabeInfoEx(lua_State* L) {
    const FixtureAstral& astral = astralOf(L);
    QList<int> levels;
    for (const FixtureAstralSector& sector : astral.sectors)
        if (sector.jumpAvailable && !levels.contains(sector.techLevel))
            levels << sector.techLevel;
    std::ranges::sort(levels);
    lua_newtable(L);
    for (const auto& [group, level] : std::views::enumerate(levels)) {
        lua_newtable(L);
        lua_pushinteger(L, level);
        lua_setfield(L, -2, "techLevel");
        lua_newtable(L);
        int at = 1;
        for (const auto& [sector, one] : std::views::enumerate(astral.sectors)) {
            if (!one.jumpAvailable || one.techLevel != level)
                continue;
            pushAstralId(L, AstralList::Sector, static_cast<std::size_t>(sector));
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, "sectors");
        lua_rawseti(L, -2, static_cast<int>(group) + 1);
    }
    return 1;
}

int astralGetAstrolabeTarget(lua_State* L) {
    const std::optional<std::size_t> target =
        worldOf(L).ships().sectorNamed(astralOf(L).astrolabe.target);
    if (!target.has_value())
        return 0;
    pushAstralId(L, AstralList::Sector, *target);
    return 1;
}

// "withoutCoins ... withoutFairies" -- who on board is stopping the jump. Two
// lists and always a table: the card types neither as "or nil".
int astralGetAstrolabeDeniedPlayers(lua_State* L) {
    const FixtureAstrolabe& astrolabe = astralOf(L).astrolabe;
    lua_newtable(L);
    for (const auto& [key, names] :
         std::initializer_list<std::pair<const char*, const QStringList*>>{
             {"withoutCoins", &astrolabe.withoutCoins},
             {"withoutFairies", &astrolabe.withoutFairies}}) {
        lua_newtable(L);
        for (qsizetype at = 0; at < names->size(); ++at) {
            pushWString(L, names->at(at));
            lua_rawseti(L, -2, static_cast<int>(at) + 1);
        }
        lua_setfield(L, -2, key);
    }
    return 1;
}

int astralAstrolabeJump(lua_State* L) {
    const std::optional<std::size_t> poi = objectIdAstralAt(L, 1, AstralList::Poi);
    // "spellId: SpellId - идентификатор заклинания, при помощи которого будет
    // происходить перемещение" -- not optional, and not any spell: the two the
    // astrolabe reported are the two it moves with.
    const ResourceInfo* const spell = resourceIdAt(L, 2, ResourceKind::Spell);
    const FixtureAstrolabe& astrolabe = astralOf(L).astrolabe;
    if (!poi.has_value() || spell == nullptr)
        return 0;
    if (spell->sysName != astrolabe.jumpSpell && spell->sysName != astrolabe.chargedJumpSpell)
        return 0;
    auto& host = worldOf(L);
    auto& ships = host.ships();
    const auto ship = ships.active();
    const auto previousSector = astralOf(L).sector;
    const bool accelerating = ships.sectorNamed(astrolabe.target).has_value();
    if (!ships.astrolabeJump(*poi))
        return 0;
    if (previousSector != astralOf(L).sector)
        host.announceHangar("EVENT_ASTRAL_SECTOR_CHANGED");
    if (ship && accelerating)
        host.fireEvent("EVENT_TRANSPORT_ACCELERATION_TARGET_CHANGED",
                       EventPayload{}.set("id", SubjectRef{.subject = ShipRef{.ship = *ship}}));
    return 0;
}

// "Выполняет проверку группы" -- the answer comes back as an event and not as a
// return value, which is why this writes nothing to the stack.
int astralCheckJump(lua_State* L) {
    const std::optional<std::size_t> poi = objectIdAstralAt(L, 1, AstralList::Poi);
    const FixtureAstralPoi* const point = poiAt(L, 1);
    if (!poi.has_value() || point == nullptr)
        return 0;
    worldOf(L).announceJumpCheck(*poi, point->sector, point->canJump);
    return 0;
}

// ---- the map's regions, and what stands in a hub ----------------------------

int astralGetAddons(lua_State* L) {
    const FixtureAstral& astral = astralOf(L);
    lua_newtable(L);
    for (std::size_t at = 0; at < astral.addons.size(); ++at) {
        pushAstralId(L, AstralList::Addon, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int astralGetAddonInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdAstralAt(L, 1, AstralList::Addon);
    const FixtureAstral& astral = astralOf(L);
    const FixtureAstralAddon* const addon =
        which.has_value() ? atOrNull(astral.addons, *which) : nullptr;
    if (addon == nullptr)
        return 0;
    lua_newtable(L);
    pushAstralId(L, AstralList::Addon, *which);
    lua_setfield(L, -2, "id");
    pushWString(L, addon->name);
    lua_setfield(L, -2, "name");
    pushWString(L, addon->description);
    lua_setfield(L, -2, "description");
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"x1", addon->x1}, {"y1", addon->y1}, {"x2", addon->x2}, {"y2", addon->y2}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    lua_setfield(L, -2, "rect");
    lua_pushnumber(L, addon->levelOffset);
    lua_setfield(L, -2, "levelOffset");
    lua_pushboolean(L, addon->isSphere ? 1 : 0);
    lua_setfield(L, -2, "isSphere");
    return 1;
}

int astralGetAddonSectors(lua_State* L) {
    const std::optional<std::size_t> which = objectIdAstralAt(L, 1, AstralList::Addon);
    const FixtureAstral& astral = astralOf(L);
    lua_newtable(L);
    if (!which.has_value())
        return 1;
    int at = 1;
    for (const auto& [sector, one] : std::views::enumerate(astral.sectors)) {
        if (one.addon != which)
            continue;
        pushAstralId(L, AstralList::Sector, static_cast<std::size_t>(sector));
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

template <AstralList Kind>
int astralGetHubList(lua_State* L) {
    const FixtureAstral& astral = astralOf(L);
    const std::size_t count = Kind == AstralList::Object ? astral.objects.size()
                                                         : astral.units.size();
    lua_newtable(L);
    for (std::size_t at = 0; at < count; ++at) {
        pushAstralId(L, Kind, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int astralGetObjectInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdAstralAt(L, 1, AstralList::Object);
    const FixtureAstral& astral = astralOf(L);
    const FixtureAstralObject* const object =
        which.has_value() ? atOrNull(astral.objects, *which) : nullptr;
    if (object == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, object->name);
    lua_setfield(L, -2, "name");
    pushWString(L, object->description);
    lua_setfield(L, -2, "description");
    pushGamePosition(L, object->posX, object->posY, object->posZ);
    lua_setfield(L, -2, "position");
    lua_pushboolean(L, object->enabled ? 1 : 0);
    lua_setfield(L, -2, "isEnabled");
    if (const std::optional<std::size_t> sector =
            worldOf(L).ships().sectorNamed(object->wormholeSector)) {
        pushAstralId(L, AstralList::Sector, *sector);
        lua_setfield(L, -2, "sectorId");
    }
    if (object->collisionRadius.has_value()) {
        lua_pushinteger(L, *object->collisionRadius);
        lua_setfield(L, -2, "collisionRadius");
    }
    for (const auto& [key, texture] :
         std::initializer_list<std::pair<const char*, const QString*>>{
             {"image", &object->imageSysName},
             {"collisionIcon", &object->collisionIconSysName}}) {
        if (texture->isEmpty())
            continue;
        pushTextureId(L, nullptr, texture->toStdString());
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "индексированный с 1 список таблиц" -- and tables, not ids: a scan is a
// sighting rather than a thing, so there is nothing here to name.
int astralGetScannedObjects(lua_State* L) {
    const FixtureAstral& astral = astralOf(L);
    lua_newtable(L);
    for (const auto& [at, scan] : std::views::enumerate(astral.scanned)) {
        lua_newtable(L);
        pushLuaText(L, scan.type);
        lua_setfield(L, -2, "type");
        pushGamePosition(L, scan.posX, scan.posY, scan.posZ);
        lua_setfield(L, -2, "position");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"durationMs", scan.durationMs}, {"elapsedMs", scan.elapsedMs}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// ---- the island under the avatar's feet -------------------------------------

int astralGetIslandCollapseTime(lua_State* L) {
    const FixtureAstralIsland& island = astralOf(L).island;
    if (!island.onIsland)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"durationMs", island.collapseDurationMs},
             {"remainingMs", island.collapseRemainingMs}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "таблица с полями: limit ... deathCount" -- always a table, unlike the
// collapse clock beside it.
int astralGetIslandDeathLimit(lua_State* L) {
    const FixtureAstralIsland& island = astralOf(L).island;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"limit", island.deathLimit}, {"deathCount", island.deathCount}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// ---- astralUnit.* -----------------------------------------------------------

[[nodiscard]] const FixtureAstralUnit* unitAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = objectIdAstralAt(L, at, AstralList::Unit);
    const FixtureAstral& astral = astralOf(L);
    return which.has_value() ? atOrNull(astral.units, *which) : nullptr;
}

int astralUnitGetImage(lua_State* L) {
    const FixtureAstralUnit* const unit = unitAt(L, 1);
    if (unit == nullptr || unit->imageSysName.isEmpty())
        return 0;
    pushTextureId(L, nullptr, unit->imageSysName.toStdString());
    return 1;
}

int astralUnitGetLevel(lua_State* L) {
    const FixtureAstralUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_pushinteger(L, unit->level);
    return 1;
}

int astralUnitHasAggro(lua_State* L) {
    const FixtureAstralUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_pushboolean(L, unit->aggro ? 1 : 0);
    return 1;
}

} // namespace

void installAstralLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installLibrary(
        L, "astral",
        {{"IsInHub", astralIsInHub},
         {"GetHubRadius", astralGetHubRadius},
         {"GetHubCenter", astralGetHubCenter},
         {"GetPlayerUnlockLevel", astralGetPlayerUnlockLevel},
         {"GetCurrentSector", astralGetCurrentSector},
         {"GetSectorInfo", astralGetSectorInfo<SectorReader::Current>},
         {"GetSectorInfoById", astralGetSectorInfo<SectorReader::Deprecated>},
         {"GetSectorEdges", astralGetSectorEdges},
         {"GetSectorRelatedQuests", astralGetSectorRelatedQuests},
         {"GetSectorAstrolabeInfo", astralGetSectorAstrolabeInfo},
         {"IsSectorKnownForPlayer", astralIsSectorKnown},
         {"IsSectorKnownForGroup", astralIsSectorKnown},
         {"GetAllPOIs", astralGetPOIs<PoiScope::Everywhere>},
         {"GetSectorPOIs", astralGetPOIs<PoiScope::OneSector>},
         {"GetPOIInfo", astralGetPOIInfo},
         {"GetPOITradeInfo", astralGetPOITradeInfo},
         {"GetSectorDirectPOI", astralGetSectorDirectPOI},
         {"GetAstrolabeInfo", astralGetAstrolabeInfo},
         {"GetAstrolabeInfoEx", astralGetAstrolabeInfoEx},
         {"GetAstrolabeTarget", astralGetAstrolabeTarget},
         {"GetAstrolabeDeniedPlayers", astralGetAstrolabeDeniedPlayers},
         {"AstrolabeJump", astralAstrolabeJump},
         {"CheckJump", astralCheckJump},
         {"GetAddons", astralGetAddons},
         {"GetAddonInfo", astralGetAddonInfo},
         {"GetAddonSectors", astralGetAddonSectors},
         {"GetObjects", astralGetHubList<AstralList::Object>},
         {"GetObjectInfo", astralGetObjectInfo},
         {"GetUnits", astralGetHubList<AstralList::Unit>},
         {"GetScannedObjects", astralGetScannedObjects},
         {"GetIslandCollapseTime", astralGetIslandCollapseTime},
         {"GetIslandDeathLimit", astralGetIslandDeathLimit}});

    installLibrary(L, "astralUnit",
                   {{"GetImage", astralUnitGetImage},
                    {"GetLevel", astralUnitGetLevel},
                    {"HasAggro", astralUnitHasAggro}});
}

} // namespace aoui::emu
