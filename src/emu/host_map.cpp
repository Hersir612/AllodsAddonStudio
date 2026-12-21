#include "emu/host_map.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include <lua.hpp>
#include "base/narrow_number.h"

#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_quests.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_object.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_map.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] const MapWorld& mapsOf(lua_State* L) { return worldOf(L).maps(); }

// ---- the values the map library speaks in -----------------------------------

// "x, y: number (int) ... width, height: number (int)" -- the card types all
// four as integers, and an addon computes pixels-per-metre by dividing by them.
void pushGeodata(lua_State* L, const FixtureGeoRect& rect) {
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"x", rect.x}, {"y", rect.y}, {"width", rect.width}, {"height", rect.height}}) {
        lua_pushinteger(L, base::saturateToInteger<lua_Integer>(value));
        lua_setfield(L, -2, key);
    }
}

// The geodata of one map, projected for where the fixture put the avatar.
[[nodiscard]] std::optional<FixtureGeoRect> geodataOf(lua_State* L, std::size_t which) {
    const WorldHost& world = worldOf(L);
    const FixtureUnit& avatar = world.avatar();
    return world.maps().geodata(which, avatar.posX, avatar.posY);
}

// A picture the run knows the NAME of and has no bytes for: the client's map,
// marker and modifier art lives in the game's own resources, not in the addon
// graph a run copied. texture_ids.h allows exactly this ("which may be null:
// the group declared the name but the descriptor points at nothing loadable"),
// and it matters because an addon branches on HAVING a texture -- ModernUI's
// minimap re-runs its whole zone setup every tick until one arrives.
//
// The name is borrowed for the length of the run, so it must be the one the
// world holds rather than a temporary built here.
void pushNamedTexture(lua_State* L, const std::string& sysName) {
    pushTextureId(L, nullptr, sysName);
}

void pushMarkerId(lua_State* L, const FixtureMapMarker& marker) {
    pushResourceId(L, ResourceKind::MapMarker,
                   worldOf(L).resources().intern(
                       ResourceKind::MapMarker, marker.sysName,
                       ResourceInfo{.name = marker.name,
                                    .sysName = marker.sysName,
                                    .description = marker.description,
                                    .imageSysName = marker.icon}));
}

[[nodiscard]] const FixtureMapMarker* markerAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::MapMarker);
    return info == nullptr ? nullptr : mapsOf(L).markerNamed(info->sysName);
}

void pushModifierId(lua_State* L, const FixtureMapModifier& modifier) {
    pushResourceId(L, ResourceKind::MapModifier,
                   worldOf(L).resources().intern(
                       ResourceKind::MapModifier, modifier.sysName,
                       ResourceInfo{.name = modifier.name,
                                    .sysName = modifier.sysName,
                                    .description = modifier.description,
                                    .imageSysName = modifier.icon}));
}

[[nodiscard]] const FixtureMapModifier* modifierAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::MapModifier);
    return info == nullptr ? nullptr : mapsOf(L).modifierNamed(info->sysName);
}

// Which map an argument names. "zonesMapId: ObjectId or nil - если nil то будет
// взята текущая зона" is the rule GetZonesMapInfo and GetObjectGeodata state
// outright; the readers that do not say it answer nothing for a missing id,
// which is what `Current::No` is for.
enum class Current : std::uint8_t { No, WhenAbsent };

[[nodiscard]] std::optional<std::size_t> mapArgument(lua_State* L, int at,
                                                     Current fallback = Current::No) {
    if (worldOf(L).death().inRealm())
        return std::nullopt;
    if (fallback == Current::WhenAbsent && lua_isnoneornil(L, at))
        return mapsOf(L).current();
    return objectIdMapAt(L, at, MapList::ZonesMap);
}

// ---- the catalogue ----------------------------------------------------------

