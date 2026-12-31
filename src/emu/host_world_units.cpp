// The read side of the world: object.* / unit.* / avatar.* over the roster,
// plus the guild, currencyExchange and userMods one-liners that answer from
// the same fixture. Split from host_world.cpp along its own section markers;
// the bodies are verbatim.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>

#include <QString>
#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_sheet.h"
#include "emu/host_ships.h"
#include "emu/host_spells.h"
#include "emu/host_world.h"
#include "emu/host_world_parts.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "emu/world_ships.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// The creature a subject belongs to, when it belongs to one at all: a creature
// names itself, a buff names its bearer, an item names nobody.
[[nodiscard]] std::optional<SlotId> bearerOf(const ObjectSubject& subject) {
    if (const auto* const creature = std::get_if<CreatureRef>(&subject))
        return creature->unit;
    if (const auto* const buff = std::get_if<BuffRef>(&subject))
        return buff->unit;
    return std::nullopt;
}

// The roster slot an id refers to, or null when the id is not ours, names a
// buff, or names a creature that is gone -- which is what object.IsExist is for.
[[nodiscard]] const WorldRoster::UnitSlot* slotAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return nullptr;
    const auto* const creature = std::get_if<CreatureRef>(handle);
    if (creature == nullptr)
        return nullptr; // a buff instance or an item is not a creature
    return hostOf(L).roster().find(creature->unit);
}

[[nodiscard]] const FixtureUnit* unitAt(lua_State* L, int at) {
    const WorldRoster::UnitSlot* const slot = slotAt(L, at);
    return slot == nullptr ? nullptr : &slot->unit;
}

// ---- buffs -----------------------------------------------------------------

// The buff a handle names, or null when it names a creature (or nothing).
[[nodiscard]] const FixtureBuff* buffAt(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return nullptr;
    const auto* const buff = std::get_if<BuffRef>(handle);
    if (buff == nullptr)
        return nullptr;
    const WorldRoster::UnitSlot* const slot = hostOf(L).roster().find(buff->unit);
    return slot == nullptr ? nullptr : slot->buff(buff->buff);
}

// The part of the buff card "Доступны как для ресурса, так и для экземпляра
// бафа" -- all that a BuffId answers -- minus what a fixture has no opinion on.
// `texture` is a UITextureId in the client, and one here too: named by the
// buff's sysName, and with the icon behind it when the fixture says where the
// icon lives and the run has the game's resources. It used to be the bare
// sysName string, which SetBackgroundTexture could only refuse.
void pushBuffResourceInfo(lua_State* L, const FixtureBuff& buff) {
    lua_newtable(L);
    // "buffId: BuffId - Id РЕСУРСА буфа", which is not the id of the instance
    // this card is about: that one is `ownerId`'s companion and the caller
    // already has it. object.GetBuffRanks is handed exactly this field and
    // takes a resource, so an ObjectId here made the pair unusable.
    pushResourceId(L, ResourceKind::Buff, worldOf(L).buffResourceId(buff));
    lua_setfield(L, -2, "buffId");
    pushWString(L, buff.name);
    lua_setfield(L, -2, "name");
    pushLuaText(L, buff.sysName);
    lua_setfield(L, -2, "sysName");
    pushGameTextureId(L, buff.sysName.toStdString(), buff.imageRef.toStdString());
    lua_setfield(L, -2, "texture");
    lua_pushboolean(L, buff.stackLimit > 1 ? 1 : 0);
    lua_setfield(L, -2, "isStackable");
    lua_pushinteger(L, buff.stackLimit);
    lua_setfield(L, -2, "stackLimit");
    lua_pushboolean(L, buff.positive ? 1 : 0);
    lua_setfield(L, -2, "isPositive");
    lua_pushboolean(L, buff.gradual ? 1 : 0);
    lua_setfield(L, -2, "isGradual");
    // "canDetach: можно ли скликивать такой баф" -- the same property
    // object.RemoveBuff refuses on ("если этот бафф можно снять (прописано в
    // его свойствах)"), so it is read from the buff rather than assumed.
    lua_pushboolean(L, buff.removable ? 1 : 0);
    lua_setfield(L, -2, "canDetach");
    // The same answer the tooltip card gives: a permanent aura has no timer.
    lua_pushboolean(L, buff.showsDuration() ? 1 : 0);
    lua_setfield(L, -2, "isNeedVisualizeDuration");
    // "priority: int (ENUM_UIBuffPriority)" -- the constant by NAME, read from
    // the run's own globals as the four buff events read it; an undeclared name
    // leaves the field out rather than guessing its number.
    lua_getglobal(L, buffPriorityConstant(buff).toUtf8().constData());
    if (lua_isnil(L, -1))
        lua_pop(L, 1);
    else
        lua_setfield(L, -2, "priority");
    // "hash_map<string, true>": the group names are the KEYS, and every value
    // is true. An addon asks `info.groups["Food"]`, so a list would answer nil
    // for every question it can ask.
    lua_newtable(L);
    for (const QString& group : buff.groups) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, group.toUtf8().constData());
    }
    lua_setfield(L, -2, "groups");
    lua_newtable(L);
    for (const auto& [at, spell] : std::views::enumerate(buff.gainSpells)) {
        pushNamedSpell(L, spell);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "gainSpells");
    // "isNeedVisualize: ... Если false для ресурса, то false для всех
    // экземпляров" -- the fixture's own flag, the one GetBuffsWithProperties
    // already filters on. It was answered as `needVisualize`, a name the card
    // never uses, and always true.
    lua_pushboolean(L, buff.needVisualize ? 1 : 0);
    lua_setfield(L, -2, "isNeedVisualize");
}

// The whole card of one buff INSTANCE: the resource's part, then the numbers
// only an instance has. Its ids come from the handle (pushBuffInstanceIds).
enum class BuffResource : std::uint8_t { Omit, Include };
void pushBuffInfo(lua_State* L, const FixtureBuff& buff, BuffResource resource) {
    const auto* card = hostOf(L).roster().buffResource(buff.sysName);
    if (resource == BuffResource::Include && card != nullptr)
        pushBuffResourceInfo(L, *card);
    else
        lua_newtable(L);
    lua_pushboolean(L, buff.needVisualize ? 1 : 0);
    lua_setfield(L, -2, "isNeedVisualize");
    if (const auto* caster = unitNamed(L, buff.producer)) {
        pushObjectId(L, caster->id);
        lua_setfield(L, -2, "casterId");
    }
    lua_pushinteger(L, static_cast<lua_Integer>(buff.durationMs));
    lua_setfield(L, -2, "durationMs");
    lua_pushinteger(L, static_cast<lua_Integer>(buff.remainingMs));
    lua_setfield(L, -2, "remainingMs");
    lua_pushinteger(L, buff.stackCount);
    lua_setfield(L, -2, "stackCount");
}

