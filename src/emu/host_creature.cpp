#include "emu/host_creature.h"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include <QString>
#include <lua.hpp>

#include "emu/buff_access.h"
#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_object.h"
#include "emu/widget_binding.h"
#include "emu/world_battle.h"
#include "emu/world_fixture.h"
#include "emu/world_guild.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/world_services.h"
#include "emu/world_ships.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// The creature an ObjectId argument names, with its slot -- half of this file
// needs the id back to hand out another one.
struct HeldUnit {
    const WorldRoster::UnitSlot* slot = nullptr;
    SlotId id{};

    [[nodiscard]] const FixtureUnit* operator->() const { return &slot->unit; }
};

[[nodiscard]] HeldUnit unitHeldAt(lua_State* L, int at) {
    const std::optional<SlotId> id = objectIdUnitAt(L, at);
    if (!id.has_value())
        return {};
    return {.slot = worldOf(L).roster().find(*id), .id = *id};
}

// ---- who the player belongs to ----------------------------------------------

// "Получить имя гильдии игрока."
//
// The AVATAR's answer comes from the guild world rather than from the roster:
// guild.GetName and this call are the same fact asked twice, and a roster entry
// carrying its own copy could name a guild the guild roster has never heard of.
// Everybody else answers from their own entry, which is all a run knows about
// somebody else's guild.
int unitGetGuildInfo(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || !held->player)
        return 0;
    const WorldHost& world = worldOf(L);
    const bool avatar = held.id == world.roster().avatarId();
    const GuildWorld& guild = world.guild();
    const FixtureGuild& own = guild.guild();
    QString name = held->guildName;
    int rank = held->guildRank;
    int level = held->guildLevel;
    int id = held->guildId;
    if (avatar && own.exists) {
        // The avatar's rank is read off its own member row rather than stored a
        // second time, which is the whole reason this branch exists.
        name = own.name;
        level = own.level;
        id = own.id;
        rank = 0;
        if (const std::optional<std::size_t> me = guild.avatarMember(); me.has_value())
            rank = guild.at(*me)->rank;
    }
    if (name.isEmpty())
        return 0; // "если персонаж в гильдии" -- and this one is not
    lua_newtable(L);
    pushWString(L, name);
    lua_setfield(L, -2, "name");
    // The three that are "or nil, если он состоит в гильдии" -- and he does, or
    // the record would not be here at all.
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"rank", rank}, {"level", level}, {"guildId", id}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "имя юнита (пустая строка, если имя не определено)" -- a WString always, and
// the empty one is the documented answer rather than nothing at all.
int unitGetTitle(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr)
        return 0;
    pushWString(L, held->title);
    return 1;
}

// "Возвращает информацию о классе тренера." Naming a trainer class is what
// makes unit.IsTrainer true, so the predicate reads this and there is no second
// flag to disagree with it.
int unitGetTrainerClass(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->trainerClass.isEmpty())
        return 0;
    lua_newtable(L);
    pushLuaText(L, held->trainerClass);
    lua_setfield(L, -2, "className");
    pushWString(L, held->trainerClassName.isEmpty() ? held->trainerClass
                                                    : held->trainerClassName);
    lua_setfield(L, -2, "name");
    if (const std::optional<ManaType> mana =
            memberFromName<ManaType>(kManaTypeNames, held->trainerManaType);
        mana.has_value()) {
        lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(*mana)));
        lua_setfield(L, -2, "manaType");
    }
    return 1;
}

int unitIsTrainer(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    // "Если передан Id игрока, вернёт false."
    lua_pushboolean(L,
                    held.slot != nullptr && !held->player && !held->trainerClass.isEmpty() ? 1 : 0);
    return 1;
}

// "Если персонаж не трио - возвращается nil. Работает только для игроков."
int unitGetTrioInfo(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || !held->player || held->trioName2.isEmpty())
        return 0;
    lua_newtable(L);
    pushWString(L, held->trioName2);
    lua_setfield(L, -2, "name2");
    pushWString(L, held->trioName3);
    lua_setfield(L, -2, "name3");
    return 1;
}

// ---- the patron --------------------------------------------------------------

int unitGetFairyPowerBonus(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->fairyPowerBonus == 0)
        return 0; // "если информация найдена" -- a creature with no patron has none
    lua_pushinteger(L, held->fairyPowerBonus);
    return 1;
}

// The patron's zodiac sign, out of the SAME catalogue a rune names one from:
// there is one Lion in the world, whoever is wearing it.
int unitGetFairyZodiacSignInfo(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->fairyZodiacSign.isEmpty())
        return 0;
    const FixtureZodiacSign* sign = nullptr;
    for (const FixtureZodiacSign& one : worldOf(L).settings().zodiacSigns)
        if (one.sysName == held->fairyZodiacSign)
            sign = &one;
    if (sign == nullptr)
        return 0;
    lua_newtable(L);
    pushLuaText(L, sign->sysName);
    lua_setfield(L, -2, "sysName");
    pushWString(L, sign->name);
    lua_setfield(L, -2, "name");
    pushWString(L, sign->description);
    lua_setfield(L, -2, "description");
    pushTextureId(L, nullptr, sign->imageSysName.toStdString());
    lua_setfield(L, -2, "image");
    return 1;
}

