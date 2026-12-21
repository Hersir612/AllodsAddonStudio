#include "emu/host_chargen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <QStringList>
#include <QStringView>
#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/valued_text.h"
#include "emu/world_chargen.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] ChargenWorld& chargenOf(lua_State* L) { return worldOf(L).chargen(); }

void pushSceneId(lua_State* L, SceneRole role) {
    pushObjectId(L, ObjectSubject{SceneCharacterRef{.role = role}});
}

// ---- remort.* ----------------------------------------------------------------

// "true, если можно получить список" -- there is a list whenever the account
// has more than the one body, which is the only thing that makes the question
// worth asking.
int remortCanGetList(lua_State* L) {
    lua_pushboolean(L, chargenOf(L).remorts().size() > 1 ? 1 : 0);
    return 1;
}

// The remort list uses 1-based indices.
int remortGetRemortsList(lua_State* L) {
    const auto& chargen = chargenOf(L);
    const auto& remorts = chargen.remorts();
    lua_newtable(L);
    for (const auto& [at, one] : std::views::enumerate(remorts)) {
        lua_newtable(L);
        pushWString(L, one.name);
        lua_setfield(L, -2, "name");
        lua_pushnumber(L, static_cast<lua_Number>(chargen.remortSwitchId(static_cast<std::size_t>(at))));
        lua_setfield(L, -2, "id");
        lua_pushinteger(L, one.level);
        lua_setfield(L, -2, "level");
        lua_pushboolean(L, one.active ? 1 : 0);
        lua_setfield(L, -2, "isActive");
        lua_pushboolean(L, one.primary ? 1 : 0);
        lua_setfield(L, -2, "isPrimary");
        // "string or nil" for both: a body whose class the account will not say
        // answers nothing rather than an empty string an addon would print.
        if (!one.sysClassName.isEmpty()) {
            pushLuaText(L, one.sysClassName);
            lua_setfield(L, -2, "sysClassName");
        }
        if (!one.sysRaceName.isEmpty()) {
            pushLuaText(L, one.sysRaceName);
            lua_setfield(L, -2, "sysRaceName");
        }
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "true, если текущий игрок является альтернативным персонажем" -- asked of a
// unit, and the only unit this world can answer for is the avatar: nobody else
// carries an account behind them here.
int remortIsAlt(lua_State* L) {
    const std::optional<SlotId> who = objectIdUnitAt(L, 1);
    const ChargenWorld& chargen = chargenOf(L);
    const FixtureRemort* const active = chargen.activeRemort();
    const bool avatar = who.has_value() && *who == worldOf(L).roster().avatarId();
    lua_pushboolean(L, avatar && active != nullptr && !active->primary ? 1 : 0);
    return 1;
}

// "имя основного персонажа игрока, если игрок является НЕАНОНИМНЫМ
// альтернативным персонажем. Иначе nil." -- three conditions, and an anonymous
// alt is the interesting one: it IS an alt, and still answers nothing.
int remortGetMainName(lua_State* L) {
    const std::optional<SlotId> who = objectIdUnitAt(L, 1);
    if (!who.has_value() || *who != worldOf(L).roster().avatarId())
        return 0;
    const ChargenWorld& chargen = chargenOf(L);
    const FixtureRemort* const active = chargen.activeRemort();
    if (active == nullptr || active->primary || active->anonymous)
        return 0;
    const auto primary = std::ranges::find(chargen.remorts(), true, &FixtureRemort::primary);
    if (primary == chargen.remorts().end())
        return 0;
    pushWString(L, primary->name);
    return 1;
}

int remortSwitchRemort(lua_State* L) {
    luaL_checktype(L, 1, LUA_TNUMBER);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    const auto value = lua_tonumber(L, 1);
    constexpr auto maxId = static_cast<lua_Number>(ChargenWorld::kMaxRemortSwitchId);
    if (std::trunc(value) != value || value < -maxId || value > maxId)
        return luaL_argerror(L, 1, "exact integer ID expected");
    const auto visibility = lua_toboolean(L, 2) != 0 ? RemortVisibility::Anonymous
                                                    : RemortVisibility::Named;
    if (worldOf(L).chargen().switchTo(int64FromStack(L, 1), visibility))
        worldOf(L).fireEvent("EVENT_REMORTS_CHANGED");
    return 0;
}

// The fixture has one spell catalogue shared by the classes.
int remortSharingList(lua_State* L) {
    lua_newtable(L);
    int at = 0;
    for (const FixtureSpell& spell : worldOf(L).settings().spells) {
        lua_newtable(L);
        pushResourceId(L, ResourceKind::Spell,
                       worldOf(L).resources().intern(
                           ResourceKind::Spell, spell.sysName,
                           ResourceInfo{.name = spell.name, .sysName = spell.sysName}));
        lua_setfield(L, -2, "spellId");
        // abilityId stays absent: these are spells, and the card types the two
        // fields "or nil" precisely because an entry is one or the other.
        lua_pushboolean(L, chargenOf(L).sharedSpells().contains(spell.sysName) ? 1 : 0);
        lua_setfield(L, -2, "isSelected");
        lua_rawseti(L, -2, ++at); // "список индексированный с 1"
    }
    return 1;
}

int remortGetSharedAbilitiesCount(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(worldOf(L).settings().spells.size()));
    return 1;
}

int remortClassSharingList(lua_State* L) {
    return resourceIdAt(L, 1, ResourceKind::CharacterClass) != nullptr ? remortSharingList(L) : 0;
}

int remortChooseSharedAbilities(lua_State* L) {
    if (!lua_istable(L, 1))
        return 0;
    QStringList names;
    const auto& spells = worldOf(L).settings().spells;
    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
        const auto* spell = resourceIdAt(L, lua_gettop(L), ResourceKind::Spell);
        if (spell == nullptr ||
            !std::ranges::contains(spells, spell->sysName, &FixtureSpell::sysName) ||
            names.contains(spell->sysName))
            return 0;
        names.push_back(spell->sysName);
        lua_pop(L, 1);
    }
    chargenOf(L).selectSharedSpells(names);
    return 0;
}