// Ships have a buff manager, but the ship fixture carries no buffs.
// Return an empty list for a valid ship and no result for an invalid id.
int pushBuffIds(lua_State* L, std::function_ref<bool(const FixtureBuff&)> matches) {
    const WorldRoster::UnitSlot* const slot = slotAt(L, 1);
    if (slot == nullptr && shipAt(L, 1) == nullptr)
        return 0;
    lua_newtable(L);
    if (slot == nullptr)
        return 1;
    int at = 0;
    for (const WorldRoster::BuffSlot& buff : slot->buffs) {
        if (!matches(buff.buff))
            continue;
        pushObjectId(L, slot->id, buff.id);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

int objectGetBuffs(lua_State* L) {
    return pushBuffIds(L, [](const FixtureBuff&) { return true; });
}

int objectGetBuffsWithProperties(lua_State* L) {
    const bool wantPositive = lua_toboolean(L, 2) != 0;
    const bool wantVisible = lua_toboolean(L, 3) != 0;
    return pushBuffIds(L, [=](const FixtureBuff& buff) {
        return buff.positive == wantPositive && buff.needVisualize == wantVisible;
    });
}

// remort.CanGetRemortsList() -- "true, если можно получить список". Nothing in
// this world has remorted, so there is no list to ask for: false is the answer,
// and it is the one every caller branches on before calling GetRemortsList.
// ---- the client's undocumented-but-real corner ------------------------------
// Every one of these is called by a published addon on a live path and works in
// the game; none is in the API docs. See resources/emu/api_names_extra.txt for
// the rule that let them in.

// ---- unit.* readers over the roster -----------------------------------------

// Both are defined further down; the two aliases below are the client's second
// spelling of each, and answering them from anywhere but the original would be
// two implementations of one question.
int objectIsFriend(lua_State* L);

// The flag readers, one line each, over the same template idiom objectFlag uses
// for the creature booleans it already answers.
template <bool FixtureUnit::* Flag>
int unitFlag(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    lua_pushboolean(L, unit != nullptr && unit->*Flag ? 1 : 0);
    return 1;
}

template <int FixtureUnit::* Value>
int unitNumberOf(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_pushinteger(L, unit->*Value);
    return 1;
}

// unit.IsEnemy / IsFriend -- undocumented spellings of object.IsEnemy and
// object.IsFriend that Healer uses; the client answers both.
int unitIsFriendAlias(lua_State* L) { return objectIsFriend(L); }

int unitIsAvatarRelated(lua_State* L) {
    const auto* slot = slotAt(L, 1);
    const auto avatar = hostOf(L).roster().avatarId();
    lua_pushboolean(L, (slot != nullptr && (slot->id == avatar || slot->owner == avatar)) ? 1 : 0);
    return 1;
}

int unitGetPetOwner(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    const WorldRoster& roster = hostOf(L).roster();
    const WorldRoster::UnitSlot* const slot = id.has_value() ? roster.find(*id) : nullptr;
    if (slot == nullptr || !slot->owner.has_value())
        return 0;
    pushObjectId(L, *slot->owner);
    return 1;
}

int unitGetPrimaryTarget(lua_State* L) {
    if (const auto* slot = slotAt(L, 1))
        if (const auto target = hostOf(L).primaryTargetSlot(slot->id)) {
            pushObjectId(L, *target);
            return 1;
        }
    return 0;
}

// unit.GetSysRace( unitId ) -- the race as the STRING form of the enum. The
// numeric sibling is deliberately not answered (see unitGetRace): the enum's own
// card calls the family textual and states no numbers.
int unitGetSysRace(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    pushLuaText(L, unit->creatureRace);
    return 1;
}

// Use the same inspection boundary as GetEquipmentItemIds.
int unitHasEquipment(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    WorldHost& world = hostOf(L);
    bool anything = false;
    if (id && (*id == world.roster().avatarId() || id == world.inspecting())) {
        for (int slot = 0; !anything && slot < static_cast<int>(DressSlot::Undressable); ++slot)
            anything =
                equipmentItem(world, *id, ItemContainer::Equipment, static_cast<DressSlot>(slot))
                    .has_value();
    }
    lua_pushboolean(L, anything ? 1 : 0);
    return 1;
}

int unitGetEquipmentSize(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    const WorldHost& world = hostOf(L);
    const bool visible = id && (*id == world.roster().avatarId() || id == world.inspecting());
    lua_pushinteger(L, visible ? static_cast<lua_Integer>(DressSlot::Undressable) : 0);
    return 1;
}

// unit.GetVeteranRank( unitId ) -- "table or nil - если ранг есть". A player
// without one has no table, which is what every caller branches on.
int unitGetVeteranRank(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr || unit->veteranRank.isEmpty())
        return 0;
    lua_newtable(L);
    pushWString(L, unit->veteranRank);
    lua_setfield(L, -2, "name");
    pushWString(L, unit->veteranRankDescription);
    lua_setfield(L, -2, "description");
    return 1;
}

struct Regalia {
    const char* type;
    ResourceKind kind;
    QString FixtureUnit::* selected;
    QStringList FixtureUnit::* available;
};

constexpr std::array kRegalia{
    Regalia{.type = "ENUM_PLAYER_REGALIA_TITLE", .kind = ResourceKind::Title,
            .selected = &FixtureUnit::title, .available = &FixtureUnit::titles},
    Regalia{.type = "ENUM_PLAYER_REGALIA_BANNER", .kind = ResourceKind::Banner,
            .selected = &FixtureUnit::banner, .available = &FixtureUnit::banners},
    Regalia{.type = "ENUM_PLAYER_REGALIA_PORTRAIT", .kind = ResourceKind::Portrait,
            .selected = &FixtureUnit::portrait, .available = &FixtureUnit::portraits},
};

[[nodiscard]] const Regalia* regaliaAt(lua_State* L, int at) {
    if (lua_isnoneornil(L, at))
        return nullptr;
    for (const Regalia& regalia : kRegalia) {
        lua_getglobal(L, regalia.type);
        const bool matches = !lua_isnil(L, -1) && lua_rawequal(L, at, -1) != 0;
        lua_pop(L, 1);
        if (matches)
            return &regalia;
    }
    return nullptr;
}

void pushRegalia(lua_State* L, const Regalia& regalia, const QString& name) {
    pushResourceId(L, regalia.kind,
                   hostOf(L).resources().intern(regalia.kind, name, ResourceInfo{.name = name}));
}

int unitGetPlayerRegalia(lua_State* L) {
    const auto* unit = unitAt(L, 1);
    const auto* regalia = regaliaAt(L, 2);
    if (unit == nullptr || !unit->player || regalia == nullptr || (unit->*regalia->selected).isEmpty())
        return 0;
    pushRegalia(L, *regalia, unit->*regalia->selected);
    return 1;
}

int avatarGetRegaliaList(lua_State* L) {
    const auto* regalia = regaliaAt(L, 1);
    if (regalia == nullptr)
        return 0;
    lua_newtable(L);
    int index = 0;
    for (const auto& name : hostOf(L).avatar().*regalia->available) {
        pushRegalia(L, *regalia, name);
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

int avatarSetRegalia(lua_State* L) {
    const auto* regalia = regaliaAt(L, 1);
    if (regalia == nullptr)
        return 0;
    auto& host = hostOf(L);
    auto& avatar = host.avatar();
    QString name;
    if (!lua_isnoneornil(L, 2)) {
        const auto* info = resourceIdAt(L, 2, regalia->kind);
        if (info == nullptr || !(avatar.*regalia->available).contains(info->name))
            return 0;
        name = info->name;
    }
    if (avatar.*regalia->selected == name)
        return 0;
    avatar.*regalia->selected = std::move(name);
    host.fireEvent("EVENT_PLAYER_REGALIA_CHANGED",
                   EventPayload().set("playerId", ObjectRef{.unit = host.roster().avatarId()})
                       .set("type", ConstantRef{.name = QString::fromLatin1(regalia->type)}));
    return 0;
}

// unit.GetZonePvPDanger( unitId ) -- "string (enum ENUM_ZoneDanger_...)". A
// STRING enum, like the creature races: the card writes the name in quotes and
// lists no numbers, so the name is the whole answer.
int unitGetZonePvPDanger(lua_State* L) {
    if (unitAt(L, 1) == nullptr)
        return 0;
    const auto zone = hostOf(L).settings().zonePvPType;
    // The fixture only has the zone type. Treat sanctuary, graveyard and
    // contested territory as neutral, and the player's homeland as friendly.
    const bool neutral = zone == ZonePvPType::Sanctuary || zone == ZonePvPType::Graveyard ||
                         zone == ZonePvPType::Contested;
    lua_pushstring(L, neutral                         ? "ENUM_ZoneDanger_Neutral"
                      : zone == ZonePvPType::Homeland ? "ENUM_ZoneDanger_Friend"
                                                      : "ENUM_ZoneDanger_Enemy");
    return 1;
}

// avatar.GetHearthStoneLocator() -- where the hearth stone points: "map, zone,
// locator: WString" and the ObjectId to hand to UseHearthStoneToLocation.
//
// FOUR values, not a table -- the card lists them as separate returns, and a
// caller writes `local map, zone, locator, id = ...`. Answering a table would
// leave every one of those four nil.
int avatarGetHearthStoneLocator(lua_State* L) {
    WorldHost& host = hostOf(L);
    if (!host.settings().hasHearthStone)
        return 0;
    // The stone is bound where the character stands: the fixture describes one
    // place, and that is the only location this world can name.
    pushWString(L, host.settings().mapName);
    pushWString(L, host.settings().zoneName);
    pushWString(L, host.settings().subZoneName);
    pushObjectId(L, host.roster().avatarId());
    return 4;
}

int objectIsValidBuff(lua_State* L) {
    lua_pushboolean(L, buffAt(L, 1) != nullptr ? 1 : 0);
    return 1;
}

// "Доступны только для экземпляра бафа: id: ObjectId - Id объекта буфа,
// ownerId: ObjectId or nil - Id объекта, на котором висит буф". An addon keys
// its slots on `id` -- ModernUI repaints an aura bar's icon only when the id it
// holds differs from the card's, so a card without one (nil == nil) left every
// icon unpainted. A BuffId resource has neither: it is nobody's instance.
void pushBuffInstanceIds(lua_State* L, int at) {
    const ObjectSubject* const handle = objectIdAt(L, at);
    if (handle == nullptr)
        return;
    const auto* const ref = std::get_if<BuffRef>(handle);
    if (ref == nullptr)
        return;
    pushObjectId(L, *handle);
    lua_setfield(L, -2, "id");
    pushObjectId(L, ref->unit);
    lua_setfield(L, -2, "ownerId");
}

// "В качестве аргумента может принимать как id экземпляра бафа, так и ресурса
// (BuffId) бафа. Набор информации для ресурса бафа является подмножеством
// набора информации для экземпляра бафа." A BuffId used to answer nil, which
// is what an addon resolving the producerBuff of a buff got back.
int objectGetBuffInfo(lua_State* L) {
    if (const FixtureBuff* const buff = buffAt(L, 1)) {
        if (lua_toboolean(L, 3) != 0) {
            const auto* card = hostOf(L).roster().buffResource(buff->sysName);
            if (card == nullptr)
                return 0;
            pushBuffResourceInfo(L, *card);
            return 1;
        }
        pushBuffInfo(L, *buff,
                     lua_isnoneornil(L, 2) || lua_toboolean(L, 2) != 0 ? BuffResource::Include
                                                                       : BuffResource::Omit);
        pushBuffInstanceIds(L, 1);
        return 1;
    }
    const ResourceInfo* const resource = resourceIdAt(L, 1, ResourceKind::Buff);
    if (resource == nullptr)
        return 0;
    if (const auto* card = hostOf(L).roster().buffResource(resource->sysName)) {
        pushBuffResourceInfo(L, *card);
        return 1;
    }
    // A resource nobody in this world wears: its own name and icon, and no
    // property the fixture never stated.
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "buffId");
    pushWString(L, resource->name);
    lua_setfield(L, -2, "name");
    pushLuaText(L, resource->sysName);
    lua_setfield(L, -2, "sysName");
    pushGameTextureId(L, resource->sysName.toStdString(), std::string{});
    lua_setfield(L, -2, "texture");
    return 1;
}

// A resource exposes its unformatted description. An instance uses the
// ValuedText representation even when the fixture supplies no description.
int objectGetBuffTooltipInfo(lua_State* L) {
    const FixtureBuff* const buff = buffAt(L, 1);
    const auto* resource = buff != nullptr ? &worldOf(L).buffResourceId(*buff)
                                           : resourceIdAt(L, 1, ResourceKind::Buff);
    if (resource == nullptr)
        return 0;
    const auto* card = buff != nullptr ? buff : hostOf(L).roster().buffResource(resource->sysName);
    lua_newtable(L);
    pushWString(L, card != nullptr ? card->name : resource->name);
    lua_setfield(L, -2, "name");
    pushGameTextureId(L, resource->sysName.toStdString(),
                      card != nullptr ? card->imageRef.toStdString() : std::string{});
    lua_setfield(L, -2, "texture");
    if (buff == nullptr) {
        pushWString(L, resource->description);
        lua_setfield(L, -2, "description");
        return 1;
    }
    pushPlainValuedText(L, resource->description);
    lua_setfield(L, -2, "description");
    const ObjectSubject* const handle = objectIdAt(L, 1);
    // "ownerId: ObjectId or nil - Id объекта, на котором висит буф, если такой
    // объект есть" -- a buff resource has no owner, an instance does, and the
    // owner is the creature it hangs on, not the buff itself.
    if (handle != nullptr)
        if (const auto* const ref = std::get_if<BuffRef>(handle)) {
            pushObjectId(L, ref->unit);
            lua_setfield(L, -2, "ownerId");
        }
    lua_pushboolean(L, buff->showsDuration() ? 1 : 0);
    lua_setfield(L, -2, "isNeedVisualizeDuration");
    lua_pushinteger(L, buff->stackCount);
    lua_setfield(L, -2, "stackCount");
    lua_pushinteger(L, static_cast<lua_Integer>(buff->durationMs));
    lua_setfield(L, -2, "durationMs");
    lua_pushinteger(L, static_cast<lua_Integer>(buff->remainingMs));
    lua_setfield(L, -2, "remainingMs");
    return 1;
}

int objectGetBuffDynamicInfo(lua_State* L) {
    const FixtureBuff* const buff = buffAt(L, 1);
    if (buff == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, static_cast<lua_Integer>(buff->durationMs));
    lua_setfield(L, -2, "durationMs");
    lua_pushinteger(L, static_cast<lua_Integer>(buff->remainingMs));
    lua_setfield(L, -2, "remainingMs");
    lua_pushinteger(L, buff->stackCount);
    lua_setfield(L, -2, "stackCount");
    return 1;
}

// GetBuffsInfo( data ) -- keyed by buff id, from either a creature or a list of
// buff ids, as the docs describe both forms.
int objectGetBuffsInfo(lua_State* L) {
    // "ignoreInvisibleBuffs" -- the card's own example lists the VISIBLE buffs
    // with it, so a buff whose isNeedVisualize is false is left out. Read
    // before anything is pushed, as everywhere on this boundary.
    const bool ignoreInvisible = lua_toboolean(L, 3) != 0;
    const auto resource = lua_isnoneornil(L, 2) || lua_toboolean(L, 2) != 0 ? BuffResource::Include
                                                                            : BuffResource::Omit;
    lua_newtable(L); // the result, built by pushing pairs into it
    const int result = lua_gettop(L);
    const auto addBuff = [L, result, ignoreInvisible, resource](int idIndex) {
        const FixtureBuff* const buff = buffAt(L, idIndex);
        if (buff == nullptr || (ignoreInvisible && !buff->needVisualize))
            return;
        lua_pushvalue(L, idIndex); // key: the id itself
        // "значения - таблицы информации о бафах": the same card as
        // GetBuffInfo of that instance, its ids included.
        pushBuffInfo(L, *buff, resource);
        pushBuffInstanceIds(L, idIndex);
        lua_settable(L, result);
    };
    if (lua_istable(L, 1)) {
        const std::size_t count = lua_objlen(L, 1);
        for (std::size_t i = 1; i <= count; ++i) {
            lua_rawgeti(L, 1, static_cast<int>(i));
            addBuff(lua_gettop(L));
            lua_pop(L, 1);
        }
        return 1;
    }
    const WorldRoster::UnitSlot* const slot = slotAt(L, 1);
    if (slot == nullptr)
        return 1; // an object with no buff manager: an empty map, not nil
    for (const WorldRoster::BuffSlot& buff : slot->buffs) {
        pushObjectId(L, slot->id, buff.id);
        const int id = lua_gettop(L);
        addBuff(id);
        lua_pop(L, 1);
    }
    return 1;
}

// ---- object.* --------------------------------------------------------------

[[nodiscard]] const FixtureShipDevice* shipDeviceAt(lua_State* L, int at) {
    const auto id = objectIdShipDeviceAt(L, at);
    return id ? hostOf(L).ships().mountedDevice(*id) : nullptr;
}

int objectIsExist(lua_State* L) {
    const bool exists =
        unitAt(L, 1) != nullptr || shipDeviceAt(L, 1) != nullptr || shipAt(L, 1) != nullptr;
    lua_pushboolean(L, exists ? 1 : 0);
    return 1;
}

int objectGetName(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit != nullptr)
        pushWString(L, unit->name);
    else if (const auto* device = shipDeviceAt(L, 1))
        pushWString(L, device->name);
    else if (const auto* ship = shipAt(L, 1))
        pushWString(L, ship->name);
    else
        return 0;
    return 1;
}

template <bool FixtureUnit::* Field>
int objectFlag(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    lua_pushboolean(L, unit != nullptr && unit->*Field);
    return 1;
}

// IsDead is true only at the body. The avatar in Purgatory is neither
// a corpse in the old zone nor a living player (avatar.IsAlive).
int objectIsDead(lua_State* L) {
    const auto* unit = unitAt(L, 1);
    const auto& world = hostOf(L);
    const bool dead =
        unit != nullptr && unit->dead && (unit != &world.avatar() || !world.death().inRealm());
    lua_pushboolean(L, dead ? 1 : 0);
    return 1;
}

// object.GetHealthInfo / GetManaInfo -- the same table shape, over different
// members. Creatures, ships and mounted devices can take damage.
template <int FixtureUnit::* Value, int FixtureUnit::* Limit>
int objectPoolInfo(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    int value = 0;
    int limit = 0;
    if (unit != nullptr) {
        if (Value != &FixtureUnit::mana || unit->manaType != ManaType::None) {
            value = unit->*Value;
            limit = unit->*Limit;
        }
    } else if (const auto* device = shipDeviceAt(L, 1)) {
        if constexpr (Value == &FixtureUnit::health) {
            value = device->health;
            limit = device->maxHealth;
        }
    } else if constexpr (Value == &FixtureUnit::health) {
        const auto* ship = shipAt(L, 1);
        if (ship == nullptr)
            return 0;
        value = ship->health;
        limit = ship->healthMaximum;
    } else {
        return 0;
    }
    lua_newtable(L);
    if constexpr (Value == &FixtureUnit::health) {
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "isInvulnerable");
    }
    for (const auto& [key, number] : std::initializer_list<std::pair<const char*, int>>{
             {"value", value},
             {"limit", limit},
             // Computed in 64 bits: the numbers are whatever the fixture file
             // says (see FixtureUnit::percentOf).
             {"valuePercents", FixtureUnit::percentOf(value, limit)}}) {
        lua_pushinteger(L, number);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// ---- positions -------------------------------------------------------------
// The only place the world does real arithmetic. Everything else here reports a
// number the fixture already holds; a distance is computed, and getting it
// wrong is the kind of thing a range-checking addon would believe.

void pushPosition(lua_State* L, const FixtureUnit& unit) {
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"posX", unit.posX}, {"posY", unit.posY}, {"posZ", unit.posZ}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
}

int avatarGetPos(lua_State* L) {
    pushPosition(L, hostOf(L).avatar());
    return 1;
}

int avatarGetDir(lua_State* L) {
    lua_pushnumber(L, hostOf(L).avatar().dir);
    return 1;
}

int objectGetPos(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    pushPosition(L, *unit);
    return 1;
}

// object.GetDistance( objectId, is2D, isInternal ) -- "Возвращает расстояние
// между аватаром и каким-либо объектом… В случае невозможности вычисления
// вернет nil." is2D ignores the height difference, which is what a range check
// on a flat map wants.
int objectGetDistance(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0; // nil: the documented answer for "cannot be computed"
    const FixtureUnit& avatar = hostOf(L).avatar();
    const double dx = unit->posX - avatar.posX;
    const double dy = unit->posY - avatar.posY;
    const double dz = lua_toboolean(L, 2) != 0 ? 0.0 : unit->posZ - avatar.posZ;
    lua_pushnumber(L, std::sqrt(dx * dx + dy * dy + dz * dz));
    return 1;
}

// avatar.GetMoney() -- "number (int64) - количество денег", in the smallest
// coin. Pushed as a lua_Number because LUA_INTEGER is what an addon does
// arithmetic on and the amounts stay far inside its exact range.
int avatarHasHearthStone(lua_State* L) {
    lua_pushboolean(L, hostOf(L).settings().hasHearthStone ? 1 : 0);
    return 1;
}

int avatarGetMoney(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(hostOf(L).settings().money));
    return 1;
}