// "идентификатор эмоции, с помощью которой выставлено это настроение" -- an
// ObjectId of an emote the run holds, so a mood naming an emote nobody has is
// no mood at all.
int unitGetMoodEmoteId(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->moodEmote.isEmpty())
        return 0;
    const std::vector<FixtureEmote>& emotes = worldOf(L).services().emotes();
    for (const auto& [at, emote] : std::views::enumerate(emotes))
        if (emote.sysName == held->moodEmote) {
            pushObjectId(L, ObjectSubject{ServiceEntryRef{
                                .kind = ServiceList::Emote,
                                .entry = static_cast<std::size_t>(at)}});
            return 1;
        }
    return 0;
}

// ---- how the client draws it -------------------------------------------------

int unitGetCharacterForm(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->characterForm.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::CharacterForm,
                   worldOf(L).resources().intern(
                       ResourceKind::CharacterForm, held->characterForm,
                       ResourceInfo{.name = held->characterForm, .sysName = held->characterForm}));
    return 1;
}

// "number(ENUM_MobWorld_OvertipCustomView)" -- a number ALWAYS, and DEFAULT is
// what a creature nobody has marked answers.
int unitGetOvertipCustomView(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    const std::optional<int> named =
        held.slot == nullptr
            ? std::nullopt
            : memberFromName<int>(kOvertipCustomViewNames, held->overtipCustomView);
    constexpr int kDefault = 1; // the second name of the family
    lua_pushinteger(L, named.value_or(kDefault));
    return 1;
}

int unitGetOvertipTexture(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->overtipTexture.isEmpty())
        return 0; // "Если таковой нет - вернет nil"
    pushTextureId(L, nullptr, held->overtipTexture.toStdString());
    return 1;
}

// "Если пула нету, возвращается nil" -- and a limit of zero IS no pool, rather
// than a pool that happens to be empty.
int unitGetHealAbsorbPoolInfo(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->healAbsorbLimit <= 0.0)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"healAbsorbValue", held->healAbsorbValue},
             {"healAbsorbLimit", held->healAbsorbLimit},
             {"healAbsorbFactor", held->healAbsorbFactor}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// ---- where it stands ---------------------------------------------------------

// "Id транспортного средства, на котором находится юнит" -- by ship NAME,
// and only for a ship the hangar holds: the id is a ShipId, so a fixture naming
// a hull nobody owns would be handing out an id that answers nothing.
int unitGetTransport(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->transport.isEmpty())
        return 0;
    const ShipWorld& ships = worldOf(L).ships();
    for (std::size_t at = 0; at < ships.count(); ++at)
        if (ships.at(at)->name == held->transport) {
            pushShipId(L, at);
            return 1;
        }
    return 0;
}

// "Работает только для главного игрока, членов его группы и рейда, а так же для
// игроков, задетекченных детекторами" -- so a plain mob has none even when the
// map knows where it stands.
int unitGetZonesMapId(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || held->zonesMap.isEmpty())
        return 0;
    switch (held.slot->role) {
        case Role::Avatar:
        case Role::Group:
        case Role::Raid:
            break;
        case Role::Target:
        case Role::Mob:
        case Role::Follower:
            return 0;
    }
    const std::optional<std::size_t> which = worldOf(L).maps().mapNamed(held->zonesMap);
    if (!which.has_value())
        return 0;
    pushObjectId(L, ObjectSubject{MapEntryRef{.kind = MapList::ZonesMap, .entry = *which}});
    return 1;
}

// ---- what a player may wear --------------------------------------------------

[[nodiscard]] const FixtureSlotUnlock* unlockOf(const FixtureUnit& unit, DressSlot slot) {
    for (const FixtureSlotUnlock& one : unit.slotUnlocks)
        if (memberFromName<DressSlot>(kDressSlotNames, one.slot) == slot)
            return &one;
    return nullptr;
}

// "состояние разлоченности для слота экипировки". A record ALWAYS: the card's
// example reads `unlock.isFullyUnlocked` without checking, and a slot nobody
// said anything about is one the account has fully open.
int unitGetEquipmentItemSlotUnlockedQualities(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    const int index = indexArgument(L, 2);
    if (held.slot == nullptr || index < 0 || index >= static_cast<int>(DressSlot::Undressable))
        return 0;
    const FixtureSlotUnlock* const unlock = unlockOf(held.slot->unit, static_cast<DressSlot>(index));
    lua_newtable(L);
    lua_pushboolean(L, unlock == nullptr || unlock->fullyUnlocked ? 1 : 0);
    lua_setfield(L, -2, "isFullyUnlocked");
    lua_newtable(L);
    if (unlock != nullptr) {
        int at = 0;
        for (const QString& quality : unlock->qualities) {
            const std::optional<ItemQuality> which =
                memberFromName<ItemQuality>(kItemQualityNames, quality);
            if (!which.has_value())
                continue;
            lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(*which)));
            lua_rawseti(L, -2, at++);
        }
    }
    lua_setfield(L, -2, "qualities");
    return 1;
}