// The three requirement lists. A RequirementsTable is a list of conditions, and
// an EMPTY one means "nothing stands in the way" -- which is the honest answer
// for a character that meets every condition, and is not the same as nil.
void pushRequirements(lua_State* L) { lua_newtable(L); }

int remortGetRequirements(lua_State* L) {
    lua_newtable(L);
    for (const char* const key : {"switchConditions", "createConditions", "resetConditions"}) {
        pushRequirements(L);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "таблица с ключом типа string и значением RequirementsTable" -- keyed by the
// race a reset would go to, so the keys are the races this world knows.
int remortRequirementsByRace(lua_State* L) {
    lua_newtable(L);
    for (const FixtureChargenFaction& faction : chargenOf(L).factions())
        for (const FixtureChargenRace& race : faction.races) {
            pushRequirements(L);
            lua_setfield(L, -2, race.sysName.toUtf8().constData());
        }
    return 1;
}

// ---- soulProgressLib.* -------------------------------------------------------

int soulGetInfo(lua_State* L) {
    lua_newtable(L);
    pushResourceId(L, ResourceKind::Currency,
                   worldOf(L).resources().intern(
                       ResourceKind::Currency, QStringLiteral("Currency_SoulTalent"),
                       ResourceInfo{.name = QStringLiteral("Вехи души"),
                                    .sysName = QStringLiteral("Currency_SoulTalent")}));
    lua_setfield(L, -2, "talentCurrency");
    lua_pushinteger(L, chargenOf(L).soulMinLevel());
    lua_setfield(L, -2, "minSoulExpLevel");
    return 1;
}

int soulGetMaxLevel(lua_State* L) {
    const int max = chargenOf(L).soulMaxLevel();
    if (max <= 0)
        return 0; // "или nil в случаи ошибки"
    lua_pushinteger(L, max);
    return 1;
}

int soulGetRerollPrice(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(chargenOf(L).soulRerollPrice()));
    return 1;
}

int soulGetSelectedTalents(lua_State* L) {
    const std::vector<int>& picked = chargenOf(L).selectedSoulTalents();
    lua_newtable(L);
    for (const auto& [at, talent] : std::views::enumerate(picked)) {
        lua_pushinteger(L, talent);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int soulGetTalentGraph(lua_State* L) {
    const ChargenWorld& chargen = chargenOf(L);
    lua_newtable(L);
    lua_newtable(L);
    for (const auto& [at, edge] : std::views::enumerate(chargen.soulEdges())) {
        lua_newtable(L);
        lua_pushinteger(L, edge.first);
        lua_setfield(L, -2, "firstNodeId");
        lua_pushinteger(L, edge.second);
        lua_setfield(L, -2, "secondNodeId");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "edges");
    lua_newtable(L);
    for (const auto& [at, node] : std::views::enumerate(chargen.soulNodes())) {
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"id", node.id}, {"x", node.x}, {"y", node.y}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_pushboolean(L, node.start ? 1 : 0);
        lua_setfield(L, -2, "start");
        // Declared by the item installer, which is what keeps the number this
        // reports equal to the ITEM_QUALITY_* an addon compares it against.
        lua_getglobal(L, node.quality.toUtf8().constData());
        lua_setfield(L, -2, "quality");
        // "socket: SocketId or nil" -- absent for a node with no gem hole.
        if (!node.socketSysName.isEmpty()) {
            // One socket template can occur at multiple qualities in a graph.
            const QString key =
                QStringLiteral("%1:%2:%3").arg(node.socketSysName, node.quality).arg(node.gemSlot);
            pushResourceId(
                L, ResourceKind::Socket,
                worldOf(L).resources().intern(ResourceKind::Socket, key,
                                              ResourceInfo{.name = node.socketSysName,
                                                           .sysName = node.socketSysName,
                                                           .gemSlot = node.gemSlot,
                                                           .socketQuality = node.quality}));
            lua_setfield(L, -2, "socket");
        }
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "nodes");
    lua_pushinteger(L, chargen.soulGraphVersion());
    lua_setfield(L, -2, "version");
    return 1;
}

int soulGetTipProgressGain(lua_State* L) {
    pushPlainValuedText(L, QStringLiteral("Опыт души растёт за задания и рейды."));
    return 1;
}

int soulSelectSoulTalents(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    std::vector<int> wanted;
    const std::size_t count = lua_objlen(L, 1);
    for (std::size_t i = 1; i <= count; ++i) {
        lua_rawgeti(L, 1, static_cast<int>(i));
        if (lua_type(L, -1) == LUA_TNUMBER) {
            const int id = intFromStack(L, -1);
            if (std::in_range<std::int16_t>(id) && lua_tonumber(L, -1) == id)
                wanted.push_back(id);
        }
        lua_pop(L, 1);
    }
    if (worldOf(L).chargen().selectSoulTalents(wanted))
        worldOf(L).fireEvent("EVENT_SOUL_PROGRESS_TALENTS_CHANGED");
    return 0;
}

int soulRerollSoulTalents(lua_State* L) {
    if (worldOf(L).chargen().rerollSoulTalents())
        worldOf(L).fireEvent("EVENT_SOUL_PROGRESS_TALENTS_CHANGED");
    return 0;
}

// ---- remortCreation.* --------------------------------------------------------

// The template catalogue: factions, their races, and each race's classes.
int chargenGetAvatarTemplatesInfo(lua_State* L) {
    const ChargenWorld& chargen = chargenOf(L);
    lua_newtable(L);
    lua_pushinteger(L, chargen.growthCount());
    lua_setfield(L, -2, "growthCount");
    lua_newtable(L);
    for (const auto& [at, faction] : std::views::enumerate(chargen.factions())) {
        lua_newtable(L);
        pushWString(L, faction.name);
        lua_setfield(L, -2, "name");
        pushLuaText(L, faction.sysName);
        lua_setfield(L, -2, "sysName");
        lua_newtable(L);
        for (const auto& [which, race] : std::views::enumerate(faction.races)) {
            lua_newtable(L);
            pushWString(L, race.name);
            lua_setfield(L, -2, "name");
            pushLuaText(L, race.sysName);
            lua_setfield(L, -2, "sysName");
            lua_newtable(L);
            for (const auto& [klass, one] : std::views::enumerate(race.classes)) {
                lua_newtable(L);
                pushWString(L, one.name);
                lua_setfield(L, -2, "name");
                pushLuaText(L, one.sysName);
                lua_setfield(L, -2, "sysName");
                lua_rawseti(L, -2, static_cast<int>(klass)); // "индексированная [0..]"
            }
            lua_setfield(L, -2, "classes");
            lua_rawseti(L, -2, static_cast<int>(which));
        }
        lua_setfield(L, -2, "races");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "factions");
    return 1;
}

// Template resources use CharacterClassId_Warrior, while the roster and
// action groups use WARRIOR. Keep the race/class pair's own sysName separate.
[[nodiscard]] QString classSystemName(const FixtureRaceClass& entry) {
    constexpr auto prefix = u"CharacterClassId_";
    QStringView name(entry.classId);
    if (name.startsWith(prefix))
        name = name.sliced(QStringView(prefix).size());
    return name.toString().toUpper();
}

int chargenGetRaceClassInfo(lua_State* L) {
    const FixtureRaceClass* const found =
        chargenOf(L).raceClass(static_cast<int>(indexArgument(L, 1)),
                               static_cast<int>(indexArgument(L, 2)),
                               static_cast<int>(indexArgument(L, 3)));
    if (found == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, found->name);
    lua_setfield(L, -2, "name");
    pushWString(L, found->description);
    lua_setfield(L, -2, "description");
    pushLuaText(L, found->sysName);
    lua_setfield(L, -2, "sysName");
    const auto className = classSystemName(*found);
    pushResourceId(
        L, ResourceKind::CharacterClass,
        worldOf(L).resources().intern(ResourceKind::CharacterClass, className,
                                      ResourceInfo{.name = found->name, .sysName = className}));
    lua_setfield(L, -2, "classId");
    return 1;
}

// Reads the four indices a template table carries.
struct TemplateIndexes {
    int faction = 0;
    int race = 0;
    int klass = 0;
    int sex = 0;
};

[[nodiscard]] TemplateIndexes templateAt(lua_State* L, int at) {
    TemplateIndexes picked;
    if (lua_type(L, at) != LUA_TTABLE)
        return picked;
    for (const auto& [key, field] : std::initializer_list<std::pair<const char*, int*>>{
             {"faction", &picked.faction},
             {"race", &picked.race},
             {"class", &picked.klass},
             {"sex", &picked.sex}}) {
        lua_getfield(L, at, key);
        *field = intFromStack(L, -1);
        lua_pop(L, 1);
    }
    return picked;
}

// "таблица названий: table of pair<number (int), boolean> - индексированная
// [0..] таблица с true" -- so a variation list is not a count but a set of
// indices, and an addon walks it rather than counting to a number.
void pushVariationSet(lua_State* L, int count) {
    lua_newtable(L);
    for (int at = 0; at < count; ++at) {
        lua_pushboolean(L, 1);
        lua_rawseti(L, -2, at);
    }
}

void pushVariationTemplate(lua_State* L, const std::map<QString, int>& counts) {
    lua_newtable(L);
    for (const char* const key : {"skins", "skinColors", "hairs", "hairColors", "faces", "facials",
                                  "additionals", "morphPresets"}) {
        const auto found = counts.find(QString::fromUtf8(key));
        // "hairColors: ... или nil - доступные цвета волос, ЕСЛИ ЕСТЬ" -- the
        // one list the card lets be absent, which is what a race with no hair
        // to colour reports.
        if (found == counts.end())
            continue;
        pushVariationSet(L, found->second);
        lua_setfield(L, -2, key);
    }
}

// "если шаблон найден, то таблица ... (иначе nil)".
int chargenGetAvatarTemplate(lua_State* L) {
    const TemplateIndexes picked = templateAt(L, 1);
    const ChargenWorld& chargen = chargenOf(L);
    const FixtureRaceClass* const found =
        chargen.raceClass(picked.faction, picked.race, picked.klass);
    const FixtureChargenRace* const race = chargen.race(picked.faction, picked.race);
    if (found == nullptr || race == nullptr)
        return 0;
    lua_newtable(L);
    // "содержит ли таблица актуальную информацию о вариациях" -- false until
    // RequestAllVariations has been asked, which is what the flag is for.
    lua_pushboolean(L, chargen.variationsActual() ? 1 : 0);
    lua_setfield(L, -2, "hasActualVariationInfo");
    lua_pushboolean(L, race->trio ? 1 : 0);
    lua_setfield(L, -2, "isTrio");
    pushVariationTemplate(L, chargen.variationCounts());
    lua_setfield(L, -2, "primaryVariationTemplateInfo");
    // "для троицы возвращаются дополнительные поля" -- so a character who is not
    // one carries neither, rather than two empty tables an addon would walk.
    if (race->trio)
        for (const char* const key : {"maleVariationTemplateInfo", "femaleVariationTemplateInfo"}) {
            pushVariationTemplate(L, chargen.variationCounts());
            lua_setfield(L, -2, key);
        }
    // "при наличии настраиваемого питомца ... иначе nil".
    if (race->pet) {
        lua_newtable(L);
        pushVariationTemplate(L, chargen.variationCounts());
        lua_rawseti(L, -2, 1);
        lua_setfield(L, -2, "pets");
    }
    return 1;
}

int chargenGetVariationsStatus(lua_State* L) {
    lua_newtable(L);
    lua_pushboolean(L, chargenOf(L).variationsActual() ? 1 : 0);
    lua_setfield(L, -2, "isActual");
    // Never in progress: there is no server to wait for, and an addon that
    // polled this would otherwise spin on a request that never resolves.
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "isInProgress");
    return 1;
}

int chargenRequestAllVariations(lua_State* L) {
    chargenOf(L).requestAllVariations();
    worldOf(L).fireEvent("EVENT_CHARGEN_VARIATIONS_RECEIVED");
    worldOf(L).fireEvent("EVENT_REMORT_VARIATIONS_INFO_CHANGED");
    return 0;
}

// "если есть персонаж на сцене, то таблица ... (иначе nil)".
int chargenGetSceneAvatarInfo(lua_State* L) {
    const ChargenWorld& chargen = chargenOf(L);
    if (!chargen.hasFigures())
        return 0;
    lua_newtable(L);
    for (const auto& [role, key] :
         std::initializer_list<std::pair<SceneRole, const char*>>{{SceneRole::Primary, "primaryId"},
                                                                  {SceneRole::Trio2, "trio2Id"},
                                                                  {SceneRole::Trio3, "trio3Id"},
                                                                  {SceneRole::Pet, "petId"}}) {
        if (chargen.figure(role) == nullptr)
            continue; // "или nil" -- absent rather than a placeholder id
        pushSceneId(L, role);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int chargenSetScene(lua_State* L) {
    // The first argument is the Control3D the scene is drawn into. There is no
    // renderer here, so it is read only far enough to refuse a call that names
    // no control -- an addon that passed nil would be told nothing otherwise.
    const char* const name = luaL_optstring(L, 2, nullptr);
    if (lua_isnoneornil(L, 1) || name == nullptr) {
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = QStringLiteral("remortCreation.SetScene"),
                           .text = QStringLiteral("remortCreation.SetScene was given no control or "
                                                  "no scene name, so no scene was made")});
        return 0;
    }
    chargenOf(L).setScene(QString::fromUtf8(name));
    return 0;
}

int chargenRemoveScene(lua_State* L) {
    chargenOf(L).removeScene();
    return 0;
}

// Both forms put the same cast on the scene; they differ in what they are told
// about it, and neither returns anything, so the scene state IS the answer.
enum class SceneAvatar : std::uint8_t { ByIndex, ByTemplate };

template <SceneAvatar Which>
int chargenSetSceneAvatar(lua_State* L) {
    ChargenWorld& chargen = chargenOf(L);
    if constexpr (Which == SceneAvatar::ByTemplate) {
        // "isTrio2Male, isTrio3Male" -- the two extra figures exist only when
        // the caller says anything about them at all.
        const bool trio = !lua_isnoneornil(L, 2) || !lua_isnoneornil(L, 3);
        chargen.setSceneAvatar(std::nullopt, trio ? SceneCast::Trio : SceneCast::Single);
    } else {
        chargen.setSceneAvatar(indexArgument(L, 1), SceneCast::Single);
    }
    if (!chargen.hasScene())
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = QStringLiteral("remortCreation.SetSceneAvatar"),
                           .text = QStringLiteral("nobody was put on the scene: SetScene has not "
                                                  "been called, so there is nothing to stand on")});
    return 0;
}