// object.IsFar( objectId ) -- "true, если объект далеко". The client uses it to
// decide whether an interactive object can still be shown; the distance itself
// is already computed above, so this is that number against one threshold.
// The threshold is ours -- the docs name none -- so it is named rather than
// spelled inline, and a fixture author who moves a creature past it sees the
// answer flip.
int objectIsFar(lua_State* L) {
    // Far enough that the client stops drawing an interactor's portrait. Chosen
    // to sit outside the usual interaction range and well inside a screen.
    constexpr double kFarAwayUnits = 30.0;
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr) {
        lua_pushboolean(L, 1); // what does not exist is not near
        return 1;
    }
    const FixtureUnit& avatar = hostOf(L).avatar();
    const double dx = unit->posX - avatar.posX;
    const double dy = unit->posY - avatar.posY;
    const double dz = unit->posZ - avatar.posZ;
    lua_pushboolean(L, std::sqrt(dx * dx + dy * dy + dz * dz) > kFarAwayUnits ? 1 : 0);
    return 1;
}

// ---- the avatar's own progression ------------------------------------------

// A class is one resource regardless of which player or API supplied it.
// GetActionGroupSpells matches the group's class by its system name.
void pushClassId(lua_State* L, const FixtureUnit& unit) {
    const auto& resource = hostOf(L).resources().intern(
        ResourceKind::CharacterClass, unit.className,
        ResourceInfo{.name = unit.classLabel, .sysName = unit.className});
    pushResourceId(L, ResourceKind::CharacterClass, resource);
}