// ---- what a quest wants of it ------------------------------------------------

// Every objective of the book that names this creature, as (quest, objective).
//
// The same walk itemLib does, and the same filter: a quest an NPC is only
// offering is not one the player has, so nothing in it is wanted yet.
[[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> objectivesWanting(
    lua_State* L, const QString& name) {
    std::vector<std::pair<std::size_t, std::size_t>> found;
    if (name.isEmpty())
        return found;
    const QuestWorld& quests = worldOf(L).quests();
    for (std::size_t which = 0; which < quests.count(); ++which) {
        const FixtureQuest& quest = *quests.at(which);
        if (quest.offered || quest.completed)
            continue;
        for (const auto& [at, objective] : std::views::enumerate(quest.objectives))
            if (objective.unit == name)
                found.emplace_back(which, static_cast<std::size_t>(at));
    }
    return found;
}

// "три варианта: nil / QuestId / ObjectId (QuestObjective)" -- one predicate
// with three questions behind it, and the second argument decides which.
int unitHasRelatedQuestObjectives(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const std::vector<std::pair<std::size_t, std::size_t>> found =
        objectivesWanting(L, held->name);
    bool has = !found.empty();
    if (const std::optional<QuestObjectiveRef> objective = objectIdQuestObjectiveAt(L, 2);
        objective.has_value()) {
        has = false;
        for (const auto& [quest, at] : found)
            has = has || (quest == objective->quest && at == objective->objective);
    } else if (const ResourceInfo* const quest = resourceIdAt(L, 2, ResourceKind::Quest);
               quest != nullptr) {
        has = false;
        for (const auto& [which, at] : found) {
            static_cast<void>(at);
            has = has || worldOf(L).quests().at(which)->sysName == quest->sysName;
        }
    }
    lua_pushboolean(L, has ? 1 : 0);
    return 1;
}

// The list itself. Indexed from ZERO here, where itemLib's is indexed from one:
// the two cards say so, and the examples read `[0]` and `[1]` to match.
int unitGetRelatedQuestObjectives(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr)
        return 0;
    const std::vector<std::pair<std::size_t, std::size_t>> found =
        objectivesWanting(L, held->name);
    if (found.empty())
        return 0;
    lua_newtable(L);
    int at = 0;
    for (const auto& [quest, objective] : found) {
        pushQuestObjectiveId(L, quest, objective);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "цели ПРОЦЕДУРНОГО ДАНЖА, которые связаны с указанным мобом" -- a different
// list from the quest one, and a run outside a procedural dungeon has none.
int unitGetRelatedGoals(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr)
        return 0;
    const std::vector<FixtureDungeonGoal>& goals = worldOf(L).battles().goals();
    std::vector<std::size_t> found;
    for (const auto& [at, goal] : std::views::enumerate(goals))
        if (goal.objective == held->name)
            found.push_back(static_cast<std::size_t>(at));
    if (found.empty())
        return 0;
    lua_newtable(L);
    int index = 1; // "индексированный с 1"
    for (const std::size_t goal : found) {
        pushObjectId(L, ObjectSubject{BattleEntryRef{.kind = BattleList::Goal,
                                                     .entry = goal}});
        lua_rawseti(L, -2, index++);
    }
    return 1;
}

// ---- what may be done to it --------------------------------------------------

// "Возвращает возможность ПРИНЦИПИАЛЬНОГО использования юнита. Только для лута
// мертвых мобов."
int unitIsUsable(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_pushboolean(L, held.slot != nullptr && held->usable ? 1 : 0);
    return 1;
}

// And whether it can be used RIGHT NOW, which is the same permission plus the
// creature's state -- "для разговора, лута из трупов мобов", and those two
// states are opposites: a mob has to be DEAD to be looted, an NPC has to be
// ALIVE to be talked to.
//
// Which of the two a creature is comes from the NPC world rather than from a
// flag on the roster entry: an interlocutor is exactly a creature the client
// has a conversation for, and that list is already what host_npc.cpp answers
// from. A second flag here could make a creature a shopkeeper the shop has
// never heard of.
int unitCanUse(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr || !held->usable) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (worldOf(L).death().inRealm()) {
        const bool available =
            worldOf(L).death().waiting() && held.slot->id == worldOf(L).soulMaster() && !held->dead;
        lua_pushboolean(L, available ? 1 : 0);
        return 1;
    }
    const bool talkable = worldOf(L).npc().interactorNamed(held->name).has_value();
    lua_pushboolean(L, talkable ? (held->dead ? 0 : 1) : (held->dead ? 1 : 0));
    return 1;
}

int unitCanHaveEnemy(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    // A corpse fights nobody, whatever the fixture says about it.
    lua_pushboolean(L, held.slot != nullptr && held->canHaveEnemy && !held->dead ? 1 : 0);
    return 1;
}

// "true, если юнит МЁРТВ и на нём будет проигрываться фаталити" -- both halves,
// so a living creature marked for one still answers false.
int unitIsFatalityDeath(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_pushboolean(L, held.slot != nullptr && held->dead && held->fatalityDeath ? 1 : 0);
    return 1;
}

int unitIsRitualEnabled(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_pushboolean(L, held.slot != nullptr && held->player && held->ritualEnabled ? 1 : 0);
    return 1;
}

int unitHasBossPlate(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_pushboolean(L, held.slot != nullptr && held->bossPlate ? 1 : 0);
    return 1;
}

// "Выделяет юнит заданным декалом и цветом."
//
// A WRITER with no reader in the API, and it is still not a no-op: the run
// remembers WHO is selected, so the report and the editor's inspector can show
// it. Same bargain object.AttachWidget3D makes about a widget hung on the world
// -- and the same cut: the decal, the colour and the thickness are a picture,
// and a run has nothing to draw them on.
int unitSelect(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr)
        return 0;
    worldOf(L).selectUnit(held.id, lua_toboolean(L, 2) != 0);
    return 0;
}

