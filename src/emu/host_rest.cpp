#include "emu/host_rest.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <QCryptographicHash>
#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/valued_text.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_map.h"
#include "emu/world_roster.h"
#include "emu/world_sheet.h"
#include "emu/world_social.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// ---- buffs, which the roster already holds ----------------------------------

[[nodiscard]] const WorldRoster::UnitSlot* slotArgument(lua_State* L, int at) {
    const std::optional<SlotId> id = objectIdUnitAt(L, at);
    return id.has_value() ? worldOf(L).roster().find(*id) : nullptr;
}

int objectGetBuffCount(lua_State* L) {
    const WorldRoster::UnitSlot* const slot = slotArgument(L, 1);
    lua_pushinteger(L, slot == nullptr ? 0 : static_cast<lua_Integer>(slot->buffs.size()));
    return 1;
}

// The buff handle carries both the creature and the buff, so the sysName is a
// lookup rather than a search.
[[nodiscard]] const FixtureBuff* buffArgument(lua_State* L, int at) {
    const std::optional<ObjectSubject> subject = objectSubjectAt(L, at);
    if (!subject.has_value())
        return nullptr;
    const auto* const ref = std::get_if<BuffRef>(&*subject);
    if (ref == nullptr)
        return nullptr;
    const WorldRoster::UnitSlot* const slot = worldOf(L).roster().find(ref->unit);
    return slot == nullptr ? nullptr : slot->buff(ref->buff);
}

int objectGetBuffSysName(lua_State* L) {
    if (const auto* resource = resourceIdAt(L, 1, ResourceKind::Buff)) {
        pushLuaText(L, resource->sysName);
        return 1;
    }
    const FixtureBuff* const buff = buffArgument(L, 1);
    if (buff == nullptr)
        return 0;
    pushLuaText(L, buff->sysName);
    return 1;
}

// "объект первого бафа с таким системным именем" -- the first match, which is
// what an addon watching for one aura by name asks for.
int objectGetBuffBySysName(lua_State* L) {
    const WorldRoster::UnitSlot* const slot = slotArgument(L, 1);
    const char* const wanted = luaL_optstring(L, 2, nullptr);
    if (slot == nullptr || wanted == nullptr)
        return 0;
    const QString name = QString::fromUtf8(wanted);
    for (const WorldRoster::BuffSlot& buff : slot->buffs)
        if (buff.buff.sysName == name) {
            pushObjectId(L, slot->id, buff.id);
            return 1;
        }
    return 0;
}