int avatarGetClassId(lua_State* L) {
    pushClassId(L, hostOf(L).avatar());
    return 1;
}

// avatar.GetClass() -- "имя класса аватара", a plain string, where GetClassId
// returns the object. The fixture's className is that same system name, which
// is what an addon keys its per-class tables by.
int avatarGetClass(lua_State* L) {
    pushLuaText(L, hostOf(L).avatar().className);
    return 1;
}

int avatarGetExperience(lua_State* L) {
    const WorldFixture& fixture = hostOf(L).settings();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"currentExp", fixture.currentExp},
             {"currentLevelExp", fixture.currentLevelExp},
             {"nextLevelExp", fixture.nextLevelExp},
             {"extraExp", fixture.extraExp},
             {"extraExpCap", fixture.extraExpCap},
             {"pvpExp", fixture.pvpExp}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, fixture.expBonus); // "number (float)", 1.0 by default
    lua_setfield(L, -2, "bonus");
    return 1;
}

// "table: key: number (int) [0..] - индекс репутации в списке" -- indexed from
// zero, not one, so ipairs would stop before the first entry. That is the
// client's convention and an addon written against it walks the list by index.
int avatarGetReputationsList(lua_State* L) {
    const WorldFixture& fixture = hostOf(L).settings();
    lua_newtable(L);
    lua_Integer index = 0;
    for (const FixtureReputation& reputation : fixture.reputations) {
        lua_newtable(L);
        auto& table = hostOf(L).resources();
        const auto& faction = table.intern(
            ResourceKind::Faction, reputation.factionId,
            ResourceInfo{.name = reputation.factionId, .sysName = reputation.factionId});
        pushResourceId(L, ResourceKind::Faction, faction);
        lua_setfield(L, -2, "factionId");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"rep", reputation.rep},
                 {"level", reputation.level},
                 {"nextLevel", reputation.nextLevel}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, static_cast<int>(index));
        ++index;
    }
    return 1;
}

// ---- unit.* ----------------------------------------------------------------

int avatarGetTarget(lua_State* L); // defined with the rest of avatar.*

// "number (integer) - количество Гнева, от 0 до 100".
int unitGetRage(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_pushinteger(L, std::clamp(unit->rage, 0, kMaxRage));
    return 1;
}

int unitGetClassId(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr || !unit->player)
        return 0;
    pushClassId(L, *unit);
    return 1;
}

// "isOn: boolean - PvP флаг; serverFlag: boolean or nil - только для игроков".
int unitGetPvPFlagInfo(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, unit->pvpFlag ? 1 : 0);
    lua_setfield(L, -2, "isOn");
    // "serverFlag / playerFlag: boolean or nil - только для игроков". Both, or
    // an addon that reads the one the docs name second finds nil where the
    // client gives it a boolean.
    if (unit->player) {
        const bool self = unit == &hostOf(L).avatar();
        lua_pushboolean(L, !self && unit->pvpFlag ? 1 : 0);
        lua_setfield(L, -2, "serverFlag");
        lua_pushboolean(L, self && unit->pvpFlag ? 1 : 0);
        lua_setfield(L, -2, "playerFlag");
    }
    // `timeLeft` stays absent on purpose, and absent is a documented answer:
    // "Имеется, если PvP флаг выставлен временно. Иначе nil." Nothing in this
    // world sets PvP for a while, so it is never temporary.
    return 1;
}