int chargenRemoveSceneAvatar(lua_State* L) {
    chargenOf(L).removeSceneAvatar();
    return 0;
}

// The figure a scene id names, or null. Every per-character writer goes through
// it, so handing one of them an id from any other library fails the same way.
[[nodiscard]] ChargenWorld::SceneFigure* figureAt(lua_State* L, int at) {
    const std::optional<SceneCharacterRef> ref = objectIdSceneCharacterAt(L, at);
    return ref.has_value() ? chargenOf(L).figure(ref->role) : nullptr;
}

int chargenRotateSceneCharacter(lua_State* L) {
    if (ChargenWorld::SceneFigure* const figure = figureAt(L, 1)) {
        constexpr double kFullTurn = 360.0;
        figure->rotation = std::fmod(figure->rotation + lua_tonumber(L, 2), kFullTurn);
    }
    return 0;
}

int chargenResetSceneCharacterRotation(lua_State* L) {
    if (ChargenWorld::SceneFigure* const figure = figureAt(L, 1))
        figure->rotation = 0.0;
    return 0;
}

int chargenSetSceneCharacterMouseRotation(lua_State* L) {
    if (ChargenWorld::SceneFigure* const figure = figureAt(L, 1))
        figure->mouseRotated = true;
    return 0;
}

int chargenSetSceneCharacterPos(lua_State* L) {
    ChargenWorld::SceneFigure* const figure = figureAt(L, 1);
    if (figure == nullptr || lua_type(L, 2) != LUA_TTABLE)
        return 0;
    for (const auto& [key, field] : std::initializer_list<std::pair<const char*, double*>>{
             {"posX", &figure->posX}, {"posY", &figure->posY}, {"posZ", &figure->posZ}}) {
        lua_getfield(L, 2, key);
        *field = lua_tonumber(L, -1);
        lua_pop(L, 1);
    }
    return 0;
}