// Every instance of one aura, because stacking auras are separate buffs in the
// client and an addon counting them has to see each.
int objectGetBuffInstances(lua_State* L) {
    const WorldRoster::UnitSlot* const slot = slotArgument(L, 1);
    // A numeric priority and a string sysName are distinct keys. Reading
    // both with luaL_optstring would silently convert the priority to text.
    const auto* resource = resourceIdAt(L, 2, ResourceKind::Buff);
    const bool priority = lua_type(L, 2) == LUA_TNUMBER;
    const auto name = resource != nullptr ? std::optional{resource->sysName}
                      : !priority         ? luaTextAt(L, 2)
                                          : std::nullopt;
    lua_newtable(L);
    if (slot == nullptr || (!priority && !name))
        return 1;
    int at = 0;
    for (const WorldRoster::BuffSlot& buff : slot->buffs) {
        if (priority) {
            lua_getglobal(L, buffPriorityConstant(buff.buff).toUtf8().constData());
            const bool match = lua_rawequal(L, 2, -1) != 0;
            lua_pop(L, 1);
            if (!match)
                continue;
        } else if (buff.buff.sysName != *name) {
            continue;
        }
        pushObjectId(L, slot->id, buff.id);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// What a creature IS. Each reads the roster's own role rather than a flag a
// fixture would have to keep consistent with it.
int objectIsMob(lua_State* L) {
    const WorldRoster::UnitSlot* const slot = slotArgument(L, 1);
    lua_pushboolean(L, slot != nullptr && !slot->unit.player && !slot->unit.pet ? 1 : 0);
    return 1;
}

int objectIsUnit2(lua_State* L) {
    lua_pushboolean(L, slotArgument(L, 1) != nullptr ? 1 : 0);
    return 1;
}

// "true, если можно атаковать" -- anything hostile and alive.
int objectCanAttack(lua_State* L) {
    const WorldRoster::UnitSlot* const slot = slotArgument(L, 1);
    lua_pushboolean(L, slot != nullptr && !slot->unit.dead && slot->unit.aggressive ? 1 : 0);
    return 1;
}

// ---- the bag, asked about by resource ---------------------------------------

// "идентификатор первого предмета с таким ресурсом" -- how an addon finds its
// stack of potions without walking the bag itself.
enum class Matches : std::uint8_t { First, All };

[[nodiscard]] std::optional<ItemContainer> containerArgument(lua_State* L, int at) {
    return enumAt(luaL_checknumber(L, at), ItemContainer::GuildStorage);
}

[[nodiscard]] const QString* itemResourceKeyAt(lua_State* L, int at) {
    if (const auto id = objectIdItemAt(L, at)) {
        const FixtureItem* const item = worldOf(L).items().find(*id);
        return item == nullptr ? nullptr : &item->resourceId;
    }
    const ResourceInfo* const resource = resourceIdAt(L, at, ResourceKind::Item);
    return resource == nullptr ? nullptr : &resource->key;
}

enum class MatchKind : std::uint8_t { Resource, Similar };

struct ItemQuery {
    const QString* key = nullptr;
    const FixtureItem* sample = nullptr;

    [[nodiscard]] bool operator()(const FixtureItem& held) const {
        return key != nullptr && held.resourceId == *key &&
               (sample == nullptr ||
                (held.level == sample->level && held.quality == sample->quality &&
                 held.cursed == sample->cursed && held.bound == sample->bound));
    }
};

[[nodiscard]] ItemQuery queryAt(lua_State* L, int at, MatchKind kind) {
    if (kind == MatchKind::Resource)
        return {.key = itemResourceKeyAt(L, at)};
    const auto id = objectIdItemAt(L, at);
    const auto* sample = id ? worldOf(L).items().find(*id) : nullptr;
    return {.key = sample == nullptr ? nullptr : &sample->resourceId, .sample = sample};
}

// Lookups take the container FIRST. Stack counts below take it LAST.
template <Matches Wanted, MatchKind Kind>
int containerFindByResource(lua_State* L) {
    const auto container = containerArgument(L, 1);
    const ItemQuery matches = queryAt(L, 2, Kind);
    if (!container || !worldOf(L).containerOpen(*container) || matches.key == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const auto& items = worldOf(L).items();
    int count = 0;
    const auto visit = [&](ItemId id) {
        const auto* held = items.find(id);
        if (held == nullptr || !matches(*held))
            return false;
        if constexpr (Wanted == Matches::All)
            if (count == 0)
                lua_newtable(L);
        pushObjectId(L, ObjectSubject{ItemRef{.item = id}});
        ++count;
        if constexpr (Wanted == Matches::All)
            lua_rawseti(L, -2, count);
        return Wanted == Matches::First;
    };
    const int size = items.sizeOf(*container);
    if (*container <= ItemContainer::EquipmentRitual3) {
        for (int slot = 0; slot < size; ++slot)
            if (const auto id = items.at(*container, slot); id && visit(*id))
                break;
    } else {
        for (const auto& [slot, id] : items.contentsOf(*container))
            if (slot >= 0 && slot < size && visit(id))
                break;
    }
    if (count == 0)
        lua_pushnil(L);
    return 1;
}

template <MatchKind Kind>
int containerStackCount(lua_State* L) {
    const auto container = containerArgument(L, 2);
    const ItemQuery matches = queryAt(L, 1, Kind);
    const int count = container && worldOf(L).containerOpen(*container)
                          ? worldOf(L).items().countMatching(*container, matches)
                          : 0;
    lua_pushinteger(L, count);
    return 1;
}

int containerGetItemSlot(lua_State* L) {
    const auto id = objectIdItemAt(L, 1);
    const auto where = id ? worldOf(L).items().placementOf(*id) : std::nullopt;
    if (!where || !worldOf(L).containerOpen(where->container) ||
        (!lua_isnoneornil(L, 2) && indexArgument(L, 2) != std::to_underlying(where->container))) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, std::to_underlying(where->container));
    lua_pushinteger(L, where->dress ? std::to_underlying(*where->dress) : where->slot.value_or(-1));
    return 2;
}

// ---- marriage ---------------------------------------------------------------
// The friend list already knows who the spouse is, so this reads it rather than
// keeping a second answer that could disagree.

// The entry itself and not its place in the list: every caller wants the name
// on it, and an index would have to be walked back into the list at each of
// them. The list outlives the call -- social() hands back a reference to the
// world's own storage.
[[nodiscard]] const FixtureSocialEntry* spouseEntry(lua_State* L) {
    for (const FixtureSocialEntry& one : worldOf(L).social().list(SocialList::Friends))
        if (one.spouse)
            return &one;
    return nullptr;
}

// Only a unique player can be a spouse. NPCs may share a player's name.
[[nodiscard]] const WorldRoster::UnitSlot* familyMember(lua_State* L, const QString& name) {
    if (name.isEmpty())
        return nullptr;
    const WorldRoster::UnitSlot* match = nullptr;
    for (const auto* slot : worldOf(L).roster().live()) {
        if (!slot->unit.player || slot->unit.name != name)
            continue;
        if (match)
            return nullptr;
        match = slot;
    }
    return match;
}

// A fixture knows the avatar's relationship in both directions. Other
// players in the roster need not share the avatar's family.
[[nodiscard]] std::optional<QString> spouseNameOf(lua_State* L) {
    const auto id = objectIdUnitAt(L, 1);
    const auto* spouse = spouseEntry(L);
    if (!id || !spouse)
        return std::nullopt;
    const auto& world = worldOf(L);
    if (*id == world.roster().avatarId())
        return spouse->name;
    const auto* partner = familyMember(L, spouse->name);
    if (partner && partner->id == *id)
        return world.avatar().name;
    return std::nullopt;
}

int familyIsExistHere(lua_State* L) {
    lua_pushboolean(L, spouseNameOf(L).has_value() ? 1 : 0);
    return 1;
}

int familyGetSpouseName(lua_State* L) {
    const auto name = spouseNameOf(L);
    if (!name)
        return 0;
    pushWString(L, *name);
    return 1;
}

int familyGetSpouseId(lua_State* L) {
    const auto name = spouseNameOf(L);
    const auto* partner = name ? familyMember(L, *name) : nullptr;
    if (!partner)
        return 0;
    pushObjectId(L, partner->id);
    return 1;
}

// "если данное заклинание действительно семейное, то таблица" -- so an ordinary
// spell answers nothing, and that is the branch every caller of this checks.
int familyGetSpellInfo(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::Spell);
    if (asked == nullptr)
        return 0;
    for (const FixtureSpell& spell : worldOf(L).settings().spells) {
        if (spell.sysName != asked->sysName || !spell.familyProgress.has_value())
            continue;
        const FixtureFamilySpell& progress = *spell.familyProgress;
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, lua_Number>>{
                 {"experience", static_cast<lua_Number>(progress.experience)},
                 {"level", static_cast<lua_Number>(progress.level)},
                 {"levelExperience", static_cast<lua_Number>(progress.levelExperience)},
                 {"nextLevelExperience",
                  static_cast<lua_Number>(progress.nextLevelExperience)}}) {
            lua_pushnumber(L, value);
            lua_setfield(L, -2, key);
        }
        return 1;
    }
    return 0;
}