int unitGetLevel(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_pushinteger(L, unit->level);
    return 1;
}

// "таблица с параметрами класса или nil, если данные недоступны".
//
// The class NAME is one of a documented, upper-case list (WARRIOR, PRIEST,
// STALKER, ...) and addons key tables by it -- BagList colours a row by
// ClassColorsIcons[className] and handed the nil straight to
// SetBackgroundColor when the fixture spelled it "warrior".
//
// A creature that is not a player character has no class, and answers nil --
// the same rule unit.GetSex already keeps, and one the corpus is written
// against: oUF-Allods reads `local class = ... unit.GetClass(id) or nil` and
// then `class and class.manaType`, which is a guard nobody writes against a
// function that cannot answer nil.
int unitGetClass(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr || !unit->player || unit->className.isEmpty())
        return 0;
    lua_newtable(L);
    pushLuaText(L, unit->className);
    lua_setfield(L, -2, "className");
    pushWString(L, unit->classLabel);
    lua_setfield(L, -2, "name");
    // "manaType: number ( enum MANA_TYPE_... )" -- and this is one of the rare
    // families whose real numbers the docs spell out (MANA 0, ENERGY 1,
    // NONE 2), so unlike the invented ones these are the game's own.
    lua_pushinteger(L, std::to_underlying(unit->manaType));
    lua_setfield(L, -2, "manaType");
    // Preserve the WString fields even if a fixture lacks a localization.
    pushWString(L, unit->greatClassLabel);
    lua_setfield(L, -2, "greatName");
    pushWString(L, unit->raceClassLabel);
    lua_setfield(L, -2, "raceClassName");
    return 1;
}

int unitGetRace(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_newtable(L);
    // Field names as the live client reports them (ModernUI's portrait code
    // reads exactly these two).
    if (unit->player && !unit->raceSysName.isEmpty()) {
        pushLuaText(L, unit->raceSysName);
        lua_setfield(L, -2, "sysCharacterRaceName");
    }
    pushLuaText(L, unit->creatureRace);
    lua_setfield(L, -2, "sysCreatureRace");
    // "characterRace: WString / nil - имя расы игрока (локализованное). Для
    // мобов и NPC всегда nil." Absent rather than empty for a non-player, which
    // is what "or nil" means everywhere else in this file.
    if (unit->player && !unit->raceSysName.isEmpty()) {
        pushWString(L, unit->raceSysName);
        lua_setfield(L, -2, "characterRace");
    }
    // GetRace declares *both* the textual and numeric representations.
    // Unknown fixture labels have no corresponding numeric constant.
    if (unit->creatureRace.startsWith(u"ENUM_CreatureRace_")) {
        const auto key = unit->creatureRace.toUtf8();
        lua_pushlstring(L, key.constData(), static_cast<std::size_t>(key.size()));
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_isnumber(L, -1) != 0)
            lua_setfield(L, -2, "creatureRace");
        else
            lua_pop(L, 1);
    }
    return 1;
}

// The avatar's selected target, or the primary target of the selected unit.
int unitGetTarget(lua_State* L) {
    const auto& world = hostOf(L);
    const auto* slot = slotAt(L, 1);
    if (slot == nullptr || (slot->id != world.roster().avatarId() && slot->id != world.targetSlot()))
        return 0;
    return unitGetPrimaryTarget(L);
}

// Mercenaries and turrets can follow a player without occupying the pet slot.
int unitGetActivePet(lua_State* L) {
    const std::optional<SlotId> owner = objectIdUnitAt(L, 1);
    const auto* pet = owner ? hostOf(L).roster().activePetOf(*owner) : nullptr;
    if (pet == nullptr)
        return 0;
    pushObjectId(L, pet->id);
    return 1;
}

int unitIsPet(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    lua_pushboolean(L, unit != nullptr && unit->pet ? 1 : 0);
    return 1;
}

// unit.GetFollowerMaster( unitId ) -- "хозяин, которому подчинен объект (пет,
// ассистент, турель и т.п.)". The roster already knows: a follower carries its
// owner's slot. Nothing to answer for anyone who follows nobody, which is the
// honest nil a meter tests for before crediting damage to an owner.
int unitGetFollowerMaster(lua_State* L) {
    const std::optional<SlotId> follower = objectIdUnitAt(L, 1);
    if (!follower.has_value())
        return 0;
    const WorldRoster::UnitSlot* const slot = hostOf(L).roster().find(*follower);
    if (slot == nullptr || !slot->owner.has_value())
        return 0;
    pushObjectId(L, *slot->owner);
    return 1;
}

// unit.GetPlayerShardName( id ) -- which shard a player is from. One world, one
// shard: the fixture names it, and everyone in it answers the same name, which
// is what a cross-shard raid roster would show for locals.
int unitGetPlayerShardName(lua_State* L) {
    const auto* unit = unitAt(L, 1);
    if (unit == nullptr || !unit->player)
        return 0;
    pushWString(L, unit->playerShard.isEmpty() ? hostOf(L).settings().shardName : unit->playerShard);
    return 1;
}

int unitIsPlayerSameShard(lua_State* L) {
    const auto* unit = unitAt(L, 1);
    const auto& host = hostOf(L);
    const auto& shard = host.avatar().playerShard;
    const bool sameShard = unit != nullptr && unit->player &&
                           (unit->playerShard.isEmpty() ? host.settings().shardName : unit->playerShard) ==
                           (shard.isEmpty() ? host.settings().shardName : shard);
    lua_pushboolean(L, sameShard ? 1 : 0);
    return 1;
}

// unit.GetZonePvPType( id ) -- which of the ZONE_TYPE_... a creature is
// standing in. It is a property of the zone, not of the creature, so everyone
// in this world answers the same value; the creature still has to exist,
// because the client raises on an id that names nobody.
//
// The constants are declared by this file (see installZoneTypes): the wall
// would otherwise invent numbers for names we then report, and a script
// comparing our answer with its own ZONE_TYPE_SANCTUARY would disagree with us.
int unitGetZonePvPType(lua_State* L) {
    const WorldHost& host = hostOf(L);
    if (unitAt(L, 1) == nullptr)
        return 0;
    lua_pushinteger(L, std::to_underlying(host.settings().zonePvPType));
    return 1;
}

// unit.GetFactionId( unitId ) -- "получить фракцию юнита", as a FactionId the
// script then asks GetInfo() of. Interned by system name, so two creatures of
// one faction hand out the SAME id and `a:IsEqual(b)` answers true.
int unitGetFactionId(lua_State* L) {
    WorldHost& host = hostOf(L);
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    pushResourceId(L, ResourceKind::Faction,
                   host.resources().intern(ResourceKind::Faction, unit->factionSysName,
                                           ResourceInfo{.name = unit->factionName,
                                                        .sysName = unit->factionSysName}));
    return 1;
}

// avatar.CalcCurrentGearScore() -- "текущий рейтинг экипировки аватара". The
// same number unit.GetGearScore reports for the avatar, because it is the same
// fact about the same character: the client derives it from the worn items,
// and the fixture states it outright.
int avatarCalcCurrentGearScore(lua_State* L) {
    lua_pushinteger(L, hostOf(L).avatar().gearScore);
    return 1;
}

// avatar.GetWarriorDamagePoolInfo() -- "значения барьеров воина (если они есть
// и активны)". A limit of zero means there is no pool, and the documented
// answer for that is nothing at all.
int avatarGetWarriorDamagePoolInfo(lua_State* L) {
    const WorldFixture& world = hostOf(L).settings();
    if (world.warriorDamagePoolLimit <= 0)
        return 0;
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(world.warriorDamagePool));
    lua_setfield(L, -2, "value");
    lua_pushnumber(L, static_cast<lua_Number>(world.warriorDamagePoolLimit));
    lua_setfield(L, -2, "limit");
    return 1;
}

// avatar.GetBarriersInfo() -- "таблица, индексированная 0..BarriersCount - 1".
// A paladin with no barriers up is a paladin, and an empty table is the shape
// its whole panel is written against.
int avatarGetBarriersInfo(lua_State* L) {
    lua_newtable(L);
    const auto& barriers = hostOf(L).settings().paladinBarriers;
    for (const auto& [index, slot] : std::views::enumerate(barriers)) {
        lua_newtable(L);
        lua_pushnumber(L, static_cast<lua_Number>(slot.damage));
        lua_setfield(L, -2, "damage");
        lua_pushnumber(L, static_cast<lua_Number>(slot.resolveTimeMs));
        lua_setfield(L, -2, "remainingTimeMs");
        lua_rawseti(L, -2, static_cast<int>(index));
    }
    return 1;
}

