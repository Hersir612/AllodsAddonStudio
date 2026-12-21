#include "emu/host_world.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <QDate>
#include <QDateTime>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QTime>
#include <QTimeZone>
#include <lua.hpp>

#include "base/contracts.h"
#include "base/narrow_number.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/host_account.h"
#include "emu/host_astral.h"
#include "emu/host_avatar.h"
#include "emu/host_battle.h"
#include "emu/host_catalogues.h"
#include "emu/host_chargen.h"
#include "emu/host_chat.h"
#include "emu/host_common.h"
#include "emu/host_conditions.h"
#include "emu/host_craft.h"
#include "emu/host_creature.h"
#include "emu/host_enchant.h"
#include "emu/host_guild.h"
#include "emu/host_guildhall.h"
#include "emu/host_items.h"
#include "emu/host_map.h"
#include "emu/host_mentor.h"
#include "emu/host_mounts.h"
#include "emu/host_npc.h"
#include "emu/host_options.h"
#include "emu/host_order.h"
#include "emu/host_party.h"
#include "emu/host_quests.h"
#include "emu/host_queue.h"
#include "emu/host_rest.h"
#include "emu/host_rules.h"
#include "emu/host_services.h"
#include "emu/host_sheet.h"
#include "emu/host_ships.h"
#include "emu/host_social.h"
#include "emu/host_spells.h"
#include "emu/host_talents.h"
#include "emu/host_trade.h"
#include "emu/host_world_parts.h"
#include "emu/indexing.h"
#include "emu/input_journal.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/sound_2d.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_guild.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_npc.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "emu/world_rules.h"
#include "emu/world_ships.h"
#include "emu/world_social.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

constexpr const char* kHostKey = "aoui.world";
constexpr const char* kUniqueIdMeta = "aoui.world.uniqueid";
constexpr const char* kUniqueIdCache = "aoui.world.uniqueids";

using ObjectKey = std::tuple<std::size_t, std::size_t, std::size_t, std::uint64_t>;

[[nodiscard]] ObjectKey keyOf(const ObjectSubject& object) {
    // The variant and its coordinates distinguish every world object.
    return std::visit(
        [&object](const auto& subject) -> ObjectKey {
            using Held = std::decay_t<decltype(subject)>;
            const std::size_t kind = object.index();
            if constexpr (std::is_same_v<Held, CreatureRef>)
                return {kind, index(subject.unit), 0, 0};
            else if constexpr (std::is_same_v<Held, BuffRef>)
                return {kind, index(subject.unit), index(subject.buff) + 1, 0};
            else if constexpr (std::is_same_v<Held, ItemRef>)
                return {kind, index(subject.item), 0, 0};
            else if constexpr (std::is_same_v<Held, MountRef>)
                return {kind, subject.mount, 0, 0};
            else if constexpr (std::is_same_v<Held, MountSkinRef>)
                return {kind, subject.mount, subject.skin + 1, 0};
            else if constexpr (std::is_same_v<Held, TitleRef>)
                return {kind, index(subject.unit), subject.title + 1, 0};
            else if constexpr (std::is_same_v<Held, GuildMemberRef>)
                return {kind, subject.member, 0, 0};
            else if constexpr (std::is_same_v<Held, QuestObjectiveRef>)
                return {kind, subject.quest, subject.objective + 1, 0};
            else if constexpr (std::is_same_v<Held, ShipRef>)
                return {kind, subject.ship, 0, 0};
            else if constexpr (std::is_same_v<Held, ShipDeviceRef>)
                return {kind, subject.ship, subject.device + 1, subject.generation};
            else if constexpr (std::is_same_v<Held, RuleEventRef>)
                return {kind, subject.entry, 0, 0};
            else if constexpr (std::is_same_v<Held, QueueEventRef>)
                return {kind, subject.entry, 0, 0};
            else if constexpr (std::is_same_v<Held, MentorRef>)
                return {kind, subject.entry, 0, 0};
            else if constexpr (std::is_same_v<Held, QuestionRef>)
                return {kind, subject.entry, 0, 0};
            else if constexpr (std::is_same_v<Held, LootBagRef>)
                return {kind, 0, 0, 0};
            else if constexpr (std::is_same_v<Held, LootRollRef>)
                return {kind, subject.roll, 0, 0};
            else if constexpr (std::is_same_v<Held, SceneCharacterRef>)
                // A scene figure is its ROLE and nothing else: there is one
                // primary, one pet, and the two trio companions.
                return {kind, static_cast<std::size_t>(std::to_underlying(subject.role)), 0, 0};
            else
                // Every entry ref keys on (which list, which entry): the kind
                // is part of the identity, not a tag beside it.
                return {kind, static_cast<std::size_t>(std::to_underlying(subject.kind)),
                        subject.entry + 1, 0};
        },
        object);
}

int uniqueIdToString(lua_State* L) {
    const auto value = uniqueIdValueAt(L, 1);
    lua_pushfstring(L, "UniqueId(%s)", value ? std::to_string(*value).c_str() : "?");
    return 1;
}

int uniqueIdEquals(lua_State* L) {
    const auto left = uniqueIdValueAt(L, 1);
    lua_pushboolean(L, left.has_value() && left == uniqueIdValueAt(L, 2) ? 1 : 0);
    return 1;
}

} // namespace

// Shared with the split-out host_world_*.cpp files (declared in
// host_world_parts.h); the bodies are unchanged, only the linkage moved.
[[nodiscard]] WorldHost& hostOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kHostKey);
    auto* const host = static_cast<WorldHost*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return *host;
}

const ObjectSubject* objectIdAt(lua_State* L, int at) {
    if (lua_type(L, at) != LUA_TNUMBER)
        return nullptr;
    const auto id = intFromStack(L, at);
    if (id <= 0 || lua_tonumber(L, at) != id)
        return nullptr;
    const auto& objects = hostOf(L).objectsById_;
    const auto found = objects.find(id);
    return found == objects.end() ? nullptr : &found->second;
}

std::optional<std::int64_t> uniqueIdValueAt(lua_State* L, int at) {
    if (lua_type(L, at) != LUA_TUSERDATA || lua_objlen(L, at) != sizeof(std::int64_t) ||
        lua_getmetatable(L, at) == 0)
        return std::nullopt;
    luaL_getmetatable(L, kUniqueIdMeta);
    const bool matches = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return matches ? std::optional{*static_cast<const std::int64_t*>(lua_touserdata(L, at))}
                   : std::nullopt;
}

WorldHost& worldOf(lua_State* L) { return hostOf(L); }


void installLibrary(lua_State* L, const char* library,
                    std::initializer_list<std::pair<const char*, lua_CFunction>> functions) {
    lua_getglobal(L, library);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        // Was a silent return, and silence is the wrong answer as the number of
        // installer files grows: a mistyped library name gives a file that
        // compiles, links, runs and registers nothing at all, and the only
        // symptom is coverage that does not move. Say it once instead.
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::Unimplemented,
                           .subject = QString::fromUtf8(library),
                           .text = QStringLiteral("no library '%1' to install into -- the API "
                                                  "list does not declare it")
                                       .arg(QString::fromUtf8(library))});
        return;
    }
    for (const auto& [name, fn] : functions) {
        // Whatever is already there must be the wall's stub. Anything else means
        // two installers registered the same name and the later one wins
        // silently -- which is a wrong answer nobody would think to look for.
        lua_pushstring(L, name);
        lua_rawget(L, -2);
        const bool taken = !lua_isnil(L, -1) && !isUnimplementedStub(L, -1);
        lua_pop(L, 1);
        if (taken)
            logLine(L, LogLine{.level = LogLine::Level::Warning,
                               .kind = LogLine::Kind::Unimplemented,
                               .subject = QStringLiteral("%1.%2")
                                              .arg(QString::fromUtf8(library),
                                                   QString::fromUtf8(name)),
                               .text = QStringLiteral("%1.%2 is installed twice -- the later "
                                                      "registration wins")
                                           .arg(QString::fromUtf8(library),
                                                QString::fromUtf8(name))});
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_pop(L, 1);
}

void pushObjectId(lua_State* L, ObjectSubject subject) {
    auto& host = hostOf(L);
    const auto key = keyOf(subject);
    auto found = host.objectIds_.find(key);
    if (found == host.objectIds_.end()) {
        if (host.lastObjectId_ == std::numeric_limits<int>::max()) {
            lua_pushnil(L);
            return;
        }
        const int id = host.lastObjectId_ + 1;
        host.objectsById_.emplace(id, subject);
        auto rollback = qScopeGuard([&host, id] { host.objectsById_.erase(id); });
        found = host.objectIds_.emplace(key, id).first;
        host.lastObjectId_ = id;
        rollback.dismiss();
    }
    lua_pushinteger(L, found->second);
}

void WorldHost::forgetItemObject(ItemId id) {
    const auto found = objectIds_.find(keyOf(ObjectSubject{ItemRef{.item = id}}));
    if (found != objectIds_.end()) {
        objectsById_.erase(found->second);
        objectIds_.erase(found);
    }
}

void pushUniqueId(lua_State* L, SlotId unit) {
    pushUniqueIdValue(L, static_cast<std::int64_t>(index(unit)) + 1);
}

void pushUniqueIdValue(lua_State* L, std::int64_t id) {
    const auto key = std::to_string(id);
    lua_getfield(L, LUA_REGISTRYINDEX, kUniqueIdCache);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kUniqueIdCache);
    }
    lua_getfield(L, -1, key.c_str());
    if (lua_type(L, -1) != LUA_TUSERDATA) {
        lua_pop(L, 1);
        auto* const storage = static_cast<std::int64_t*>(lua_newuserdata(L, sizeof(id)));
        std::construct_at(storage, id);
        if (luaL_newmetatable(L, kUniqueIdMeta) != 0) {
            lua_pushliteral(L, "UniqueId");
            lua_setfield(L, -2, "apitype");
            lua_pushcfunction(L, uniqueIdToString);
            lua_setfield(L, -2, "__tostring");
            lua_newtable(L);
            lua_pushcfunction(L, uniqueIdEquals);
            lua_setfield(L, -2, "IsEqual");
            lua_pushcfunction(L, +[](lua_State* state) {
                lua_pushboolean(state, uniqueIdValueAt(state, 1).has_value() ? 1 : 0);
                return 1;
            });
            lua_setfield(L, -2, "IsValid");
            lua_pushcfunction(L, +[](lua_State* state) {
                const auto value = uniqueIdValueAt(state, 1);
                if (!value)
                    return 0;
                lua_pushnumber(state, static_cast<lua_Number>(*value));
                return 1;
            });
            lua_setfield(L, -2, "GetInstanceId");
            lua_setfield(L, -2, "__index");
        }
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -1);
        lua_setfield(L, -3, key.c_str());
    }
    lua_remove(L, -2);
}

void pushMountedDeviceList(lua_State* L, const ShipWorld& ships, std::optional<std::size_t> ship) {
    lua_newtable(L);
    const auto* hull = ship ? ships.at(*ship) : nullptr;
    if (hull == nullptr)
        return;
    int position = 0;
    for (std::size_t at = 0; at < hull->devices.size(); ++at)
        if (const auto ref = ships.mountedId(*ship, at)) {
            pushShipDeviceId(L, *ref);
            lua_rawseti(L, -2, ++position);
        }
}

std::optional<ObjectSubject> objectSubjectAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    return handle == nullptr ? std::nullopt : std::optional<ObjectSubject>(*handle);
}

std::optional<SlotId> objectIdUnitAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const creature = std::get_if<CreatureRef>(handle);
    return creature == nullptr ? std::nullopt : std::optional<SlotId>(creature->unit);
}

std::optional<ItemId> objectIdItemAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const item = std::get_if<ItemRef>(handle);
    return item == nullptr ? std::nullopt : std::optional<ItemId>(item->item);
}

std::optional<MountRef> objectIdMountAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const mount = std::get_if<MountRef>(handle);
    return mount == nullptr ? std::nullopt : std::optional<MountRef>(*mount);
}

std::optional<LootRollRef> objectIdLootRollAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const roll = std::get_if<LootRollRef>(handle);
    return roll == nullptr ? std::nullopt : std::optional<LootRollRef>(*roll);
}

std::optional<CatalogueEntryRef> objectIdCatalogueAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<CatalogueEntryRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<CatalogueEntryRef>(*entry);
}

std::optional<SceneCharacterRef> objectIdSceneCharacterAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const figure = std::get_if<SceneCharacterRef>(handle);
    return figure == nullptr ? std::nullopt : std::optional<SceneCharacterRef>(*figure);
}

std::optional<MapEntryRef> objectIdMapAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<MapEntryRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<MapEntryRef>(*entry);
}

std::optional<std::size_t> objectIdMapAt(lua_State* L, int at, MapList kind) {
    const std::optional<MapEntryRef> entry = objectIdMapAt(L, at);
    return entry.has_value() && entry->kind == kind ? std::optional<std::size_t>(entry->entry)
                                                    : std::nullopt;
}

std::optional<OptionEntryRef> objectIdOptionAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<OptionEntryRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<OptionEntryRef>(*entry);
}

std::optional<std::size_t> objectIdOptionAt(lua_State* L, int at, OptionLevel level) {
    const std::optional<OptionEntryRef> entry = objectIdOptionAt(L, at);
    return entry.has_value() && entry->kind == level ? std::optional<std::size_t>(entry->entry)
                                                     : std::nullopt;
}

std::optional<std::size_t> objectIdRuleEventAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<RuleEventRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<std::size_t>(entry->entry);
}

const WorldRoster::UnitSlot* unitNamed(lua_State* L, const QString& name) {
    if (name.isEmpty())
        return nullptr;
    for (const WorldRoster::UnitSlot* const slot : worldOf(L).roster().live())
        if (slot->unit.name == name)
            return slot;
    return nullptr;
}

std::optional<std::size_t> objectIdBattleAt(lua_State* L, int at, BattleList kind) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<BattleEntryRef>(handle);
    return entry != nullptr && entry->kind == kind ? std::optional<std::size_t>(entry->entry)
                                                   : std::nullopt;
}

std::optional<std::size_t> objectIdQuestListAt(lua_State* L, int at, QuestList kind) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<QuestListRef>(handle);
    return entry != nullptr && entry->kind == kind ? std::optional<std::size_t>(entry->entry)
                                                   : std::nullopt;
}

std::optional<std::size_t> objectIdSheetAt(lua_State* L, int at, SheetList kind) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<SheetEntryRef>(handle);
    return entry != nullptr && entry->kind == kind ? std::optional<std::size_t>(entry->entry)
                                                   : std::nullopt;
}

std::optional<std::size_t> objectIdNpcAt(lua_State* L, int at, NpcList kind) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<NpcEntryRef>(handle);
    return entry != nullptr && entry->kind == kind ? std::optional<std::size_t>(entry->entry)
                                                   : std::nullopt;
}

std::optional<std::size_t> objectIdQuestionAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<QuestionRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<std::size_t>(entry->entry);
}

std::optional<std::size_t> objectIdAstralAt(lua_State* L, int at, AstralList kind) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<AstralEntryRef>(handle);
    return entry != nullptr && entry->kind == kind ? std::optional<std::size_t>(entry->entry)
                                                   : std::nullopt;
}

std::optional<std::size_t> objectIdHangarAt(lua_State* L, int at, HangarList kind) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<HangarEntryRef>(handle);
    return entry != nullptr && entry->kind == kind ? std::optional<std::size_t>(entry->entry)
                                                   : std::nullopt;
}

std::optional<std::size_t> objectIdQueueEventAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<QueueEventRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<std::size_t>(entry->entry);
}

std::optional<std::size_t> objectIdMentorAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<MentorRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<std::size_t>(entry->entry);
}

std::optional<ServiceEntryRef> objectIdServiceAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<ServiceEntryRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<ServiceEntryRef>(*entry);
}

std::optional<SocialEntryRef> objectIdSocialAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const entry = std::get_if<SocialEntryRef>(handle);
    return entry == nullptr ? std::nullopt : std::optional<SocialEntryRef>(*entry);
}

std::optional<ShipRef> objectIdShipAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const ship = std::get_if<ShipRef>(handle);
    return ship == nullptr ? std::nullopt : std::optional<ShipRef>(*ship);
}