int familyIsSpouse(lua_State* L) {
    auto name = asText(L, 1);
    if (const auto id = objectIdUnitAt(L, 1)) {
        const auto* player = worldOf(L).roster().find(*id);
        if (player && player->unit.player)
            name = player->unit.name;
    }
    const FixtureSocialEntry* const spouse = spouseEntry(L);
    if (spouse == nullptr || !name.has_value()) {
        lua_pushboolean(L, 0);
        return 1;
    }
    lua_pushboolean(L, spouse->name == *name ? 1 : 0);
    return 1;
}


// ---- the client's own odds and ends -----------------------------------------

// "Значения задаются командой script_var" -- a config FILE, so a value arrives
// as text and is typed by what it looks like: "поддерживаются типы boolean,
// number, string", in that order of specificity.
int commonGetScriptCfgVar(lua_State* L) {
    const QString name = checkLuaText(L, 1);
    for (const auto& [key, value] : worldOf(L).settings().scriptCfgVars) {
        if (key != name)
            continue;
        if (value == QLatin1StringView("true") || value == QLatin1StringView("false")) {
            lua_pushboolean(L, value == QLatin1StringView("true") ? 1 : 0);
            return 1;
        }
        bool numeric = false;
        const double number = value.toDouble(&numeric);
        if (numeric)
            lua_pushnumber(L, number);
        else
            pushLuaText(L, value);
        return 1;
    }
    lua_pushnil(L); // "nil, если переменная не определена"
    return 1;
}

void pushGoalId(lua_State* L, const FixtureGoal& goal) {
    const ResourceInfo* const info = worldOf(L).resources().find(ResourceKind::Goal, goal.sysName);
    if (info != nullptr)
        pushResourceId(L, ResourceKind::Goal, *info);
    else
        lua_pushnil(L);
}

void pushGoal(lua_State* L, const FixtureGoal& goal, GoalLevel level) {
    const WorldHost& world = worldOf(L);
    lua_newtable(L);
    pushGoalId(L, goal);
    lua_setfield(L, -2, "goalId");
    // "1 - активна, 2 - выполнена" -- the numbers are the client's, not ours.
    constexpr lua_Integer kActive = 1;
    constexpr lua_Integer kDone = 2;
    lua_pushinteger(L, goal.done ? kDone : kActive);
    lua_setfield(L, -2, "state");
    // "локатор для автобега ... или nil если нет" -- and a goal with no map is
    // one nothing can run to.
    if (const std::optional<std::size_t> map = world.maps().mapNamed(goal.zonesMap);
        map.has_value()) {
        lua_newtable(L);
        pushObjectId(L, ObjectSubject{MapEntryRef{.kind = MapList::ZonesMap, .entry = *map}});
        lua_setfield(L, -2, "zoneId");
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
                 {"posX", goal.posX}, {"posY", goal.posY}, {"posZ", goal.posZ}}) {
            lua_pushnumber(L, value);
            lua_setfield(L, -2, key);
        }
        lua_setfield(L, -2, "position");
        lua_setfield(L, -2, "locator");
    }
    if (level == GoalLevel::Stage || goal.stages.empty())
        return;
    lua_newtable(L);
    int at = 0;
    for (const FixtureGoal& stage : goal.stages) {
        pushGoal(L, stage, GoalLevel::Stage);
        lua_rawseti(L, -2, at++); // "список, начинающийся с 0"
    }
    lua_setfield(L, -2, "stages");
}