int chargenSetSceneCharacterScaleFactor(lua_State* L) {
    if (ChargenWorld::SceneFigure* const figure = figureAt(L, 1))
        // A scale of zero or less is not a figure a scene could draw, so it is
        // refused rather than stored -- an addon reading it back would find its
        // own bad number and blame the emulator.
        if (const double scale = lua_tonumber(L, 2); scale > 0.0)
            figure->scale = scale;
    return 0;
}

int chargenSetSceneCharacterVariation(lua_State* L) {
    ChargenWorld::SceneFigure* const figure = figureAt(L, 1);
    if (figure == nullptr || lua_type(L, 2) != LUA_TTABLE)
        return 0;
    figure->variation.clear();
    lua_pushnil(L);
    while (lua_next(L, 2) != 0) {
        // Only string keys name a variation. lua_tostring on any other key
        // would turn it into a string IN PLACE, and the next lua_next would
        // then fail on a key the table does not have ("invalid key to 'next'").
        if (lua_type(L, -2) == LUA_TSTRING)
            figure->variation[QString::fromUtf8(lua_tostring(L, -2))] = intFromStack(L, -1);
        lua_pop(L, 1);
    }
    return 0;
}

enum class Screen : std::uint8_t { Remort, ChangeRoom };

template <Screen Which>
int chargenSetCameraPath(lua_State* L) {
    auto& scene = chargenOf(L);
    scene.setCameraPath(optLuaText(L, 1), optLuaText(L, 2), lua_tonumber(L, 3));
    // With no renderer an immediate route finishes in the same frame.
    if (scene.hasScene() && !scene.cameraPath().isEmpty() && scene.cameraDelay() == 0.0)
        worldOf(L).fireEvent(Which == Screen::Remort
                                 ? "EVENT_REMORT_CHARACTER_SCENE_CAMERA_READY"
                                 : "EVENT_CHANGE_ROOM_CHARACTER_SCENE_CAMERA_READY");
    return 0;
}

