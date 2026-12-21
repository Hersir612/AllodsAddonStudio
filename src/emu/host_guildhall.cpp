#include "emu/host_guildhall.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_quests.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/world_guild.h"
#include "emu/world_quests.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] const FixtureGuild& guildOf(lua_State* L) { return worldOf(L).guild().guild(); }

void pushGuildResource(lua_State* L, ResourceKind kind, const QString& sysName) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName, ResourceInfo{.name = sysName, .sysName = sysName}));
}

void pushResourceList(lua_State* L, ResourceKind kind, const QStringList& names, int first) {
    lua_newtable(L);
    for (const auto& [at, name] : std::views::enumerate(names)) {
        pushGuildResource(L, kind, name);
        lua_rawseti(L, -2, static_cast<int>(at) + first);
    }
}

// Which quest of the avatar's book a QuestId names. The guild's own quest lists
// name quests by sysName, and only a quest the book holds has a description --
// so the two libraries answer for the ones a run really knows about.
[[nodiscard]] std::optional<std::size_t> bookQuestNamed(lua_State* L, const QString& sysName) {
    const QuestWorld& book = worldOf(L).quests();
    for (std::size_t at = 0; at < book.count(); ++at)
        if (book.at(at)->sysName == sysName)
            return at;
    return std::nullopt;
}

// "список заданий, индексация с 1 ... questId, count, texture, requiredItems" --
// one shape, written by both libraries.
void pushGuildQuests(lua_State* L, const std::vector<FixtureGuildQuest>& quests) {
    lua_newtable(L);
    for (const auto& [at, quest] : std::views::enumerate(quests)) {
        lua_newtable(L);
        if (const std::optional<std::size_t> which = bookQuestNamed(L, quest.quest))
            pushQuestId(L, *which);
        else
            pushGuildResource(L, ResourceKind::Quest, quest.quest);
        lua_setfield(L, -2, "questId");
        lua_pushinteger(L, quest.count);
        lua_setfield(L, -2, "count");
        if (!quest.texture.empty()) {
            pushTextureId(L, nullptr, quest.texture);
            lua_setfield(L, -2, "texture");
        }
        if (!quest.requiredItems.isEmpty()) {
            pushResourceList(L, ResourceKind::Item, quest.requiredItems, 0);
            lua_setfield(L, -2, "requiredItems"); // "or nil ... индексация с 0"
        }
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
}

// The two quest readers both libraries have, and both "аналогично
// avatar.GetQuestInfo( questId )" -- so they answer with the book's own record.
enum class QuestPart : std::uint8_t { Info, Reward };

template <QuestPart Which>
int guildQuestPart(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Quest);
    if (info == nullptr)
        return 0;
    const std::optional<std::size_t> which = bookQuestNamed(L, info->sysName);
    if (!which.has_value())
        return 0; // a quest the run has no description of
    if constexpr (Which == QuestPart::Info)
        pushQuestInfo(L, *which);
    else
        pushQuestReward(L, *which);
    return 1;
}

// ---- guildHallLib.* ---------------------------------------------------------

int hallIsExist(lua_State* L) {
    lua_pushboolean(L, guildOf(L).hall.exists ? 1 : 0);
    return 1;
}

// "result ... reason: table(RequirementsTable)" -- the record is always there,
// and the reason list is what a greyed-out button draws its tooltip from.
int hallCanCreate(lua_State* L) {
    const FixtureGuild& guild = guildOf(L);
    const bool can = guild.exists && !guild.hall.exists && guild.hall.canCreate;
    lua_newtable(L);
    lua_pushboolean(L, can ? 1 : 0);
    lua_setfield(L, -2, "result");
    lua_newtable(L);
    lua_newtable(L);
    if (!can) {
        lua_newtable(L);
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "success");
        lua_pushstring(L, guild.hall.exists ? "ENUM_ActionFailCause_Void"
                                            : "ENUM_ActionFailCause_Disabled");
        lua_setfield(L, -2, "sysCause");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "isInNotPredicate");
        lua_rawseti(L, -2, 0); // "индексированный с 0 список"
    }
    lua_setfield(L, -2, "requirements");
    lua_setfield(L, -2, "reason");
    return 1;
}

int hallGetName(lua_State* L) {
    pushWString(L, guildOf(L).hall.name);
    return 1;
}

enum class HallProgress : std::uint8_t { Total, Daily };

template <HallProgress Which>
int hallGetExperience(lua_State* L) {
    const FixtureGuildHall& hall = guildOf(L).hall;
    lua_pushinteger(L, Which == HallProgress::Total ? hall.experience : hall.experienceDaily);
    return 1;
}

int hallGetStatesInfo(lua_State* L) {
    const FixtureGuildHall& hall = guildOf(L).hall;
    if (hall.states.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, state] : std::views::enumerate(hall.states)) {
        lua_newtable(L);
        pushWString(L, state.description);
        lua_setfield(L, -2, "description");
        lua_pushinteger(L, state.requiredExp);
        lua_setfield(L, -2, "requiredExp");
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексация с 1"
    }
    return 1;
}