int commonGetAllodsGoals(lua_State* L) {
    lua_newtable(L);
    int at = 0;
    for (const FixtureGoal& goal : worldOf(L).settings().allodsGoals) {
        pushGoal(L, goal, GoalLevel::Goal);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// Unlike the in-game list of records, the loading screen takes resource ids.
int commonGetAllodsGoalsOnLoadingScreen(lua_State* L) {
    lua_newtable(L);
    int at = 0;
    for (const FixtureGoal& goal : worldOf(L).settings().allodsGoals) {
        if (!goal.showOnLoadingScreen.value_or(!goal.done))
            continue;
        pushGoalId(L, goal);
        lua_rawseti(L, -2, ++at);
    }
    return at == 0 ? 0 : 1;
}

int commonGetCredits(lua_State* L) {
    lua_newtable(L);
    int office = 1; // "индексированный с 1"
    for (const FixtureCreditsOffice& one : worldOf(L).settings().credits) {
        lua_newtable(L);
        if (!one.info.isEmpty()) {
            pushWString(L, one.info);
            lua_setfield(L, -2, "officeInfo");
        }
        lua_newtable(L);
        int group = 1;
        for (const FixtureCreditsGroup& team : one.groups) {
            lua_newtable(L);
            pushWString(L, team.header);
            lua_setfield(L, -2, "groupHeader");
            if (!team.subHeader.isEmpty()) {
                pushWString(L, team.subHeader);
                lua_setfield(L, -2, "groupSubHeader");
            }
            lua_newtable(L);
            int member = 1;
            for (const FixtureCreditsItem& person : team.items) {
                lua_newtable(L);
                pushWString(L, person.name);
                lua_setfield(L, -2, "name");
                if (!person.type.isEmpty()) {
                    pushWString(L, person.type);
                    lua_setfield(L, -2, "type");
                }
                if (!person.special.isEmpty()) {
                    pushLuaText(L, person.special);
                    lua_setfield(L, -2, "special");
                }
                lua_rawseti(L, -2, member++);
            }
            lua_setfield(L, -2, "items");
            lua_rawseti(L, -2, group++);
        }
        lua_setfield(L, -2, "groups");
        lua_rawseti(L, -2, office++);
    }
    return 1;
}


// "Базовая информация о бонусе комплектной экипировки" -- the SAME four fields
// itemLib.GetSetBonusRoot lists, out of the same catalogue.
//
// NB nothing in the documented API hands a SetBonusId out: this call is the
// only place the type appears at all. So the answer is right for the id it is
// documented to take, and a run has no way to produce one -- which is a gap in
// the DOCS rather than in the world.
int commonGetSetBonusInfo(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::SetBonus);
    if (asked == nullptr)
        return 0;
    for (const FixtureSetBonus& bonus : worldOf(L).settings().setBonuses) {
        if (bonus.sysName != asked->sysName)
            continue;
        lua_newtable(L);
        pushWString(L, bonus.name);
        lua_setfield(L, -2, "name");
        pushPlainValuedText(L, bonus.description);
        lua_setfield(L, -2, "description");
        pushWString(L, bonus.loreDescription);
        lua_setfield(L, -2, "loreDescription");
        if (!bonus.sourceGlossary.isEmpty()) {
            pushResourceId(L, ResourceKind::Glossary,
                           worldOf(L).resources().intern(
                               ResourceKind::Glossary, bonus.sourceGlossary,
                               ResourceInfo{.name = bonus.sourceGlossary,
                                            .sysName = bonus.sourceGlossary}));
            lua_setfield(L, -2, "sourceDescription");
        }
        return 1;
    }
    return 0;
}

// The special stat as the CATALOGUE knows it, which is a different question
// from avatar.GetSpecialStats: that one is what this character has, this one is
// what the stat IS. The id a caller holds comes from the first.
int commonGetSpecialStatInfo(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::SpecialStat);
    if (asked == nullptr)
        return 0;
    for (const FixtureStat& stat : worldOf(L).sheet().sheet().special) {
        if (stat.sysName != asked->sysName)
            continue;
        lua_newtable(L);
        pushWString(L, stat.name);
        lua_setfield(L, -2, "name");
        pushWString(L, stat.tooltipName);
        lua_setfield(L, -2, "tooltipName");
        pushWString(L, stat.description);
        lua_setfield(L, -2, "shortDescription");
        if (!stat.type.isEmpty()) {
            lua_getglobal(L, stat.type.toUtf8().constData());
            lua_setfield(L, -2, "type");
        }
        return 1;
    }
    return 0;
}