// NB IsExist and GetName used to live here, over a bool and a string on the
// fixture. host_guild.cpp answers them from the guild roster now, and the two
// registrations overlapped until installLibrary's duplicate check said so --
// the third time that check has found a placeholder outliving the subsystem
// that replaced it.

int guildGetTexture(lua_State* L) {
    const auto& guild = hostOf(L).guild().guild();
    if (!guild.exists || guild.texture.empty())
        return 0;
    pushTextureId(L, nullptr, guild.texture);
    return 1;
}

// userMods.GetAccountUniqueId() -- "уникальный приватный строковый
// идентификатор аккаунта", 32 upper-case hex characters. It lives here rather
// than beside the rest of userMods because the value is the world's: a fixture
// that wants to be a different account says so, and everything an addon files
// under the account follows.
int userModsGetAccountUniqueId(lua_State* L) {
    pushLuaText(L, hostOf(L).settings().accountUniqueId);
    return 1;
}

// currencyExchange.IsServiceActive() -- whether this shard runs the exchange.
int currencyExchangeIsServiceActive(lua_State* L) {
    lua_pushboolean(L, hostOf(L).settings().currencyExchangeActive ? 1 : 0);
    return 1;
}

// object.IsUnit( objectId ) -- whether the object is a creature at all. Every
// id a fixture hands out names one, so this is "does it still exist".
int objectIsUnit(lua_State* L) {
    lua_pushboolean(L, unitAt(L, 1) != nullptr ? 1 : 0);
    return 1;
}

// object.IsFriend( objectId ) -- "дружественен ли объект главному игроку".
//
// A fixture has no factions and no war, so friendliness is read off the roster
// instead: the avatar, whoever shares its party or raid, and anything following
// one of them is a friend; a mob is not. That is the same line the client draws
// for everything an addon does with the answer -- ModernUI gates inspecting and
// its friendly nameplates on it -- and it makes the fixture's own composition,
// which an author controls, the thing that decides.
// The predicate itself, so the pool readers can ask the same question: they hide
// their numbers for anyone who is not a friend, and two spellings of "friendly"
// would be two places for the line to move.
[[nodiscard]] bool isFriendlySlot(const WorldRoster& roster, const WorldRoster::UnitSlot* slot) {
    if (slot == nullptr)
        return false;
    const auto sideWith = [](Role role) {
        return role == Role::Avatar || role == Role::Group || role == Role::Raid;
    };
    if (sideWith(slot->role))
        return true;
    // A pet is as friendly as whoever it follows.
    if (slot->role == Role::Follower && slot->owner.has_value()) {
        const WorldRoster::UnitSlot* const owner = roster.find(*slot->owner);
        return owner != nullptr && sideWith(owner->role);
    }
    return false;
}

int objectIsFriend(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    const WorldRoster& roster = hostOf(L).roster();
    lua_pushboolean(L, isFriendlySlot(roster, id.has_value() ? roster.find(*id) : nullptr) ? 1 : 0);
    return 1;
}

int objectGetManaType(lua_State* L) {
    const auto* unit = unitAt(L, 1);
    lua_pushinteger(L, std::to_underlying(unit == nullptr ? ManaType::None : unit->manaType));
    return 1;
}

// object.AttachWidget3D( objectId, wtControl3D, widget, heightOffset ) --
// "привязывает указанный контрол как Widget3D к заданному объекту". The
// attachment is remembered and the position is not: a run has no camera, so
// nothing recomputes where a point in the world lands on screen, and the widget
// keeps the place its own placement gives it.
int objectAttachWidget3D(lua_State* L) {
    const auto subject = combatTargetAt(L, 1);
    if (!subject)
        return 0;
    auto& registry = bindingFor(L).registry();
    const auto& control = WidgetBinding::checkControl3D(L, 2);
    const auto& widget = WidgetBinding::check(L, 3);
    registry.bindWorldWidget(widget, control, *subject);
    return 0;
}

// object.IsEnemy( objectId ) -- "враждебен главному игроку". The mirror of
// IsFriend and NOT its negation: a creature the roster does not know is neither,
// and neither is a neutral one. Mobs are what a fixture puts in a run to be
// fought, so they are the hostile ones; a pet is as hostile as its owner.
int objectIsEnemy(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    const WorldRoster& roster = hostOf(L).roster();
    const WorldRoster::UnitSlot* const slot = id.has_value() ? roster.find(*id) : nullptr;
    if (slot == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    bool hostile = slot->role == Role::Mob;
    if (!hostile && slot->role == Role::Follower && slot->owner.has_value()) {
        const WorldRoster::UnitSlot* const owner = roster.find(*slot->owner);
        hostile = owner != nullptr && owner->role == Role::Mob;
    }
    lua_pushboolean(L, hostile ? 1 : 0);
    return 1;
}

// unit.CanSelectTarget( unitId ) -- "можно ли выделить данное существо в цель".
int unitCanSelectTarget(lua_State* L) {
    const auto& world = hostOf(L);
    const auto* slot = slotAt(L, 1);
    const bool available =
        slot != nullptr && (!world.death().inRealm() || slot->id == world.soulMaster() ||
                            slot->id == world.roster().avatarId());
    lua_pushboolean(L, available ? 1 : 0);
    return 1;
}

// unit.GetRuneWoundsComplexity( unitId ) -- "руническая сложность ран юнита",
// and its undocumented sibling GetRelativeWoundsComplexity, which Universe
// caches beside it and the client answers (the same class of undocumented-but-
// real call as table.nkeys). Nobody in a fixture is wounded unless it says so.
int unitGetWoundsComplexity(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_pushinteger(L, unit->woundsComplexity);
    return 1;
}

// unit.GetQuality( unitId ) -- "элитность юнита", one of UNIT_QUALITY_*. The
// fixture says, and the docs say what to answer when it does not: "Для игроков
// вернет UNIT_QUALITY_COMMON".
int unitGetQuality(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    // "Для игроков вернет UNIT_QUALITY_COMMON" -- outright, whatever the
    // fixture says about them.
    lua_pushinteger(L, std::to_underlying(unit->player ? UnitQuality::Common : unit->quality));
    return 1;
}

// unit.GetReputationLevel( mobId ) -- standing with the creature's faction, one
// of REPUTATION_LEVEL_*. A fixture field, because nothing else in a run has an
// opinion and an addon that colours a nameplate by it needs both branches.
int unitGetReputationLevel(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    lua_getglobal(L, unit->reputationLevel.toUtf8().constData());
    return 1;
}

// unit.IsAfk( id ) -- whoever the fixture says stepped away.
int unitIsAfk(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    lua_pushboolean(L, unit != nullptr && unit->afk ? 1 : 0);
    return 1;
}

int unitGetMobActionProgress(lua_State* L) {
    const auto id = objectIdUnitAt(L, 1);
    const auto& world = worldOf(L);
    const auto* action = id && *id != world.roster().avatarId() ? world.castAction(*id) : nullptr;
    if (action == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, action->durationMs);
    lua_setfield(L, -2, "duration");
    lua_pushinteger(L, world.castProgressMs(*action));
    lua_setfield(L, -2, "progress");
    pushWString(L, action->name);
    lua_setfield(L, -2, "name");
    if (action->spell != nullptr) {
        pushResourceId(L, ResourceKind::Spell, *action->spell);
        lua_setfield(L, -2, "spellId");
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "isPrecast");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "isChannel");
    }
    return 1;
}

int avatarGetActiveBuild(lua_State* L) {
    lua_pushinteger(L, hostOf(L).activeBuildIndex());
    return 1;
}

// avatar.GetServerId() -- "постоянный идентификатор аватара". A plain number,
// not an id object: addons concatenate it into a settings key
// (`userID.."_"..buildID` is how Universe names a profile), which no userdata
// would survive. Stable for the run, which is all a key needs.
int avatarGetServerId(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(index(hostOf(L).roster().avatarId())) + 1);
    return 1;
}