// "prevRequiredExp - требуемое количество прогресса для достижения ПРЕДЫДУЩЕГО
// состояния": the floor of the bar the panel draws, which is why the record
// carries the neighbour's number and not just its own.
int hallGetCurrentStateInfo(lua_State* L) {
    const FixtureGuildHall& hall = guildOf(L).hall;
    const FixtureGuildHallState* const state =
        hall.exists ? atOrNull(hall.states, hall.currentState) : nullptr;
    if (state == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, state->description);
    lua_setfield(L, -2, "description");
    lua_pushinteger(L, state->requiredExp);
    lua_setfield(L, -2, "requiredExp");
    // The floor of the bar is the state below, and the first state has none.
    const FixtureGuildHallState* const below = atOrNull(hall.states, hall.currentState - 1);
    lua_pushinteger(L, below == nullptr ? 0 : below->requiredExp);
    lua_setfield(L, -2, "prevRequiredExp");
    return 1;
}

int hallGetQuests(lua_State* L) {
    const FixtureGuildHall& hall = guildOf(L).hall;
    if (hall.quests.empty())
        return 0;
    pushGuildQuests(L, hall.quests);
    return 1;
}

int hallGetTeleportSpell(lua_State* L) {
    const FixtureGuildHall& hall = guildOf(L).hall;
    if (!hall.exists || hall.teleportSpell.isEmpty())
        return 0;
    pushGuildResource(L, ResourceKind::Spell, hall.teleportSpell);
    return 1;
}

int hallCreate(lua_State* L) {
    auto& world = worldOf(L);
    const auto index = indexArgument(L, 3);
    if (lua_type(L, 3) == LUA_TNUMBER && lua_tonumber(L, 3) == index &&
        world.guild().createHall(asText(L, 1).value_or(QString()), asText(L, 2).value_or(QString()),
                                 index)) {
        world.fireEvent("EVENT_GUILD_HALL_STATE_CHANGED");
        world.fireEvent("EVENT_GUILD_BOSS_CHANGED");
    }
    return 0;
}

// ---- guildBossLib.* ---------------------------------------------------------

int bossIsExist(lua_State* L) {
    lua_pushboolean(L, guildOf(L).boss.exists ? 1 : 0);
    return 1;
}

int bossGetSelfName(lua_State* L) {
    const FixtureGuildBoss& boss = guildOf(L).boss;
    if (!boss.exists || boss.selfName.isEmpty())
        return 0;
    pushWString(L, boss.selfName);
    return 1;
}

int bossGetInfo(lua_State* L) {
    const FixtureGuildBoss& boss = guildOf(L).boss;
    if (!boss.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"experience", boss.experience},
             {"gearScore", boss.gearScore},
             {"currentState", boss.currentState}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    pushWString(L, boss.name);
    lua_setfield(L, -2, "name");
    pushWString(L, boss.description);
    lua_setfield(L, -2, "description");
    lua_newtable(L);
    for (const auto& [at, state] : std::views::enumerate(boss.states)) {
        lua_newtable(L);
        lua_pushinteger(L, state.experienceLimit);
        lua_setfield(L, -2, "experienceLimit");
        if (!state.openSlots.isEmpty()) {
            lua_newtable(L);
            for (const auto& [slot, open] : std::views::enumerate(state.openSlots)) {
                pushLuaText(L, open);
                lua_rawseti(L, -2, static_cast<int>(slot) + 1);
            }
            lua_setfield(L, -2, "availableAbilitySlots"); // "or nil"
        }
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексируется с 1"
    }
    lua_setfield(L, -2, "states");
    return 1;
}