// "table of ObjectId - индексированная с 0 таблица с идентификаторами блоков
// карт". Eight addons of the corpus walk this list on their first frame and
// compare block NAMES against a table of translations to work out which
// language the client runs in.
int cartographerGetMapBlocks(lua_State* L) {
    const std::vector<FixtureMapBlock>& blocks = mapsOf(L).blocks();
    lua_newtable(L);
    for (std::size_t at = 0; at < blocks.size(); ++at) {
        pushMapId(L, MapList::Block, at);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int cartographerGetMapBlockInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMapAt(L, 1, MapList::Block);
    const FixtureMapBlock* const block =
        which.has_value() ? mapsOf(L).block(*which) : nullptr;
    if (block == nullptr)
        return 0; // "table or nil - если такой блок найден"
    lua_newtable(L);
    pushMapId(L, MapList::Block, *which);
    lua_setfield(L, -2, "id");
    pushWString(L, block->name);
    lua_setfield(L, -2, "name");
    pushWString(L, block->description);
    lua_setfield(L, -2, "description");
    lua_pushboolean(L, block->showInList ? 1 : 0);
    lua_setfield(L, -2, "isShowInList");
    // "zonesMaps: table of ObjectId - список идентификаторов интерфейсных карт
    // зон, которые входят в этот блок". Every map of the block, including the
    // ones it does not show: the filtering is isShowInList, which the caller
    // reads for itself.
    lua_newtable(L);
    const std::vector<std::size_t> members = mapsOf(L).mapsOfBlock(block->sysName);
    for (const auto& [at, member] : std::views::enumerate(members)) {
        pushMapId(L, MapList::ZonesMap, member);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "zonesMaps");
    return 1;
}

// cartographer.GetZonesMapId( sysName ) -- "ObjectId or nil ... если карта
// найдена".
int cartographerGetZonesMapId(lua_State* L) {
    const std::optional<std::size_t> which = mapsOf(L).mapNamed(checkLuaText(L, 1));
    if (!which.has_value())
        return 0;
    pushMapId(L, MapList::ZonesMap, *which);
    return 1;
}

int cartographerGetZonesMapInfo(lua_State* L) {
    const std::optional<std::size_t> which = mapArgument(L, 1, Current::WhenAbsent);
    const FixtureZonesMap* const map = which.has_value() ? mapsOf(L).map(*which) : nullptr;
    if (map == nullptr)
        return 0; // "table or nil - если такая карта есть"
    lua_newtable(L);
    pushMapId(L, MapList::ZonesMap, *which);
    lua_setfield(L, -2, "id");
    pushLuaText(L, map->sysName);
    lua_setfield(L, -2, "sysName");
    pushWString(L, map->name);
    lua_setfield(L, -2, "name");
    pushWString(L, map->description);
    lua_setfield(L, -2, "description");
    if (const std::optional<std::size_t> block = mapsOf(L).blockNamed(map->block)) {
        pushMapId(L, MapList::Block, *block);
        lua_setfield(L, -2, "mapBlockId"); // "or nil" for a map in no block
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isShowInList", map->showInList},
             {"isShowPositions", map->showPositions},
             {"isShowQuestProgress", map->showQuestProgress},
             {"isUnknown", map->unknown},
             {"isNeedTeleportUnlock", map->needTeleportUnlock}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    using OptionalField = std::pair<const char*, const std::optional<int>*>;
    for (const auto& [key, value] : std::initializer_list<OptionalField>{
             {"minLevel", &map->minLevel},
             {"maxLevel", &map->maxLevel},
             {"zoneCeil", &map->zoneCeil},
             {"zoneFloor", &map->zoneFloor}})
        pushOptionalInt(L, *value, key);
    if (!map->texture.empty()) {
        pushNamedTexture(L, map->texture);
        lua_setfield(L, -2, "texture");
    }
    // "sysMapResources: table - массив имен отладочных карт" -- available only
    // in a debug client, which a run is in every way that matters here: it
    // knows the names, so it answers with them rather than with nothing.
    lua_newtable(L);
    for (const auto& [at, zone] : std::views::enumerate(map->zones)) {
        pushLuaText(L, zone);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "sysMapResources");
    return 1;
}

// "Получить список идентификаторов интерфейсных карт, которые доступны в
// календаре" -- rules.GetZonesMaps, which is a map question wearing another
// library's name.
int rulesGetZonesMaps(lua_State* L) {
    const std::vector<FixtureZonesMap>& maps = mapsOf(L).maps();
    lua_newtable(L);
    int at = 0;
    for (const auto& [which, map] : std::views::enumerate(maps)) {
        if (!map.inCalendar)
            continue;
        pushMapId(L, MapList::ZonesMap, static_cast<std::size_t>(which));
        lua_rawseti(L, -2, at++); // "индексированная с 0"
    }
    return 1;
}

// ---- the zone the avatar is standing in -------------------------------------

int cartographerGetCurrentZoneInfo(lua_State* L) {
    const WorldFixture& fixture = worldOf(L).settings();
    lua_newtable(L);
    pushWString(L, fixture.allodName);
    lua_setfield(L, -2, "allod");
    pushWString(L, fixture.zoneName);
    lua_setfield(L, -2, "zoneName");
    pushWString(L, fixture.subZoneName);
    lua_setfield(L, -2, "subZoneName");
    // The system names are what an addon GATES on: they do not change with the
    // client's language, and a module armed for one zone is armed by this.
    pushLuaText(L, fixture.sysZoneName);
    lua_setfield(L, -2, "sysZoneName");
    pushLuaText(L, fixture.sysSubZoneName);
    lua_setfield(L, -2, "sysSubZoneName");
    if (const std::optional<std::size_t> current = mapsOf(L).current()) {
        pushMapId(L, MapList::ZonesMap, *current);
        lua_setfield(L, -2, "zonesMapId"); // "or nil" when the fixture has none
    }
    return 1;
}

// GetCurrentMapInfo() -- "описание карты, в которой находится персонаж". What
// kind of ground it is, which is what an addon that only works over the Astral
// asks before it does anything at all.
int cartographerGetCurrentMapInfo(lua_State* L) {
    const WorldFixture& fixture = worldOf(L).settings();
    lua_newtable(L);
    pushWString(L, fixture.mapName.isEmpty() ? fixture.zoneName : fixture.mapName);
    lua_setfield(L, -2, "name");
    pushWString(L, fixture.mapDescription);
    lua_setfield(L, -2, "description");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isTerrain", fixture.mapIsTerrain},
             {"isAstralIsland", fixture.mapIsAstralIsland},
             {"isStartInstance", fixture.mapIsStartInstance}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, fixture.mapSize);
    lua_setfield(L, -2, "size");
    // The two debug-client-only names, for the same reason sysMapResources is
    // answered above.
    pushLuaText(L, fixture.mapSysName);
    lua_setfield(L, -2, "mapSysName");
    pushLuaText(L, fixture.sysZoneName);
    lua_setfield(L, -2, "zoneSysName");
    return 1;
}

// "таблица, со значениями true по индексам имеющихся строковых аттрибутов" --
// the attributes are the KEYS, which is what the card's own example reads
// (`GetCurrentZoneAttributes()[ "Goblinoball" ]`).
int cartographerGetCurrentZoneAttributes(lua_State* L) {
    const QStringList& attributes = worldOf(L).settings().zoneAttributes;
    lua_newtable(L);
    for (const QString& attribute : attributes) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, attribute.toUtf8().constData());
    }
    return 1;
}

