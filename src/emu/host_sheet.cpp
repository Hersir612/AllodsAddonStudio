#include "emu/host_sheet.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>
#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_sheet.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] const FixtureSheet& sheetOf(lua_State* L) { return worldOf(L).sheet().sheet(); }

void pushSheetResource(lua_State* L, ResourceKind kind, const QString& sysName) {
    QString label = sysName;
    if (kind == ResourceKind::UnlockCategory) {
        const auto& all = sheetOf(L).unlocks;
        const auto match = std::ranges::find(all, sysName, &FixtureUnlock::category);
        if (match != all.end() && !match->categoryName.isEmpty())
            label = match->categoryName;
    }
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(kind, sysName,
                                                 ResourceInfo{.name = label, .sysName = sysName}));
}

// ---- the stat record --------------------------------------------------------

// The four derived numbers a stat's description is written in terms of,
// calculated from a value. `next` is the same calculation one point higher,
// which is why it is derived rather than stored: two copies of one sum are two
// chances for a fixture to contradict itself.
void pushSecondary(lua_State* L, const FixtureStat& stat, double atValue) {
    lua_newtable(L);
    static constexpr std::array<const char*, 4> kDerived{"N1", "N2", "N3", "N4"};
    for (const auto& [name, base, perPoint] :
         std::views::zip(kDerived, stat.secondary, stat.secondaryPerPoint)) {
        lua_pushnumber(L, base + perPoint * atValue);
        lua_setfield(L, -2, name);
    }
    lua_pushboolean(L, stat.secondaryLow ? 1 : 0);
    lua_setfield(L, -2, "isLow");
    lua_pushboolean(L, stat.secondaryReduced ? 1 : 0);
    lua_setfield(L, -2, "isReduced");
}

// Which half of the record a caller wants. A special stat carries a name, a
// tooltip name, a resource id and a class on top of the numbers; an innate one
// carries only its enum name. Both share everything else, which is exactly what
// "возвращаемые значения как в avatar.GetInnateStats()" means.
enum class StatShape : std::uint8_t { Innate, Special };

template <StatShape Shape>
void pushStat(lua_State* L, const FixtureStat& stat) {
    lua_newtable(L);
    // Absent rather than empty for a record that has no name: "Возвращаемые
    // значения как в avatar.GetInnateStats(), КРОМЕ sysName" is what GetPower,
    // GetStamina, GetWisdom and GetManaRegen all say, and it is why the client's
    // own interface script assigns one to those four before showing them.
    if (!stat.sysName.isEmpty()) {
        pushLuaText(L, stat.sysName);
        lua_setfield(L, -2, "sysName");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"base", stat.base},
             {"effective", stat.effective()},
             {"talents", stat.talents},
             {"equipment", stat.equipment},
             {"enchants", stat.enchants},
             {"buffs", stat.buffs},
             {"fairyBonus", stat.fairyBonus}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushboolean(L, stat.cursed ? 1 : 0);
    lua_setfield(L, -2, "isCursed");
    if constexpr (Shape == StatShape::Innate) {
        // "secondary: table ... current / next" -- only the innate stats have
        // derived numbers; a special stat IS a derived number.
        lua_newtable(L);
        pushSecondary(L, stat, stat.effective());
        lua_setfield(L, -2, "current");
        pushSecondary(L, stat, stat.effective() + 1.0);
        lua_setfield(L, -2, "next");
        lua_setfield(L, -2, "secondary");
        return;
    }
    pushSheetResource(L, ResourceKind::SpecialStat, stat.sysName);
    lua_setfield(L, -2, "id");
    pushWString(L, stat.name);
    lua_setfield(L, -2, "name");
    pushWString(L, stat.tooltipName);
    lua_setfield(L, -2, "tooltipName");
    if (!stat.description.isEmpty()) {
        pushPlainValuedText(L, stat.description);
        lua_setfield(L, -2, "description");
    }
    if (!stat.type.isEmpty()) {
        lua_getglobal(L, stat.type.toUtf8().constData());
        lua_setfield(L, -2, "type");
    }
}