// ---- the creature as a ValuedObject ------------------------------------------

int unitGetUnitValuedObject(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr)
        return 0;
    pushValuedObject(L, ValuedObjectContents{.type = ValuedObjectType::Creature,
                                             .subject = ObjectSubject{CreatureRef{.unit = held.id}}});
    return 1;
}

// "по ИМЕНИ игрока" -- and not by id, which is the whole difference: the client
// hands one of these out for a name read off a chat line.
//
// Prefer the supplied cross-shard identity. A name on its own can only be
// resolved against this shard's roster.
int unitGetPlayerValuedObject(lua_State* L) {
    const QString name = asText(L, 1).value_or(QString());
    if (name.isEmpty())
        return 0;
    const auto suppliedShard = asText(L, 2);
    if (!suppliedShard && !lua_isnoneornil(L, 2))
        return 0;
    const auto& localShard = worldOf(L).settings().shardName;
    const auto& shard = suppliedShard ? *suppliedShard : localShard;
    auto id = uniqueIdValueAt(L, 3);
    if (lua_isnoneornil(L, 3) && shard == localShard) {
        if (const auto* known = unitNamed(L, name); known != nullptr && known->unit.player)
            id = std::int64_t{index(known->id)} + 1;
    }
    if (!id && !lua_isnoneornil(L, 3))
        return 0;
    pushPlayerValuedObject(L, name, shard, id);
    return 1;
}

// ---- unit.GetEquipmentSlotBonus ---------------------------------------------

// A slot includes active effects on the wearer. Item inspection alone
// always reports the unmodified base bonus.
int unitGetEquipmentSlotBonus(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    const int slot = indexArgument(L, 2);
    const int container = indexArgument(L, 3);
    if (held.slot == nullptr || slot < 0 || slot >= static_cast<int>(DressSlot::Undressable) ||
        container < 0 || std::cmp_greater_equal(container, kItemContainerNames.size()))
        return 0;
    const auto worn = equipmentItem(worldOf(L), held.id, static_cast<ItemContainer>(container),
                                    static_cast<DressSlot>(slot));
    const auto* item = worn ? worldOf(L).items().find(*worn) : nullptr;
    if (item == nullptr)
        return 0;
    auto bonus = item->bonus;
    for (const auto& active : held.slot->buffs) {
        const auto extra = item->buffBonuses.find(active.buff.sysName);
        if (extra != item->buffBonuses.end())
            addItemBonus(bonus, extra->second);
    }
    pushItemBonus(L, bonus);
    return 1;
}

// ---- object.*: what a thing IS, and what an addon has hung on it -------------

// The buff an ObjectId argument names -- a (creature, buff) pair, because that
// pair IS a buff's identity.
[[nodiscard]] std::optional<BuffRef> buffRefAt(lua_State* L, int at) {
    const std::optional<ObjectSubject> subject = objectSubjectAt(L, at);
    if (!subject.has_value())
        return std::nullopt;
    if (const auto* const ref = std::get_if<BuffRef>(&*subject))
        return *ref;
    return std::nullopt;
}

// The subject an ObjectId argument names, whatever kind it is. object.* asks
// about creatures, ships, devices and buffs alike, so unlike unitHeldAt this
// keeps the whole variant.
[[nodiscard]] std::optional<ObjectSubject> subjectAt(lua_State* L, int at) {
    return objectSubjectAt(L, at);
}