std::optional<ShipDeviceRef> objectIdShipDeviceAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const device = std::get_if<ShipDeviceRef>(handle);
    return device == nullptr ? std::nullopt : std::optional<ShipDeviceRef>(*device);
}

std::optional<QuestObjectiveRef> objectIdQuestObjectiveAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const objective = std::get_if<QuestObjectiveRef>(handle);
    return objective == nullptr ? std::nullopt : std::optional<QuestObjectiveRef>(*objective);
}

std::optional<GuildMemberRef> objectIdGuildMemberAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const member = std::get_if<GuildMemberRef>(handle);
    return member == nullptr ? std::nullopt : std::optional<GuildMemberRef>(*member);
}

std::optional<MountSkinRef> objectIdMountSkinAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return std::nullopt;
    const auto* const skin = std::get_if<MountSkinRef>(handle);
    return skin == nullptr ? std::nullopt : std::optional<MountSkinRef>(*skin);
}

WorldHost::WorldHost(EventBus& bus, WorldFixture fixture)
    : bus_(BusFanout{bus}), roster_(std::move(fixture)),
      // Declared after the roster, so the fixture is already moved in.
      mounts_(roster_.settings().stable), guild_(roster_.settings().guildRoster),
      quests_(roster_.settings().quests), ships_(roster_.settings().hangar),
      social_(roster_.settings().friends, roster_.settings().ignored),
      services_(roster_.settings()),
      maps_(roster_.settings().mapBlocks, roster_.settings().zonesMaps,
            roster_.settings().mapMarkers, roster_.settings().mapModifiers,
            roster_.settings().sosObjects, roster_.settings().tracks, roster_.settings().mapSysName,
            roster_.settings().mapName, roster_.settings().sysZoneName),
      options_(roster_.settings().optionPages, roster_.settings().optionGroups,
               roster_.settings().optionBlocks, roster_.settings().options),
      rules_(roster_.settings().ruleEvents, roster_.settings().wishmasters,
             roster_.settings().billingBonuses),
      order_(roster_.settings().orders, roster_.settings().orderBonuses,
             roster_.settings().orderPrestige, roster_.settings().orderRating,
             roster_.settings().joinedOrder, roster_.settings().orderVoteWeight,
             roster_.settings().orderMaxVotes, roster_.settings().orderBonusDurationDays,
             roster_.settings().orderScore, roster_.settings().orderTopPosition,
             roster_.settings().orderActiveBonus, roster_.settings().orderTrainingEvent,
             roster_.settings().orderRatingEvent, roster_.settings().orderSeasonStart),
      mentors_(roster_.settings()), battles_(roster_.settings()), queues_(roster_.settings()),
      accounts_(roster_.settings().account), sheet_(roster_.settings().sheet),
      catalogues_(roster_.settings().lots, roster_.settings().wardrobe, roster_.settings().medals,
                  roster_.settings().tutorials, roster_.settings().boardSections,
                  roster_.settings().boardPosts),
      craft_(roster_.settings().forgeRecipes, roster_.settings().diceRecipes,
             roster_.settings().forgeTierOrder, roster_.settings().craftQualification,
             roster_.settings().diceSlots, roster_.settings().diceRerolls,
             roster_.settings().maxLockedDices, roster_.settings().maxRecipeLevel,
             roster_.settings().diceValues),
      chargen_(roster_.settings().chargenFactions, roster_.settings().remorts,
               roster_.settings().soulNodes, roster_.settings().soulEdges,
               roster_.settings().selectedSoulTalents, roster_.settings().chargenVariationCounts,
               roster_.settings().chargenGrowthCount, roster_.settings().soulGraphVersion,
               roster_.settings().soulMaxLevel, roster_.settings().soulMinLevel,
               roster_.settings().soulRerollPrice),
      // Seeded from the world, not from a clock: see randomBetween().
      rng_(static_cast<std::mt19937::result_type>(roster_.settings().epochMs)) {
    avatar().maxHealth = std::max(1, avatar().maxHealth);
    avatar().health = avatar().dead ? 0 : std::clamp(avatar().health, 0, avatar().maxHealth);
    const auto leader = [this](const QString& name, Role role) -> std::optional<SlotId> {
        const auto id = roster_.uniqueUnitNamed(name);
        return id && roster_.find(*id)->role == role ? id : std::nullopt;
    };
    groupLeader_ = leader(settings().groupLeader, Role::Group);
    raidLeader_ = leader(settings().raidLeader, Role::Raid);
    target_ = roster_.fixtureTargetId(); // a fixture with a target starts on it
    announcedTargetOfTarget_ = targetOfTargetSlot();
    for (const auto& held : roster_.find(roster_.avatarId())->buffs)
        acceptProc(roster_.avatarId(), held.id, held.buff);
    const int device = settings().activeUsableDevice;
    if (const auto ship = ships_.active(); ship && device >= 0)
        usedDevice_ = ships_.mountedId(*ship, static_cast<std::size_t>(device));
    personal_.attach(&roster_);
    resources_.loadGoals(settings().allodsGoals);
    // Items get their ids in the order the fixture lists them, so two runs of
    // one fixture agree about every id -- the same promise the roster makes.
    items_.load(roster_.settings().containers, roster_.settings().equipment);
    for (const auto& sample : settings().craftSamples)
        if (!craftSamples_.contains(sample.sysName))
            craftSamples_.emplace(sample.sysName, items_.addLoose(sample));
    workshopSkill_ = settings().sheet.activeCraftingSkill;
    items_.loadPowered(roster_.settings().poweredWeapons);
    loadLootIfReady();
    catalogues_.setTutorialCategories(roster_.settings().tutorialCategories);
    catalogues_.setBoardRules(
        CatalogueWorld::BoardRules{.postLimit = roster_.settings().boardPostLimit,
                                   .postCurrency = roster_.settings().boardPostCurrency,
                                   .postPrice = roster_.settings().boardPostPrice,
                                   .operationInProgress = roster_.settings().boardOperation});
    quests_.load(roster_.settings().questShares, roster_.settings().secrets);
    // The mount loans a fixture starts with. Built here rather than in either
    // world, because a loan names a MOUNT and a FRIEND and neither world knows
    // the other -- and a borrowed mount is a fact about the friendship, not
    // about the animal.
    std::vector<SocialWorld::MountLoan> loans;
    for (std::size_t at = 0; at < mounts_.count(); ++at)
        if (const QString& lender = mounts_.at(at)->borrowedFrom; !lender.isEmpty())
            loans.push_back(SocialWorld::MountLoan{.mount = at, .borrower = {}, .lender = lender});
    social_.loadLoans(std::move(loans));
    services_.loadMail(items_);
    // What the ship's navigator starts out watching and zoomed on. The zoom is
    // the pair the fixture already had (observedTransport / observedAstralUnit,
    // which avatar.GetObserved* answer with); the target is its own name, and
    // it is a ship OR an astral unit, so it lands in whichever half it resolves
    // against.
    navZoom_ = NavigatorMark{.transport = roster_.settings().observedTransport,
                             .astral = roster_.settings().observedAstralUnit};
    if (const QString& watched = roster_.settings().navigatorTarget; !watched.isEmpty()) {
        const bool aShip = std::ranges::any_of(
            ships_.hangar().ships,
            [&watched](const FixtureShip& one) { return one.name == watched; });
        navTarget_ = aShip ? NavigatorMark{.transport = watched, .astral = {}}
                           : NavigatorMark{.transport = {}, .astral = watched};
    }
    // After the items: a vendor's wares are items of the world that nobody
    // owns, and the NPC world mints them through the item world.
    npc_.load(items_, roster_.settings().npc);
    syncNpcService();
    services_.seedPanels(settings(), items_, activeBuildIndex(), avatar().className);
    const auto& guild = guild_.guild();
    for (const auto grants : {std::span(guild.abilityItems), std::span(guild.spellItems),
                              std::span(guild.titleItems), std::span(guild.lifestyleItems)}) {
        for (const auto& grant : grants) {
            if (grant.item.isEmpty() || items_.idBySysName(grant.item))
                continue;
            FixtureItem item{};
            item.sysName = grant.item;
            item.name = grant.item;
            // A grant can reference a world item that nobody carries.
            static_cast<void>(items_.addLoose(std::move(item)));
        }
    }
    // History and queue rewards expose item ObjectIds even when nobody
    // carries the item. Fixtures identify those items by their system name.
    const auto ensureItem = [this](const QString& name) {
        if (name.isEmpty() || items_.idBySysName(name))
            return;
        FixtureItem item{};
        item.sysName = name;
        item.name = name;
        static_cast<void>(items_.addLoose(std::move(item)));
    };
    for (const auto& operation : guild.itemOperations)
        ensureItem(operation.item);
    const auto ensureRewards = [&ensureItem](const FixtureQueueReward& reward) {
        for (const auto& item : reward.mandatoryItems)
            ensureItem(item);
        for (const auto& item : reward.alternativeItems)
            ensureItem(item);
    };
    for (const auto& player : settings().mentorPlayers)
        for (const auto& reward : player.rewards)
            ensureItem(reward.itemName);
    for (const auto& event : queues_.events())
        ensureRewards(event.reward);
    for (const auto& destination : queues_.destinations())
        ensureRewards(destination.reward);
    // A wardrobe entry is an item instance, separate from a copy of the
    // same resource in a bag. Keep the two identities distinct for itemLib.
    FixtureContainer closet{.slotType = ItemContainer::Checkroom};
    for (const auto& category : catalogues_.wardrobe())
        for (const auto& collection : category.collections)
            for (const auto& piece : collection.items) {
                FixtureItem item;
                item.sysName = piece.sysName;
                item.name = piece.name;
                item.imageRef = piece.icon;
                item.dressSlot = memberFromName<DressSlot>(kDressSlotNames, piece.dressSlot);
                item.quality = memberFromName<ItemQuality>(kItemQualityNames, piece.quality)
                                   .value_or(ItemQuality::Common);
                closet.filled.emplace_back(closet.size++, std::move(item));
            }
    if (closet.size > 0 && items_.contentsOf(ItemContainer::Checkroom).empty())
        items_.load({std::move(closet)}, {});
    loadExchange();
    seedItemResources(0);
    talents_.load(roster_.settings());
    // The hairdresser's half of the scene world: how the player's own characters
    // look, and what changing it costs.
    chargen_.loadAppearance(roster_.settings().appearance, roster_.settings().appearancePetIndex,
                            roster_.settings().changeRoomCosts);
    // A customization session, if the fixture put the run inside one. After the
    // items, because the slot it names has to be able to hold one of them.
    if (const std::optional<DressSlot> slot =
            memberFromName<DressSlot>(kDressSlotNames, roster_.settings().customizingSlot))
        bench_.beginSession(*slot);
    // The rest of the interface is watching the avatar and its target, as the
    // client's own frames do. Without this an addon that subscribes to damage
    // with no filter -- MSBT does exactly that -- would see nothing here while
    // seeing everything in the game.
    personal_.setBaseline(roster_.avatarId(), target_);
    bus_.setPersonalEvents(&personal_);
    // NB the fan-out is filled by the constructor's initialiser below rather
    // than here: setPersonalEvents has to reach the first bus, and a second one
    // that joins later gets it in alsoTellsEventsTo.
    // How many character scenes exist is a property of the world, fixed when
    // the world is: mission.GetMaxCharacterSceneCount answers from the same
    // number, so the table and the count cannot disagree.
    scenes_.resize(static_cast<std::size_t>(std::max(0, settings().maxCharacterScenes)));
    refreshContextActions();
}

void WorldHost::seedItemResources(std::size_t first) {
    // Include loose items created by vendors and service panels at startup.
    for (const auto& item : items_.entries().subspan(first)) {
        if (item.resourceIntId > 0)
            // Seed lookup by serialized ID before an addon asks for an item.
            static_cast<void>(resources_.intern(ResourceKind::Item, item.resourceId,
                                                ResourceInfo{.name = item.name,
                                                             .sysName = item.sysName,
                                                             .description = item.description,
                                                             .intId = item.resourceIntId}));
    }
}

// Source-bound loot belongs to one kill. Neither resurrection nor reloading a
// stock form can create another copy or restart the distribution clocks.
void WorldHost::loadLootIfReady() {
    if (lootLoadedAtMs_)
        return;
    if (!settings().loot.source.isEmpty()) {
        const auto source = lootSource();
        const auto* slot = source ? roster_.find(*source) : nullptr;
        if (!slot || !slot->unit.dead)
            return;
        lootOwner_ = source;
    }
    lootLoadedAtMs_ = nowMs();
    const auto first = items_.entries().size();
    items_.loadLoot(settings().loot);
    items_.loadRolls(settings().lootRolls, roster_);
    seedItemResources(first);
}