// A stat list the fixture may have written short. A stat the fixture never
// named is all zeroes under its enum name, which is what a character with
// nothing in it has -- not a hole in a documented range.
//
// `SysNames` is a second array and not `Names` again, because the two are not
// the same family for a resistance: the index is `RESISTANCE_DIVINE` and the
// name the record carries is `ENUM_EDIVINE` (see world_sheet.h). For the innate
// stats the caller passes the one array twice, which is the honest way to say
// the two forms coincide there.
template <const auto& Names, const auto& SysNames,
          std::vector<FixtureStat> FixtureSheet::* Field>
int avatarStatTable(lua_State* L) {
    const std::vector<FixtureStat>& stats = sheetOf(L).*Field;
    lua_newtable(L);
    for (std::size_t at = 0; at < Names.size(); ++at) {
        const FixtureStat* const known = atOrNull(stats, at);
        FixtureStat entry = known != nullptr ? *known : FixtureStat{};
        entry.sysName = QString::fromLatin1(nameAt(SysNames, at));
        pushStat<StatShape::Innate>(L, entry);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная [0..]"
    }
    return 1;
}

// "Работает только когда avatar.CanImproveInnateStats() дает true" -- and it is
// the base list plus what has been earmarked, which is the whole point of it
// being a separate call.
int avatarGetImprovedInnateStats(lua_State* L) {
    const FixtureSheet& sheet = sheetOf(L);
    if (sheet.pendingInnate.empty())
        return 0;
    lua_newtable(L);
    for (std::size_t at = 0; at < kInnateStatNames.size(); ++at) {
        const FixtureStat* const known = atOrNull(sheet.innate, at);
        FixtureStat entry = known != nullptr ? *known : FixtureStat{};
        entry.sysName = QString::fromLatin1(nameAt(kInnateStatNames, at));
        const int* const earmarked = atOrNull(sheet.pendingInnate, at);
        entry.base += earmarked != nullptr ? *earmarked : 0;
        pushStat<StatShape::Innate>(L, entry);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "таблица с полями, аналогичными элементам списка" -- one entry rather than
// the list, for the derived numbers a sheet shows on their own.
template <FixtureStat FixtureSheet::* Field>
int avatarSingleStat(lua_State* L) {
    pushStat<StatShape::Innate>(L, sheetOf(L).*Field);
    return 1;
}

// The mana regen is the one of the four that carries an extra field: the tick
// its numbers are per.
int avatarGetManaRegen(lua_State* L) {
    const FixtureSheet& sheet = sheetOf(L);
    pushStat<StatShape::Innate>(L, sheet.manaRegen);
    lua_pushinteger(L, sheet.manaRegenTickMs);
    lua_setfield(L, -2, "tickMs");
    return 1;
}

// "base / effective" and nothing else: the three weapon speeds have their own
// two-field record.
template <double FixtureSheet::* Base, double FixtureSheet::* Effective>
int avatarWeaponSpeed(lua_State* L) {
    const FixtureSheet& sheet = sheetOf(L);
    lua_newtable(L);
    lua_pushnumber(L, sheet.*Base);
    lua_setfield(L, -2, "base");
    lua_pushnumber(L, sheet.*Effective);
    lua_setfield(L, -2, "effective");
    return 1;
}

int avatarGetSpecialStats(lua_State* L) {
    const std::vector<FixtureStat>& stats = sheetOf(L).special;
    lua_newtable(L);
    for (const auto& [at, stat] : std::views::enumerate(stats)) {
        pushStat<StatShape::Special>(L, stat);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированная [1..]"
    }
    return 1;
}

// "ValuedText or nil - описание с подставленными текущими значениями".
int avatarGetInnateStatDescription(lua_State* L) {
    const char* const wanted = luaL_optstring(L, 1, nullptr);
    if (wanted == nullptr)
        return 0;
    const QString sysName = QString::fromUtf8(wanted);
    for (const FixtureStat& stat : sheetOf(L).innate)
        if (stat.sysName == sysName && !stat.description.isEmpty()) {
            pushPlainValuedText(L, stat.description);
            return 1;
        }
    return 0;
}

// A list of special stats by resource, as the recommendation record carries
// them: "resourceId: SpecialStatId ... innateType or nil".
void pushRecommendedStats(lua_State* L, const QStringList& names) {
    lua_newtable(L);
    for (const auto& [at, name] : std::views::enumerate(names)) {
        lua_newtable(L);
        pushSheetResource(L, ResourceKind::SpecialStat, name);
        lua_setfield(L, -2, "resourceId");
        // "innateType: ENUM_InnateStats_... or nil - только для InnateStats".
        if (name.startsWith(QLatin1StringView("ENUM_InnateStats_"))) {
            lua_getglobal(L, name.toUtf8().constData());
            lua_setfield(L, -2, "innateType");
        }
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
}

int avatarGetRecommendedStats(lua_State* L) {
    const FixtureSheet& sheet = sheetOf(L);
    lua_newtable(L);
    // All three are "Table or nil": a tier nothing is recommended for is absent
    // rather than an empty list of recommendations.
    if (!sheet.commonGoldStats.isEmpty()) {
        pushRecommendedStats(L, sheet.commonGoldStats);
        lua_setfield(L, -2, "commonGoldStats");
    }
    if (!sheet.commonSilverStats.isEmpty()) {
        pushRecommendedStats(L, sheet.commonSilverStats);
        lua_setfield(L, -2, "commonSilverStats");
    }
    if (sheet.slotStats.empty())
        return 1;
    // "ключом является enum DRESS_SLOT" -- keyed by the slot, not listed.
    lua_newtable(L);
    for (const auto& [slot, tiers] : sheet.slotStats) {
        lua_pushinteger(L, slot);
        lua_newtable(L);
        pushRecommendedStats(L, tiers.first);
        lua_setfield(L, -2, "goldStats");
        pushRecommendedStats(L, tiers.second);
        lua_setfield(L, -2, "silverStats");
        lua_rawset(L, -3);
    }
    lua_setfield(L, -2, "slots");
    return 1;
}

// "table или nil - nil если нет информации" -- the patron's bonus and which
// stat it sits on.
int avatarGetStatsBonusesPart(lua_State* L) {
    const FixtureSheet& sheet = sheetOf(L);
    if (!sheet.hasFairyBonus)
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "isBonusesEmpty"); // "не используется", and the docs say so
    lua_newtable(L);
    lua_pushinteger(L, sheet.fairyStatPoints);
    lua_setfield(L, -2, "statPointsCount");
    lua_pushinteger(L, worldOf(L).settings().sheet.fairyCurrentStat);
    lua_setfield(L, -2, "currentStat");
    lua_newtable(L);
    for (const auto& [at, allowed] : std::views::enumerate(sheet.fairyAllowedStats)) {
        const FixtureStat* found = nullptr;
        for (const FixtureStat& stat : sheet.special)
            if (stat.sysName == allowed)
                found = &stat;
        FixtureStat entry = found != nullptr ? *found : FixtureStat{};
        entry.sysName = allowed;
        pushStat<StatShape::Special>(L, entry);
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "isAllowed");
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированный [1..]"
    }
    lua_setfield(L, -2, "stats");
    lua_setfield(L, -2, "fairyBonus");
    return 1;
}

// ---- skills, proficiencies, variables ---------------------------------------

int avatarGetSkills(lua_State* L) {
    const std::vector<FixtureSkill>& skills = sheetOf(L).skills;
    lua_newtable(L);
    for (const auto& [at, skill] : std::views::enumerate(skills)) {
        pushSheetResource(L, ResourceKind::Skill, skill.sysName);
        lua_rawseti(L, -2, static_cast<int>(at)); // walked with GetTableSize from 0
    }
    return 1;
}

[[nodiscard]] const FixtureSkill* skillAt(lua_State* L, int at) {
    const ResourceInfo* const resource = resourceIdAt(L, at, ResourceKind::Skill);
    return resource == nullptr ? nullptr : worldOf(L).sheet().skillNamed(resource->sysName);
}

// "Дает информацию по любому скиллу, даже если он не изучен игроком. В этом
// случае score = nil."
int avatarGetSkillInfo(lua_State* L) {
    const FixtureSkill* const skill = skillAt(L, 1);
    if (skill == nullptr)
        return 0;
    lua_newtable(L);
    pushSheetResource(L, ResourceKind::Skill, skill->sysName);
    lua_setfield(L, -2, "id");
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, const std::optional<int>*>>{
             {"score", &skill->score}, {"exp", &skill->exp}}) {
        if (!value->has_value())
            continue;
        lua_pushinteger(L, **value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// The ceiling in the game, and the ceiling for this level. Two calls and two
// numbers: an addon shows the second as a bar inside the first.
template <int FixtureSkill::* Field>
int avatarSkillCeiling(lua_State* L) {
    const FixtureSkill* const skill = skillAt(L, 1);
    lua_pushinteger(L, skill == nullptr ? 0 : skill->*Field);
    return 1;
}

// "если никакого крафта сейчас не происходит, то возвращается nil".
int avatarGetActiveCraftingSkill(lua_State* L) {
    const QString& active = worldOf(L).workshopSkill();
    if (active.isEmpty())
        return 0;
    pushSheetResource(L, ResourceKind::Skill, active);
    return 1;
}

int avatarGetProficiencies(lua_State* L) {
    const std::vector<FixtureProficiency>& all = sheetOf(L).proficiencies;
    lua_newtable(L);
    for (std::size_t at = 0; at < all.size(); ++at) {
        pushSheetId(L, SheetList::Proficiency, at);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированный с 0"
    }
    return 1;
}

int avatarGetProficiencyInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdSheetAt(L, 1, SheetList::Proficiency);
    const FixtureProficiency* const one =
        which.has_value() ? worldOf(L).sheet().proficiency(*which) : nullptr;
    if (one == nullptr)
        return 0;
    lua_newtable(L);
    pushSheetId(L, SheetList::Proficiency, *which);
    lua_setfield(L, -2, "id");
    pushWString(L, one->name);
    lua_setfield(L, -2, "name");
    pushWString(L, one->description);
    lua_setfield(L, -2, "description");
    if (!one->sysInfo.isEmpty()) {
        pushLuaText(L, one->sysInfo);
        lua_setfield(L, -2, "sysInfo");
    }
    if (!one->imageSysName.isEmpty()) {
        pushTextureId(L, nullptr, one->imageSysName.toStdString());
        lua_setfield(L, -2, "image");
    }
    return 1;
}

int avatarGetVariables(lua_State* L) {
    const std::vector<FixtureVariable>& all = sheetOf(L).variables;
    lua_newtable(L);
    for (const auto& [at, variable] : std::views::enumerate(all)) {
        pushSheetResource(L, ResourceKind::Variable, variable.sysName);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    return 1;
}

// "variableId: VariableId or string - или идентификатор ресурса переменной или
// АЛИАС" -- both, because a class mechanic's script knows the alias and the
// panel that draws it knows the resource.
int avatarGetVariableInfo(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1, ResourceKind::Variable);
    const QString sysName = resource != nullptr ? resource->sysName : optLuaText(L, 1);
    const FixtureVariable* const one = worldOf(L).sheet().variableNamed(sysName);
    if (one == nullptr)
        return 0;
    lua_newtable(L);
    pushSheetResource(L, ResourceKind::Variable, one->sysName);
    lua_setfield(L, -2, "id");
    pushLuaText(L, one->sysName);
    lua_setfield(L, -2, "sysName");
    pushWString(L, one->name);
    lua_setfield(L, -2, "name");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"value", one->value}, {"minValue", one->minValue}, {"maxValue", one->maxValue}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushboolean(L, one->hasRelatedSpell ? 1 : 0);
    lua_setfield(L, -2, "hasRelatedSpell");
    return 1;
}

// ---- the unlocks ------------------------------------------------------------

// Which of the three lists a caller wants. All three are the same walk with a
// different filter, and all three are "индексированная с 1".
enum class UnlockScope : std::uint8_t { All, Infinite, Temporary };

template <UnlockScope Scope>
int avatarGetUnlocks(lua_State* L) {
    const std::vector<FixtureUnlock>& all = sheetOf(L).unlocks;
    lua_newtable(L);
    int at = 1;
    for (const auto& [entry, unlock] : std::views::enumerate(all)) {
        if constexpr (Scope == UnlockScope::Infinite)
            if (unlock.temporary)
                continue;
        if constexpr (Scope == UnlockScope::Temporary)
            if (!unlock.temporary)
                continue;
        pushSheetId(L, SheetList::Unlock, static_cast<std::size_t>(entry));
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "unlockId: ObjectId(Number) or UnlockId(ResourceId)" -- both, and the record
// carries whichever the caller did not hand in.
[[nodiscard]] std::optional<std::size_t> unlockAt(lua_State* L, int at) {
    if (const std::optional<std::size_t> object = objectIdSheetAt(L, at, SheetList::Unlock))
        return object;
    const ResourceInfo* const resource = resourceIdAt(L, at, ResourceKind::Unlock);
    return resource == nullptr ? std::nullopt
                               : worldOf(L).sheet().unlockNamed(resource->sysName);
}

int avatarGetUnlockInfo(lua_State* L) {
    const std::optional<std::size_t> which = unlockAt(L, 1);
    const FixtureUnlock* const one =
        which.has_value() ? worldOf(L).sheet().unlock(*which) : nullptr;
    if (one == nullptr)
        return 0;
    lua_newtable(L);
    pushSheetId(L, SheetList::Unlock, *which);
    lua_setfield(L, -2, "id");
    pushSheetResource(L, ResourceKind::Unlock, one->sysName);
    lua_setfield(L, -2, "unlockId");
    pushWString(L, one->name);
    lua_setfield(L, -2, "name");
    pushWString(L, one->description);
    lua_setfield(L, -2, "description");
    pushLuaText(L, one->sysName);
    lua_setfield(L, -2, "sysName");
    if (!one->sourceGlossary.isEmpty()) {
        pushSheetResource(L, ResourceKind::Glossary, one->sourceGlossary);
        lua_setfield(L, -2, "sourceDescription");
    }
    if (!one->sysDebugName.isEmpty()) {
        pushLuaText(L, one->sysDebugName);
        lua_setfield(L, -2, "sysDebugName");
    }
    if (!one->imageSysName.isEmpty()) {
        pushTextureId(L, nullptr, one->imageSysName.toStdString());
        lua_setfield(L, -2, "image");
    }
    lua_pushboolean(L, one->boundToRemort ? 1 : 0);
    lua_setfield(L, -2, "isBoundToRemort");
    // "дата окончания ... ЕСЛИ анлок временный, иначе nil": the clock belongs
    // to the temporary half, and an endless unlock has none.
    if (one->temporary) {
        pushFullDateTime(L, one->endTimeMs);
        lua_setfield(L, -2, "endTime");
    }
    // "category: table or nil - ЕСЛИ возможность принадлежит какой-либо
    // категории". A record and not the id alone: an addon draws the category's
    // name beside the unlock without a second call, and one published addon
    // indexes straight into it.
    if (one->category.isEmpty())
        return 1;
    lua_newtable(L);
    pushWString(L, one->categoryName);
    lua_setfield(L, -2, "name");
    pushLuaText(L, one->category);
    lua_setfield(L, -2, "sysName");
    pushSheetResource(L, ResourceKind::UnlockCategory, one->category);
    lua_setfield(L, -2, "categoryId");
    lua_setfield(L, -2, "category");
    return 1;
}

int avatarHasUnlock(lua_State* L) {
    lua_pushboolean(L, unlockAt(L, 1).has_value() ? 1 : 0);
    return 1;
}

int avatarGetUnlockCategories(lua_State* L) {
    const QStringList categories = worldOf(L).sheet().unlockCategories();
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(categories)) {
        pushSheetResource(L, ResourceKind::UnlockCategory, category);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированная с 1"
    }
    return 1;
}

template <UnlockScope Scope>
int avatarGetUnlocksInCategory(lua_State* L) {
    const ResourceInfo* const category = resourceIdAt(L, 1, ResourceKind::UnlockCategory);
    const std::vector<FixtureUnlock>& all = sheetOf(L).unlocks;
    lua_newtable(L);
    if (category == nullptr)
        return 1;
    int at = 1;
    for (const auto& [entry, unlock] : std::views::enumerate(all)) {
        if (unlock.category != category->sysName)
            continue;
        if constexpr (Scope == UnlockScope::Infinite)
            if (unlock.temporary)
                continue;
        if constexpr (Scope == UnlockScope::Temporary)
            if (!unlock.temporary)
                continue;
        pushSheetId(L, SheetList::Unlock, static_cast<std::size_t>(entry));
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// The category lists narrowed the same way: an account with only endless
// unlocks in a category has that category in one list and not in the other.
template <UnlockScope Scope>
int avatarGetUnlockCategoriesOf(lua_State* L) {
    const std::vector<FixtureUnlock>& all = sheetOf(L).unlocks;
    QStringList categories;
    for (const FixtureUnlock& one : all) {
        if (one.category.isEmpty() || categories.contains(one.category))
            continue;
        if (Scope == UnlockScope::Infinite && one.temporary)
            continue;
        if (Scope == UnlockScope::Temporary && !one.temporary)
            continue;
        categories << one.category;
    }
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(categories)) {
        pushSheetResource(L, ResourceKind::UnlockCategory, category);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// ---- the purse, by category -------------------------------------------------

int avatarGetCurrencyCategories(lua_State* L) {
    QStringList categories;
    for (const FixtureCurrency& currency : worldOf(L).settings().currencies)
        if (!currency.category.isEmpty() && !categories.contains(currency.category))
            categories << currency.category;
    categories.sort();
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(categories)) {
        pushSheetResource(L, ResourceKind::CurrencyCategory, category);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    return 1;
}

int avatarGetCategoryCurrencies(lua_State* L) {
    const ResourceInfo* const category = resourceIdAt(L, 1, ResourceKind::CurrencyCategory);
    lua_newtable(L);
    if (category == nullptr)
        return 1;
    std::vector<const FixtureCurrency*> matching;
    for (const auto& currency : worldOf(L).settings().currencies)
        if (currency.category == category->sysName)
            matching.push_back(&currency);
    std::ranges::stable_sort(matching, {}, &FixtureCurrency::name);
    int at = 0;
    for (const auto* currency : matching) {
        pushSheetResource(L, ResourceKind::Currency, currency->sysName);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "Возвращает информацию об альтернативной валюте по её ВНУТРИИГРОВОМУ ИМЕНИ" --
// a plain string, not a resource: this is how a script that only knows the name
// gets an id at all.
int avatarGetCurrencyId(lua_State* L) {
    const char* const wanted = luaL_optstring(L, 1, nullptr);
    if (wanted == nullptr)
        return 0;
    const QString sysName = QString::fromUtf8(wanted);
    for (const FixtureCurrency& currency : worldOf(L).settings().currencies)
        if (currency.sysName == sysName) {
            pushSheetResource(L, ResourceKind::Currency, sysName);
            return 1;
        }
    return 0;
}

// ---- what the shard and the account say -------------------------------------

template <int FixtureSheet::* Field>
int avatarSheetNumber(lua_State* L) {
    lua_pushinteger(L, sheetOf(L).*Field);
    return 1;
}

template <bool FixtureSheet::* Field>
int avatarSheetFlag(lua_State* L) {
    lua_pushboolean(L, sheetOf(L).*Field ? 1 : 0);
    return 1;
}

int avatarGetDestinyPoints(lua_State* L) {
    const FixtureSheet& sheet = sheetOf(L);
    lua_newtable(L);
    lua_pushinteger(L, sheet.destinyPoints);
    lua_setfield(L, -2, "total");
    lua_pushinteger(L, sheet.destinyBonus);
    lua_setfield(L, -2, "bonus");
    return 1;
}

int avatarGetBonusPools(lua_State* L) {
    const std::vector<FixtureBonusPool>& pools = sheetOf(L).bonusPools;
    lua_newtable(L);
    for (const auto& [at, pool] : std::views::enumerate(pools)) {
        lua_newtable(L);
        lua_getglobal(L, pool.type.toUtf8().constData());
        lua_setfield(L, -2, "type");
        pushLuaText(L, pool.type);
        lua_setfield(L, -2, "sysType");
        lua_pushinteger(L, pool.total);
        lua_setfield(L, -2, "total");
        lua_pushinteger(L, pool.left);
        lua_setfield(L, -2, "left");
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированный с 0"
    }
    return 1;
}

// AvatarGetGlobalRates always includes one entry for each documented
// scaler. Keep explicit overrides and custom rates in fixture order.
[[nodiscard]] std::vector<FixtureGlobalRate> completeRates(const FixtureSheet& sheet) {
    auto rates = sheet.globalRates;
    for (auto& rate : rates) {
        // Older fixtures used these two convenience names.
        if (rate.type == u"ENUM_GlobalScalerType_Experience")
            rate.type = QStringLiteral("ENUM_GlobalScalerType_MobExp");
        else if (rate.type == u"ENUM_GlobalScalerType_Money")
            rate.type = QStringLiteral("ENUM_GlobalScalerType_QuestMoney");
    }
    for (const auto* name : kGlobalScalerNames) {
        const auto key = QString::fromLatin1(name);
        if (!std::ranges::contains(rates, key, &FixtureGlobalRate::type)) {
            FixtureGlobalRate rate;
            rate.type = key;
            rates.push_back(std::move(rate));
        }
    }
    return rates;
}

// "isCustom" decides which HALF of the record is written: a typed rate has a
// type and no prose, a custom one has prose and no type. Writing both would be
// a record the client cannot send.
int avatarGetGlobalRates(lua_State* L) {
    const auto rates = completeRates(sheetOf(L));
    lua_newtable(L);
    for (const auto& [at, rate] : std::views::enumerate(rates)) {
        const bool custom = rate.type.isEmpty();
        lua_newtable(L);
        lua_pushboolean(L, custom ? 1 : 0);
        lua_setfield(L, -2, "isCustom");
        if (custom) {
            for (const auto& [key, text] :
                 std::initializer_list<std::pair<const char*, const QString*>>{
                     {"title", &rate.title}, {"description", &rate.description}}) {
                pushLuaText(L, *text);
                lua_setfield(L, -2, key);
            }
        } else {
            lua_getglobal(L, rate.type.toUtf8().constData());
            lua_setfield(L, -2, "type");
            pushLuaText(L, rate.type);
            lua_setfield(L, -2, "sysType");
        }
        lua_pushnumber(L, rate.value);
        lua_setfield(L, -2, "value");
        if (rate.remainingMs.has_value()) {
            lua_pushinteger(L, *rate.remainingMs);
            lua_setfield(L, -2, "remainingMs");
        }
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированный с 0"
    }
    return 1;
}

// "если получение следующего уровня невозможно из-за отсутствия некой
// возможности" -- and nothing at all when the level is not blocked.
int avatarGetNextLevelUnlockInfo(lua_State* L) {
    const FixtureSheet& sheet = sheetOf(L);
    if (sheet.nextLevelUnlockName.isEmpty())
        return 0;
    lua_newtable(L);
    pushWString(L, sheet.nextLevelUnlockName);
    lua_setfield(L, -2, "unlockName");
    pushWString(L, sheet.nextLevelUnlockDescription);
    lua_setfield(L, -2, "unlockDescription");
    return 1;
}

int avatarIsNextLevelLocked(lua_State* L) {
    lua_pushboolean(L, sheetOf(L).nextLevelUnlockName.isEmpty() ? 0 : 1);
    return 1;
}

int avatarGetAchievementValue(lua_State* L) {
    const ResourceInfo* const rule = resourceIdAt(L, 1, ResourceKind::Rule);
    lua_pushinteger(L, rule == nullptr ? 0 : worldOf(L).sheet().achievement(rule->sysName));
    return 1;
}

int avatarGetGlossaryDescription(lua_State* L) {
    const ResourceInfo* const glossary = resourceIdAt(L, 1, ResourceKind::Glossary);
    if (glossary == nullptr)
        return 0;
    pushPlainValuedText(L, worldOf(L).sheet().glossary(glossary->sysName));
    return 1;
}

// "таблица c дополнительным описанием фракции" -- what a faction is TO THE
// AVATAR, which is a different question from what the faction is.
int avatarGetFactionInfo(lua_State* L) {
    const ResourceInfo* const faction = resourceIdAt(L, 1, ResourceKind::Faction);
    if (faction == nullptr)
        return 0;
    const FixtureFactionStanding* const standing = worldOf(L).sheet().faction(faction->sysName);
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isSame", standing != nullptr && standing->same},
             {"isFriend", standing != nullptr && standing->friendly},
             {"isPassive", standing != nullptr && standing->passive}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    return 1;
}

} // namespace

void pushInnateStat(lua_State* L, const FixtureStat& stat) {
    pushStat<StatShape::Innate>(L, stat);
}

void installSheetLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // Whoever reports a constant declares it. The innate-stat names travel as
    // strings AND as numbers (GetRecommendedStats reports `innateType` as the
    // constant), which is why this family is declared like the numeric ones.
    for (const auto& family : {std::span<const char* const>(kInnateStatNames),
                               std::span<const char* const>(kResistanceNames),
                               std::span<const char* const>(kSpecialStatTypeNames),
                               std::span<const char* const>(kDevelopmentTrackNames),
                               std::span<const char* const>(kGlobalScalerNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });

    installLibrary(
        L, "avatar",
        {{"GetInnateStats",
          avatarStatTable<kInnateStatNames, kInnateStatNames, &FixtureSheet::innate>},
         {"GetResistances",
          avatarStatTable<kResistanceNames, kResistanceSysNames, &FixtureSheet::resistances>},
         {"GetImprovedInnateStats", avatarGetImprovedInnateStats},
         {"GetInnateStatDescription", avatarGetInnateStatDescription},
         {"GetPower", avatarSingleStat<&FixtureSheet::power>},
         {"GetWisdom", avatarSingleStat<&FixtureSheet::wisdom>},
         {"GetStamina", avatarSingleStat<&FixtureSheet::stamina>},
         {"GetManaRegen", avatarGetManaRegen},
         {"GetMainhandSpeed",
          avatarWeaponSpeed<&FixtureSheet::mainhandSpeed,
                            &FixtureSheet::mainhandSpeedEffective>},
         {"GetOffhandSpeed",
          avatarWeaponSpeed<&FixtureSheet::offhandSpeed, &FixtureSheet::offhandSpeedEffective>},
         {"GetRangedSpeed",
          avatarWeaponSpeed<&FixtureSheet::rangedSpeed, &FixtureSheet::rangedSpeedEffective>},
         {"GetSpecialStats", avatarGetSpecialStats},
         {"GetRecommendedStats", avatarGetRecommendedStats},
         {"GetStatsBonusesPart", avatarGetStatsBonusesPart},
         {"GetSkills", avatarGetSkills},
         {"GetSkillInfo", avatarGetSkillInfo},
         {"GetMaxSkillScore", avatarSkillCeiling<&FixtureSkill::maxScore>},
         {"GetCurrentMaxSkillScore", avatarSkillCeiling<&FixtureSkill::currentMaxScore>},
         {"GetActiveCraftingSkill", avatarGetActiveCraftingSkill},
         {"GetProficiencies", avatarGetProficiencies},
         {"GetProficiencyInfo", avatarGetProficiencyInfo},
         {"GetVariables", avatarGetVariables},
         {"GetVariableInfo", avatarGetVariableInfo},
         {"GetUnlocks", avatarGetUnlocks<UnlockScope::All>},
         {"GetInfiniteUnlocks", avatarGetUnlocks<UnlockScope::Infinite>},
         {"GetTemporaryUnlocks", avatarGetUnlocks<UnlockScope::Temporary>},
         {"GetUnlockInfo", avatarGetUnlockInfo},
         {"HasUnlock", avatarHasUnlock},
         {"GetUnlockCategories", avatarGetUnlockCategories},
         {"GetInfiniteUnlockCategories", avatarGetUnlockCategoriesOf<UnlockScope::Infinite>},
         {"GetTemporaryUnlockCategories", avatarGetUnlockCategoriesOf<UnlockScope::Temporary>},
         {"GetUnlocksInCategory", avatarGetUnlocksInCategory<UnlockScope::All>},
         {"GetInfiniteUnlocksInCategory", avatarGetUnlocksInCategory<UnlockScope::Infinite>},
         {"GetTemporaryUnlocksInCategory",
          avatarGetUnlocksInCategory<UnlockScope::Temporary>},
         {"GetCurrencyCategories", avatarGetCurrencyCategories},
         {"GetCategoryCurrencies", avatarGetCategoryCurrencies},
         {"GetCurrencyId", avatarGetCurrencyId},
         {"GetDestinyPoints", avatarGetDestinyPoints},
         {"GetBonusPools", avatarGetBonusPools},
         {"GetGlobalRates", avatarGetGlobalRates},
         {"GetShardLevelCap", avatarSheetNumber<&FixtureSheet::shardLevelCap>},
         {"GetRubyStartLevel", avatarSheetNumber<&FixtureSheet::rubyStartLevel>},
         {"GetTalentSelectMinLevel", avatarSheetNumber<&FixtureSheet::talentSelectMinLevel>},
         {"IsFastLevelUpAvailable", avatarSheetFlag<&FixtureSheet::fastLevelUp>},
         {"IsNextLevelLocked", avatarIsNextLevelLocked},
         {"GetNextLevelUnlockInfo", avatarGetNextLevelUnlockInfo},
         {"GetAchievementValue", avatarGetAchievementValue},
         {"GetGlossaryDescription", avatarGetGlossaryDescription},
         {"GetFactionInfo", avatarGetFactionInfo}});
}

} // namespace aoui::emu