// Whether `list` already holds this (subject, key) pair, and where.
template <std::equality_comparable Key>
[[nodiscard]] std::vector<std::pair<ObjectSubject, Key>>::iterator markOf(
    std::vector<std::pair<ObjectSubject, Key>>& list, const ObjectSubject& subject,
    const Key& key) {
    return std::ranges::find_if(list, [&](const auto& entry) {
        return entry.first == subject && entry.second == key;
    });
}

// object.AddToProjected( objectId, pos ) / RemoveFromProjected( objectId ).
//
// Membership in a list, which is exactly what a run CAN hold: the list is what
// GetProjectedInfo reads back, and an object added twice is in it once.
enum class Projected : std::uint8_t { Add, Remove };

template <Projected Which>
int objectProject(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    if (!subject.has_value())
        return 0;
    auto& projected = worldOf(L).scene().projected;
    if constexpr (Which == Projected::Add) {
        const int pos = indexArgument(L, 2);
        const auto at = std::ranges::find_if(
            projected, [&subject](const auto& entry) { return entry.first == *subject; });
        if (at == projected.end())
            projected.emplace_back(*subject, pos);
        else
            at->second = pos; // added again at another point: the last one wins
    } else {
        std::erase_if(projected,
                      [&subject](const auto& entry) { return entry.first == *subject; });
    }
    return 0;
}

// The projection itself.
//
// `playerDistance` is REAL -- distances between creatures are the one piece of
// arithmetic this world does. The rest is what a run without a camera can say
// honestly: the viewpoint IS the avatar, so `cameraDistance` is the same
// number; nothing occludes a fixture, so `isLos` is true; and the screen
// position is the boundary of the documented [-1, 1] range, which is where the
// client puts anything that is not in view. The card's own example branches on
// `math.abs(posX) ~= 1` for exactly that case.
enum class Projection : std::uint8_t { Listed, Instant };

template <Projection Which>
int objectProjectedInfo(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    if (!subject.has_value())
        return 0;
    // The attachment point the instant form is handed is accepted and not
    // used, for the same reason the screen position is not computed: it moves
    // a point in a view, and there is no view.
    if constexpr (Which == Projection::Listed) {
        const auto& projected = worldOf(L).scene().projected;
        if (std::ranges::none_of(projected, [&subject](const auto& entry) {
                return entry.first == *subject;
            }))
            return 0; // "если он ЕСТЬ в списке для проецирования"
    }
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    const WorldHost& world = worldOf(L);
    const WorldRoster::UnitSlot* const slot = unit.has_value() ? world.roster().find(*unit) : nullptr;
    const FixtureUnit& me = world.avatar();
    const double distance =
        slot == nullptr ? 0.0
                        : std::hypot(slot->unit.posX - me.posX, slot->unit.posY - me.posY,
                                     slot->unit.posZ - me.posZ);
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"posX", 1.0}, {"posY", 1.0},
             {"playerDistance", distance}, {"cameraDistance", distance}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isLos", true}, {"canProject", true}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// object.AttachWidget2D / DetachWidget2D.
//
// "Убирает 2D-виджеты, привязанные к объекту ... Если параметр не указан, то
// удаляются ВСЕ виджеты, относящиеся к объекту" -- two different removals, and
// the argument decides which.
int objectAttachWidget2D(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    if (!subject.has_value())
        return 0;
    const model::Widget& widget = WidgetBinding::check(L, 2);
    auto& widgets = worldOf(L).scene().widgets2D;
    if (markOf(widgets, *subject, &widget) == widgets.end())
        widgets.emplace_back(*subject, &widget);
    return 0;
}

int objectDetachWidget2D(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    if (!subject.has_value())
        return 0;
    auto& widgets = worldOf(L).scene().widgets2D;
    if (lua_isnoneornil(L, 2)) {
        std::erase_if(widgets, [&subject](const auto& entry) { return entry.first == *subject; });
        return 0;
    }
    const model::Widget& widget = WidgetBinding::check(L, 2);
    std::erase_if(widgets, [&](const auto& entry) {
        return entry.first == *subject && entry.second == &widget;
    });
    return 0;
}

// The 3D half of the same pair. Attaching lives in host_world.cpp beside the
// rest of what a widget can be told to do; only the detach was missing.
//
// ObjectDetachWidget3D.md: detach the widget from this object only.
int objectDetachWidget3D(lua_State* L) {
    const auto subject = combatTargetAt(L, 1);
    if (!subject)
        return 0;
    bindingFor(L).registry().detachWorldWidget(WidgetBinding::check(L, 2), *subject);
    return 0;
}

int objectDetachAllWidgets3D(lua_State* L) {
    if (const auto subject = combatTargetAt(L, 1))
        bindingFor(L).registry().detachWorldWidgetsOf(*subject);
    return 0;
}