void WorldHost::install(LuaVm& vm) {
    lua_State* const L = vm.state();
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kHostKey);
    lua_pushstring(L, settings().localization.toUtf8().constData());
    lua_setfield(L, LUA_REGISTRYINDEX, "aoui.localization");

    // The ready-check states, declared here rather than left to the API wall.
    // The wall mints a distinct number for every documented constant, which is
    // enough for scripts that only compare them with each other -- but the poll
    // now REPORTS one of these in its members table, and a reported value that
    // does not equal the constant an addon compares it against is worse than no
    // subsystem at all. Same rule the drag-and-drop constants pay: whoever
    // reports a value declares it, beside the enum it comes from.
    for (const auto& [name, state] :
         std::initializer_list<std::pair<const char*, WorldHost::Ready>>{
             {"READY_CHECK_READY_STATE_UNKNOWN", WorldHost::Ready::Unknown},
             {"READY_CHECK_READY_STATE_READY", WorldHost::Ready::Yes},
             {"READY_CHECK_READY_STATE_NOT_READY", WorldHost::Ready::No},
         })
        vm.declareGlobal(name, [state = state](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(std::to_underlying(state)));
        });

    // The zone types, for the same reason and by the same rule: this world
    // answers unit.GetZonePvPType with one of them.
    for (const auto& [at, name] : std::views::enumerate(kZonePvPTypeNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
    // And the mana types, which unit.GetClass reports. These numbers are not
    // ours: the docs state them ("MANA_TYPE_MANA ( 0 )"), which is rare enough
    // to be worth saying out loud.
    for (const auto& [at, name] : std::views::enumerate(kManaTypeNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
    // And the unit qualities, which unit.GetQuality reports as a NUMBER.
    for (const auto& [at, name] : std::views::enumerate(kUnitQualityNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
    // And the sexes, which unit.GetSex reports as a number. Without these the
    // wall minted them as arbitrary sequence numbers while GetSex answered the
    // fixture's raw 1 or 2, so `info.sex == SEX_MALE` was false for every
    // character in the world -- the exact failure this rule exists to prevent.
    // The values follow the convention the fixture already used (1 male,
    // 2 female); the docs state no numbers for this family, as for almost all
    // of them, so only agreement between reporter and constant is available.
    // The client architecture, for the same reason: common.GetClientArch
    // REPORTS one of these, and addons index a table of bytecode variants by it.
    // WIN64 is what this build answers -- the vendored LuaJIT is GC64, and the
    // addons' own dumps carry the FR2 flag only a 64-bit VM loads.
    for (const auto& [name, value] : std::initializer_list<std::pair<const char*, lua_Integer>>{
             {"CLIENT_ARCH_WIN32", 0}, {"CLIENT_ARCH_WIN64", 1}})
        vm.declareGlobal(name, [value = value](lua_State* stateL) {
            lua_pushinteger(stateL, value);
        });

    for (const auto& [at, name] : std::views::enumerate(kSexNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });

    // The object.* / unit.* / avatar.* readers and the guild /
    // currencyExchange / userMods one-liners moved to host_world_units.cpp;
    // this call keeps their registration exactly where the tables stood.
    installWorldUnitLibraries(vm);
    // The bags and the wardrobe, with their four enum families. Last, because
    // it replaces two entries the unit and avatar tables above still carried.
    installItemLibraries(vm);
    installConditionLibraries(vm);
    installMountLibraries(vm);
    installGuildLibraries(vm);
    installGuildHallLibraries(vm);
    installQuestLibraries(vm);
    installChatAndProgressLibraries(vm);
    installShipLibraries(vm);
    installAstralLibraries(vm);
    installAccountLibraries(vm);
    installNpcLibraries(vm);
    installSheetLibraries(vm);
    installCreatureLibraries(vm);
    installPartyLibraries(vm);
    installSocialLibraries(vm);
    installTradeLibraries(vm);
    installAvatarLibraries(vm);
    // Last, so it can fill whatever the domain installers left.
    installSpellLibraries(vm);
    installServiceLibraries(vm);
    installCatalogueLibraries(vm);
    installCraftLibraries(vm);
    installEnchantLibraries(vm);
    installChargenLibraries(vm);
    installRemainingLibraries(vm);
    installTalentLibraries(vm);
    installMapLibraries(vm);
    // group.* / loot.* / raid.* / interaction / auction and the second
    // avatar entry moved to host_world_party.cpp; the call preserves their
    // place in the registration order (installLibrary overwrites, so the
    // order is the behaviour).
    installWorldPartyLibraries(vm);
    // soulProgressLib / mission.* / common.* moved to host_world_mission.cpp,
    // again in place.
    installWorldMissionLibraries(vm);
    // options.* is the client's SETTINGS screen, and host_options.cpp answers
    // for it now: the page/group/block/option tree, the three values every
    // option carries and the six writers that move them. This line used to
    // hold fifteen honest empties -- Universe walks the tree on startup to
    // find the party-to-raid switch and died on `pageIds[3]` when GetPageIds
    // answered nil.
    installOptionLibraries(vm);
    // The sound family: the two Create calls and the flag they answer to. After
    // the line above rather than beside the rest of common, because
    // IsSoundEnabled used to be a hard-coded `false` in host_common.cpp -- which
    // has no world to ask -- and is a fixture field now.
    installSoundLibraries(vm);
    installQueueLibraries(vm);
    installBattleLibraries(vm);
    installRuleLibraries(vm);
    installOrderLibraries(vm);
    installMentorLibraries(vm);
    // NB no mount.* here any more. The stable used to answer an empty list from
    // this line; host_mounts.cpp answers for it now, and the two registrations
    // overlapped until installLibrary's duplicate check said so. This is the
    // same trap the bags left behind once -- a stale placeholder outliving the
    // subsystem that replaced it -- and it is why that check exists.
}

std::int64_t WorldHost::nowMs() const { return bus_.nowMs(); }

std::optional<double> WorldHost::randomBetween(double low, double high) {
    if (!std::isfinite(high - low)) // false for a NaN or infinite end too
        return std::nullopt;
    if (low > high)
        std::swap(low, high);
    return std::uniform_real_distribution<double>(low, high)(rng_);
}

int WorldHost::randomBetween(int low, int high) {
    // "[min..max]" -- inclusive. A caller that hands them over the wrong way
    // round means the range between them, which is what the client's own
    // scripts assume when they compute both ends.
    if (low > high)
        std::swap(low, high);
    return std::uniform_int_distribution<int>(low, high)(rng_);
}

// A knob turn is an input like a click is, and a run that cannot be repeated
// without someone remembering which sliders they dragged is not repeatable.
// The bus is where a claim's ceiling is complained about (it has the log), and
// the world is where a claim is made from Lua. One hop rather than a second
// sink.


void WorldHost::noteKnob(InputEntry::Verb verb, int value) {
    if (recorder_)
        recorder_(InputEntry{.atMs = bus_.nowMs(), .verb = verb, .c = value});
}

void WorldHost::setHealth(int value) {
    setHealthOf(roster_.avatarId(), value);
    noteKnob(InputEntry::Verb::Health, avatar().health);
}

void WorldHost::setHealthOf(SlotId slot, int value) {
    WorldRoster::UnitSlot* const found = roster_.find(slot);
    if (found == nullptr)
        return; // whoever it was has left the world
    FixtureUnit& unit = found->unit;
    if (slot == roster_.avatarId() && unit.dead)
        return;
    const int before = unit.health;
    const int beforePercents = unit.healthPercent();
    unit.health = std::clamp(value, 0, unit.maxHealth);
    // The world changes BEFORE the event goes out: a handler that reads the
    // pool back has to agree with the delta it was handed. And the deltas are
    // what the docs name -- an addon that floats a "-1500" reads healthDelta,
    // one that redraws a bar reads object.GetHealthInfo.
    bus_.fire("EVENT_OBJECT_HEALTH_CHANGED",
               healthPayload(slot, unit.health - before,
                             unit.healthPercent() - beforePercents));
}

void WorldHost::startCheckingDiminishing(SlotId unit) {
    if (roster_.exists(unit))
        diminishingWatch_.insert(unit);
}

void WorldHost::setDiminishing(SlotId unit, const QString& group, int level) {
    auto* slot = roster_.find(unit);
    if (slot == nullptr || level < 0 || level > 3 ||
        !std::ranges::any_of(kDiminishingGroupNames, [&group](const char* name) {
            return group == QLatin1String(name);
        }))
        return;
    auto& list = slot->unit.diminishing;
    const auto found = std::ranges::find(list, group, &std::pair<QString, int>::first);
    if (found != list.end()) {
        if (found->second == level)
            return;
        found->second = level;
    } else {
        if (level == 0)
            return;
        list.emplace_back(group, level);
    }
    if (!diminishingWatch_.contains(unit))
        return;
    bus_.fire("EVENT_OBJECT_DIMINISHING_GROUP_CHANGED",
              EventPayload().set("objectId", ObjectRef{.unit = unit})
                            .set("group", ConstantRef{.name = group})
                            .set("level", std::int64_t{level}));
    bus_.fire("EVENT_OBJECT_DIMINISHING_CHANGED");
}

void WorldHost::setMana(int value) {
    if (avatar().manaType == ManaType::None)
        return;
    const int clamped = std::clamp(value, 0, avatar().maxMana);
    noteKnob(InputEntry::Verb::Mana, clamped);
    updateManaPool(roster_.avatarId(), clamped, std::nullopt);
}

void WorldHost::changeMana(SlotId caster, SlotId target, int amount) {
    const auto* slot = roster_.find(target);
    if (slot != nullptr && roster_.exists(caster)) {
        const auto value = std::clamp(std::int64_t{slot->unit.mana} + amount,
                                      std::int64_t{0}, std::int64_t{slot->unit.maxMana});
        updateManaPool(target, static_cast<int>(value), caster);
    }
}

void WorldHost::updateManaPool(SlotId target, int value, std::optional<SlotId> caster) {
    auto* slot = roster_.find(target);
    if (slot == nullptr || slot->unit.manaType == ManaType::None || slot->unit.mana == value)
        return;
    auto& unit = slot->unit;
    const auto delta = std::int64_t{value} - unit.mana;
    const int beforePercents = unit.manaPercent();
    const auto* source = caster ? roster_.find(*caster) : nullptr;
    const auto casterOwner = source == nullptr ? std::nullopt : source->owner;
    const auto targetOwner = slot->owner;
    unit.mana = value;
    const auto percentDelta = std::int64_t{unit.manaPercent() - beforePercents};
    if (target == roster_.avatarId())
        refreshContextActions();
    bus_.fire("EVENT_OBJECT_MANA_CHANGED", EventPayload()
                                               .about(target)
                                               .set("id", ObjectRef{.unit = target})
                                               .set("manaDelta", delta)
                                               .set("manaPercentsDelta", percentDelta));
    if (caster)
        bus_.fire("EVENT_MANA_RECEIVED",
                  EventPayload().about(target)
                      .participants(caster, casterOwner, targetOwner)
                      .set("unitId", ObjectRef{.unit = target})
                      .set("casterId", ObjectRef{.unit = *caster})
                      .set("addedMana", delta)
                      .set("isFall", false)
                      .set("isExploit", false));
}

void WorldHost::setRage(int value) {
    // "количество Гнева, от 0 до 100" -- the range is the docs', not ours.
    avatar().rage = std::clamp(value, 0, kMaxRage);
    noteKnob(InputEntry::Verb::Rage, avatar().rage);
    bus_.fire("EVENT_UNIT_RAGE_CHANGED",
               EventPayload().about(roster_.avatarId())
                   .set("unitId", ObjectRef{.unit = roster_.avatarId()}));
}

void WorldHost::setPvPFlag(PvPFlag flag) {
    avatar().pvpFlag = flag == PvPFlag::On;
    noteKnob(InputEntry::Verb::PvPFlag, avatar().pvpFlag ? 1 : 0);
    bus_.fire("EVENT_UNIT_PVP_FLAG_CHANGED",
               EventPayload().about(roster_.avatarId())
                   .set("unitId", ObjectRef{.unit = roster_.avatarId()}));
}

void WorldHost::setZone(const QString& zone, const QString& subZone) {
    roster_.settings().zoneName = zone;
    roster_.settings().subZoneName = subZone;
    if (recorder_)
        recorder_(InputEntry{.atMs = bus_.nowMs(),
                             .verb = InputEntry::Verb::Zone,
                             .text = zone + u'\t' + subZone});
    // Addons react to the event, not to the fixture; the client sends both the
    // client-side and the server-side zone change, and so do we.
    bus_.fire("EVENT_AVATAR_CLIENT_ZONE_CHANGED");
    bus_.fire("EVENT_AVATAR_ZONE_CHANGED");
}

void WorldHost::setTarget(std::optional<std::size_t> unitIndex) {
    // The dock and the journal count positions; everything inside counts
    // identities. Out of range clears the target rather than raising.
    setTargetSlot(unitIndex.has_value() ? roster_.at(*unitIndex) : std::nullopt);
}

void WorldHost::setTargetSlot(std::optional<SlotId> slot) {
    setTargetSlot(slot, TargetInput::Record);
}

void WorldHost::setTargetSlot(std::optional<SlotId> slot, TargetInput input) {
    if (death_.inRealm() && slot && slot != soulMaster_ && slot != roster_.avatarId())
        return;
    const auto previous = target_;
    target_ = slot.has_value() && roster_.exists(*slot) ? slot : std::nullopt;
    // Ending an inspection can synchronously select another unit. Record the
    // requested target before Lua runs so replay observes the same transition.
    if (input == TargetInput::Record) {
        const std::optional<std::size_t> position = targetIndex();
        noteKnob(InputEntry::Verb::Target,
                 position.has_value() ? static_cast<int>(*position) : -1);
    }
    // "При потере цели инспекция сбрасывается" -- and its own event says so.
    if (inspecting_.has_value() && inspecting_ != target_)
        endInspect();
    // The stock frames follow the target, so the baseline follows it too.
    personal_.setBaseline(roster_.avatarId(), target_);
    // "isTargetDead: boolean or nil - true, когда таргет поменялся в результате
    // его смерти, иначе nil". A knob turn is never a death.
    refreshContextActions();
    if (target_ && target_ != previous && target_ == lootSource() && lootAvailable())
        bus_.fire("EVENT_LOOT_BAG_SELECTED",
                  EventPayload{}.set("lootBagId", SubjectRef{.subject = LootBagRef{}}));
    bus_.fire("EVENT_AVATAR_TARGET_CHANGED", EventPayload());
    announceTargetOfTarget();
}

std::optional<SlotId> WorldHost::primaryTargetSlot(SlotId unit) const {
    if (unit == roster_.avatarId())
        return target_;
    const auto* slot = roster_.find(unit);
    if (slot == nullptr || !slot->primaryTarget || !roster_.exists(*slot->primaryTarget))
        return std::nullopt;
    return slot->primaryTarget;
}

std::optional<SlotId> WorldHost::targetOfTargetSlot() const {
    if (!target_ || *target_ == roster_.avatarId())
        return std::nullopt;
    return primaryTargetSlot(*target_);
}

void WorldHost::setPrimaryTargetSlot(SlotId unit, std::optional<SlotId> target) {
    auto* slot = roster_.find(unit);
    if (slot == nullptr || unit == roster_.avatarId() || (target && !roster_.exists(*target)))
        return;
    slot->primaryTarget = target;
    announceTargetOfTarget();
}

void WorldHost::announceTargetOfTarget() {
    const auto current = targetOfTargetSlot();
    if (std::exchange(announcedTargetOfTarget_, current) != current)
        bus_.fire("EVENT_AVATAR_TARGET_TARGET_CHANGED", EventPayload());
}

void WorldHost::setCombat(CombatState state) {
    noteKnob(InputEntry::Verb::Combat, state == CombatState::Fighting ? 1 : 0);
    applyCombat(state);
}

void WorldHost::applyCombat(CombatState state) {
    const bool fighting = state == CombatState::Fighting;
    const auto participants = std::views::concat(
        std::views::single(roster_.avatarId()),
        roster_.withRole(Role::Target) | std::views::transform(&WorldRoster::UnitSlot::id));
    std::vector<SlotId> changed;
    for (const SlotId id : participants) {
        auto* slot = roster_.find(id);
        AOUI_EXPECTS(slot != nullptr);
        if (slot->unit.inCombat != fighting) {
            slot->unit.inCombat = fighting;
            changed.push_back(id);
        }
    }
    for (const SlotId id : changed)
        if (roster_.exists(id))
            announceCombat(id, state);
}

void WorldHost::setCombatOf(SlotId unit, CombatState state) {
    WorldRoster::UnitSlot* const slot = roster_.find(unit);
    if (slot == nullptr || unit == roster_.avatarId() || slot->role == Role::Target)
        return;
    const bool fighting = state == CombatState::Fighting;
    if (slot->unit.inCombat == fighting)
        return; // the client says it when the state changes, not when it is restated
    slot->unit.inCombat = fighting;
    announceCombat(unit, state);
    const auto* pet = roster_.activePetOf(roster_.avatarId());
    if (pet && pet->id == unit)
        bus_.fire("EVENT_ACTIVE_PET_STATE_CHANGED");
}

namespace {
// A pet can keep attacking a different unit after its owner switches targets.
// End that attack only when the pet or its own victim leaves the fight.
void endPetAttack(WorldHost& world, SlotId lost) {
    const auto& roster = world.roster();
    const auto* pet = roster.activePetOf(roster.avatarId());
    if (!pet || (pet->id != lost && pet->primaryTarget != lost))
        return;
    const auto id = pet->id;
    world.setPrimaryTargetSlot(id, std::nullopt);
    if (!world.primaryTargetSlot(id))
        world.setCombatOf(id, WorldHost::CombatState::Idle);
}
} // namespace

SlotId WorldHost::spawn(FixtureUnit unit, Role role, std::optional<SlotId> owner) {
    const bool mayBecomeActivePet = role == Role::Follower && unit.pet && owner.has_value() &&
                                    roster_.activePetOf(*owner) == nullptr;
    const SlotId id = roster_.add(std::move(unit), role, owner);
    auto* const slot = roster_.find(id);
    AOUI_EXPECTS(slot != nullptr);
    slot->primaryTarget = roster_.uniqueUnitNamed(slot->unit.primaryTarget);
    if (!death_.inRealm())
        bus_.fire("EVENT_UNITS_CHANGED", EventPayload()
                                             .set("spawned", ObjectList{.units = {id}})
                                             .set("despawned", ObjectList{}));
    if (role == Role::Raid)
        announceMember(id, "EVENT_RAID_MEMBER_ADDED");
    else if (role == Role::Group) {
        if (roster_.withRole(Role::Group).size() == 1)
            bus_.fire("EVENT_GROUP_APPEARED");
        announceMember(id, "EVENT_GROUP_MEMBER_ADDED");
        bus_.fire("EVENT_GROUP_CHANGED");
    }
    if (role == Role::Follower)
        announceFollowers(owner);
    if (mayBecomeActivePet) {
        const auto* activePet = roster_.activePetOf(*owner);
        if (activePet != nullptr && activePet->id == id)
            announceActivePet(*owner);
        if (*owner == roster_.avatarId() && roster_.activePetOf(*owner))
            bus_.fire("EVENT_ACTIVE_PET_EXIST_CHANGED", EventPayload{}.set("lastType", 0));
    }
    return id;
}

void WorldHost::TransitionQueue::run(std::function<void()> command) {
    // Limit both queued work and a pair of listeners undoing one another
    // forever. A nested call appends work without growing the Lua stack.
    constexpr std::size_t kMaxChanges = 128;
    if (pending_.size() >= kMaxChanges)
        return;
    pending_.push_back(std::move(command));
    if (running_)
        return;
    const QScopedValueRollback dispatch(running_, true);
    for (std::size_t i = 0; i < kMaxChanges && !pending_.empty(); ++i) {
        const auto next = std::move(pending_.front());
        pending_.pop_front();
        next();
    }
    pending_.clear();
}

void WorldHost::despawn(SlotId unit) {
    const auto* slot = roster_.find(unit);
    if (slot != nullptr && (slot->role == Role::Group || slot->role == Role::Raid))
        partyChanges_.run([this, unit] { applyDespawn(unit); });
    else
        applyDespawn(unit);
}

void WorldHost::applyDespawn(SlotId unit) {
    if (unit == roster_.avatarId())
        return; // The avatar exists for the entire run; it cannot leave its own world.
    if (auto* delivery = protecting(unit)) {
        delivery->after.emplace_back([this, unit] { despawn(unit); });
        return;
    }
    const WorldRoster::UnitSlot* const slot = roster_.find(unit);
    if (slot == nullptr)
        return;
    const Role role = slot->role;
    const std::optional<SlotId> owner = slot->owner;
    // Told BEFORE the slot dies: the events carry the name, and that is the
    // point of carrying it -- an addon can say who left even though the id it
    // held no longer resolves to anyone.
    if (role == Role::Raid)
        announceMember(unit, "EVENT_RAID_MEMBER_REMOVED");
    else if (role == Role::Group)
        announceMember(unit, "EVENT_GROUP_MEMBER_REMOVED");

    const bool activePetChanged = [&] {
        if (role != Role::Follower || !owner)
            return false;
        const auto* active = roster_.activePetOf(*owner);
        return active != nullptr && active->id == unit;
    }();
    finishCast(unit);
    const bool removedSource = lootSource() == unit;
    roster_.remove(unit);
    endPetAttack(*this, unit);
    tickContacts(0);
    // During an exchange notification the remaining listeners still see the
    // current phase. announceExchange handles the lost partner on return.
    if (!dispatchingExchange_ && exchange_ && exchange_->partner == unit)
        finishExchange(ExchangeState::Lost);
    if (removedSource) {
        closeLootBag();
        announceLootAvailability();
    }
    refreshContextActions();
    checkReadyQuorum();
    if (target_ == unit)
        setTargetSlot(std::nullopt, TargetInput::AlreadyRecorded);
    else
        announceTargetOfTarget();
    if (!death_.inRealm())
        bus_.fire("EVENT_UNITS_CHANGED", EventPayload()
                                             .set("spawned", ObjectList{})
                                             .set("despawned", ObjectList{.units = {unit}}));
    if (role == Role::Follower)
        announceFollowers(owner);
    if (activePetChanged) {
        announceActivePet(*owner);
        if (*owner == roster_.avatarId()) {
            const auto& name = avatar().className;
            const int last = name == u"NECROMANCER" ? 1
                             : name == u"DRUID"     ? 2
                             : name == u"PSIONIC"   ? 3
                                                    : 0;
            bus_.fire("EVENT_ACTIVE_PET_EXIST_CHANGED", EventPayload{}.set("lastType", last));
        }
    }
    if (role == Role::Raid)
        bus_.fire("EVENT_RAID_CHANGED", EventPayload());
    else if (role == Role::Group) {
        if (roster_.withRole(Role::Group).empty())
            bus_.fire("EVENT_GROUP_DISAPPEARED");
        bus_.fire("EVENT_GROUP_CHANGED");
    }
}

void WorldHost::setVitality(SlotId unit, Vitality state) {
    WorldRoster::UnitSlot* const slot = roster_.find(unit);
    if (slot == nullptr || slot->unit.dead == (state == Vitality::Dead))
        return;
    const bool player = unit == roster_.avatarId();
    const bool leftRealm = player && death_.inRealm();
    if (player && death_.transitioning)
        return;
    {
        // Cleanup can fire Lua callbacks (for example, when a cast ends).
        // Publish the death before allowing any of them to start a new phase.
        const QScopedValueRollback guard(death_.transitioning, player || death_.transitioning);
        slot->unit.dead = state == Vitality::Dead;
        if (player) {
            death_.phase = DeathState::Phase::Outside;
            death_.offer.reset();
            death_.deadlineMs.reset();
            if (state == Vitality::Dead)
                resurrect_.reset();
            const int before = avatar().health;
            const int percent = avatar().healthPercent();
            avatar().health = state == Vitality::Dead ? 0 : avatar().maxHealth;
            if (leftRealm)
                leaveDeathRealm();
            announceCombatHealth(unit, avatar().health - before,
                                 avatar().healthPercent() - percent);
        }
        if (state == Vitality::Dead) {
            endPetAttack(*this, unit);
            finishCast(unit);
        }
        if (lootSource() == unit) {
            if (state == Vitality::Dead)
                loadLootIfReady();
            else
                closeLootBag();
            announceLootAvailability();
            advanceRolls();
        }
        refreshContextActions();
    }
    if (player) {
        announceDeath("EVENT_AVATAR_ALIVE_CHANGED",
                      EventPayload().set("alive", state == Vitality::Alive));
        if (leftRealm)
            bus_.fire("EVENT_RESPAWN_FROM_GRAVEYARD");
    }
    // A handler may already have moved the avatar off the ground.
    if (!leftRealm &&
        (!player || (!death_.inRealm() && avatar().dead == (state == Vitality::Dead)))) {
        EventPayload changed;
        changed.about(unit).set("unitId", ObjectRef{.unit = unit});
        if (player)
            announceDeath("EVENT_UNIT_DEAD_CHANGED", changed);
        else
            bus_.fire("EVENT_UNIT_DEAD_CHANGED", changed);
    }
}

void WorldHost::createRaid(RaidSize size) {
    partyChanges_.run([this, size] { applyCreateRaid(size); });
}

void WorldHost::applyCreateRaid(RaidSize size) {
    if (!canCommand(Party::Group))
        return;
    // The party becomes the raid's first subgroup, which is where the client
    // puts the avatar and everyone who was standing with it.
    for (const WorldRoster::UnitSlot* const member : roster_.withRole(Role::Group)) {
        WorldRoster::UnitSlot* const slot = roster_.find(member->id);
        slot->role = Role::Raid;
        slot->raidGroup = 0;
    }
    // The small raid has twelve seats. For a full raid use the same number
    // of subgroups as the shipped raid fixture.
    constexpr int kSmallGroups = 2;
    constexpr int kFullGroups = 5;
    roster_.setRaidGroupCount(size == RaidSize::Small ? kSmallGroups : kFullGroups);
    setLeader(Party::Raid, roster_.avatarId());
    bus_.fire("EVENT_GROUP_CONVERTED");
    bus_.fire("EVENT_RAID_APPEARED");
    bus_.fire("EVENT_RAID_CHANGED", EventPayload());
}

void WorldHost::disbandRaid() {
    partyChanges_.run([this] { applyDisbandRaid(); });
}

void WorldHost::applyDisbandRaid() {
    if (!canCommand(Party::Raid))
        return;
    const auto members = roster_.withRole(Role::Raid);
    // Keep the entire transition together when a combat event still needs
    // one of the departing members to be addressable by its original id.
    for (const auto* member : members) {
        if (member->raidGroup == 0)
            continue;
        if (auto* delivery = protecting(member->id)) {
            delivery->after.emplace_back([this] { disbandRaid(); });
            return;
        }
    }
    // Everyone in the avatar's own subgroup stays with it as a party; the rest
    // of the raid is no longer anybody the addon should draw.
    std::vector<SlotId> leaving;
    for (const auto* member : members) {
        if (member->raidGroup == 0) {
            WorldRoster::UnitSlot* const slot = roster_.find(member->id);
            slot->role = Role::Group;
            slot->raidGroup = -1;
        } else {
            leaving.push_back(member->id);
        }
    }
    for (const SlotId id : leaving)
        applyDespawn(id);
    raidActions_.clear();
    roster_.setRaidGroupCount(0); // there is no raid to have subgroups
    bus_.fire("EVENT_RAID_DISAPPEARED");
    if (!roster_.withRole(Role::Group).empty())
        bus_.fire("EVENT_GROUP_CONVERTED");
    bus_.fire("EVENT_RAID_CHANGED", EventPayload());
}

void WorldHost::removeMember(SlotId unit) {
    despawn(unit);
}

namespace {
struct CombatantView {
    std::reference_wrapper<int> health;
    int limit{};
    QString name{};
    std::optional<SlotId> owner{};
};

[[nodiscard]] std::optional<CombatantView> combatant(WorldHost& world, CombatTarget target) {
    if (const auto* unit = std::get_if<SlotId>(&target)) {
        if (auto* slot = world.roster().find(*unit))
            return CombatantView{.health = slot->unit.health,
                                 .limit = slot->unit.maxHealth,
                                 .name = slot->unit.name,
                                 .owner = slot->owner};
    } else {
        const auto ref = std::get<ShipDeviceRef>(target);
        if (auto* device = world.ships().mountedDevice(ref))
            return CombatantView{.health = device->health,
                                 .limit = device->maxHealth,
                                 .name = device->name,
                                 .owner = std::nullopt};
    }
    return std::nullopt;
}

[[nodiscard]] EventValue combatId(CombatTarget target) {
    if (const auto* unit = std::get_if<SlotId>(&target))
        return ObjectRef{.unit = *unit};
    return SubjectRef{.subject = std::get<ShipDeviceRef>(target)};
}

enum class SourceDetails : std::uint8_t { Visible, Withheld };

[[nodiscard]] EventPayload combatHeader(const WorldRoster& roster, std::optional<SlotId> source,
                                        CombatTarget target, const CombatantView& view,
                                        SourceDetails details) {
    EventPayload payload;
    const auto* from = source ? roster.find(*source) : nullptr;
    payload.about(target)
        .participants(from == nullptr ? std::nullopt : source,
                      from == nullptr ? std::nullopt : from->owner, view.owner)
        .set("targetId", combatId(target))
        .set("targetName", Wide{.text = view.name})
        .set("sourceHasMaster", from != nullptr && from->owner.has_value());
    if (details == SourceDetails::Visible && from != nullptr) {
        payload.set("sourceId", ObjectRef{.unit = from->id})
            .set("sourceName", Wide{.text = from->unit.name});
        if (const auto* owner = from->owner ? roster.find(*from->owner) : nullptr)
            payload.set("sourceMasterId", ObjectRef{.unit = owner->id})
                .set("sourceMasterName", Wide{.text = owner->unit.name});
    }
    if (const auto* owner = view.owner ? roster.find(*view.owner) : nullptr)
        payload.set("targetMasterId", ObjectRef{.unit = owner->id})
            .set("targetMasterName", Wide{.text = owner->unit.name});
    return payload;
}
} // namespace

void WorldHost::announceCombatHealth(CombatTarget target, int delta, int percentDelta) {
    // A blow handler may just have unbolted the device or removed the member.
    // Devices report percentage changes; units keep their usual exact delta.
    if (delta != 0 && (std::holds_alternative<SlotId>(target) || percentDelta != 0) &&
        combatant(*this, target))
        bus_.fire("EVENT_OBJECT_HEALTH_CHANGED", healthPayload(target, delta, percentDelta));
}

WorldHost::CombatDelivery* WorldHost::protecting(CombatTarget id) {
    const auto* unit = std::get_if<SlotId>(&id);
    CombatDelivery* outermost = nullptr;
    for (auto* scope = delivery_; scope != nullptr; scope = scope->parent) {
        if (scope->target == id ||
            (unit != nullptr && std::ranges::contains(scope->related, std::optional{*unit})))
            outermost = scope;
    }
    return outermost;
}

bool WorldHost::fireCombat(const char* event, const EventPayload& header, RelatedUnits related) {
    const auto target = header.subject();
    AOUI_EXPECTS(target.has_value());
    CombatDelivery scope{.target = *target, .related = related, .parent = delivery_};
    bool received = false;
    {
        const QScopedValueRollback current(delivery_, &scope);
        received = bus_.fireAndCheckDelivery(event, header);
    }
    for (const auto& apply : scope.after)
        apply();
    return received;
}

void WorldHost::announceBlow(const char* event, EventPayload& payload, std::optional<SlotId> source,
                             CombatTarget target, int delayMs) {
    std::optional<Attribution> update;
    const auto at = base::addSaturating(bus_.nowMs(), std::int64_t{delayMs});
    if (delayMs > 0 && delayMs <= 5000 && source) {
        if (const auto view = combatant(*this, target)) {
            const auto seq = ++sequence_;
            payload.set("sequenceId", seq);
            auto header = combatHeader(roster_, source, target, *view, SourceDetails::Visible);
            header.set("sequenceId", seq).set("isFinalEvent", true);
            update = Attribution{.event = std::string(event) + "_UPDATE", .header = std::move(header)};
        }
    }
    const bool received = fireCombat(event, payload,
                                    {delayMs > 0 ? std::nullopt : payload.source(),
                                     delayMs > 0 ? std::nullopt : payload.sourceOwner(),
                                     payload.targetOwner()});
    if (received && update)
        attributions_.emplace(at, std::move(*update));
}

// A hit. The order is the rule the whole milestone runs on: the world moves
// first, then the events go out -- a handler that reads GetHealthInfo back has
// to agree with the amount it was just handed.
void WorldHost::damage(std::optional<SlotId> source, CombatTarget target, int amount,
                       const QString& ability, Blow blow, int revealSourceAfterMs) {
    const auto hit = combatant(*this, target);
    // A follow-up hit on the corpse still reaches combat logs without a second
    // lethal flag. Only the transfer to Purgatory takes it out of the fight.
    if (!hit || amount <= 0 || (target == CombatTarget{roster_.avatarId()} && death_.inRealm()))
        return;
    const int before = hit->health.get();
    const int beforePercents = FixtureUnit::percentOf(hit->health.get(), hit->limit);
    hit->health.get() = std::max(0, before - amount);
    const bool lethal = hit->health.get() == 0 && before > 0;

    auto blow_ =
        combatHeader(roster_, source, target, *hit,
                     revealSourceAfterMs > 0 ? SourceDetails::Withheld : SourceDetails::Visible);
    blow_.set("amount", std::int64_t{amount})
        .set("ability", Wide{.text = ability})
        // "sysSubElement: string (enum ENUM_SubElement_...)". A fixture has no
        // schools of magic; physical is the one every addon has a bucket for.
        // The SPELLING is the documented one, upper case (enums/SubElement.md):
        // addons key tables by it, and "ENUM_SubElement_Physical" -- which this
        // invented -- missed every one of them, so UniverseMeter packed a nil
        // damage type and raised on every blow of the fight.
        .set("sysSubElement", Ascii{.text = QStringLiteral("ENUM_SubElement_PHYSICAL")})
        .set("damageSource",
             ConstantRef{.name = ability.isEmpty() ? QStringLiteral("ENUM_DamageSource_MAINATTACK")
                                                   : QStringLiteral("ENUM_DamageSource_SPELL")})
        .set("isCritical", blow == Blow::Critical)
        .set("isFall", false)
        .set("isExploit", false);
    // "если был факт срабатывания соответствующего модификатора ... иначе 0".
    // Nothing in a written fight is blocked, parried, resisted or absorbed, and
    // zero is the documented way to say so -- an absent key would make a meter
    // that subtracts them arithmetic on nil.
    for (const char* const field :
         {"shieldBlock", "parry", "resist", "barrier", "absorb", "toMount", "multipliersAbsorb",
          "runesAbsorb", "overallAbsorbedDamage", "overallPreventedDamage"})
        blow_.set(field, std::int64_t{0});
    auto& total = pendingDamage_[target];
    total = base::addSaturating(total, std::int64_t{amount});
    constexpr std::int64_t kDamageWindowMs = 100;
    if (!damageFlushAtMs_)
        damageFlushAtMs_ = base::addSaturating(bus_.nowMs(), kDamageWindowMs);
    if (lethal)
        blow_.set("lethal", true); // "or nil": absent when it was not
    const int delta = hit->health.get() - before;
    const int percentDelta = FixtureUnit::percentOf(hit->health.get(), hit->limit) - beforePercents;
    const auto* unit = std::get_if<SlotId>(&target);
    announceBlow(unit ? "EVENT_UNIT_DAMAGE_RECEIVED" : "EVENT_DEVICE_DAMAGE_RECEIVED", blow_,
                 source, target, revealSourceAfterMs);
    announceCombatHealth(target, delta, percentDelta);
    if (unit && lethal)
        setVitality(*unit, Vitality::Dead);
}

// Damage and healing share identities, but not their amount fields.
void WorldHost::heal(std::optional<SlotId> healer, CombatTarget target, int amount,
                     const QString& ability, Blow blow, int revealSourceAfterMs, int healthLevel) {
    const auto healed = combatant(*this, target);
    if (!healed || amount <= 0 || (target == CombatTarget{roster_.avatarId()} && avatar().dead))
        return;
    const int before = healed->health.get();
    const int beforePercents = FixtureUnit::percentOf(healed->health.get(), healed->limit);
    // In 64 bits: `before + amount` are both int and a large heal on a large
    // pool is a plausible pair of numbers, not an exotic one.
    healed->health.get() =
        static_cast<int>(std::min<std::int64_t>(healed->limit, std::int64_t{before} + amount));
    const int applied = healed->health.get() - before;

    auto cure =
        combatHeader(roster_, healer, target, *healed,
                     revealSourceAfterMs > 0 ? SourceDetails::Withheld : SourceDetails::Visible);
    cure.set("heal", std::int64_t{applied})
        .set("healthLevel", std::int64_t{healthLevel})
        .set("overload", std::int64_t{amount - applied})
        .set("ability", Wide{.text = ability})
        .set("isCritical", blow == Blow::Critical)
        .set("isGlancing", false)
        .set("isLifeSteal", false)
        .set("isFall", false)
        .set("resisted", std::int64_t{0})
        .set("runeResisted", std::int64_t{0})
        .set("absorbed", std::int64_t{0})
        .set("lethality", 0.0);
    const int percentDelta =
        FixtureUnit::percentOf(healed->health.get(), healed->limit) - beforePercents;
    const auto* unit = std::get_if<SlotId>(&target);
    announceBlow(unit ? "EVENT_UNIT_HEAL_RECEIVED" : "EVENT_DEVICE_HEAL_RECEIVED", cure, healer,
                 target, revealSourceAfterMs);
    announceCombatHealth(target, applied, percentDelta);
    if (unit && applied > 0 && before == 0)
        setVitality(*unit, Vitality::Alive);
}

SlotId WorldHost::addBuff(SlotId unit, FixtureBuff buff) {
    if (WorldRoster::BuffSlot* const held = roster_.sameBuff(unit, buff)) {
        FixtureBuff& effect = held->buff;
        const bool changed = effect.stackCount != buff.stackCount ||
                             effect.durationMs != buff.durationMs ||
                             effect.remainingMs != buff.remainingMs ||
                             effect.groups != buff.groups || effect.gainSpells != buff.gainSpells;
        effect.groups = std::move(buff.groups);
        effect.gainSpells = std::move(buff.gainSpells);
        effect.stackCount = buff.stackCount;
        effect.durationMs = buff.durationMs;
        effect.remainingMs = buff.remainingMs;
        roster_.rememberBuffResource(effect);
        const SlotId id = held->id; // The handler can remove the instance.
        // The countdown's own ticking is "естественное течение времени" and
        // tells nobody; only a change like this one does.
        if (changed) {
            acceptProc(unit, id, effect);
            bus_.fire("EVENT_OBJECT_BUFF_CHANGED", buffPayload(unit, id, effect));
        }
        return id;
    }
    const SlotId id = roster_.addBuff(unit, std::move(buff));
    if (const WorldRoster::UnitSlot* const slot = roster_.find(unit))
        if (const FixtureBuff* const added = slot->buff(id)) {
            acceptProc(unit, id, *added);
            bus_.fire("EVENT_OBJECT_BUFF_ADDED", buffPayload(unit, id, *added));
        }
    return id;
}

void WorldHost::removeBuff(SlotId unit, SlotId buff) {
    auto* const slot = roster_.find(unit);
    if (!slot)
        return;
    const auto held = std::ranges::find(slot->buffs, buff, &WorldRoster::BuffSlot::id);
    if (held == slot->buffs.end() || held->removing)
        return;
    // Invalidate the id after notification. A synchronous handler can remove
    // another effect (invalidating iterators) or try to detach this one again.
    held->removing = true;
    bus_.fire("EVENT_OBJECT_BUFF_REMOVED", buffPayload(unit, buff, held->buff));
    roster_.removeBuff(unit, buff);
}

const ResourceInfo& WorldHost::buffResourceId(const FixtureBuff& buff) {
    return resources().intern(
        ResourceKind::Buff, buff.sysName,
        ResourceInfo{.name = buff.name, .sysName = buff.sysName, .description = buff.description});
}

// The caster is optional. Only identify it when the roster has one match.
EventPayload WorldHost::buffPayload(SlotId unit, SlotId buff, const FixtureBuff& effect) {
    EventPayload payload;
    payload.about(unit)
        .set("objectId", ObjectRef{.unit = unit})
        .set("buffName", Wide{.text = effect.name})
        .set("buffId", ObjectRef{.unit = unit, .buff = buff})
        .set("sysName", Ascii{.text = effect.sysName})
        .set("resourceId", ResourceRef{.kind = ResourceKind::Buff, .info = &buffResourceId(effect)})
        .set("isNeedVisualize", effect.needVisualize)
        .set("interfacePriority", ConstantRef{.name = buffPriorityConstant(effect)});
    if (const auto caster = roster_.uniqueUnitNamed(effect.producer))
        payload.set("casterId", ObjectRef{.unit = *caster});
    return payload;
}

void WorldHost::startCast(SlotId caster, const QString& name, std::int64_t durationMs,
                          bool emitStart) {
    const auto* slot = roster_.find(caster);
    if (slot == nullptr || slot->unit.dead)
        return;
    finishCast(caster);
    // A finish handler can already have started the next action.
    slot = roster_.find(caster);
    if (slot == nullptr || slot->unit.dead || casts_.contains(caster) || durationMs <= 0)
        return;

    const auto& spells = settings().spells;
    const auto match = std::ranges::find(spells, name, &FixtureSpell::sysName);
    const FixtureSpell* spell = match == spells.end() ? nullptr : &*match;
    if (spell == nullptr && !name.isEmpty() &&
        std::ranges::count(spells, name, &FixtureSpell::name) == 1)
        spell = &*std::ranges::find(spells, name, &FixtureSpell::name);
    beginCast(caster, name, durationMs, spell, {}, {}, emitStart);
}

const ResourceInfo& WorldHost::spellResourceId(const FixtureSpell& spell) {
    return resources().intern(ResourceKind::Spell, spell.sysName,
                              ResourceInfo{.name = spell.name,
                                           .sysName = spell.sysName,
                                           .description = spell.description});
}

void WorldHost::beginCast(SlotId caster, const QString& name, std::int64_t durationMs,
                          const FixtureSpell* spell, std::optional<MountRide> summon,
                          std::optional<std::size_t> effectSpell, bool emitStart) {
    const auto now = nowMs();
    const auto* resource = spell && !spell->sysName.isEmpty() ? &spellResourceId(*spell) : nullptr;
    const auto label = spell && !spell->name.isEmpty() ? spell->name : name;
    // An instant spell rejects a duplicate Run* in the same tick, but never draws a bar.
    casts_.emplace(
        caster,
        CastAction{.name = label,
                   .durationMs = durationMs,
                   .beganAtMs = now,
                   .endsAtMs = base::addSaturating(now, std::max<std::int64_t>(1, durationMs)),
                   .spell = resource,
                   .imageRef = summon  ? mounts_.image(*summon)
                               : spell ? spell->imageRef
                                       : QString{},
                   .summon = summon,
                   .effectSpell = durationMs > 0 ? effectSpell : std::nullopt,
                   .effectTarget = spell && spell->needsTarget ? target_ : std::nullopt});
    if (durationMs <= 0 || !emitStart)
        return;
    EventPayload cast;
    cast.about(caster)
        .set("duration", durationMs)
        .set("progress", std::int64_t{0})
        .set("name", Wide{.text = label});
    if (resource != nullptr)
        cast.set("spellId", ResourceRef{.kind = ResourceKind::Spell, .info = resource})
            .set("isPrecast", true)
            .set("isChannel", false);
    if (caster == roster_.avatarId()) {
        cast.set("launchWhenReady", spell == nullptr || spell->launchWhenReady);
        bus_.fire("EVENT_ACTION_PROGRESS_START", cast);
        refreshContextActions();
    } else {
        cast.set("id", ObjectRef{.unit = caster});
        bus_.fire("EVENT_MOB_ACTION_PROGRESS_START", cast);
    }
}

void WorldHost::finishCast(SlotId caster, CastEnd end) {
    const auto action = casts_.extract(caster);
    if (action.empty() || action.mapped().durationMs <= 0)
        return;
    if (end == CastEnd::Completed && action.mapped().effectSpell && !avatar().dead) {
        const auto& spell = settings().spells.at(*action.mapped().effectSpell);
        const auto* target = target_ ? roster_.find(*target_) : nullptr;
        if (!spell.needsTarget ||
            (action.mapped().effectTarget == target_ && target && !target->unit.dead))
            applyClassEffect(spell);
    }
    if (end == CastEnd::Completed && action.mapped().summon && !avatar().dead)
        changeRide(action.mapped().summon);
    if (caster == roster_.avatarId()) {
        bus_.fire("EVENT_ACTION_PROGRESS_FINISH", EventPayload{});
        refreshContextActions();
    } else
        bus_.fire("EVENT_MOB_ACTION_PROGRESS_FINISH",
                  EventPayload().about(caster).set("id", ObjectRef{.unit = caster}));
}

const WorldHost::CastAction* WorldHost::castAction(SlotId caster) const {
    const auto found = casts_.find(caster);
    if (found == casts_.end() || found->second.durationMs <= 0 ||
        castProgressMs(found->second) >= found->second.durationMs)
        return nullptr;
    return &found->second;
}

std::int64_t WorldHost::castProgressMs(const CastAction& cast) const {
    // HUD layout runs after the world's timers but before the Lua frame handler.
    const auto now = std::max(nowMs(), spellTimerMs_);
    return std::clamp<std::int64_t>(now - cast.beganAtMs, 0, cast.durationMs);
}

bool WorldHost::canStartReadyCheck() const {
    if (announcingReady_ || (readyCheck_ && readyCheck_->inProgress))
        return false;
    const bool raid = roster_.raidGroupCount().has_value();
    const bool leads = leaderOf(raid ? Party::Raid : Party::Group) == roster_.avatarId();
    const bool assists =
        raid && hasRaidRight(roster_.avatarId(), RaidRight::Helper);
    return (leads || assists) && !roster_.withRole(raid ? Role::Raid : Role::Group).empty();
}

std::int64_t WorldHost::readyCheckRemainingMs() const {
    if (!readyCheck_ || !readyCheck_->inProgress)
        return 0;
    // The HUD is refreshed after the world advances, before the Lua frame tick.
    return std::max<std::int64_t>(0, readyCheck_->endsAtMs - std::max(nowMs(), spellTimerMs_));
}

void WorldHost::startReadyCheck() {
    if (!canStartReadyCheck())
        return;
    constexpr std::int64_t kReplyDelayMs = 1000;
    const auto now = nowMs();
    ReadyCheck poll{.serial = readyCheck_ ? readyCheck_->serial + 1 : 1,
                    .initiator = roster_.avatarId(),
                    .autoReplyAtMs = base::addSaturating(now, kReplyDelayMs),
                    .endsAtMs = base::addSaturating(now, readyCheckWindowMs()),
                    .inProgress = true,
                    .members = {{roster_.avatarId(), Ready::Unknown}}};
    if (const auto groups = roster_.raidGroupCount()) {
        for (int group = 0; group < *groups; ++group)
            for (const auto* slot : roster_.raidGroup(group))
                poll.members.emplace_back(slot->id, Ready::Unknown);
    } else {
        for (const auto* slot : roster_.withRole(Role::Group))
            poll.members.emplace_back(slot->id, Ready::Unknown);
    }
    if (poll.members.size() == 1)
        return;
    readyCheck_ = std::move(poll);
    {
        const QScopedValueRollback notifying(announcingReady_, true);
        bus_.fire("EVENT_READY_CHECK_STARTED",
                  EventPayload().set("initiatorId", UniqueRef{.unit = roster_.avatarId()}));
    }
    // A STARTED handler may have answered. Every VM must hear STARTED first.
    if (pendingReadyChange_)
        announceReadyChange();
    checkReadyQuorum();
}

void WorldHost::reportReadyCheck(Ready answer) {
    if (readyCheckRemainingMs() == 0 || answer == Ready::Unknown)
        return;
    auto& current = readyCheck_->members.front().second;
    if (current == answer)
        return;
    current = answer;
    announceReadyChange();
    checkReadyQuorum();
}

void WorldHost::announceReadyChange() {
    if (announcingReady_) {
        pendingReadyChange_ = true;
        return;
    }
    const QScopedValueRollback notifying(announcingReady_, true);
    pendingReadyChange_ = false;
    bus_.fire("EVENT_READY_CHECK_INFO_CHANGED");
    // At most one follow-up per dispatch, even if a script toggles its answer
    // from inside its own INFO_CHANGED handler.
    if (std::exchange(pendingReadyChange_, false)) {
        bus_.fire("EVENT_READY_CHECK_INFO_CHANGED");
        pendingReadyChange_ = false;
    }
}

void WorldHost::autoReplyReadyCheck() {
    readyCheck_->autoReplyAtMs.reset();
    // Membership is fixed at the start. Recheck presence after each Lua callback.
    for (auto& [id, state] : readyCheck_->members) {
        if (id == roster_.avatarId() || state != Ready::Unknown || !roster_.exists(id))
            continue;
        state = Ready::Yes;
        announceReadyChange();
    }
    checkReadyQuorum();
}

void WorldHost::checkReadyQuorum() {
    if (!readyCheck_ || !readyCheck_->inProgress || announcingReady_)
        return;
    bool hasPeer = false;
    bool waiting = false;
    for (const auto& [id, answer] : readyCheck_->members) {
        if (!roster_.exists(id))
            continue;
        hasPeer |= id != roster_.avatarId();
        waiting |= answer == Ready::Unknown;
    }
    if (!hasPeer || !waiting || readyCheckRemainingMs() == 0)
        finishReadyCheck();
}

void WorldHost::finishReadyCheck() {
    readyCheck_->inProgress = false;
    const QScopedValueRollback notifying(announcingReady_, true);
    bus_.fire("EVENT_READY_CHECK_ENDED");
}

void WorldHost::runCombatStep(std::int64_t atMs, std::function_ref<void()> perform) {
    advanceCombat(atMs);
    bus_.atTime(atMs, perform);
}

void WorldHost::tickBuffsToward(std::int64_t untilMs) {
    auto deltaMs =
        barrierInterval(items_.rollInterval(roster_.buffInterval(untilMs - buffClockMs_)));
    for (const auto& contact : settings().psionicContacts)
        if (contact.remainingMs > 0)
            deltaMs = std::min<std::int64_t>(deltaMs, contact.remainingMs);
    std::vector<std::size_t> captured;
    if (queues_.pvpBattle() && !queues_.progress().completed &&
        !queues_.progress().waitForScenario) {
        deltaMs = battles_.captureInterval(deltaMs);
        queues_.tickBattle(deltaMs);
        captured = battles_.tickCaptures(deltaMs);
    }
    buffClockMs_ += deltaMs;
    items_.tickTimers(deltaMs);
    for (auto& action : roster_.settings().contextActions)
        action.cooldownRemainingMs -=
            static_cast<int>(std::min<std::int64_t>(action.cooldownRemainingMs, deltaMs));
    const auto expired = roster_.tickBuffs(deltaMs);
    bus_.atTime(buffClockMs_, [&] {
        tickContacts(deltaMs);
        tickBarriers(deltaMs);
        for (const auto index : captured)
            announceCheckpoint(index);
        refreshContextActions();
        advanceRolls();
        for (const auto& [unit, buff] : expired)
            removeBuff(unit, buff);
    });
}

void WorldHost::advanceCombat(std::int64_t untilMs) {
    // Offer even the shortest roll before consuming its first millisecond.
    if (lootLoadedAtMs_ && *lootLoadedAtMs_ == buffClockMs_) {
        bus_.atTime(buffClockMs_, [&] {
            announceLootAvailability();
            advanceRolls();
        });
    }
    for (;;) {
        const auto next = attributions_.begin();
        const auto nextCast = std::ranges::min_element(casts_, {},
            [](const auto& action) { return action.second.endsAtMs; });
        const auto pollAt =
            readyCheck_ && readyCheck_->inProgress
                ? std::optional{std::min(readyCheck_->endsAtMs, readyCheck_->autoReplyAtMs.value_or(
                                                                    readyCheck_->endsAtMs))}
                : std::nullopt;
        const auto boundary = std::min(
            {untilMs, pollAt.value_or(untilMs), death_.deadlineMs.value_or(untilMs),
             next == attributions_.end() ? untilMs : next->first,
             raidActions_.empty() ? untilMs : raidActions_.begin()->first,
             nextCast == casts_.end() ? untilMs : nextCast->second.endsAtMs,
             queues_.vote() ? queues_.vote()->deadlineMs : untilMs,
             pendingItemUses_.empty() ? untilMs : pendingItemUses_.begin()->first,
             pendingMemberNoticeMs_.value_or(untilMs), damageFlushAtMs_.value_or(untilMs)});
        if (buffClockMs_ < boundary) {
            tickBuffsToward(boundary);
            continue; // Expiry handlers ran synchronously; read the queues again.
        }
        if (death_.deadlineMs == boundary) {
            bus_.atTime(boundary, [&] { expireDeathTimer(); });
        } else if (pendingMemberNoticeMs_ == boundary) {
            bus_.atTime(boundary, [&] { notifyMemberScores(); });
        } else if (queues_.vote() && queues_.vote()->deadlineMs == boundary) {
            bus_.atTime(boundary, [&] { endLfgVote(); });
        } else if (!pendingItemUses_.empty() && pendingItemUses_.begin()->first == boundary) {
            bus_.atTime(boundary, [&] { completeNextItemUse(); });
        } else if (!raidActions_.empty() && raidActions_.begin()->first == boundary) {
            // Pop first: listeners can disband the raid or issue another move.
            const auto due = raidActions_.extract(raidActions_.begin());
            bus_.atTime(boundary, due.mapped());
        } else if (pollAt == boundary) {
            bus_.atTime(boundary, [&] {
                if (readyCheck_->endsAtMs == boundary)
                    finishReadyCheck();
                else
                    autoReplyReadyCheck();
            });
        } else if (nextCast != casts_.end() && nextCast->second.endsAtMs == boundary) {
            const auto time = nextCast->second.endsAtMs;
            const auto caster = nextCast->first;
            bus_.atTime(time, [&] { finishCast(caster, CastEnd::Completed); });
        } else if (next != attributions_.end() && next->first == boundary) {
            const auto note = attributions_.extract(next);
            const auto& update = note.mapped();
            if (const auto target = update.header.subject(); target && combatant(*this, *target))
                bus_.atTime(note.key(), [&] { fireCombat(update.event.c_str(), update.header); });
        } else if (damageFlushAtMs_ && *damageFlushAtMs_ == boundary) {
            const auto atMs = *damageFlushAtMs_;
            damageFlushAtMs_.reset();
            const auto totals = std::exchange(pendingDamage_, {});
            bus_.atTime(atMs, [&] {
                for (const auto& [unit, amount] : totals)
                    if (combatant(*this, unit))
                        bus_.fire(
                            "EVENT_DAMAGE_RECEIVED_SIMPLE",
                            EventPayload().set("objectId", combatId(unit)).set("amount", amount));
            });
        } else {
            return;
        }
    }
}

void WorldHost::advance(std::int64_t nowMs, std::size_t auctionRequests) {
    advanceCombat(nowMs);
    advanceSpellTimers(nowMs);
    // The remaining timers and their notifications belong to the end of the frame.
    bus_.atTime(nowMs, [&] { advanceFrame(nowMs, auctionRequests); });
}

void WorldHost::advanceFrame(std::int64_t nowMs, std::size_t auctionRequests) {
    advanceExchange();
    // The frame-based clocks still consume the whole frame. Buffs have
    // already advanced to nowMs, in order with the fight and its callbacks.
    if (const std::int64_t deltaMs = nowMs - bus_.frameStartMs(); deltaMs > 0) {
        roster_.tickTimers(deltaMs);
        sheet_.tickTimers(deltaMs);
        mentors_.tickTimers(deltaMs);
        ships_.tickTimers(deltaMs);
        bool mailboxChanged = false;
        for (const std::size_t at : services_.tickTimers(deltaMs))
            mailboxChanged = services_.deleteMail(at) || mailboxChanged;
        if (mailboxChanged)
            fireEvent("EVENT_MAILBOX_CHANGED_ON_SERVER");
        const MapWorld::ExpiredMarks marks = maps_.tickTimers(deltaMs);
        for (const std::size_t at : marks.sos) {
            bus_.fire("EVENT_SOS_FINISHED",
                      EventPayload{}.set("id", SubjectRef{.subject = MapEntryRef{
                                                              .kind = MapList::Sos, .entry = at}}));
            maps_.removeSos(at);
        }
        for (const std::size_t at : marks.tracks) {
            bus_.fire("EVENT_TRACK_REMOVED",
                      EventPayload{}.set("id", SubjectRef{.subject = MapEntryRef{
                                                              .kind = MapList::Track, .entry = at}}));
            maps_.removeTrack(at);
        }
    }
    advanceRolls();
    refreshContextActions();
    catalogues_.finishAuctionRequests(*this, auctionRequests);
}

// The two arrays differ only in length, so every caller reaches its slot the
// same way: ask the family `size` names for the slot at `slotIndex`, and get
// nothing when the index is not one of that family's ("0..3 для нормальных
// портретов, 0..15 для маленьких" -- an addon picks the number).
std::optional<SlotId> WorldHost::portrait(int slotIndex, PortraitSize size) const {
    const std::optional<SlotId>* const held = size == PortraitSize::Small
                                                  ? atOrNull(smallPortraits_, slotIndex)
                                                  : atOrNull(portraits_, slotIndex);
    return held != nullptr ? *held : std::nullopt;
}

bool WorldHost::setPortrait(int slotIndex, PortraitSize size, SlotId unit) {
    std::optional<SlotId>* const slot = size == PortraitSize::Small
                                            ? atOrNull(smallPortraits_, slotIndex)
                                            : atOrNull(portraits_, slotIndex);
    if (slot == nullptr)
        return false;
    std::optional<SlotId>& held = *slot;
    // Taking a slot somebody else had is the engine reclaiming it, and that is
    // exactly what EVENT_MISSION_FREE_PORTRAIT_SLOT is for: "скрипт обязан
    // очистить текстуры фонового слоя для всех виджетов, которые использовали
    // данный слот". Asking for the portrait already there changes nothing.
    if (held.has_value() && *held != unit)
        bus_.fire("EVENT_MISSION_FREE_PORTRAIT_SLOT",
                   EventPayload().set("slot", static_cast<std::int64_t>(slotIndex)));
    held = unit;
    return true;
}

void WorldHost::freePortrait(int slotIndex, PortraitSize size) {
    std::optional<SlotId>* const held = size == PortraitSize::Small
                                            ? atOrNull(smallPortraits_, slotIndex)
                                            : atOrNull(portraits_, slotIndex);
    if (held == nullptr)
        return;
    // No event: the script asked for this one, and the docs put the clearing of
    // the widgets on the script in the same breath ("также скрипт должен
    // очистить фоновые слои"). The event is for the slots it did not release.
    held->reset();
}

int WorldHost::characterSceneCount() const { return static_cast<int>(scenes_.size()); }

const WorldHost::CharacterScene* WorldHost::characterScene(int index) const {
    return atOrNull(scenes_, index);
}

bool WorldHost::setCharacterSceneFigure(int index, SceneFigure figure) {
    // "unitId: ObjectId or nil - идентификатор отображаемого юнита, или nil для
    // очистки": clearing is a documented use of the same call, and it is the
    // empty alternative here.
    CharacterScene* const found = atOrNull(scenes_, index);
    if (found == nullptr)
        return false;
    CharacterScene& scene = *found;
    scene.figure = figure;
    // A scene that changed hands is not still wearing what the last figure was
    // trying on: the client rebuilds it.
    scene.dressed.clear();
    return true;
}

bool WorldHost::rotateCharacterScene(int index, double angle) {
    CharacterScene* const scene = atOrNull(scenes_, index);
    if (scene == nullptr)
        return false;
    scene->rotation += angle;
    return true;
}

bool WorldHost::resetCharacterSceneRotation(int index) {
    CharacterScene* const scene = atOrNull(scenes_, index);
    if (scene == nullptr)
        return false;
    scene->rotation = 0.0;
    return true;
}

bool WorldHost::setCharacterSceneSmoothRotation(int index, bool smooth) {
    CharacterScene* const scene = atOrNull(scenes_, index);
    if (scene == nullptr)
        return false;
    scene->smoothRotation = smooth;
    return true;
}

bool WorldHost::dressCharacterScene(int index, std::vector<ItemId> items) {
    CharacterScene* const scene = atOrNull(scenes_, index);
    if (scene == nullptr)
        return false;
    scene->dressed = std::move(items);
    return true;
}

WorldHost::SpellCasting WorldHost::casting() const {
    const auto action = casts_.find(roster_.avatarId());
    SpellCasting state{.prepared = preparedSpell_};
    if (action != casts_.end() && action->second.endsAtMs > nowMs()) {
        const auto& cast = action->second;
        state.casting = cast.spell ? cast.spell->sysName : cast.name;
        state.endsAtMs = cast.endsAtMs;
    }
    return state;
}

bool WorldHost::prepareSpell(const QString& sysName) {
    if (sysName.isEmpty() || preparedSpell_ == sysName)
        return false;
    preparedSpell_ = sysName;
    return true;
}

void WorldHost::advanceSpellTimers(std::int64_t atMs) {
    // A cast can begin in a callback inside the frame. Only time after that
    // callback belongs to the new cooldown, so synchronize before starting it.
    if (atMs <= spellTimerMs_)
        return;
    const auto elapsed = atMs - spellTimerMs_;
    spellTimerMs_ = atMs;
    auto& fixture = roster_.settings();
    for (auto& spell : fixture.spells)
        spell.cooldownRemainingMs -= std::min(spell.cooldownRemainingMs, elapsed);
    fixture.globalCooldownRemainingMs -= static_cast<int>(
        std::min<std::int64_t>(fixture.globalCooldownRemainingMs, elapsed));
}

std::int64_t WorldHost::cooldownRemaining(std::int64_t remaining) const {
    const auto elapsed = std::max(nowMs(), spellTimerMs_) - spellTimerMs_;
    return remaining - std::min(remaining, elapsed);
}

std::int64_t WorldHost::spellCooldownRemaining(const FixtureSpell& spell) const {
    return cooldownRemaining(spell.cooldownRemainingMs);
}

std::int64_t WorldHost::globalCooldownRemaining() const {
    return cooldownRemaining(settings().globalCooldownRemainingMs);
}

bool WorldHost::canRunSpell(const FixtureSpell& spell, CasterResources resources) const {
    const auto* target = target_ ? roster_.find(*target_) : nullptr;
    return spell.enabled &&
           (!spell.needsTarget ||
            (target != nullptr && !target->unit.dead && target_ != roster_.avatarId())) &&
           (spell.changeForm.isEmpty() ||
            (avatar().className == u"WARLOCK" && avatar().characterForm != spell.changeForm)) &&
           (resources == CasterResources::Ignore || avatar().mana >= spell.manaCost);
}

bool WorldHost::startCasting(std::size_t spellIndex) {
    advanceSpellTimers(nowMs());
    auto& fixture = roster_.settings();
    auto* const spell = atOrNull(fixture.spells, spellIndex);
    const auto canStart = [&] {
        return spell != nullptr && !spell->sysName.isEmpty() && !avatar().dead &&
               canRunSpell(*spell, CasterResources::Check) && spell->cooldownRemainingMs == 0 &&
               (spell->ignoreGlobalCooldown || fixture.globalCooldownRemainingMs == 0);
    };
    if (!canStart() || casting().casting == spell->sysName)
        return false;
    const auto caster = roster_.avatarId();
    if (casts_.contains(caster)) {
        finishCast(caster);
        if (casts_.contains(caster) || !canStart())
            return false;
    }
    // Casting consumes whatever was readied: the client does not keep a
    // prepared spell after it has been thrown.
    preparedSpell_.clear();
    spell->cooldownRemainingMs = std::max<std::int64_t>(0, spell->cooldownMs);
    if (!spell->ignoreGlobalCooldown)
        fixture.globalCooldownRemainingMs = std::max(0, fixture.globalCooldownMs);
    beginCast(caster, spell->sysName, spell->prepareDurationMs, spell, {}, spellIndex);
    if (spell->prepareDurationMs == 0)
        applyClassEffect(*spell);
    refreshContextActions();
    EventPayload effect;
    effect.set("id", ResourceRef{.kind = ResourceKind::Spell, .info = &spellResourceId(*spell)});
    if (spell->cooldownMs > 0) {
        effect.set("effect", ConstantRef{.name = QStringLiteral("EFFECT_TYPE_COOLDOWN_STARTED")})
            .set("duration", spell->cooldownMs)
            .set("remaining", spellCooldownRemaining(*spell));
    } else {
        // Preserve the cast notification for a spell with no specific effect.
        // The global cooldown alone never starts a spell cooldown.
        effect.set("effect", ConstantRef{.name = QStringLiteral("EFFECT_TYPE_UNKNOWN")});
    }
    bus_.fire("EVENT_SPELLBOOK_ELEMENT_EFFECT", effect);
    return true;
}

bool WorldHost::stopCasting(const QString& sysName) {
    advanceSpellTimers(nowMs());
    const auto caster = roster_.avatarId();
    const bool clearPrepared =
        !preparedSpell_.isEmpty() && (sysName.isEmpty() || preparedSpell_ == sysName);
    const bool clearAction =
        casts_.contains(caster) && (sysName.isEmpty() || casting().casting == sysName);
    if (clearPrepared)
        preparedSpell_.clear();
    if (clearAction)
        finishCast(caster);
    return clearPrepared || clearAction;
}

int WorldHost::channel() const {
    // The fixture says where the avatar started; switching moves it from there.
    return channel_.value_or(roster_.settings().currentChannel);
}

void WorldHost::switchChannel(int channel) { channel_ = channel; }

void WorldHost::enableDetector(int kind, bool enable) {
    if (enable)
        detectors_.insert(kind);
    else
        detectors_.erase(kind);
}

std::optional<ShipDeviceRef> WorldHost::activeUsableDevice() const {
    if (!usedDevice_ || ships_.active() != usedDevice_->ship)
        return std::nullopt;
    const auto* device = ships_.mountedDevice(*usedDevice_);
    return device != nullptr && device->usable && *device->usable != UsableDevice::NotUsable
               ? usedDevice_
               : std::nullopt;
}

bool WorldHost::stopUsingDevice() {
    if (!activeUsableDevice())
        return false;
    usedDevice_.reset();
    return true;
}

void WorldHost::refitDevice(std::optional<std::size_t> replacement) {
    const auto ship = ships_.active();
    if (!ship)
        return;
    const auto slot = ships_.hangar().replacing.shipDevice;
    const auto apply = [this, ship, slot, replacement] {
        // Another handler can switch ships. Never apply a queued request to
        // a different mount. Remove followed by replace on this mount is valid.
        if (ships_.active() == ship && ships_.hangar().replacing.shipDevice == slot &&
            (replacement ? ships_.replaceDevice(*replacement) : ships_.removeDevice()))
            fireEvent("EVENT_TRANSPORT_DEVICES_CHANGED",
                      EventPayload{}.set("id", SubjectRef{.subject = ShipRef{.ship = *ship}}));
    };
    if (const auto installed = ships_.mountedId(*ship, slot)) {
        if (auto* delivery = protecting(*installed)) {
            delivery->after.emplace_back(apply);
            return;
        }
    }
    apply();
}

bool WorldHost::answerMapVars(bool accept) {
    if (mapVars_.has_value())
        return false;
    mapVars_ = accept;
    return true;
}

void WorldHost::setMood(const QString& sysName) {
    if (avatar().moodEmote == sysName)
        return;
    avatar().moodEmote = sysName;
    bus_.fire("EVENT_UNIT_MOOD_CHANGED", EventPayload()
                                             .about(roster_.avatarId())
                                             .set("unitId", ObjectRef{.unit = roster_.avatarId()}));
}

QString WorldHost::playEmote(std::size_t index) {
    const auto* emote = atOrNull(services_.emotes(), index);
    if (!emote)
        return {};
    const auto& text =
        target_ && !emote->textTarget.isEmpty() ? emote->textTarget : emote->textNoTarget;
    const auto line =
        QStringLiteral("%1: %2").arg(avatar().name, text.isEmpty() ? emote->name : text);
    if (emote->hasMood)
        setMood(emote->sysName);
    return line;
}

void WorldHost::setActiveBuild(int index) {
    if (!settings().canActivateBuild(index))
        return;
    activeBuild_ = index;
    // The client shows what it just made active, which is why one call moves
    // both: an addon that set a build and then read GetViewedBuild would
    // otherwise see the old one.
    talents_.setViewedBuild(index);
    announceSpell("EVENT_AVATAR_BUILD_CHANGED");
}

bool WorldHost::setRitualPreset(int preset) {
    int current = ritualPreset_.value_or(-1);
    if (current < 0)
        for (const auto& [at, name] : std::views::enumerate(kDummyTypeNames))
            if (roster_.settings().ritualPreset == QLatin1StringView(name))
                current = static_cast<int>(at);
    if (current == preset)
        return false;
    ritualPreset_ = preset;
    return true;
}

bool WorldHost::cancelClassChange() {
    if (classChangeCancelled_ || roster_.settings().classChangerTo.isEmpty())
        return false;
    classChangeCancelled_ = true;
    return true;
}

bool WorldHost::setLoggingOut(bool leaving) {
    if (loggingOut_ == leaving)
        return false;
    loggingOut_ = leaving;
    return true;
}

bool WorldHost::setCharacterScenePosition(int index, double posX, double posY,
                                          double posZ) {
    CharacterScene* const found = atOrNull(scenes_, index);
    if (found == nullptr)
        return false;
    CharacterScene& scene = *found;
    scene.posX = posX;
    scene.posY = posY;
    scene.posZ = posZ;
    return true;
}

bool WorldHost::setCharacterSceneScale(int index, double scale) {
    CharacterScene* const scene = atOrNull(scenes_, index);
    if (scene == nullptr)
        return false;
    scene->scale = scale;
    return true;
}

bool WorldHost::startInspect(SlotId unit) {
    // "Объектом может быть игрок, дружественный аватару, и являющийся целью
    // аватара" -- and UnitMenu.lua says the same in a comment before it calls.
    const WorldRoster::UnitSlot* const slot = roster_.find(unit);
    if (slot == nullptr || !slot->unit.player || !settings().inspectAllowed ||
        target_ != unit)
        return false;
    if (inspecting_ == unit)
        return true; // already looking at them; the client sends nothing twice
    inspecting_ = unit;
    bus_.fire("EVENT_INSPECT_STARTED", EventPayload());
    return true;
}

void WorldHost::endInspect() {
    if (!inspecting_.has_value())
        return;
    inspecting_.reset();
    bus_.fire("EVENT_INSPECT_FINISHED", EventPayload());
}

// "Событие о провале попытки экипировать предмет. Приходит либо itemId либо
// slot" -- and the code is one of the client's own ENUM_DressResult_ strings.
// A refusal is announced, never swallowed: an addon that asked for a swap is
// waiting for one of the two events, and silence is what hangs it.
void WorldHost::reportEquipFailed() {
    bus_.fire("EVENT_EQUIP_FAILED",
               EventPayload()
                   .set("sysCode", Ascii{.text = QStringLiteral("ENUM_DressResult_WrongSlot")})
                   .set("slotType", static_cast<std::int64_t>(
                                        std::to_underlying(ItemContainer::Equipment))));
}

void WorldHost::announceEquipmentChanged() {
    bus_.fire("EVENT_UNIT_EQUIPMENT_CHANGED",
              EventPayload()
                  .set("unitId", ObjectRef{.unit = roster_.avatarId()})
                  .set("slotType",
                       static_cast<std::int64_t>(std::to_underlying(ItemContainer::Equipment)))
                  .about(roster_.avatarId()));
    bus_.fire("EVENT_INVENTORY_CHANGED", EventPayload());
}

bool WorldHost::unequipItemToSlot(ItemId item, int inventorySlot) {
    if (!items_.unequip(item, inventorySlot)) {
        const auto code = items_.at(ItemContainer::Inventory, inventorySlot)
                              ? QStringLiteral("ENUM_DressResult_NoSpace")
                              : QStringLiteral("ENUM_DressResult_WrongSlot");
        bus_.fire("EVENT_UNEQUIP_FAILED",
                  EventPayload()
                      .set("slot", static_cast<std::int64_t>(inventorySlot))
                      .set("sysCode", Ascii{.text = code}));
        return false;
    }
    announceEquipmentChanged();
    return true;
}

void WorldHost::equipItem(ItemId item, DressSlot slot) {
    // The world changes first, then the client's event goes out -- an addon
    // reacts to the event and reads the world back inside the handler.
    const auto* held = items_.find(item);
    const auto errors = held ? dressFailures(*this, *held, slot) : QStringList{};
    if (errors.isEmpty() && items_.equip(item, slot) == ItemWorld::DressOutcome::Dressed) {
        announceEquipmentChanged();
        return;
    }
    const auto placement = items_.placementOf(item);
    const auto container = placement ? placement->container : ItemContainer::Equipment;
    const auto code =
        errors.isEmpty() ? QStringLiteral("ENUM_DressResult_WrongSlot") : errors.front();
    bus_.fire("EVENT_EQUIP_FAILED",
              EventPayload()
                  .set("sysCode", Ascii{.text = code})
                  .set("itemId", ItemObjectRef{.item = item})
                  .set("slotType", static_cast<std::int64_t>(std::to_underlying(container))));
}

// The commit half of the client's two-step talent write. Nothing is announced
// when nothing was marked: an addon that clears its marks and applies them has
// not changed the character, and an event saying otherwise would send it
// redrawing a tree that did not move.
void WorldHost::applyStoredTalents() {
    if (talents_.applyStored())
        bus_.fire("EVENT_TALENTS_CHANGED", EventPayload());
}

void WorldHost::setLootScheme(int scheme) {
    if (scheme == lootScheme_)
        return;
    lootScheme_ = scheme;
    bus_.fire("EVENT_GROUP_LOOT_SCHEME_CHANGED", EventPayload());
}

void WorldHost::setLootMinQuality(int quality) {
    if (quality == lootMinQuality_)
        return;
    lootMinQuality_ = quality;
    bus_.fire("EVENT_GROUP_ITEM_QUALITY_CHANGED", EventPayload());
}

// The three member events share their fields ("name, id or nil, uniqueId or
// nil"), and all three are read by an addon rebuilding a row.
void WorldHost::announceMember(SlotId unit, const char* event) {
    const WorldRoster::UnitSlot* const slot = roster_.find(unit);
    if (slot == nullptr)
        return;
    EventPayload payload;
    payload.set("name", Wide{.text = slot->unit.name}).set("id", ObjectRef{.unit = unit});
    if (slot->unit.player)
        payload.set("uniqueId", UniqueRef{.unit = unit});
    bus_.fire(event, payload);
}

void WorldHost::announceFollowers(std::optional<SlotId> owner) {
    if (!owner.has_value() || !roster_.exists(*owner))
        return;
    bus_.fire("EVENT_UNIT_FOLLOWERS_LIST_CHANGED",
               EventPayload().set("id", ObjectRef{.unit = *owner}));
}

void WorldHost::announceActivePet(SlotId owner) {
    const auto* member = roster_.find(owner);
    if (member == nullptr)
        return;
    const bool avatar = owner == roster_.avatarId();
    if (avatar) {
        petPoints_.reset();
        petAggro_.reset();
        petMove_.reset();
        petSpell_.reset();
        bus_.fire("EVENT_ACTIVE_PET_CHANGED", EventPayload{});
    }
    if (!roster_.raidGroupCount() && (member->role == Role::Group || (avatar && !roster_.withRole(Role::Group).empty()))) {
        bus_.fire("EVENT_PARTY_MEMBER_ACTIVE_PET_CHANGED",
                  EventPayload().set("playerId", ObjectRef{.unit = owner}));
    }
}

void WorldHost::spendStatPoints(int points) {
    WorldFixture& settings = roster_.settings();
    settings.freeStatPoints = std::max(0, settings.freeStatPoints - points);
    bus_.fire("EVENT_AVATAR_STATS_CHANGED", EventPayload{});
}

void WorldHost::fireEvent(const char* name, const EventPayload& payload) { bus_.fire(name, payload); }

void WorldHost::announceWishmaster(const QString& sysName) {
    // The lamp is reported as the RESOURCE the card names, not as its name:
    // "resourceId: WishmasterResourceId", and a string there would be a value no
    // addon could hand back to WishmasterRollMultiplying.
    const FixtureWishmaster* const lamp = rules_.lampNamed(sysName);
    if (lamp == nullptr)
        return;
    const ResourceInfo& info =
        resources_.intern(ResourceKind::Wishmaster, lamp->sysName,
                          ResourceInfo{.name = lamp->name,
                                       .sysName = lamp->sysName,
                                       .description = lamp->description});
    bus_.fire("EVENT_WISHMASTER_MULTIPLYING",
               EventPayload{}.set("resourceId",
                                  ResourceRef{.kind = ResourceKind::Wishmaster, .info = &info}));
}

void WorldHost::announceOrderVote(bool accepted, const QString& reason) {
    bus_.fire("EVENT_ORDER_VOTE_ANSWER", EventPayload{}
                                              .set("isOk", accepted)
                                              .set("result", Ascii{.text = reason}));
}

void WorldHost::announceMentorMessage(std::size_t mentor) {
    bus_.fire("EVENT_MENTOR_MESSAGE_CHANGED",
               EventPayload{}.set("mentorId", SubjectRef{.subject = MentorRef{.entry = mentor}}));
}

void WorldHost::announceApprenticeGone(std::size_t mentor, std::size_t apprentice) {
    bus_.fire("EVENT_MENTOR_APPRENTICE_REMOVED",
               EventPayload{}
                   .set("mentorId", SubjectRef{.subject = MentorRef{.entry = mentor}})
                   .set("mentorPlayerId", SubjectRef{.subject = MentorRef{.entry = apprentice}}));
}

void WorldHost::announceOptionChanged(const QString& sysCustomId) {
    // "sysCustomId: string" -- an Ascii field, not a WString: it is the name an
    // addon switches on, never one a player reads.
    bus_.fire("EVENT_OPTION_CHANGED",
               EventPayload{}.set("sysCustomId", Ascii{.text = sysCustomId}));
}

void WorldHost::switchPvPFlag() {
    FixtureUnit& me = avatar();
    me.pvpFlag = !me.pvpFlag;
    bus_.fire("EVENT_AVATAR_PVP_FLAG_CHANGED", EventPayload{});
}

void WorldHost::addSocialEntry(SocialList which, const QString& name, const QString& description) {
    FixtureSocialEntry entry{.name = name, .description = description};
    if (which == SocialList::Friends) {
        const auto id = roster_.uniqueUnitNamed(name);
        const auto* member = id ? roster_.find(*id) : nullptr;
        if (member && member->unit.player && member->unit.name == name) {
            entry.level = member->unit.level;
            entry.logged = true;
            entry.onlineStatus = QStringLiteral("ENUM_AvatarOnlineStatus_Online");
            entry.zoneName = settings().zoneName;
        }
    }
    if (!social_.add(which, std::move(entry)))
        return;
    EventPayload payload;
    payload.set("name", Wide{.text = name});
    if (which == SocialList::Ignored) {
        const SocialEntryRef ref{.kind = which, .entry = social_.list(which).size() - 1};
        payload.set("id", SubjectRef{.subject = ref});
    }
    bus_.fire(which == SocialList::Friends ? "EVENT_AVATAR_FRIEND_ADDED"
                                           : "EVENT_AVATAR_IGNORE_ADDED",
              payload);
    announceSocial(which);
}

void WorldHost::removeSocialEntry(SocialList which, std::size_t entry) {
    const auto* row = atOrNull(social_.list(which), entry);
    if (!row)
        return;
    const QString name = row->name;
    const bool couldVisit = canVisitBestFriend(social_, std::nullopt);
    if (!social_.remove(which, entry))
        return;
    bus_.fire(which == SocialList::Friends ? "EVENT_AVATAR_FRIEND_REMOVED"
                                           : "EVENT_AVATAR_IGNORE_REMOVED",
              EventPayload{}.set("name", Wide{.text = name}));
    if (couldVisit != canVisitBestFriend(social_, std::nullopt))
        bus_.fire("EVENT_BEST_FRIEND_TELEPORT_STATE_CHANGED", EventPayload{});
    announceSocial(which);
}

void WorldHost::announceSocial(SocialList which) {
    bus_.fire(which == SocialList::Friends ? "EVENT_AVATAR_FRIEND_LIST_CHANGED"
                                           : "EVENT_AVATAR_IGNORE_LIST_CHANGED",
              EventPayload{});
    // Keep the earlier emulator names for existing scripts and recordings.
    bus_.fire(which == SocialList::Friends ? "EVENT_FRIEND_LIST_CHANGED"
                                            : "EVENT_IGNORE_LIST_CHANGED",
               EventPayload{});
}

void WorldHost::announceShips() {
    bus_.fire("EVENT_HANGAR_SHIPS_CHANGED", EventPayload{});
}

void WorldHost::announceHangar(const char* event) { bus_.fire(event, EventPayload{}); }

void WorldHost::announceTalk(const char* event) {
    bus_.fire(event, EventPayload{});
}

void WorldHost::syncNpcService() {
    // All changes are visible before the first callback. A handler can end
    // this conversation, reopen a service, or begin a different conversation.
    const auto* npc = npc_.interlocutor();
    const auto service = npc_.service();
    const auto conversation = npc_.conversation();
    const bool wasOpen = depositAccess_ && depositAccess_->open;
    depositAccess_.reset();
    if (service == NpcService::Deposit)
        depositAccess_ = DepositAccess{.conversation = conversation, .open = true};
    services_.setAtPostbox(npc ? npc->isMailBox : settings().atMailBox);
    const bool closeMail = service != NpcService::Mail && services_.mailBoxOpen();
    if (closeMail)
        services_.closeMailBox();
    if (wasOpen != containerOpen(ItemContainer::Deposite))
        announceDepositChange();
    if (closeMail && conversation == npc_.conversation() && !services_.mailBoxOpen()) {
        fireEvent("EVENT_MAILBOX_CLOSED");
        if (conversation == npc_.conversation() && !services_.mailBoxOpen())
            fireEvent("EVENT_MAILBOX_CHANGED");
    }
}

bool WorldHost::startTalking(const QString& name) {
    if (death_.transitioning || death_.ready() || !npc_.startInteract(name))
        return false;
    const auto conversation = npc_.conversation();
    catalogues_.clearAuctionSearch();
    syncNpcService();
    if (conversation == npc_.conversation())
        announceTalk("EVENT_TALK_STARTED");
    return true;
}

void WorldHost::stopTalking() {
    if (!npc_.stopInteract())
        return;
    const auto conversation = npc_.conversation();
    catalogues_.clearAuctionSearch();
    syncNpcService();
    if (conversation == npc_.conversation())
        announceTalk("EVENT_TALK_STOPPED");
}

bool WorldHost::selectService(NpcService service, const QString& auction) {
    const auto previous = npc_.service();
    const auto session = npc_.auctionSession();
    if (!npc_.selectService(service, auction))
        return false;
    if (session != npc_.auctionSession())
        catalogues_.clearAuctionSearch();
    if (previous == service)
        return true;
    const auto conversation = npc_.conversation();
    const auto current = [&] {
        return conversation == npc_.conversation() && service == npc_.service();
    };
    syncNpcService();
    if (current() && service == NpcService::Vendor)
        announceTalk("EVENT_VENDOR_LIST_UPDATED");
    return current();
}

void WorldHost::leaveService() {
    // An addon can already have ended the conversation.
    static_cast<void>(selectService(NpcService::Dialogue));
}

bool WorldHost::changeMoney(std::int64_t delta) {
    auto& balance = roster_.settings().money;
    if (balance < 0 || delta < -balance ||
        delta > std::numeric_limits<std::int64_t>::max() - balance)
        return false;
    balance += delta;
    return true;
}

void WorldHost::announceMoney() {
    bus_.fire("EVENT_AVATAR_MONEY_CHANGED", EventPayload{});
}

void WorldHost::announceItems(const char* event) {
    refreshContextActions();
    bus_.fire(event, EventPayload{});
}

bool WorldHost::containerOpen(ItemContainer container) const {
    // The catalogue can resolve a wardrobe id before the window opens.
    // The container view is available only for the open session.
    if (container == ItemContainer::Checkroom)
        return catalogues_.window() == CatalogueWorld::Window::Open;
    if (container == ItemContainer::Deposite)
        return depositAccess_ && depositAccess_->conversation == npc_.conversation() &&
               depositAccess_->open;
    return container != ItemContainer::Bestiary || openContainers_.contains(container);
}

bool WorldHost::containerInteracting(ItemContainer container) const {
    if (container == ItemContainer::Deposite) {
        return npc_.service() == NpcService::Deposit;
    }
    return true;
}

void WorldHost::setContainerOpen(ItemContainer container, bool open) {
    if (container != ItemContainer::Deposite) {
        if (container != ItemContainer::Bestiary || containerOpen(container) == open)
            return;
        if (open)
            openContainers_.insert(container);
        else
            openContainers_.erase(container);
        bus_.fire("EVENT_CONTAINER_CHANGED",
                  EventPayload{}.set("slotType", std::to_underlying(container)));
        return;
    }
    if (!containerInteracting(container)) {
        if (open && npc_.interactionsKnown())
            // A conversation with a non-banker simply refuses this request.
            static_cast<void>(selectService(NpcService::Deposit));
        return;
    }
    const bool wasOpen = containerOpen(container);
    if (wasOpen == open)
        return;
    depositAccess_ = DepositAccess{.conversation = npc_.conversation(), .open = open};
    announceDepositChange();
}

void WorldHost::announceDepositChange() {
    const auto conversation = npc_.conversation();
    const bool open = containerOpen(ItemContainer::Deposite);
    bus_.fire("EVENT_CONTAINER_CHANGED",
              EventPayload{}.set("slotType", std::to_underlying(ItemContainer::Deposite)));
    if (npc_.conversation() == conversation && containerOpen(ItemContainer::Deposite) == open)
        announceItems("EVENT_DEPOSITE_BOX_CHANGED");
}

bool WorldHost::toggleDepositInteraction() {
    if (containerInteracting(ItemContainer::Deposite)) {
        stopTalking();
        return true;
    }
    const auto* current = npc_.interlocutor();
    if (current && current->isDepositeBoxAccessor)
        return selectService(NpcService::Deposit);
    const auto& interactors = npc_.interactors();
    const auto banker = std::ranges::find_if(interactors, &FixtureInteractor::isDepositeBoxAccessor);
    const auto next = npc_.conversation() + 1;
    if (banker == interactors.end() || !startTalking(banker->name))
        return false;
    if (npc_.conversation() == next && npc_.requestInteractions())
        announceTalk("EVENT_INTERACTION_STARTED");
    if (npc_.conversation() == next && npc_.service() == NpcService::Dialogue)
        // The input was consumed even when a Lua callback cancels the bank.
        static_cast<void>(selectService(NpcService::Deposit));
    return true;
}

void WorldHost::announceSpell(const char* event) {
    refreshContextActions();
    bus_.fire(event, EventPayload{});
}

void WorldHost::announceQuest(const char* event) { bus_.fire(event, EventPayload{}); }

bool WorldHost::askForNextQuest() {
    // "false, если клиент находится в состоянии ожидания ответа от сервера" --
    // and in this world he never is: the answer is the event the caller raises
    // immediately after, on the same thread, so the wait is over before any
    // second ask can happen. Answering true always is the honest emulation of
    // that, not a shortcut -- and the latch is kept so the day this world grows
    // a real round trip has somewhere to put it.
    waitingForNextQuest_ = false;
    return true;
}

void WorldHost::announceBoxOpened(bool opened) {
    // "sysResult: string (enum \"ENUM_BoxOperationResult_...\") - код
    // результата" -- a TEXT enum, so the name itself travels. Only two of the
    // eleven codes are reachable here: the box opened, or the thing handed in
    // was not a box at all.
    bus_.fire("EVENT_BOX_OPERATION_RESULT",
               EventPayload{}.set("sysResult",
                                  Ascii{.text = QString::fromLatin1(
                                            opened ? "ENUM_BoxOperationResult_OperationSuccess"
                                                   : "ENUM_BoxOperationResult_ItemIsNotBox")}));
}

void WorldHost::announceQuestionRemoved(std::size_t question) {
    bus_.fire("EVENT_QUESTION_REMOVED",
               EventPayload{}.set("id", SubjectRef{.subject = QuestionRef{.entry = question}}));
}

void WorldHost::announceWheelItems(std::int64_t wheel) {
    const auto* entry = accounts().wheel(wheel);
    if (!entry)
        return;
    // GameIds are numeric. Prefer a fixture's resource id, otherwise use
    // the first item of this kind as its stable, run-local catalogue number.
    const auto numbers = [&](const QStringList& names) {
        CraftDice list;
        for (const auto& name : names) {
            const auto id = items().idBySysName(name);
            if (!id)
                continue;
            const auto value = items().find(*id)->resourceIntId;
            list.values.push_back(value > 0 ? value : static_cast<int>(*id) + 1);
        }
        return list;
    };
    bus_.fire("EVENT_WHEELOFLOOT_ITEMS", EventPayload{}
                                             .set("wheelId", static_cast<double>(wheel))
                                             .set("slots", numbers(entry->rollSlots))
                                             .set("prizes", numbers(entry->prizes)));
}

void WorldHost::announceJumpCheck(std::size_t poi, const QString& sector, bool success) {
    EventPayload payload;
    payload.set("id", SubjectRef{.subject = AstralEntryRef{.kind = AstralList::Poi, .entry = poi}})
        .set("isSuccess", success)
        .set("sectorId", ResourceRef{.kind = ResourceKind::AstralSector,
                                     .info = &resources_.intern(
                                         ResourceKind::AstralSector, sector,
                                         ResourceInfo{.name = sector, .sysName = sector})});
    if (!success) {
        const auto index = ships().sectorNamed(sector);
        const auto& astral = ships().astral();
        if (index && astral.sectors.at(*index).requiredUnlock > astral.playerUnlockLevel)
            payload.set("failEntries", Wide{avatar().name});
        else
            payload.set("failEntries", ObjectList{}); // no more specific reason in this fixture
    }
    bus_.fire("EVENT_ASTRAL_SECTOR_CHECK_JUMP_RESULT", payload);
}

void WorldHost::announceRenameReply(bool success, const QString& sysNameErrorKind,
                                    const QString& name) {
    bus_.fire("EVENT_TRANSPORT_RENAME_REPLY_RESULT", EventPayload{}
                                                          .set("success", success)
                                                          .set("sysNameErrorKind",
                                                               Ascii{.text = sysNameErrorKind})
                                                          .set("name", Wide{.text = name}));
}

void WorldHost::announceCurrentQuest() {
    EventPayload payload;
    if (const auto current = quests_.current())
        payload.set("questId", ResourceRef{.kind = ResourceKind::Quest,
                                          .info = &questResource(*this, *quests_.at(*current))});
    bus_.fire("EVENT_CURRENT_QUEST_CHANGED", payload);
}

void WorldHost::announceQuestBook() { bus_.fire("EVENT_QUEST_BOOK_CHANGED", EventPayload{}); }

std::optional<SlotId> WorldHost::guildPlayer(const FixtureGuildMember& member) const {
    if (member.isAvatar)
        return roster().avatarId();
    return member.online() ? roster().uniqueUnitNamed(member.name) : std::nullopt;
}

namespace {
[[nodiscard]] EventPayload guildMemberPayload(const WorldHost& world, std::size_t member,
                                              const FixtureGuildMember& entry) {
    EventPayload payload;
    payload.set("id", SubjectRef{.subject = GuildMemberRef{.member = member}});
    if (const auto player = world.guildPlayer(entry))
        payload.set("playerId", ObjectRef{.unit = *player});
    payload.set("name", Wide{.text = entry.name});
    return payload;
}
} // namespace

void WorldHost::announceGuildMember(std::size_t member) {
    if (const auto* entry = guild_.at(member))
        bus_.fire("EVENT_GUILD_MEMBER_CHANGED", guildMemberPayload(*this, member, *entry));
}

void WorldHost::changeGuildRank(std::size_t member, int rank) {
    if (!guild_.changeRank(member, rank))
        return;
    const auto payload = guildMemberPayload(*this, member, *guild_.at(member));
    bus_.fire("EVENT_GUILD_MEMBER_RANK_CHANGED", payload);
    bus_.fire("EVENT_GUILD_MEMBER_CHANGED", payload);
}

void WorldHost::setGuildText(GuildText field, const QString& text,
                             std::optional<std::size_t> member) {
    if (!guild_.setText(field, text, member))
        return;
    switch (field) {
    case GuildText::Message:
        bus_.fire("EVENT_GUILD_MESSAGE_CHANGED", EventPayload{});
        break;
    case GuildText::Description:
        bus_.fire("EVENT_GUILD_DESCRIPTION_CHANGED", EventPayload{});
        bus_.fire("EVENT_GUILD_INFO_CHANGED", EventPayload{});
        break;
    case GuildText::Member:
        announceGuildMember(*member);
        break;
    }
}

void WorldHost::changeRide(std::optional<MountRide> ride) {
    const auto previous = mounts_.active();
    const auto look = mounts_.activeSkin();
    if (!mounts_.ride(ride))
        return;
    const bool changedSkin = look != mounts_.activeSkin();
    if (previous != mounts_.active())
        fireEvent("EVENT_ACTIVE_MOUNT_CHANGED");
    if (changedSkin)
        fireEvent("EVENT_ACTIVE_MOUNT_SKIN_CHANGED");
}

void WorldHost::summon(MountRide ride) {
    if (avatar().dead || !mounts_.available(ride))
        return;
    const auto caster = roster_.avatarId();
    finishCast(caster);
    // Finish handlers may have started a replacement action.
    if (casts_.contains(caster) || avatar().dead || !mounts_.available(ride) ||
        (mounts_.active() == ride.mount && mounts_.activeSkin() == ride.look))
        return;
    preparedSpell_.clear();
    const auto* mount = mounts_.at(ride.mount);
    const auto duration = mount->currentLevelStats.castTimeMs;
    if (duration <= 0)
        changeRide(ride);
    else
        beginCast(caster, mount->name, duration, nullptr, ride);
}

void WorldHost::dismount() {
    const auto caster = roster_.avatarId();
    if (const auto* cast = castAction(caster); cast && cast->summon)
        finishCast(caster);
    changeRide(std::nullopt);
}

bool WorldHost::setMountSkin(MountSkinRef skin) {
    if (!mounts_.wear(skin))
        return false;
    fireEvent("EVENT_ACTIVE_MOUNT_SKIN_CHANGED");
    return true;
}

void WorldHost::setMetamorphSkin(MountSkinRef skin) {
    if (mounts_.morph(skin) && mounts_.active() == mounts_.stable().metamorph)
        fireEvent("EVENT_ACTIVE_MOUNT_SKIN_CHANGED");
}

void WorldHost::feedMount(std::size_t mount, int amount) {
    if (mounts_.feed(mount, amount) <= 0)
        return;
    fireEvent("EVENT_STABLE_FOOD_CHANGED");
    fireEvent("EVENT_STABLE_MOUNT_CHANGED",
              EventPayload{}.set("id", SubjectRef{.subject = MountRef{.mount = mount}}));
}

void WorldHost::announceLootForGreedNeed(std::size_t roll) {
    const ItemWorld::LootRoll* const entry = items_.rollAt(roll);
    if (entry == nullptr)
        return;
    bus_.fire("EVENT_LOOT_FOR_GREED_NEED",
               EventPayload{}
                   .set("rollId", SubjectRef{.subject = LootRollRef{.roll = roll}})
                   .set("itemId", ItemObjectRef{.item = entry->item})
                   .set("count", static_cast<std::int64_t>(entry->count)));
}

void WorldHost::announceGreedNeedSelected(std::size_t roll, std::size_t looter) {
    const ItemWorld::LootRoll* const entry = items_.rollAt(roll);
    const ItemWorld::LootRoll::Looter* const found =
        entry != nullptr ? atOrNull(entry->looters, looter) : nullptr;
    if (found == nullptr)
        return;
    const ItemWorld::LootRoll::Looter& who = *found;
    EventPayload payload;
    payload.set("rollId", SubjectRef{.subject = LootRollRef{.roll = roll}});
    if (roster_.exists(who.unit))
        payload.set("looterId", ObjectRef{.unit = who.unit});
    payload.set("looterName", Wide{.text = who.name});
    const qsizetype choice = greedNeedChoiceNames().indexOf(who.choice);
    payload.set("choice", static_cast<std::int64_t>(std::max<qsizetype>(0, choice)));
    bus_.fire("EVENT_GREED_NEED_SELECTED", payload);
}

void WorldHost::fireInspectedMedals(SlotId unit) {
    // "medals - table of Number(ObjectId) ... индексированный с 1". Empty for
    // anybody but the avatar: a fixture holds ONE character's medal case, and
    // an empty list is what the client sends for somebody who has earned none.
    bus_.fire("EVENT_INSPECT_AVATAR_MEDALS_RESULT",
               EventPayload{}
                   .about(unit)
                   .set("unitId", ObjectRef{.unit = unit})
                   .set("medals", ObjectList{}));
}

void WorldHost::fireFoundMedalRanks(const std::vector<const ResourceInfo*>& ranks) {
    // The card gives this event's "поля" as "table of MedalRankId" and no field
    // name at all -- so the params ARE the list. See EventPayload::whole.
    bus_.fire("EVENT_MEDALS_SEARCH_RESULTS",
               EventPayload{}.whole(
                   ResourceList{.kind = ResourceKind::MedalRank, .infos = ranks}));
}

void WorldHost::fireFoundTutorials(const QString& request,
                                   std::vector<const ResourceInfo*> tutorials,
                                   std::vector<const ResourceInfo*> categories) {
    EventPayload payload;
    // "id: TutorialId - идентификатор обучения" -- one of them, beside the
    // list: the first match is the one the client scrolls to.
    if (!tutorials.empty())
        payload.set("id", ResourceRef{.kind = ResourceKind::Tutorial, .info = tutorials.front()});
    payload.set("request", Wide{.text = request})
        .set("tutorials",
             ResourceList{.kind = ResourceKind::Tutorial, .infos = std::move(tutorials)})
        .set("categories", ResourceList{.kind = ResourceKind::TutorialCategory,
                                        .infos = std::move(categories)});
    bus_.fire("EVENT_TUTORIAL_SEARCH_RESULT", payload);
}

void WorldHost::announceMountTalents(std::size_t mount) {
    bus_.fire("EVENT_STABLE_MOUNT_TALENTS_CHANGED",
               EventPayload{}.set("id", SubjectRef{.subject = MountRef{.mount = mount}}));
}

void WorldHost::announceCombat(SlotId unit, CombatState state) {
    bus_.fire("EVENT_OBJECT_COMBAT_STATUS_CHANGED",
               EventPayload()
                   .about(unit)
                   .set("objectId", ObjectRef{.unit = unit})
                   .set("inCombat", state == CombatState::Fighting));
}

// EVENT_OBJECT_HEALTH_CHANGED as the docs describe it. The absorb and
// invulnerability fields stay out: a fixture models neither, and the docs mark
// every one of them "or nil".
EventPayload WorldHost::healthPayload(CombatTarget target, int delta, int percentsDelta) {
    return EventPayload()
        .about(target)
        .set("id", combatId(target))
        .set("healthDelta", std::int64_t{delta})
        .set("healthPercentsDelta", std::int64_t{percentsDelta})
        .set("isInvulnerableChanged", false);
}

} // namespace aoui::emu