// "Постоянный уникальный СТРОКОВЫЙ идентификатор ... 32 символа в верхнем
// регистре."
//
// Derived from what the resource IS -- its kind and its lookup key -- rather
// than from where it happens to sit, because "постоянный" is the whole point:
// the same resource has to give the same string in every run, and a pointer or
// an index would not.
int userModsGetResourcePersistentId(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1);
    if (resource == nullptr || lua_getmetatable(L, 1) == 0) {
        lua_pushnil(L);
        return 1;
    }
    // The table interns resources by (type, key). The same system name can
    // describe different resources, including items from different templates.
    lua_getfield(L, -1, "apitype");
    const QByteArray type = lua_tostring(L, -1);
    lua_pop(L, 2);
    const auto& key = resource->key.isEmpty() ? resource->sysName : resource->key;
    const QByteArray digest =
        QCryptographicHash::hash(type + ':' + key.toUtf8(), QCryptographicHash::Md5);
    lua_pushstring(L, digest.toHex().toUpper().constData());
    return 1;
}


// ---- moving something from one container to another --------------------------

// Where a move would put it: the container, and the slot inside it.
//
// "Если указан nil, то слот подберётся автоматически" -- so an absent slot is
// not a missing argument, it is the caller asking the client to find room. Both
// forms end here.
struct MoveTarget {
    std::optional<ItemContainer> container;
    std::optional<int> slot;
};

[[nodiscard]] MoveTarget targetAt(lua_State* L, int containerIndex, int slotIndex) {
    MoveTarget target{.container = containerArgument(L, containerIndex), .slot = std::nullopt};
    if (!lua_isnoneornil(L, slotIndex))
        target.slot = indexArgument(L, slotIndex);
    return target;
}

// Whether the move is one the client would let through, and -- the second
// answer -- whether it would restart the item's clock.
//
// The two are one function because the pair is one question: the card returns
// them together, and a caller greys a slot out on the first while warning about
// the second.
struct MoveVerdict {
    bool allowed = false;
    bool lifetimeChanges = false;
    const char* invalidArgument = nullptr;
    // Where it would land, once "auto" has been resolved. Only meaningful when
    // `allowed`, which is why the move itself reads it rather than recomputing.
    int slot = 0;
};

enum class MoveForm : std::uint8_t { ById, BySlot };

[[nodiscard]] MoveVerdict checkMove(const WorldHost& world, std::optional<ItemId> item,
                                    const MoveTarget& target, std::optional<int> count,
                                    MoveForm form) {
    const ItemWorld& items = world.items();
    if (!target.container)
        return {.invalidArgument = "invalid destination container"};
    if (!world.containerOpen(*target.container))
        return {};
    const int size = items.sizeOf(*target.container);
    if (target.slot && (*target.slot < 0 || (size > 0 && *target.slot >= size)))
        return {.invalidArgument = "invalid destination slot"};
    const auto from = item ? items.placementOf(*item) : std::nullopt;
    if (!from && form == MoveForm::ById)
        return {.invalidArgument = "item is not in a player container"};
    if (*target.container <= ItemContainer::EquipmentRitual3 ||
        (from && (from->dress || !world.containerOpen(from->container))))
        return {};
    const FixtureItem* const held = item.has_value() ? items.find(*item) : nullptr;
    if (!from || held == nullptr || !held->enabled || held->locked)
        return {};
    if (size <= 0)
        return {}; // a container the world does not hold has no room in it
    // "количество перемещаемых предметов. Если указан nil, то не проверяется."
    if (count && (*count < 1 || *count > held->count))
        return {};
    int slot = target.slot.value_or(-1);
    if (slot < 0) {
        // Find room, which is what a nil slot asks for.
        const std::map<int, ItemId>& contents = items.contentsOf(*target.container);
        for (int at = 0; at < size; ++at)
            if (!contents.contains(at)) {
                slot = at;
                break;
            }
        if (slot < 0)
            return {}; // a full container is a real state, not a reason to grow
    } else if (const auto occupied = items.at(*target.container, slot)) {
        const auto* other = items.find(*occupied);
        // A missing count requests the entire source stack. Check the same
        // quantity that transferStack will commit, including for bank slots.
        if (!other || occupied == item || !stackable(*other, *held, other->count) ||
            count.value_or(held->count) > other->stackLimit - other->count)
            return {};
    }
    // "изменится время жизни предмета" -- a temporary item's clock stops in the
    // bank and starts again when it comes out, and nothing else moves it.
    const bool bank = *target.container == ItemContainer::Deposite;
    const bool wasInBank = from->container == ItemContainer::Deposite;
    return {.allowed = true,
            .lifetimeChanges = held->temporaryDurationMs > 0 && bank != wasInBank,
            .slot = slot};
}