// object.Highlight( objectId, type, color, ... ) -- and "снять подсветку" is
// the same call with a nil colour, which is why this is one function.
int objectHighlight(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    const char* const kind = luaL_optstring(L, 2, nullptr);
    if (!subject.has_value() || kind == nullptr)
        return 0;
    const QString type = QString::fromUtf8(kind);
    auto& highlights = worldOf(L).scene().highlights;
    const auto at = markOf(highlights, *subject, type);
    if (lua_isnoneornil(L, 3)) {
        if (at != highlights.end())
            highlights.erase(at);
    } else if (at == highlights.end()) {
        highlights.emplace_back(*subject, type);
    }
    return 0;
}

// "Задает область вокруг объекта, где убирается трава" -- or nil, which turns
// it off. One object at a time, as the card's argument shape says.
int objectSetCutTerrainArea(lua_State* L) {
    worldOf(L).scene().cutTerrain = subjectAt(L, 1);
    return 0;
}

// object.StartVisualAction / StopVisualAction -- a visual script on a channel.
// The script is a picture; WHICH channel is running is state.
enum class VisualAction : std::uint8_t { Start, Stop };

template <VisualAction Which>
int objectVisualAction(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    if (!subject.has_value())
        return 0;
    const int channel = indexArgument(L, 2);
    auto& running = worldOf(L).scene().visualActions;
    const auto at = markOf(running, *subject, channel);
    if constexpr (Which == VisualAction::Start) {
        if (at == running.end())
            running.emplace_back(*subject, channel);
    } else if (at != running.end()) {
        running.erase(at);
    }
    return 0;
}

// ---- what a buff came from, and what ranks it comes in -----------------------