// The three questions about the current map that are asked of the library
// rather than of the map record. Each is false with no current map, which is
// the same answer a character in a place with no interface map gets.
enum class MapTrait : std::uint8_t { Anonymized, Rift, Common };

template <MapTrait Which>
int cartographerCurrentMapIs(lua_State* L) {
    const std::optional<std::size_t> current = mapsOf(L).current();
    const FixtureZonesMap* const map = current.has_value() ? mapsOf(L).map(*current) : nullptr;
    const bool answer = map != nullptr && (Which == MapTrait::Anonymized ? map->anonymized
                                           : Which == MapTrait::Rift     ? map->rift
                                                                         : map->common);
    lua_pushboolean(L, answer ? 1 : 0);
    return 1;
}

// ---- what is drawn on a map -------------------------------------------------

// "table of InterfaceMapMarkerId - индексированная с 0 таблица с
// идентификаторами ресурсов маркеров, которые присутствуют на заданной карте".
// Derived from what actually stands on the map rather than held as a second
// list: a map that listed a marker nothing wears would send every caller
// straight to an empty GetMapMarkerObjects.
int cartographerGetMapMarkers(lua_State* L) {
    const std::optional<std::size_t> which = mapArgument(L, 1);
    const FixtureZonesMap* const map = which.has_value() ? mapsOf(L).map(*which) : nullptr;
    lua_newtable(L);
    if (map == nullptr)
        return 1;
    int at = 0;
    QStringList seen;
    for (const FixtureMapMarkerObject& object : map->markerObjects) {
        if (seen.contains(object.marker))
            continue;
        const FixtureMapMarker* const marker = mapsOf(L).markerNamed(object.marker);
        if (marker == nullptr)
            continue; // an object under a marker type the fixture never described
        seen << object.marker;
        pushMarkerId(L, *marker);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int cartographerGetMarkerInfo(lua_State* L) {
    const FixtureMapMarker* const marker = markerAt(L, 1);
    if (marker == nullptr)
        return 0; // "table or nil - если такой тип маркера найден"
    lua_newtable(L);
    pushWString(L, marker->name);
    lua_setfield(L, -2, "name");
    // "syaName" (sic) is how the card spells it, and the client is what the
    // card describes -- ModernUI reads `info.syaName or info.sysName`, which
    // says its author saw the typo in the wild. The documented name is what
    // gets answered here.
    pushLuaText(L, marker->sysName);
    lua_setfield(L, -2, "syaName");
    pushWString(L, marker->description);
    lua_setfield(L, -2, "description");
    lua_pushinteger(L, marker->priority);
    lua_setfield(L, -2, "priority");
    if (!marker->icon.empty()) {
        pushNamedTexture(L, marker->icon);
        lua_setfield(L, -2, "image");
    }
    return 1;
}

// "индексированный с 0 список с описаниями объектов на карте ... pos:
// GamePosition, geodata: table or nil".
int cartographerGetMapMarkerObjects(lua_State* L) {
    const std::optional<std::size_t> which = mapArgument(L, 1);
    const FixtureMapMarker* const marker = markerAt(L, 2);
    const FixtureZonesMap* const map = which.has_value() ? mapsOf(L).map(*which) : nullptr;
    lua_newtable(L);
    if (map == nullptr || marker == nullptr)
        return 1;
    const std::optional<FixtureGeoRect> geodata = geodataOf(L, *which);
    int at = 0;
    for (const FixtureMapMarkerObject& object : map->markerObjects) {
        if (object.marker != marker->sysName)
            continue;
        lua_newtable(L);
        pushGamePosition(L, object.posX, object.posY, object.posZ);
        lua_setfield(L, -2, "pos");
        if (geodata.has_value()) {
            pushGeodata(L, *geodata);
            lua_setfield(L, -2, "geodata");
        }
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "Возвращает НОВЫЙ экземпляр ValuedObject для модификатора карты" -- a fresh
// wrapper each call, so an addon can put two of them in one line of text.
int cartographerGetMapModifierValuedObject(lua_State* L) {
    const ResourceInfo* const modifier = resourceIdAt(L, 1, ResourceKind::MapModifier);
    if (modifier == nullptr)
        return 0;
    pushValuedObject(L, ValuedObjectType::MapModifier, ResourceKind::MapModifier, *modifier);
    return 1;
}

int cartographerGetCurrentMapModifiers(lua_State* L) {
    const std::optional<std::size_t> current = mapsOf(L).current();
    const FixtureZonesMap* const map = current.has_value() ? mapsOf(L).map(*current) : nullptr;
    lua_newtable(L);
    if (map == nullptr)
        return 1;
    int at = 0;
    for (const QString& sysName : map->modifiers) {
        const FixtureMapModifier* const modifier = mapsOf(L).modifierNamed(sysName);
        if (modifier == nullptr)
            continue;
        pushModifierId(L, *modifier);
        lua_rawseti(L, -2, at++); // "индексированная с 0 таблица"
    }
    return 1;
}

int cartographerGetMapModifierInfo(lua_State* L) {
    const FixtureMapModifier* const modifier = modifierAt(L, 1);
    if (modifier == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, modifier->name);
    lua_setfield(L, -2, "name");
    pushWString(L, modifier->description);
    lua_setfield(L, -2, "description");
    lua_pushinteger(L, modifier->difficult);
    lua_setfield(L, -2, "difficult");
    if (modifier->finishTimeMs.has_value()) {
        lua_pushnumber(L, static_cast<lua_Number>(*modifier->finishTimeMs));
        lua_setfield(L, -2, "finishTime"); // "or nil если есть"
    }
    if (!modifier->icon.empty()) {
        pushNamedTexture(L, modifier->icon);
        lua_setfield(L, -2, "image");
    }
    return 1;
}

// ---- projecting things onto a map -------------------------------------------

int cartographerGetMapGeodata(lua_State* L) {
    const std::optional<std::size_t> which = mapArgument(L, 1, Current::WhenAbsent);
    if (!which.has_value())
        return 0;
    const std::optional<FixtureGeoRect> geodata = geodataOf(L, *which);
    if (!geodata.has_value())
        return 0;
    pushGeodata(L, *geodata);
    return 1;
}

// "Возвращается, если интерактивный объект objectId находится в зоне,
// принадлежащей интерфейсной карте зон zonesMapId. Если он не находится в этих
// зонах ... возвращается nil."
//
// Everything the roster holds is standing in the current zone -- that is what a
// fixture describes -- so an object projects onto the current map and onto no
// other. A creature that has left the world projects nowhere at all, which is
// the same answer object.IsExist gives about it.
int cartographerGetObjectGeodata(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    const std::optional<std::size_t> which = mapArgument(L, 2, Current::WhenAbsent);
    if (!unit.has_value() || !which.has_value() || worldOf(L).roster().find(*unit) == nullptr)
        return 0;
    if (mapsOf(L).current() != *which)
        return 0;
    const std::optional<FixtureGeoRect> geodata = geodataOf(L, *which);
    if (!geodata.has_value())
        return 0;
    pushGeodata(L, *geodata);
    return 1;
}

// The geodata of one quest location, when the map it names is the one being
// asked about. A point shown on another map is not an error -- it is the
// documented nil, and the Geodata card spells out why the same point can have
// geodata on one map and none on another.
[[nodiscard]] std::optional<FixtureGeoRect> locationGeodata(lua_State* L,
                                                            const FixtureQuestLocation& location,
                                                            std::size_t map) {
    const FixtureZonesMap* const target = mapsOf(L).map(map);
    if (target == nullptr || location.zonesMap != target->sysName)
        return std::nullopt;
    return geodataOf(L, map);
}

// "table или nil - если ошибка, то nil; иначе таблица с полями: returnGeodata:
// Geodata or nil - геодата точки возвращения".
int cartographerGetQuestGeodata(lua_State* L) {
    const std::optional<std::size_t> quest = questArgument(L, 1);
    const std::optional<std::size_t> which = mapArgument(L, 2, Current::WhenAbsent);
    const FixtureQuest* const taken =
        quest.has_value() ? worldOf(L).quests().at(*quest) : nullptr;
    if (taken == nullptr || !which.has_value())
        return 0;
    lua_newtable(L);
    if (taken->returnLocation.has_value())
        if (const std::optional<FixtureGeoRect> geodata =
                locationGeodata(L, *taken->returnLocation, *which)) {
            pushGeodata(L, *geodata);
            lua_setfield(L, -2, "returnGeodata");
        }
    return 1;
}

// "индексированная с 0 таблица геодат, соответствующим точкам из
// avatar.GetQuestObjectiveInfo( objectiveId ).locations" -- and a hole where a
// point has none, which the card makes explicit ("полученая таблица может
// содержать nil, по тем индексам точек, для которых не получено геодаты").
int cartographerGetQuestObjectiveGeodata(lua_State* L) {
    const std::optional<QuestObjectiveRef> ref = objectIdQuestObjectiveAt(L, 1);
    const std::optional<std::size_t> which = mapArgument(L, 2, Current::WhenAbsent);
    if (!ref.has_value() || !which.has_value())
        return 0;
    const FixtureQuest* const quest = worldOf(L).quests().at(ref->quest);
    const FixtureQuestObjective* const objective =
        quest == nullptr ? nullptr : atOrNull(quest->objectives, ref->objective);
    if (objective == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [at, location] : std::views::enumerate(objective->locations)) {
        const std::optional<FixtureGeoRect> geodata = locationGeodata(L, location, *which);
        if (!geodata.has_value())
            continue; // the hole the card describes
        pushGeodata(L, *geodata);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// ---- the quests a map holds -------------------------------------------------

enum class QuestImportance : std::uint8_t { Important, Low };

template <QuestImportance Which>
int cartographerGetZonesMapQuests(lua_State* L) {
    const std::optional<std::size_t> which = mapArgument(L, 1, Current::WhenAbsent);
    const FixtureZonesMap* const map = which.has_value() ? mapsOf(L).map(*which) : nullptr;
    if (map == nullptr)
        return 0; // "table or nil - если такая карта есть"
    const QuestWorld& book = worldOf(L).quests();
    std::vector<std::size_t> current;
    std::vector<std::size_t> completed;
    int total = 0;
    for (std::size_t at = 0; at < book.count(); ++at) {
        const FixtureQuest* const quest = book.at(at);
        if (quest->zonesMap != map->sysName)
            continue;
        if (quest->lowQuest != (Which == QuestImportance::Low))
            continue;
        ++total;
        if (quest->state == QuestState::Completed)
            completed.push_back(at);
        else if (quest->state != QuestState::Failed)
            current.push_back(at);
    }
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::size_t>>{
             {"totalCount", static_cast<std::size_t>(total)},
             {"currentCount", current.size()},
             {"completedCount", completed.size()}}) {
        lua_pushinteger(L, static_cast<lua_Integer>(value));
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, list] :
         std::initializer_list<std::pair<const char*, const std::vector<std::size_t>*>>{
             {"currentQuests", &current}, {"completedQuests", &completed}}) {
        lua_newtable(L);
        for (const auto& [at, quest] : std::views::enumerate(*list)) {
            pushQuestId(L, quest);
            lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексирован с 1"
        }
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "true, если финализирующее задание данной карты выполнено". Read from the
// book rather than from a flag on the map: a fixture that could set both would
// be able to say the zone is finished while the quest that finishes it is still
// in progress.
int cartographerIsFinalQuestCompleted(lua_State* L) {
    const std::optional<std::size_t> which = mapArgument(L, 1, Current::WhenAbsent);
    const FixtureZonesMap* const map = which.has_value() ? mapsOf(L).map(*which) : nullptr;
    bool completed = false;
    if (map != nullptr) {
        const QuestWorld& book = worldOf(L).quests();
        for (std::size_t at = 0; at < book.count() && !completed; ++at) {
            const FixtureQuest* const quest = book.at(at);
            completed = quest->finalQuest && quest->zonesMap == map->sysName &&
                        quest->state == QuestState::Completed;
        }
    }
    lua_pushboolean(L, completed ? 1 : 0);
    return 1;
}

// "Можно ли найти путь для этой карты." A map nothing can be routed to is the
// astral and the unknown places, which is the same set that shows no positions.
int cartographerCanNavigateToPoint(lua_State* L) {
    const std::optional<std::size_t> which = mapArgument(L, 1, Current::WhenAbsent);
    const FixtureZonesMap* const map = which.has_value() ? mapsOf(L).map(*which) : nullptr;
    lua_pushboolean(L, map != nullptr && map->navigable && !map->unknown ? 1 : 0);
    return 1;
}

// ---- the calls for help -----------------------------------------------------

int cartographerGetSosObjects(lua_State* L) {
    const std::vector<FixtureSos>& calls = mapsOf(L).sos();
    lua_newtable(L);
    for (std::size_t at = 0; at < calls.size(); ++at) {
        pushMapId(L, MapList::Sos, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированная с 1"
    }
    return 1;
}

int cartographerGetSosInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMapAt(L, 1, MapList::Sos);
    const FixtureSos* const call = which.has_value() ? mapsOf(L).call(*which) : nullptr;
    if (call == nullptr)
        return 0;
    lua_newtable(L);
    pushMapId(L, MapList::Sos, *which);
    lua_setfield(L, -2, "id");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"durationMs", call->durationMs}, {"remainingMs", call->remainingMs}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    pushWString(L, call->requesterName);
    lua_setfield(L, -2, "requesterName");
    pushWString(L, call->message);
    lua_setfield(L, -2, "message");
    // "zonesMapId: ObjectId or nil - идентификатор интерфейсной карты, где
    // поставлен объект, если она найдена." An addon draws the dot only when the
    // call is on the map it is drawing (ModernUI compares this against the
    // minimap's own id), so a call on a map the catalogue does not describe
    // says so by leaving the field out.
    if (const std::optional<std::size_t> map = mapsOf(L).mapNamed(call->zonesMap)) {
        pushMapId(L, MapList::ZonesMap, *map);
        lua_setfield(L, -2, "zonesMapId");
    }
    pushGamePosition(L, call->posX, call->posY, call->posZ);
    lua_setfield(L, -2, "position");
    return 1;
}

// ---- objects.* : what is being followed in the zone -------------------------

int objectsGetTracks(lua_State* L) {
    const std::vector<FixtureTrack>& tracks = mapsOf(L).tracks();
    lua_newtable(L);
    for (std::size_t at = 0; at < tracks.size(); ++at) {
        pushMapId(L, MapList::Track, at);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированный с 0 список"
    }
    return 1;
}

int objectsGetTrackInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMapAt(L, 1, MapList::Track);
    const FixtureTrack* const track = which.has_value() ? mapsOf(L).track(*which) : nullptr;
    if (track == nullptr)
        return 0;
    const WorldRoster::UnitSlot* const followed = unitNamed(L, track->unitName);
    lua_newtable(L);
    pushMapId(L, MapList::Track, *which);
    lua_setfield(L, -2, "id");
    if (followed != nullptr) {
        // "objectId: ObjectId or nil - идентификатор отслеживаемого объекта,
        // может отсутствовать": present exactly when the creature is in the
        // world, so a panel can target what it is drawing.
        pushObjectId(L, followed->id);
        lua_setfield(L, -2, "objectId");
    }
    pushWString(L, track->playerName);
    lua_setfield(L, -2, "playerName");
    pushWString(L, track->text);
    lua_setfield(L, -2, "text");
    pushLuaText(L, track->sysName);
    lua_setfield(L, -2, "sysName");
    // "level: number (integer) or 0" -- zero is the documented answer for a
    // track that follows something without one, so the field is always there.
    lua_pushinteger(L, followed != nullptr ? followed->unit.level : track->level);
    lua_setfield(L, -2, "level");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"durationMs", track->durationMs}, {"remainingMs", track->remainingMs}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    // "position or nil: GamePosition - координаты объекта, если можно
    // получить": the creature's own if it is here, the fixture's otherwise.
    if (followed != nullptr)
        pushGamePosition(L, followed->unit.posX, followed->unit.posY, followed->unit.posZ);
    else
        pushGamePosition(L, track->posX, track->posY, track->posZ);
    lua_setfield(L, -2, "position");
    return 1;
}

} // namespace

void installMapLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installLibrary(
        L, "cartographer",
        {{"GetMapBlocks", cartographerGetMapBlocks},
         {"GetMapBlockInfo", cartographerGetMapBlockInfo},
         {"GetZonesMapId", cartographerGetZonesMapId},
         {"GetZonesMapInfo", cartographerGetZonesMapInfo},
         {"GetCurrentZoneInfo", cartographerGetCurrentZoneInfo},
         {"GetCurrentMapInfo", cartographerGetCurrentMapInfo},
         {"GetCurrentZoneAttributes", cartographerGetCurrentZoneAttributes},
         {"IsCurrentZoneAnonymizedMap", cartographerCurrentMapIs<MapTrait::Anonymized>},
         {"IsCurrentZoneRiftMap", cartographerCurrentMapIs<MapTrait::Rift>},
         {"IsOnCommon", cartographerCurrentMapIs<MapTrait::Common>},
         {"GetMapMarkers", cartographerGetMapMarkers},
         {"GetMarkerInfo", cartographerGetMarkerInfo},
         {"GetMapMarkerObjects", cartographerGetMapMarkerObjects},
         {"GetCurrentMapModifiers", cartographerGetCurrentMapModifiers},
         {"GetMapModifierValuedObject", cartographerGetMapModifierValuedObject},
         {"GetMapModifierInfo", cartographerGetMapModifierInfo},
         {"GetMapGeodata", cartographerGetMapGeodata},
         {"GetObjectGeodata", cartographerGetObjectGeodata},
         {"GetQuestGeodata", cartographerGetQuestGeodata},
         {"GetQuestObjectiveGeodata", cartographerGetQuestObjectiveGeodata},
         {"GetZonesMapQuests", cartographerGetZonesMapQuests<QuestImportance::Important>},
         {"GetZonesMapLowQuests", cartographerGetZonesMapQuests<QuestImportance::Low>},
         {"IsFinalQuestCompleted", cartographerIsFinalQuestCompleted},
         {"CanNavigateToPoint", cartographerCanNavigateToPoint},
         {"GetSosObjects", cartographerGetSosObjects},
         {"GetSosInfo", cartographerGetSosInfo}});

    installLibrary(L, "objects",
                   {{"GetTracks", objectsGetTracks}, {"GetTrackInfo", objectsGetTrackInfo}});

    installLibrary(L, "rules", {{"GetZonesMaps", rulesGetZonesMaps}});
}

} // namespace aoui::emu