// The item a MoveSlotItem call names: the pair (container, slot) rather than an
// id, which is the whole difference between the two spellings.
[[nodiscard]] std::optional<ItemId> itemInSlot(lua_State* L, int containerIndex, int slotIndex) {
    const std::optional<ItemContainer> container = containerArgument(L, containerIndex);
    const int slot = indexArgument(L, slotIndex);
    const auto& world = worldOf(L);
    if (container && !world.containerOpen(*container))
        return std::nullopt;
    const auto& items = world.items();
    if (!container || slot < 0 || slot >= items.sizeOf(*container)) {
        // luaL_error transfers control to the invoking Lua frame.
        static_cast<void>(luaL_error(L, "containerLib: invalid source slot"));
        return std::nullopt;
    }
    return items.at(*container, slot);
}

template <MoveForm Form>
int containerCheckMove(lua_State* L) {
    const std::optional<ItemId> item =
        Form == MoveForm::ById ? objectIdItemAt(L, 1) : itemInSlot(L, 1, 2);
    const MoveTarget target =
        Form == MoveForm::ById ? targetAt(L, 2, 3) : targetAt(L, 3, 4);
    const int countIndex = Form == MoveForm::ById ? 4 : 5;
    const auto count = lua_isnoneornil(L, countIndex) ? std::nullopt
                                                    : std::optional{indexArgument(L, countIndex)};
    const MoveVerdict verdict = checkMove(worldOf(L), item, target, count, Form);
    if (verdict.invalidArgument != nullptr)
        return luaL_error(L, "containerLib: %s", verdict.invalidArgument);
    lua_pushboolean(L, verdict.allowed ? 1 : 0);
    lua_pushboolean(L, verdict.lifetimeChanges ? 1 : 0);
    return 2;
}

void transferStack(WorldHost& world, ItemId item, ItemContainer to, int slot,
                   std::optional<int> count) {
    auto& items = world.items();
    const auto from = items.placementOf(item);
    auto* held = items.find(item);
    if (!from || held == nullptr)
        return;
    if (!from->slot)
        return;
    const auto name = held->sysName;
    ItemId moved = item;
    const auto combined = items.at(to, slot);
    bool removed = false;
    if (combined) {
        auto* stack = items.find(*combined);
        const auto amount = count.value_or(held->count);
        stack->count += amount;
        held->count -= amount;
        moved = *combined;
        if (held->count == 0) {
            items.detach(item);
            removed = true;
        }
    } else if (count && *count < held->count) {
        FixtureItem part = *held;
        part.count = *count;
        held->count -= *count;
        moved = items.addLoose(std::move(part));
    } else {
        items.detach(moved);
        removed = true;
    }
    if (!combined)
        items.place(to, slot, moved);
    // Snapshot IDs and names before invoking any callback. Handlers can
    // re-enter the world and invalidate pointers into its item catalogue.
    const bool crossed = from->container != to;
    const auto slotPayload = [&](ItemContainer container, int position, ItemId id) {
        EventPayload payload;
        payload.set("ownerId", ObjectRef{.unit = world.roster().avatarId()})
            .set("slotType", std::to_underlying(container))
            .set("slot", std::int64_t{position})
            .set("itemId", ItemObjectRef{.item = id});
        return payload;
    };
    auto source = slotPayload(from->container, *from->slot, item);
    if (removed) {
        source.set("sysName", Ascii{.text = name})
            .set("isRemovedItem", crossed || combined.has_value());
        world.fireEvent("EVENT_CONTAINER_ITEM_REMOVED", source);
    } else {
        world.fireEvent("EVENT_CONTAINER_ITEM_CHANGED", source);
    }
    auto destination = slotPayload(to, slot, moved);
    if (combined) {
        world.fireEvent("EVENT_CONTAINER_ITEM_CHANGED", destination);
    } else {
        destination.set("sysName", Ascii{.text = name}).set("isNewItem", crossed || moved != item);
        world.fireEvent("EVENT_CONTAINER_ITEM_ADDED", destination);
    }
    world.fireEvent("EVENT_CONTAINER_CHANGED",
                    EventPayload{}.set("slotType", std::to_underlying(from->container)));
    if (crossed)
        world.fireEvent("EVENT_CONTAINER_CHANGED",
                        EventPayload{}.set("slotType", std::to_underlying(to)));
    if (from->container == ItemContainer::Inventory || to == ItemContainer::Inventory)
        world.announceItems("EVENT_INVENTORY_CHANGED");
    if (from->container == ItemContainer::Deposite || to == ItemContainer::Deposite)
        world.announceItems("EVENT_DEPOSITE_BOX_CHANGED");
}