// "Возвращает информацию об источнике бафа."
int objectGetBuffProducer(lua_State* L) {
    const std::optional<BuffRef> ref = buffRefAt(L, 1);
    const WorldRoster::UnitSlot* const slot =
        ref.has_value() ? worldOf(L).roster().find(ref->unit) : nullptr;
    const FixtureBuff* const buff = slot == nullptr ? nullptr : slot->buff(ref->buff);
    if (buff == nullptr)
        return 0;
    lua_newtable(L);
    if (const WorldRoster::UnitSlot* const caster = unitNamed(L, buff->producer);
        caster != nullptr) {
        pushObjectId(L, caster->id);
        lua_setfield(L, -2, "casterId");
    }
    // At most one of the four, which is what the card's four "or nil" lines say.
    for (const auto& [key, kind, sysName] :
         std::initializer_list<std::tuple<const char*, ResourceKind, const QString*>>{
             {"spellId", ResourceKind::Spell, &buff->producerSpell},
             {"abilityId", ResourceKind::Ability, &buff->producerAbility},
             {"buffId", ResourceKind::Buff, &buff->producerBuff},
             {"mapModifierId", ResourceKind::MapModifier, &buff->producerMapModifier}}) {
        if (sysName->isEmpty())
            continue;
        pushResourceId(L, kind,
                       worldOf(L).resources().intern(
                           kind, *sysName, ResourceInfo{.name = *sysName, .sysName = *sysName}));
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "Ключ - номер ранга, значение - ресурс бафа соответствующего ранга. ЕСЛИ У
// БАФА НЕТ РАНГОВ, ТО СЧИТАЕТСЯ БАФОМ 1 РАНГА" -- so every buff has a chain,
// and a buff nobody wrote one for has a chain of itself.
int objectGetBuffRanks(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::Buff);
    if (asked == nullptr)
        return 0;
    QStringList chain{asked->sysName};
    for (const FixtureBuffRanks& ranks : worldOf(L).settings().buffRanks)
        if (ranks.sysName == asked->sysName && !ranks.ranks.isEmpty())
            chain = ranks.ranks;
    lua_newtable(L);
    int rank = 1;
    for (const QString& one : chain) {
        pushResourceId(L, ResourceKind::Buff,
                       worldOf(L).resources().intern(
                           ResourceKind::Buff, one, ResourceInfo{.name = one, .sysName = one}));
        lua_rawseti(L, -2, rank++);
    }
    return 1;
}

// "Снимает ПОЗИТИВНЫЙ бафф ... если этот бафф можно снять ... Также бафф можно
// снять только с персонажа главного игрока, его питомца и его корабля."
//
// Three refusals and not one, and each is the client's: a debuff cannot be
// shrugged off, a permanent aura is not removable, and nobody strips a buff off
// somebody else's character.
int objectRemoveBuff(lua_State* L) {
    const std::optional<BuffRef> ref = buffRefAt(L, 1);
    if (ref)
        detachPlayerBuff(worldOf(L), *ref);
    return 0;
}

// ---- who is looking at it, and what it can finish ----------------------------

// "Хеш-мап активных детекторов": the KEY is the detector's own constant and the
// value is true, so a caller writes `detectors[CLIENT_DETECTOR_QUEST_NPC]`.
int objectGetDetectors(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_newtable(L);
    if (held.slot == nullptr)
        return 1;
    for (const QString& detector : held->detectors) {
        lua_getglobal(L, detector.toUtf8().constData());
        if (lua_isnumber(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    return 1;
}

int objectIsDetected(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_pushboolean(L, held.slot != nullptr && !held->detectors.isEmpty() ? 1 : 0);
    return 1;
}

int objectStartCheckDiminishing(lua_State* L) {
    if (const auto unit = objectIdUnitAt(L, 1))
        worldOf(L).startCheckingDiminishing(*unit);
    return 0;
}

// "таблица, в которой ключом является группа ENUM_DiminishingGroup, а значением
// уровень диминишинга (от 0 до 3)".
int objectGetDiminishingState(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_newtable(L);
    if (held.slot == nullptr)
        return 1;
    for (const auto& [group, level] : held->diminishing) {
        lua_getglobal(L, group.toUtf8().constData());
        if (lua_isnumber(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushinteger(L, level);
        lua_rawset(L, -3);
    }
    return 1;
}

// "В списке ТОЛЬКО тайны мира, ОТКРЫТЫЕ игроком" -- which is why this is a
// filter over the run's own secret list and not a copy of what the creature
// names: an object can be HasWorldSecret and still answer an empty list.
int objectGetWorldSecrets(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_newtable(L);
    if (held.slot == nullptr)
        return 1;
    const std::vector<FixtureSecret>& secrets = worldOf(L).quests().secrets();
    int at = 0;
    for (const auto& [which, secret] : std::views::enumerate(secrets)) {
        if (!held->worldSecrets.contains(secret.quest))
            continue;
        // "открытые (начатые для исследования) игроком": a secret with no
        // opened component is one the player has not started.
        const bool opened = std::ranges::any_of(
            secret.components, [](const FixtureSecretComponent& one) { return one.opened; });
        if (!opened)
            continue;
        pushObjectId(L, ObjectSubject{QuestListRef{.kind = QuestList::Secret,
                                                   .entry = static_cast<std::size_t>(which)}});
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int objectHasWorldSecret(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    // "Если передан Id игрока, вернёт false."
    lua_pushboolean(L,
                    held.slot != nullptr && !held->player && held->finishesSecrets ? 1 : 0);
    return 1;
}

// ---- what KIND of thing it is ------------------------------------------------

// "Проверяет, МОЖЕТ ЛИ интерактивный объект иметь бафы. Если аргумент не
// является id интерактивного объекта - вернет false (БЕЗ ОШИБКИ)."
//
// A creature can, and so can a ship -- object.RemoveBuff names "персонажа
// главного игрока, его питомца И ЕГО КОРАБЛЯ" as the three things a buff can be
// taken off. A spell resource cannot, which is the card's own counter-example,
// and it is a wrong ARGUMENT rather than an error.
int objectHasBuffManager(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    const bool canCarry = subject.has_value() &&
                          (std::holds_alternative<CreatureRef>(*subject) ||
                           std::holds_alternative<ShipRef>(*subject));
    lua_pushboolean(L, canCarry ? 1 : 0);
    return 1;
}

// "выглядит как моб" -- anything that is a creature and not a character.
int objectHasMobVisual(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_pushboolean(L, held.slot != nullptr && !held->player ? 1 : 0);
    return 1;
}

// "имеет квесты на выдачу или приём" -- asked of the NPC world, which is where
// those two lists already are. A flag here could light a quest marker over
// somebody the conversation has nothing for.
int objectHasQuest(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    bool has = false;
    if (held.slot != nullptr && !held->player) {
        const NpcWorld& npc = worldOf(L).npc();
        const std::optional<std::size_t> which = npc.interactorNamed(held->name);
        const FixtureInteractor* const one =
            which.has_value() ? atOrNull(npc.interactors(), *which) : nullptr;
        if (one != nullptr)
            has = !one->readyToGive.isEmpty() || !one->readyToAccept.isEmpty();
    }
    lua_pushboolean(L, has ? 1 : 0);
    return 1;
}

int objectIsAstralUnit(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    lua_pushboolean(L, held.slot != nullptr && held->astralUnit ? 1 : 0);
    return 1;
}

// A ship survives for the run. Its equipment can be replaced, so an old
// device handle must still name the installation currently in that slot.
int objectIsDevice(lua_State* L) {
    const auto ref = objectIdShipDeviceAt(L, 1);
    lua_pushboolean(L, ref && worldOf(L).ships().mountedDevice(*ref) != nullptr ? 1 : 0);
    return 1;
}

int objectIsTransport(lua_State* L) {
    const std::optional<ObjectSubject> subject = subjectAt(L, 1);
    lua_pushboolean(L, subject.has_value() && std::holds_alternative<ShipRef>(*subject) ? 1 : 0);
    return 1;
}

// "находится ли указанный объект в радиусе meleeRange" -- real arithmetic over
// the fixture's own reach, which is the same number avatar.GetMeleeRange
// reports.
int objectIsInUsageRange(lua_State* L) {
    const HeldUnit held = unitHeldAt(L, 1);
    if (held.slot == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const WorldHost& world = worldOf(L);
    const FixtureUnit& me = world.avatar();
    const double distance = std::hypot(held->posX - me.posX, held->posY - me.posY,
                                       held->posZ - me.posZ);
    lua_pushboolean(L, distance <= world.settings().meleeRange ? 1 : 0);
    return 1;
}

} // namespace

void installCreatureLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    for (const auto& [at, name] : std::views::enumerate(kOvertipCustomViewNames))
        vm.declareGlobal(name, [at](lua_State* state) {
            lua_pushinteger(state, static_cast<lua_Integer>(at));
        });

    installLibrary(L, "unit",
                   {{"GetGuildInfo", unitGetGuildInfo},
                    {"GetTitle", unitGetTitle},
                    {"GetTrainerClass", unitGetTrainerClass},
                    {"IsTrainer", unitIsTrainer},
                    {"GetTrioInfo", unitGetTrioInfo},
                    {"GetFairyPowerBonus", unitGetFairyPowerBonus},
                    {"GetFairyZodiacSignInfo", unitGetFairyZodiacSignInfo},
                    {"GetMoodEmoteId", unitGetMoodEmoteId},
                    {"GetCharacterForm", unitGetCharacterForm},
                    {"GetOvertipCustomView", unitGetOvertipCustomView},
                    {"GetOvertipTexture", unitGetOvertipTexture},
                    {"GetHealAbsorbPoolInfo", unitGetHealAbsorbPoolInfo},
                    {"GetTransport", unitGetTransport},
                    {"GetZonesMapId", unitGetZonesMapId},
                    {"GetEquipmentItemSlotUnlockedQualities",
                     unitGetEquipmentItemSlotUnlockedQualities},
                    {"GetEquipmentSlotBonus", unitGetEquipmentSlotBonus},
                    {"HasRelatedQuestObjectives", unitHasRelatedQuestObjectives},
                    {"GetRelatedQuestObjectives", unitGetRelatedQuestObjectives},
                    {"GetRelatedGoals", unitGetRelatedGoals},
                    {"IsUsable", unitIsUsable},
                    {"CanUse", unitCanUse},
                    {"CanHaveEnemy", unitCanHaveEnemy},
                    {"IsFatalityDeath", unitIsFatalityDeath},
                    {"IsRitualEnabled", unitIsRitualEnabled},
                    {"HasBossPlate", unitHasBossPlate},
                    {"Select", unitSelect},
                    {"GetUnitValuedObject", unitGetUnitValuedObject},
                    {"GetPlayerValuedObject", unitGetPlayerValuedObject}});

    // ENUM_DiminishingGroup_* is not in the API's constant list, so nothing
    // else declares it -- and object.GetDiminishingState keys its answer by
    // one. Same rule ENUM_FloatingBudgetType_* is declared by.
    for (const auto& [at, name] : std::views::enumerate(kDiminishingGroupNames))
        vm.declareGlobal(name, [at](lua_State* state) {
            lua_pushinteger(state, static_cast<lua_Integer>(at));
        });

    installLibrary(L, "object",
                   {{"AddToProjected", objectProject<Projected::Add>},
                    {"RemoveFromProjected", objectProject<Projected::Remove>},
                    {"GetProjectedInfo", objectProjectedInfo<Projection::Listed>},
                    {"GetInstantProjectedInfo", objectProjectedInfo<Projection::Instant>},
                    {"AttachWidget2D", objectAttachWidget2D},
                    {"DetachWidget2D", objectDetachWidget2D},
                    {"DetachWidget3D", objectDetachWidget3D},
                    {"DetachAllWidgets3D", objectDetachAllWidgets3D},
                    {"Highlight", objectHighlight},
                    {"SetCutTerrainArea", objectSetCutTerrainArea},
                    {"StartVisualAction", objectVisualAction<VisualAction::Start>},
                    {"StopVisualAction", objectVisualAction<VisualAction::Stop>},
                    {"GetBuffProducer", objectGetBuffProducer},
                    {"GetBuffRanks", objectGetBuffRanks},
                    {"RemoveBuff", objectRemoveBuff},
                    {"GetDetectors", objectGetDetectors},
                    {"IsDetected", objectIsDetected},
                    {"GetDiminishingState", objectGetDiminishingState},
                    {"StartCheckDiminishing", objectStartCheckDiminishing},
                    {"GetWorldSecrets", objectGetWorldSecrets},
                    {"HasWorldSecret", objectHasWorldSecret},
                    {"HasBuffManager", objectHasBuffManager},
                    {"HasMobVisual", objectHasMobVisual},
                    {"HasQuest", objectHasQuest},
                    {"IsAstralUnit", objectIsAstralUnit},
                    {"IsDevice", objectIsDevice},
                    {"IsTransport", objectIsTransport},
                    {"IsInUsageRange", objectIsInUsageRange}});
}

} // namespace aoui::emu