int chargenSetChargenEquipType(lua_State* L) {
    const auto which = static_cast<std::size_t>(indexArgument(L, 1));
    if (which < kChargenEquipTypeNames.size())
        chargenOf(L).setEquipType(static_cast<ChargenEquipType>(which));
    return 0;
}

int chargenShowHelm(lua_State* L) {
    chargenOf(L).setHelmShown(lua_toboolean(L, 1) != 0);
    return 0;
}

template <Screen Which>
int chargenToggleZoom(lua_State* L) {
    auto& scene = chargenOf(L);
    const auto before = scene.zoom();
    scene.toggleZoom();
    if (before != scene.zoom())
        worldOf(L).fireEvent(Which == Screen::Remort ? "EVENT_REMORT_ZOOM_TRIGGER_CHANGED"
                                                     : "EVENT_CHANGE_ROOM_ZOOM_TRIGGER_CHANGED");
    return 0;
}

int chargenIsZoomEnabled(lua_State* L) {
    lua_pushboolean(L, chargenOf(L).zoomEnabled() ? 1 : 0);
    return 1;
}

template <ChargenZoom Where>
int chargenIsZoomAt(lua_State* L) {
    lua_pushboolean(L, chargenOf(L).zoom() == Where ? 1 : 0);
    return 1;
}