template <MoveForm Form>
int containerMove(lua_State* L) {
    const std::optional<ItemId> item =
        Form == MoveForm::ById ? objectIdItemAt(L, 1) : itemInSlot(L, 1, 2);
    const MoveTarget target =
        Form == MoveForm::ById ? targetAt(L, 2, 3) : targetAt(L, 3, 4);
    const int countIndex = Form == MoveForm::ById ? 4 : 5;
    const auto count = lua_isnoneornil(L, countIndex) ? std::nullopt
                                                    : std::optional{indexArgument(L, countIndex)};
    const MoveVerdict verdict = checkMove(worldOf(L), item, target, count, Form);
    if (verdict.invalidArgument != nullptr)
        return luaL_error(L, "containerLib: %s", verdict.invalidArgument);
    if (!verdict.allowed)
        return luaL_error(L, "%s: cannot move item",
                          Form == MoveForm::ById ? "containerLib.MoveItem"
                                                 : "containerLib.MoveSlotItem");
    transferStack(worldOf(L), *item, *target.container, verdict.slot, count);
    return 0;
}

int containerIsInteracting(lua_State* L) {
    const auto container = containerArgument(L, 1);
    lua_pushboolean(L, container && worldOf(L).containerInteracting(*container) ? 1 : 0);
    return 1;
}

int containerIsItemEnabled(lua_State* L) {
    const std::optional<ItemId> item = objectIdItemAt(L, 1);
    const auto* entry = item ? worldOf(L).items().find(*item) : nullptr;
    lua_pushboolean(
        L, entry != nullptr && (entry->enabled || !worldOf(L).items().placementOf(*item)) ? 1 : 0);
    return 1;
}

int containerIsItemSlotEnabled(lua_State* L) {
    const std::optional<ItemContainer> container = containerArgument(L, 1);
    const int slot = indexArgument(L, 2);
    const auto& world = worldOf(L);
    if (container && !world.containerOpen(*container)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const auto& items = world.items();
    if (!container || slot < 0 || slot >= items.sizeOf(*container))
        return luaL_error(L, "containerLib.IsItemSlotEnabled: invalid container slot");
    const auto id = items.at(*container, slot);
    const auto* item = id ? items.find(*id) : nullptr;
    lua_pushboolean(L, item == nullptr || item->enabled ? 1 : 0);
    return 1;
}

} // namespace

bool WorldHost::moveContainerSlot(ItemContainer from, int source, ItemContainer to, int destination,
                                  std::optional<int> count) {
    if (!containerOpen(from) || !containerOpen(to))
        return false;
    const auto item = items().at(from, source);
    if (!item)
        return false;
    const auto verdict = checkMove(*this, item, MoveTarget{.container = to, .slot = destination},
                                   count, MoveForm::BySlot);
    if (!verdict.allowed)
        return false;
    transferStack(*this, *item, to, verdict.slot, count);
    return true;
}

void installRemainingLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    // The client's own odds and ends, over the world rather than over nothing:
    // host_common.cpp installs the family before the world exists, so these
    // nine sat there as documented emptiness until there was something to
    // answer them from.
    installLibrary(L, "common",
                   {{"GetScriptCfgVar", commonGetScriptCfgVar},
                    {"GetAllodsGoals", commonGetAllodsGoals},
                    {"GetAllodsGoalsOnLoadingScreen", commonGetAllodsGoalsOnLoadingScreen},
                    {"GetCredits", commonGetCredits},
                    {"GetSetBonusInfo", commonGetSetBonusInfo},
                    {"GetSpecialStatInfo", commonGetSpecialStatInfo}});
    installLibrary(L, "userMods",
                   {{"GetResourcePersistentId", userModsGetResourcePersistentId}});

    installLibrary(L, "object",
                   {{"GetBuffCount", objectGetBuffCount},
                    {"GetBuffSysName", objectGetBuffSysName},
                    {"GetBuffBySysName", objectGetBuffBySysName},
                    {"GetBuffInstances", objectGetBuffInstances},
                    {"IsMob", objectIsMob},
                    {"IsUsable", objectIsUnit2},
                    {"CanAttack", objectCanAttack}});

    // unit.* is answered by host_world.cpp (the questions a frame asks every
    // tick) and host_creature.cpp (the ones a panel asks once). Only IsEnemy is
    // left here, beside the object.* answer it shares its rule with.
    installLibrary(L, "unit", {{"IsEnemy", objectCanAttack}});

    installLibrary(
        L, "containerLib",
        {{"GetFirstResourceItemId", containerFindByResource<Matches::First, MatchKind::Resource>},
         {"GetFirstSimilarItemId", containerFindByResource<Matches::First, MatchKind::Similar>},
         {"GetAllResourceItemIds", containerFindByResource<Matches::All, MatchKind::Resource>},
         {"GetAllSimilarItemIds", containerFindByResource<Matches::All, MatchKind::Similar>},
         {"GetResourceItemStackCount", containerStackCount<MatchKind::Resource>},
         {"GetSimilarItemStackCount", containerStackCount<MatchKind::Similar>},
         {"GetItemSlot", containerGetItemSlot},
         // Moving between containers. The check and the move refuse
         // the same things, because the move IS the check plus the
         // two lines that carry it out.
         {"CheckMoveItem", containerCheckMove<MoveForm::ById>},
         {"CheckMoveSlotItem", containerCheckMove<MoveForm::BySlot>},
         {"MoveItem", containerMove<MoveForm::ById>},
         {"MoveSlotItem", containerMove<MoveForm::BySlot>},
         {"IsInteracting", containerIsInteracting},
         {"IsItemEnabled", containerIsItemEnabled},
         {"IsItemSlotEnabled", containerIsItemSlotEnabled}});

    // IsExist moved here from host_world.cpp, where it was a hard-coded `false`
    // that contradicted the three calls beside it: the friend list already
    // knows who the spouse is, and a run that answered "no family" while
    // GetSpouseName answered a name was telling an addon two things at once.
    installLibrary(L, "family",
                   {{"IsExist", familyIsExistHere},
                    {"GetSpouseName", familyGetSpouseName},
                    {"GetSpouseId", familyGetSpouseId},
                    {"GetSpellInfo", familyGetSpellInfo},
                    {"IsSpouse", familyIsSpouse}});

    // Everything below used to be installed here as honest emptiness; each
    // library has since been answered in full by its own host file, and the
    // notes stay as the map of where.

    // craft is answered in full by host_craft.cpp -- the forge catalogue, the
    // reforge sequence and the dice mini-game. Nothing is left here.

    // remortCreation, remort and soulProgressLib are answered in full by
    // host_chargen.cpp -- the scene has no picture, but almost none of that
    // library is about drawing: it is state a panel reads back.

    // guild is answered in full by host_guild.cpp now -- the bank, the talent
    // fields, the boss, the rewards and every writer. Nothing is left here.

    // cartographer is answered IN FULL by host_map.cpp now -- the block
    // catalogue, the interface maps, their markers and modifiers, the calls for
    // help, every projection, and the ValuedObject wrapper that used to be the
    // one hole in it (see valued_object.h).

    // binding is answered in full by host_services.cpp now, rebinding flow
    // included: a run has no keyboard, so the KEY is delivered by the fixture or
    // the dock, and everything around it -- the listening state, the conflict,
    // the three ways to end an edit -- is real state.

    // Only what the box itself has no model for: opening and closing it (a run
    // never stands at one), the server round trips, and returning a letter.
    // mailBox is answered in full by host_services.cpp: standing at the box,
    // opening it, asking for a page of letters and doing something to them.

    // guildHallLib and guildBossLib are answered by host_guildhall.cpp -- the
    // stronghold, the boss and the quests both grow on.

    // rules is answered by host_rules.cpp (the calendar, the magic lamp and the
    // billing bonuses) and by host_map.cpp (GetZonesMaps, which is a map
    // question wearing this library's name). Nothing is left here.

    // spellLib is answered in full by host_spells.cpp -- the book, the state a
    // rotation reads back, and everything the client knows about the RESOURCE.

    // checkroomLib is answered in full by host_catalogues.cpp -- including the
    // acts, which move fixture state rather than doing nothing under a writer's
    // name. Nothing is left here.

    // auction is answered in full by host_catalogues.cpp: the hall's rules, the
    // search and its pages, the bids and the lot a player puts up.



    // NB no tutorialLib, bulletinBoard or medalsLib here any more: the tutorial
    // book's categories and prose, the board's rules and the achievement tree
    // are all answered by host_catalogues.cpp now, from a fixture that carries
    // them.

    // objects.* is the pair of track readers, answered by host_map.cpp: what is
    // being followed through the zone the avatar stands in.

    // NB no common.*Sound* here any more. This line used to hold the four sound
    // calls as honest empties, on the argument that a run has no audio device.
    // Two of them never needed one: the group getters read the addon's OWN
    // descriptor (text_groups.cpp answers them now, beside the text and texture
    // groups it already did), and the two Create calls hand back an object
    // whose whole observable state -- playing, paused, muted, volume -- is
    // client-side bookkeeping the addon itself set (sound_2d.cpp). What no
    // device can be faked for is the audio, and nothing here claims otherwise.
}

} // namespace aoui::emu