// "таблица где КЛЮЧОМ является индекс слота способностей босса".
int bossGetAbilitiesSlots(lua_State* L) {
    const FixtureGuildBoss& boss = guildOf(L).boss;
    if (!boss.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [at, slotName] : std::views::enumerate(kGuildBossSlotNames)) {
        const QString name = QString::fromUtf8(slotName);
        QStringList spells;
        QStringList abilities;
        for (const auto& [slot, list] : boss.slotSpells)
            if (slot == name)
                spells = list;
        for (const auto& [slot, list] : boss.slotAbilities)
            if (slot == name)
                abilities = list;
        if (spells.isEmpty() && abilities.isEmpty())
            continue;
        lua_newtable(L);
        if (!spells.isEmpty()) {
            pushResourceList(L, ResourceKind::Spell, spells, 1);
            lua_setfield(L, -2, "spells"); // "or nil"
        }
        if (!abilities.isEmpty()) {
            pushResourceList(L, ResourceKind::Ability, abilities, 1);
            lua_setfield(L, -2, "abilities");
        }
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

enum class BossChoice : std::uint8_t { Spells, Abilities };

template <BossChoice Which>
int bossGetSelected(lua_State* L) {
    const FixtureGuildBoss& boss = guildOf(L).boss;
    const QStringList& chosen =
        Which == BossChoice::Spells ? boss.selectedSpells : boss.selectedAbilities;
    if (!boss.exists || chosen.isEmpty())
        return 0;
    pushResourceList(L, Which == BossChoice::Spells ? ResourceKind::Spell : ResourceKind::Ability,
                     chosen, 1);
    return 1;
}

int bossGetVariations(lua_State* L) {
    const FixtureGuildBoss& boss = guildOf(L).boss;
    if (boss.variations.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, one] : std::views::enumerate(boss.variations)) {
        lua_newtable(L);
        pushWString(L, one.name);
        lua_setfield(L, -2, "name");
        pushWString(L, one.description);
        lua_setfield(L, -2, "description");
        for (const auto& [key, picture] :
             std::initializer_list<std::pair<const char*, const std::string*>>{
                 {"preview", &one.preview}, {"background", &one.background}}) {
            if (picture->empty())
                continue;
            pushTextureId(L, nullptr, *picture);
            lua_setfield(L, -2, key);
        }
        pushResourceList(L, ResourceKind::Spell, one.spells, 1);
        lua_setfield(L, -2, "spells");
        pushResourceList(L, ResourceKind::Ability, one.abilities, 1);
        lua_setfield(L, -2, "abilities");
        lua_newtable(L);
        for (const auto& [state, preview] : std::views::enumerate(one.previewStates)) {
            lua_pushinteger(L, preview);
            lua_rawseti(L, -2, static_cast<int>(state) + 1);
        }
        lua_setfield(L, -2, "previewStates");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "table of (SpellId or AbilityId)" -- one table holding both kinds, which is
// why the pick is split by the id's KIND rather than by two arguments.
int bossSelectAbilities(lua_State* L) {
    QStringList spells;
    QStringList abilities;
    if (lua_type(L, 1) == LUA_TTABLE) {
        lua_pushnil(L);
        while (lua_next(L, 1) != 0) {
            if (const ResourceInfo* const spell = resourceIdAt(L, -1, ResourceKind::Spell))
                spells << spell->sysName;
            else if (const ResourceInfo* const ability =
                         resourceIdAt(L, -1, ResourceKind::Ability))
                abilities << ability->sysName;
            lua_pop(L, 1);
        }
    }
    WorldHost& world = worldOf(L);
    const auto& boss = world.guild().guild().boss;
    const bool newSpells = spells != boss.selectedSpells;
    const bool newAbilities = abilities != boss.selectedAbilities;
    if ((newSpells || newAbilities) &&
        world.guild().selectBossAbilities(std::move(spells), std::move(abilities))) {
        if (newSpells)
            world.fireEvent("EVENT_GUILD_BOSS_SPELLS_CHANGED");
        if (newAbilities)
            world.fireEvent("EVENT_GUILD_BOSS_ABILITIES_CHANGED");
        world.fireEvent("EVENT_GUILD_BOSS_CHANGED");
    }
    return 0;
}

int bossGetQuests(lua_State* L) {
    const FixtureGuild& guild = guildOf(L);
    if (guild.bossQuests.empty())
        return 0;
    pushGuildQuests(L, guild.bossQuests);
    return 1;
}

} // namespace

void installGuildHallLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installLibrary(L, "guildHallLib",
                   {{"IsExist", hallIsExist},
                    {"CanCreate", hallCanCreate},
                    {"Create", hallCreate},
                    {"GetName", hallGetName},
                    {"GetExperience", hallGetExperience<HallProgress::Total>},
                    {"GetExperienceDaily", hallGetExperience<HallProgress::Daily>},
                    {"GetStatesInfo", hallGetStatesInfo},
                    {"GetCurrentStateInfo", hallGetCurrentStateInfo},
                    {"GetQuests", hallGetQuests},
                    {"GetQuestInfo", guildQuestPart<QuestPart::Info>},
                    {"GetQuestReward", guildQuestPart<QuestPart::Reward>},
                    {"GetTeleportSpell", hallGetTeleportSpell}});

    installLibrary(L, "guildBossLib",
                   {{"IsExist", bossIsExist},
                    {"GetInfo", bossGetInfo},
                    {"GetSelfName", bossGetSelfName},
                    {"GetAbilitiesSlots", bossGetAbilitiesSlots},
                    {"GetSelectedSpells", bossGetSelected<BossChoice::Spells>},
                    {"GetSelectedAbilities", bossGetSelected<BossChoice::Abilities>},
                    {"GetVariations", bossGetVariations},
                    {"SelectAbilities", bossSelectAbilities},
                    {"GetQuests", bossGetQuests},
                    {"GetQuestInfo", guildQuestPart<QuestPart::Info>},
                    {"GetQuestReward", guildQuestPart<QuestPart::Reward>}});
}

} // namespace aoui::emu