// unit.GetSex( unitId ) -- "sex: number (enum SEX_XXX), name: WString,
// raceSexName: WString". All three, because the card's own example reads
//     common.LogInfo( sex.raceSexName .. " - это " .. sex.name )
// with no nil check: an addon written to the documentation concatenates both,
// and answering only `sex` killed it on the emulator while working in the game.
int unitGetSex(lua_State* L) {
    const FixtureUnit* const unit = unitAt(L, 1);
    if (unit == nullptr || !unit->player)
        return 0; // "если передан Id NPC или моба, то возвращается nil"
    lua_newtable(L);
    lua_pushinteger(L, unit->sex);
    lua_setfield(L, -2, "sex");
    // The localised names are client strings; a fixture may give them, and what
    // falls back is a plain rendering rather than nothing, so the concatenation
    // above produces a sentence either way.
    const QString name = unit->sexName.isEmpty() ? defaultSexName(unit->sex) : unit->sexName;
    pushWString(L, name);
    lua_setfield(L, -2, "name");
    pushWString(L, unit->raceSexName.isEmpty() ? name : unit->raceSexName);
    lua_setfield(L, -2, "raceSexName");
    return 1;
}

// ---- avatar.* --------------------------------------------------------------

int avatarGetId(lua_State* L) {
    pushObjectId(L, hostOf(L).roster().avatarId()); // the first slot, always
    return 1;
}

int avatarIsExist(lua_State* L) {
    lua_pushboolean(L, 1);
    return 1;
}

int avatarGetTarget(lua_State* L) {
    WorldHost& host = hostOf(L);
    // The dock's "target" knob decides; a fixture with a target starts on it.
    // A target that died and was removed is no target at all.
    const std::optional<SlotId> target = host.targetSlot();
    if (!target.has_value() || !host.roster().exists(*target))
        return 0;
    pushObjectId(L, *target);
    return 1;
}