// ---- changeRoom: the hairdresser --------------------------------------------
//
// Seventeen of the library's twenty-one calls ARE remortCreation's, on the same
// scene: "Одновременно (в разных аддонах) может быть только одна сцена", and the
// client's two screens drive it through two names. They are registered twice
// below rather than reimplemented. What is genuinely different is the four
// calls that are about the PLAYER's own look rather than about a new character.

// "table or nil" -- the template for the avatar's own race, asked for by SEX
// rather than by the three template indexes remortCreation takes.
int changeRoomGetAvatarTemplate(lua_State* L) {
    const ChargenWorld& chargen = chargenOf(L);
    const QString race = worldOf(L).avatar().raceSysName;
    const FixtureChargenRace* found = nullptr;
    for (int faction = 0; found == nullptr; ++faction) {
        const FixtureChargenRace* const first = chargen.race(faction, 0);
        if (first == nullptr)
            break;
        for (int at = 0; const FixtureChargenRace* one = chargen.race(faction, at); ++at)
            if (one->sysName == race) {
                found = one;
                break;
            }
    }
    if (found == nullptr)
        return 0; // a race the chargen tables do not describe has no template
    lua_newtable(L);
    lua_pushboolean(L, chargen.variationsActual() ? 1 : 0);
    lua_setfield(L, -2, "hasActualVariationInfo");
    lua_pushboolean(L, found->trio ? 1 : 0);
    lua_setfield(L, -2, "isTrio");
    pushVariationTemplate(L, chargen.variationCounts());
    lua_setfield(L, -2, "primaryVariationTemplateInfo");
    if (found->trio)
        for (const char* const key : {"maleVariationTemplateInfo", "femaleVariationTemplateInfo"}) {
            pushVariationTemplate(L, chargen.variationCounts());
            lua_setfield(L, -2, key);
        }
    if (found->pet) {
        lua_newtable(L);
        pushVariationTemplate(L, chargen.variationCounts());
        lua_rawseti(L, -2, 1);
        lua_setfield(L, -2, "pets");
    }
    return 1;
}

// One character's look, as GetPlayerIndexes reports it: the name, the sex and
// the eight variation indexes under `variations`.
void pushAppearance(lua_State* L, const FixtureAppearance& look) {
    lua_newtable(L);
    pushWString(L, look.name);
    lua_setfield(L, -2, "name");
    lua_getglobal(L, nameAt(kSexNames, static_cast<std::size_t>(look.sex) % kSexNames.size()));
    lua_setfield(L, -2, "sexId");
    lua_newtable(L);
    for (const auto& [key, value] : look.variations) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key.toUtf8().constData());
    }
    lua_setfield(L, -2, "variations");
}

int changeRoomGetPlayerIndexes(lua_State* L) {
    const ChargenWorld& chargen = chargenOf(L);
    if (chargen.appearance().empty())
        return 0; // "table or nil - если нет ошибки"
    lua_newtable(L);
    for (const auto& [key, role] :
         std::initializer_list<std::pair<const char*, SceneRole>>{{"primary", SceneRole::Primary},
                                                                  {"secondary", SceneRole::Trio2},
                                                                  {"tertiary", SceneRole::Trio3},
                                                                  {"pet", SceneRole::Pet}}) {
        const FixtureAppearance* const look = chargen.appearanceOf(role);
        if (look == nullptr)
            continue; // "or nil - ... если он есть"
        pushAppearance(L, *look);
        lua_setfield(L, -2, key);
    }
    if (chargen.appearanceOf(SceneRole::Pet) != nullptr) {
        lua_pushinteger(L, chargen.petIndex());
        lua_setfield(L, -2, "petIndex");
    }
    return 1;
}

int changeRoomGetTicketCurrencyId(lua_State* L) {
    const QString& currency = chargenOf(L).costs().ticketCurrency;
    if (currency.isEmpty())
        return 0;
    pushResourceId(
        L, ResourceKind::Currency,
        worldOf(L).resources().intern(ResourceKind::Currency, currency,
                                      ResourceInfo{.name = currency, .sysName = currency}));
    return 1;
}

// The variation table an argument carries, in the keys the card names.
[[nodiscard]] std::map<QString, int> variationTableAt(lua_State* L, int at) {
    std::map<QString, int> variations;
    if (lua_type(L, at) != LUA_TTABLE)
        return variations;
    lua_pushnil(L);
    while (lua_next(L, at) != 0) {
        // String keys only, and tested before lua_tostring for the reason
        // chargenSetSceneCharacterVariation gives.
        if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TNUMBER) {
            auto key = QString::fromUtf8(lua_tostring(L, -2));
            if (key == QStringLiteral("skinTexture"))
                key = QStringLiteral("skin");
            else if (key == QStringLiteral("hairType"))
                key = QStringLiteral("hair");
            else if (key == QStringLiteral("facialType"))
                key = QStringLiteral("facial");
            else if (key == QStringLiteral("morphPresetIndex"))
                key = QStringLiteral("body");
            variations.emplace(key, intFromStack(L, -1));
        }
        lua_pop(L, 1);
    }
    return variations;
}

enum class MakeAvatar : std::uint8_t { Create, Reset };

template <MakeAvatar Which>
int chargenMakeAvatar(lua_State* L) {
    if (!lua_istable(L, 2) || !lua_istable(L, 3))
        return 0;
    const auto name = asText(L, 1);
    const auto picked = templateAt(L, 2);
    auto& world = chargenOf(L);
    const auto* race = world.race(picked.faction, picked.race);
    const auto* klass = world.raceClass(picked.faction, picked.race, picked.klass);
    if (!name || race == nullptr || klass == nullptr || picked.sex < 0 || picked.sex > 1)
        return 0;
    if constexpr (Which == MakeAvatar::Reset) {
        const auto value = lua_tonumber(L, 8);
        if (lua_type(L, 8) != LUA_TNUMBER || std::trunc(value) != value ||
            std::abs(value) > static_cast<lua_Number>(ChargenWorld::kMaxRemortSwitchId))
            return 0;
    }
    const auto reset =
        Which == MakeAvatar::Reset ? std::optional{int64FromStack(L, 8)} : std::nullopt;
    std::map<SceneRole, FixtureAppearance> looks;
    looks.emplace(SceneRole::Primary, FixtureAppearance{.name = *name,
                                                        .sex = picked.sex + 1,
                                                        .variations = variationTableAt(L, 3)});
    for (const auto& [role, at] : std::initializer_list<std::pair<SceneRole, int>>{
             {SceneRole::Trio2, 4}, {SceneRole::Trio3, 5}, {SceneRole::Pet, 7}}) {
        if (!(role == SceneRole::Pet ? race->pet : race->trio))
            continue;
        if (!lua_istable(L, at))
            return 0;
        lua_getfield(L, at, "name");
        const auto companion = asText(L, -1);
        lua_pop(L, 1);
        if (!companion)
            return 0;
        lua_getfield(L, at, "isMale");
        const auto sex = lua_toboolean(L, -1) != 0 ? 1 : 2;
        lua_pop(L, 1);
        looks.emplace(role, FixtureAppearance{.name = *companion,
                                              .sex = sex,
                                              .variations = variationTableAt(L, at)});
    }
    FixtureRemort character{
        .name = *name, .sysClassName = classSystemName(*klass), .sysRaceName = race->sysName};
    if (world.saveRemort(std::move(character), std::move(looks), intFromStack(L, 6), reset))
        worldOf(L).fireEvent("EVENT_REMORTS_CHANGED");
    return 0;
}

// "Попытка применить изменения, выбранные в парикмахерской." A writer, and the
// one call of this library that changes what the world says about the player.
// EVENT_CHANGE_ROOM_STARTED asks to open the salon, not to apply a result.
int changeRoomUse(lua_State* L) {
    WorldHost& world = worldOf(L);
    const int sex = lua_toboolean(L, 1) != 0 ? 1 : 2; // isMale, in the SEX_* order
    for (const auto& [at, role] : std::initializer_list<std::pair<int, SceneRole>>{
             {2, SceneRole::Primary},
             {3, SceneRole::Trio2},
             {4, SceneRole::Trio3},
             {5, SceneRole::Pet}}) {
        if (lua_type(L, at) != LUA_TTABLE)
            continue;
        // Only the primary character's sex is what `isMale` describes; a
        // companion keeps its own, which the card leaves to the scene.
        const std::optional<int> wanted =
            role == SceneRole::Primary ? std::optional<int>(sex) : std::nullopt;
        (void)world.chargen().applyAppearance(role, variationTableAt(L, at), wanted);
    }
    return 0;
}

} // namespace