// "Получить список всех юнитов в зоне действия аватара ( сам аватар
// исключается )". The avatar used to be in the list, which is a difference an
// addon feels as a duplicate frame or a self-targeting nameplate.
int avatarGetUnitList(lua_State* L) {
    const WorldRoster& roster = hostOf(L).roster();
    lua_newtable(L);
    int at = 0;
    for (const WorldRoster::UnitSlot* const slot : roster.live()) {
        if (slot->id == roster.avatarId() ||
            (hostOf(L).death().inRealm() && slot->id != hostOf(L).soulMaster()))
            continue;
        pushObjectId(L, slot->id);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// avatar.GetUniqueId() -- the identity that outlives being nearby.
int avatarGetUniqueId(lua_State* L) {
    pushUniqueId(L, hostOf(L).roster().avatarId());
    return 1;
}

int avatarTargetSelf(lua_State* L) {
    WorldHost& host = hostOf(L);
    host.setTargetSlot(host.roster().avatarId(), WorldHost::TargetInput::AlreadyRecorded);
    return 0;
}

// Keep the world's existing one percent per tick estimate. The fixture
// has no separate health tick interval, so use a two-second simulation tick.
int avatarGetHealthRegen(lua_State* L) {
    constexpr int kPoolDivisor = 100;
    constexpr int kHealthTickMs = 2000;
    FixtureStat regen;
    const int healthPerTick = hostOf(L).avatar().maxHealth / kPoolDivisor;
    regen.base = healthPerTick;
    pushInnateStat(L, regen);
    lua_pushinteger(L, kHealthTickMs);
    lua_setfield(L, -2, "tickMs");
    return 1;
}

int avatarSelectTarget(lua_State* L) {
    const ObjectSubject* const handle = objectIdAt(L, 1);
    hostOf(L).setTargetSlot(handle == nullptr ? std::nullopt : bearerOf(*handle),
                           WorldHost::TargetInput::AlreadyRecorded);
    return 0;
}

int avatarUnselectTarget(lua_State* L) {
    hostOf(L).setTargetSlot(std::nullopt, WorldHost::TargetInput::AlreadyRecorded);
    return 0;
}

// avatar.IsAlive() -- the fixture's avatar, unless it says otherwise.
int avatarIsAlive(lua_State* L) {
    lua_pushboolean(L, hostOf(L).avatar().dead ? 0 : 1);
    return 1;
}

// unit.GetFollowers( id ) -- pets, mercenaries, a turret. An empty list rather
// than nil for a creature with none: every caller in the corpus walks whatever
// it gets.
int unitGetFollowers(lua_State* L) {
    lua_newtable(L);
    const std::optional<SlotId> owner = objectIdUnitAt(L, 1);
    if (!owner.has_value())
        return 1;
    int at = 0;
    for (const WorldRoster::UnitSlot* const follower : hostOf(L).roster().followersOf(*owner)) {
        pushObjectId(L, follower->id);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// The three yes/no questions a menu asks about states the emulator holds but
// does not simulate. Each reads its own fixture field: hard-coding an answer
// would leave an author testing the other branch with nowhere to say so.
int avatarIsInspectAllowed(lua_State* L) {
    lua_pushboolean(L, hostOf(L).settings().inspectAllowed ? 1 : 0);
    return 1;
}

// ---- inspection ------------------------------------------------------------

int avatarStartInspect(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    if (!unit.has_value())
        return luaL_error(L, "avatar.StartInspect: unitId must be an ObjectId");
    // A refusal is the client's answer too: StartInspect on somebody who is not
    // a player, or not the current target, simply does not start one.
    static_cast<void>(hostOf(L).startInspect(*unit));
    return 0;
}

int avatarEndInspect(lua_State* L) {
    hostOf(L).endInspect();
    return 0;
}

int avatarIsTargetInspected(lua_State* L) {
    const WorldHost& host = hostOf(L);
    const bool inspected = host.inspecting().has_value() && host.inspecting() == host.targetSlot();
    lua_pushboolean(L, inspected ? 1 : 0);
    return 1;
}

// "rank: number (int) or nil ... playerId: ObjectId or nil ... mountId: ObjectId
// or nil". Absent fields are absent, not nil: the run models no inspect skill
// and no mounts, and a key that exists with a nil value would still read as nil
// while making `next()` disagree.
int avatarGetInspectInfo(lua_State* L) {
    const WorldHost& host = hostOf(L);
    lua_newtable(L);
    if (const std::optional<SlotId> unit = host.inspecting()) {
        pushObjectId(L, *unit);
        lua_setfield(L, -2, "playerId");
    }
    return 1;
}

// The avatar's own equipment rating, plus the thresholds that unlock a sector
// pass and new recipes. The thresholds are the game's economy, not the world's
// state: a fixture cannot know them, and empty lists are what an addon walking
// them finds when it has none -- which is the branch every caller handles.
int avatarGetGearScoreInfo(lua_State* L) {
    lua_newtable(L);
    lua_pushinteger(L, hostOf(L).avatar().gearScore);
    lua_setfield(L, -2, "currentValue");
    lua_newtable(L);
    lua_setfield(L, -2, "levelsPass");
    lua_newtable(L);
    lua_setfield(L, -2, "levelsRecipe");
    return 1;
}

// A number the fixture carries per creature, for the avatar and for anyone an
// addon inspects. Zero for anybody the roster does not know.
template <int FixtureUnit::* Field>
int unitNumber(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    const WorldRoster::UnitSlot* const slot =
        unit.has_value() ? hostOf(L).roster().find(*unit) : nullptr;
    lua_pushinteger(L, slot != nullptr ? slot->unit.*Field : 0);
    return 1;
}

// NB the equipment readers moved to host_items.cpp when items stopped being a
// hole in this world: they read the wardrobe now, not an empty table.

// "Наличие покровителя можно определить по флагу isExist" -- so a patron
// nobody has is a table saying exactly that, rather than a nil an addon has to
// guess the meaning of.
int unitGetFairyInfo(lua_State* L) {
    const auto* unit = unitAt(L, 1);
    if (unit == nullptr)
        return 0;
    const auto& patron = unit->patron;
    lua_newtable(L);
    lua_pushboolean(L, patron.has_value() ? 1 : 0);
    lua_setfield(L, -2, "isExist");
    if (!patron)
        return 1;
    pushWString(L, patron->name);
    lua_setfield(L, -2, "name");
    pushWString(L, patron->description);
    lua_setfield(L, -2, "description");
    for (const auto& [field, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"rank", patron->rank}, {"level", patron->level}, {"experience", patron->experience},
             {"levelExperience", patron->levelExperience},
             {"nextLevelExperience", patron->nextLevelExperience},
             {"dpsBonus", patron->dpsBonus}, {"healBonus", patron->healBonus},
             {"powerBonus", unit->fairyPowerBonus}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, field);
    }
    lua_pushboolean(L, patron->hungry ? 1 : 0);
    lua_setfield(L, -2, "isHungry");
    lua_pushboolean(L, patron->alwaysActive ? 1 : 0);
    lua_setfield(L, -2, "isAlwaysActive");
    if (patron->remainingMs.value_or(0) > 0) {
        lua_pushinteger(L, *patron->remainingMs);
        lua_setfield(L, -2, "remainingMs");
    }
    if (patron->currentRankRemainingMs) {
        lua_pushinteger(L, *patron->currentRankRemainingMs);
        lua_setfield(L, -2, "currentRankRemainingMs");
    }
    return 1;
}

} // namespace

void installWorldUnitLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    // PlayerRegalia lists title, banner, portrait in this order. The upstream
    // var_dump example passes 0 for titles. Use the same ordinal for a literal,
    // a named constant and the type reported by EVENT_PLAYER_REGALIA_CHANGED.
    for (const auto& [at, regalia] : std::views::enumerate(kRegalia))
        vm.declareGlobal(regalia.type, [at](lua_State* state) {
            lua_pushinteger(state, static_cast<lua_Integer>(at));
        });

    installLibrary(
        L, "object",
        {{"IsPet", unitIsPet},
         {"IsExist", objectIsExist},
         {"GetName", objectGetName},
         {"IsPlayer", objectFlag<&FixtureUnit::player>},
         {"IsDead", objectIsDead},
         {"IsInCombat", objectFlag<&FixtureUnit::inCombat>},
         {"GetHealthInfo", objectPoolInfo<&FixtureUnit::health, &FixtureUnit::maxHealth>},
         {"GetManaType", objectGetManaType},
         {"GetManaInfo", objectPoolInfo<&FixtureUnit::mana, &FixtureUnit::maxMana>},
         {"GetBuffs", objectGetBuffs},
         {"GetBuffsWithProperties", objectGetBuffsWithProperties},
         {"GetBuffInfo", objectGetBuffInfo},
         {"GetBuffsInfo", objectGetBuffsInfo},
         {"GetBuffDynamicInfo", objectGetBuffDynamicInfo},
         {"GetBuffTooltipInfo", objectGetBuffTooltipInfo},
         {"IsValidBuff", objectIsValidBuff},
         {"GetPos", objectGetPos},
         {"IsUnit", objectIsUnit},
         {"IsFriend", objectIsFriend},
         {"IsEnemy", objectIsEnemy},
         {"AttachWidget3D", objectAttachWidget3D},
         {"GetDistance", objectGetDistance},
         {"IsFar", objectIsFar}});
    installLibrary(L, "unit",
                   {{"GetLevel", unitGetLevel},
                    {"IsAvatarRelated", unitIsAvatarRelated},
                    {"GetPetOwner", unitGetPetOwner},
                    {"GetPrimaryTarget", unitGetPrimaryTarget},
                    {"GetSysRace", unitGetSysRace},
                    {"HasEquipment", unitHasEquipment},
                    {"GetEquipmentSize", unitGetEquipmentSize},
                    {"GetVeteranRank", unitGetVeteranRank},
                    {"GetPlayerRegalia", unitGetPlayerRegalia},
                    {"GetZonePvPDanger", unitGetZonePvPDanger},
                    {"GetWill", unitNumberOf<&FixtureUnit::will>},
                    {"GetWoundsComplexity", unitNumberOf<&FixtureUnit::woundsComplexity>},
                    {"IsAggressive", unitFlag<&FixtureUnit::aggressive>},
                    {"IsGreat", unitFlag<&FixtureUnit::great>},
                    {"IsTagged", unitFlag<&FixtureUnit::tagged>},
                    {"IsTaggedByMainPlayer", unitFlag<&FixtureUnit::taggedByAvatar>},
                    {"IsFriend", unitIsFriendAlias},
                    {"GetTarget", unitGetTarget},
                    {"GetActivePet", unitGetActivePet},
                    {"GetClass", unitGetClass},
                    {"GetRace", unitGetRace},
                    {"GetSex", unitGetSex},
                    {"IsPlayer", objectFlag<&FixtureUnit::player>},
                    {"GetFollowers", unitGetFollowers},
                    {"GetFollowerMaster", unitGetFollowerMaster},
                    {"CanSelectTarget", unitCanSelectTarget},
                    {"GetQuality", unitGetQuality},
                    {"GetRuneWoundsComplexity", unitGetWoundsComplexity},
                    {"GetRelativeWoundsComplexity", unitGetWoundsComplexity},
                    {"GetReputationLevel", unitGetReputationLevel},
                    {"IsAfk", unitIsAfk},
                    {"GetMobActionProgress", unitGetMobActionProgress},
                    {"GetPlayerShardName", unitGetPlayerShardName},
                    {"IsPlayerSameShard", unitIsPlayerSameShard},
                    {"GetZonePvPType", unitGetZonePvPType},
                    {"GetFactionId", unitGetFactionId},
                    {"IsPet", unitIsPet},
                    {"GetRage", unitGetRage},
                    {"GetPvPFlagInfo", unitGetPvPFlagInfo},
                    {"GetClassId", unitGetClassId},
                    {"GetGearScore", unitNumber<&FixtureUnit::gearScore>},
                    {"GetPlayerSoulLevel", unitNumber<&FixtureUnit::soulLevel>},
                    {"GetFairyInfo", unitGetFairyInfo}});
    installLibrary(L, "avatar",
                   {{"GetId", avatarGetId},
                    {"GetMoney", avatarGetMoney},
                    {"HasHearthStone", avatarHasHearthStone},
                    {"GetHearthStoneLocator", avatarGetHearthStoneLocator},
                    // "при отсутствии таковых - пустая таблица" -- the docs
                    // spell the empty answer out, so this is the documented
                    // reply for a character with none rather than a placeholder
                    // standing in for a model. Same for the rest here: nothing
                    // in this world detects objects, offers teleport targets or
                    // grants unlocks, and each empty list is what the client
                    // gives when there is none.
                    {"IsExist", avatarIsExist},
                    {"GetTarget", avatarGetTarget},
                    {"GetUnitList", avatarGetUnitList},
                    {"GetUniqueId", avatarGetUniqueId},
                    {"GetRegaliaList", avatarGetRegaliaList},
                    {"SetRegalia", avatarSetRegalia},
                    {"TargetSelf", avatarTargetSelf},
                    {"GetHealthRegen", avatarGetHealthRegen},
                    {"SelectTarget", avatarSelectTarget},
                    {"UnselectTarget", avatarUnselectTarget},
                    {"IsAlive", avatarIsAlive},
                    {"GetPos", avatarGetPos},
                    {"GetDir", avatarGetDir},
                    {"GetClassId", avatarGetClassId},
                    {"GetClass", avatarGetClass},
                    {"GetActiveBuild", avatarGetActiveBuild},
                    {"GetServerId", avatarGetServerId},
                    {"GetExperience", avatarGetExperience},
                    {"GetReputationsList", avatarGetReputationsList},
                    // NB no GetSpellBook: host_spells.cpp answers it from a real
                    // book now. Fifth stale placeholder the check has caught.
                    // NB no GetQuestBook: host_quests.cpp answers it from a real
                    // book now, and this empty list outlived it by one commit.
                    {"IsInspectAllowed", avatarIsInspectAllowed},
                    {"StartInspect", avatarStartInspect},
                    {"EndInspect", avatarEndInspect},
                    {"IsTargetInspected", avatarIsTargetInspected},
                    {"GetInspectInfo", avatarGetInspectInfo},
                    {"GetGearScoreInfo", avatarGetGearScoreInfo},
                    {"CalcCurrentGearScore", avatarCalcCurrentGearScore},
                    {"GetWarriorDamagePoolInfo", avatarGetWarriorDamagePoolInfo},
                    {"GetBarriersInfo", avatarGetBarriersInfo}});
    installLibrary(L, "guild", {{"GetTexture", guildGetTexture}});
    installLibrary(L, "currencyExchange",
                   {{"IsServiceActive", currencyExchangeIsServiceActive}});
    installLibrary(L, "userMods", {{"GetAccountUniqueId", userModsGetAccountUniqueId}});
}

} // namespace aoui::emu