void installChargenLibraries(LuaVm& vm) {
    // Declared because SetChargenEquipType takes one and this file is what
    // reports the family's numbering.
    for (const auto& [at, name] : std::views::enumerate(kChargenEquipTypeNames))
        vm.declareGlobal(name, [at](lua_State* state) {
            lua_pushinteger(state, static_cast<lua_Integer>(at));
        });

    installLibrary(vm.state(), "remort",
                   {{"CanGetRemortsList", remortCanGetList},
                    {"GetRemortsList", remortGetRemortsList},
                    {"IsAlt", remortIsAlt},
                    {"GetMainName", remortGetMainName},
                    {"SwitchRemort", remortSwitchRemort},
                    {"GetAbilitiesForSharing", remortSharingList},
                    {"GetClassAbilitiesForSharing", remortClassSharingList},
                    {"GetSharedAbilitiesCount", remortGetSharedAbilitiesCount},
                    {"ChooseSharedAbilities", remortChooseSharedAbilities},
                    {"GetRequirements", remortGetRequirements},
                    {"GetCreateRemortRequirements", remortRequirementsByRace},
                    {"GetResetRemortRequirements", remortRequirementsByRace}});

    installLibrary(vm.state(), "soulProgressLib",
                   {{"GetInfo", soulGetInfo},
                    {"GetMaxLevel", soulGetMaxLevel},
                    {"GetRerollPrice", soulGetRerollPrice},
                    {"GetSelectedTalents", soulGetSelectedTalents},
                    {"GetTalentGraph", soulGetTalentGraph},
                    {"GetTipProgressGain", soulGetTipProgressGain},
                    {"SelectSoulTalents", soulSelectSoulTalents},
                    {"RerollSoulTalents", soulRerollSoulTalents}});

    installLibrary(vm.state(), "remortCreation",
                   {{"GetAvatarTemplatesInfo", chargenGetAvatarTemplatesInfo},
                    {"GetAvatarTemplatesRaceClassInfo", chargenGetRaceClassInfo},
                    {"GetAvatarTemplate", chargenGetAvatarTemplate},
                    {"GetVariationsStatus", chargenGetVariationsStatus},
                    {"RequestAllVariations", chargenRequestAllVariations},
                    {"GetSceneAvatarInfo", chargenGetSceneAvatarInfo},
                    {"SetScene", chargenSetScene},
                    {"RemoveScene", chargenRemoveScene},
                    {"SetSceneAvatar", chargenSetSceneAvatar<SceneAvatar::ByIndex>},
                    {"SetSceneAvatarByTemplate", chargenSetSceneAvatar<SceneAvatar::ByTemplate>},
                    {"RemoveSceneAvatar", chargenRemoveSceneAvatar},
                    {"RotateSceneCharacter", chargenRotateSceneCharacter},
                    {"ResetSceneCharacterRotation", chargenResetSceneCharacterRotation},
                    {"SetSceneCharacterMouseRotation", chargenSetSceneCharacterMouseRotation},
                    {"SetSceneCharacterPos", chargenSetSceneCharacterPos},
                    {"SetSceneCharacterScaleFactor", chargenSetSceneCharacterScaleFactor},
                    {"SetSceneCharacterVariation", chargenSetSceneCharacterVariation},
                    {"SetCameraPath", chargenSetCameraPath<Screen::Remort>},
                    {"SetChargenEquipType", chargenSetChargenEquipType},
                    {"ChargenShowHelm", chargenShowHelm},
                    {"ToggleZoom", chargenToggleZoom<Screen::Remort>},
                    {"IsZoomEnabled", chargenIsZoomEnabled},
                    {"IsZoomOnFace", chargenIsZoomAt<ChargenZoom::Face>},
                    {"IsZoomOnFar", chargenIsZoomAt<ChargenZoom::Far>},
                    {"CreateAvatar", chargenMakeAvatar<MakeAvatar::Create>},
                    {"ResetAvatar", chargenMakeAvatar<MakeAvatar::Reset>}});

    // The hairdresser. Seventeen of these are the SAME functions on the SAME
    // scene -- the client's two screens drive one scene through two library
    // names, and reimplementing them here would be a second scene that could
    // disagree with the first about where a character is standing.
    installLibrary(vm.state(), "changeRoom",
                   {{"GetSceneAvatarInfo", chargenGetSceneAvatarInfo},
                    {"SetScene", chargenSetScene},
                    {"RemoveScene", chargenRemoveScene},
                    {"SetSceneAvatarByTemplate", chargenSetSceneAvatar<SceneAvatar::ByTemplate>},
                    {"RotateSceneCharacter", chargenRotateSceneCharacter},
                    {"ResetSceneCharacterRotation", chargenResetSceneCharacterRotation},
                    {"SetSceneCharacterMouseRotation", chargenSetSceneCharacterMouseRotation},
                    {"SetSceneCharacterPos", chargenSetSceneCharacterPos},
                    {"SetSceneCharacterScaleFactor", chargenSetSceneCharacterScaleFactor},
                    {"SetSceneCharacterVariation", chargenSetSceneCharacterVariation},
                    {"SetCameraPath", chargenSetCameraPath<Screen::ChangeRoom>},
                    {"SetChargenEquipType", chargenSetChargenEquipType},
                    {"ChargenShowHelm", chargenShowHelm},
                    {"ToggleZoom", chargenToggleZoom<Screen::ChangeRoom>},
                    {"IsZoomEnabled", chargenIsZoomEnabled},
                    {"IsZoomOnFace", chargenIsZoomAt<ChargenZoom::Face>},
                    {"IsZoomOnFar", chargenIsZoomAt<ChargenZoom::Far>},
                    // And the four that are about the PLAYER rather than about a
                    // character being built.
                    {"GetAvatarTemplate", changeRoomGetAvatarTemplate},
                    {"GetPlayerIndexes", changeRoomGetPlayerIndexes},
                    {"GetTicketCurrencyId", changeRoomGetTicketCurrencyId},
                    {"Use", changeRoomUse}});
}

} // namespace aoui::emu
