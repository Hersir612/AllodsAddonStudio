#include "emu/host_mounts.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_object.h"
#include "emu/valued_text.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_mounts.h"
#include "emu/world_roster.h"
#include "emu/world_social.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] MountWorld& mountsOf(lua_State* L) { return worldOf(L).mounts(); }

// The mount an ObjectId argument names, or null when the value is not a mount
// id or names one this stable does not have.
[[nodiscard]] const FixtureMount* mountAt(lua_State* L, int at) {
    const std::optional<MountRef> ref = objectIdMountAt(L, at);
    return ref.has_value() ? mountsOf(L).at(ref->mount) : nullptr;
}

void pushStats(lua_State* L, const FixtureMountStats& stats) {
    lua_newtable(L);
    lua_pushnumber(L, stats.speed);
    lua_setfield(L, -2, "speed");
    lua_pushinteger(L, stats.health);
    lua_setfield(L, -2, "health");
    lua_pushnumber(L, stats.regen);
    lua_setfield(L, -2, "regen");
    lua_pushnumber(L, static_cast<lua_Number>(stats.castTimeMs));
    lua_setfield(L, -2, "castTimeMs");
}

// mount.GetMounts() -- "интексированный с 0 список". Zero-based, and that is not
// a typo in the docs: the example reads `skins[ 0 ]` and `mounts` the same way,
// and a one-based list would leave every such addon reading nil.
int mountGetMounts(lua_State* L) {
    const MountWorld& world = mountsOf(L);
    lua_newtable(L);
    for (std::size_t at = 0; at < world.count(); ++at) {
        pushMountId(L, at);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int mountIsStableExist(lua_State* L) {
    lua_pushboolean(L, mountsOf(L).stable().exists ? 1 : 0);
    return 1;
}

int mountIsMountExist(lua_State* L) {
    lua_pushboolean(L, mountAt(L, 1) != nullptr ? 1 : 0);
    return 1;
}

// "table or nil - если есть конюшня": a character with no stable has no numbers
// to report, and the absent table is what the callers branch on.
int mountGetStableInfo(lua_State* L) {
    const FixtureStable& stable = mountsOf(L).stable();
    if (!stable.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, lua_Number>>{
             {"singleFeedSatiationTime", static_cast<lua_Number>(stable.singleFeedSatiationTime)},
             {"maxSatiationTime", static_cast<lua_Number>(stable.maxSatiationTime)},
             {"maxExperienceToday", static_cast<lua_Number>(stable.maxExperienceToday)}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"maxLevel", stable.maxLevel},
             {"maxGrade", stable.maxGrade},
             {"slotsCount", stable.slotsCount},
             {"foodCount", stable.foodCount}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int mountGetInfo(lua_State* L) {
    const std::optional<MountRef> ref = objectIdMountAt(L, 1);
    const FixtureMount* const mount = ref.has_value() ? mountsOf(L).at(ref->mount) : nullptr;
    if (mount == nullptr)
        return 0;
    lua_newtable(L);
    pushMountId(L, ref->mount);
    lua_setfield(L, -2, "id");
    // The widget map has no stock mount images. Keep its cards free of unresolved IDs.
    if (!mount->imageRef.isEmpty() && bindingFor(L).clientInterfaceActive()) {
        pushGameTextureId(L, mount->sysName.toStdString(), mount->imageRef.toStdString());
        lua_setfield(L, -2, "image");
    }
    pushWString(L, mount->name);
    lua_setfield(L, -2, "name");
    pushPlainValuedText(L, mount->description);
    lua_setfield(L, -2, "description");
    if (!mount->sysName.isEmpty()) {
        pushLuaText(L, mount->sysName);
        lua_setfield(L, -2, "sysName");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"grade", mount->grade}, {"level", mount->level}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, lua_Number>>{
             {"experience", static_cast<lua_Number>(mount->experience)},
             {"levelExperience", static_cast<lua_Number>(mount->levelExperience)},
             {"nextLevelExperience", static_cast<lua_Number>(mount->nextLevelExperience)},
             {"experienceToday", static_cast<lua_Number>(mount->experienceToday)},
             {"satiationMs", static_cast<lua_Number>(mount->satiationMs)}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    const auto& social = worldOf(L).social();
    const auto* loan = social.loanOf(ref->mount);
    const auto lender = loan && !loan->lender.isEmpty()
                            ? social.find(SocialList::Friends, loan->lender)
                            : std::nullopt;
    const auto borrower = loan && !loan->borrower.isEmpty()
                              ? social.find(SocialList::Friends, loan->borrower)
                              : std::nullopt;
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"canGainExperience", mount->canGainExperience},
             {"canBeFeeded", mount->canBeFeeded},
             {"canBeMorphed", mount->canBeMorphed},
             {"isProbe", mount->isProbe},
             {"isExoMount", mount->isExoMount},
             {"hasLender", lender.has_value()},
             {"hasBorrower", borrower.has_value()}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    if (lender || borrower) {
        pushObjectId(L, ObjectSubject{SocialEntryRef{.kind = SocialList::Friends,
                                                     .entry = lender ? *lender : *borrower}});
        lua_setfield(L, -2, lender ? "lenderId" : "borrowerId");
    }
    // "or nil - если у животного есть время жизни": present only for a mount the
    // fixture gave one to.
    if (mount->timeActivatedLeftMs.has_value()) {
        lua_pushnumber(L, static_cast<lua_Number>(*mount->timeActivatedLeftMs));
        lua_setfield(L, -2, "timeActivatedLeftMs");
    }
    if (mount->timeTotalLeftMs.has_value()) {
        lua_pushnumber(L, static_cast<lua_Number>(*mount->timeTotalLeftMs));
        lua_setfield(L, -2, "timeTotalLeftMs");
    }
    pushStats(L, mount->currentLevelStats);
    lua_setfield(L, -2, "currentLevelStats");
    pushStats(L, mount->nextLevelStats);
    lua_setfield(L, -2, "nextLevelStats");
    return 1;
}

int mountGetMountSkins(lua_State* L) {
    const std::optional<MountRef> ref = objectIdMountAt(L, 1);
    const FixtureMount* const mount = ref.has_value() ? mountsOf(L).at(ref->mount) : nullptr;
    if (mount == nullptr)
        return 0;
    lua_newtable(L);
    for (std::size_t at = 0; at < mount->skins.size(); ++at) {
        pushMountSkinId(L, ref->mount, at);
        lua_rawseti(L, -2, static_cast<int>(at)); // zero-based, as GetMounts is
    }
    return 1;
}

int mountGetSkinInfo(lua_State* L) {
    const std::optional<MountSkinRef> ref = objectIdMountSkinAt(L, 1);
    const FixtureMount* const mount = ref.has_value() ? mountsOf(L).at(ref->mount) : nullptr;
    const FixtureMountSkin* const skin =
        mount != nullptr ? atOrNull(mount->skins, ref->skin) : nullptr;
    if (skin == nullptr)
        return 0;
    lua_newtable(L);
    pushMountSkinId(L, ref->mount, ref->skin);
    lua_setfield(L, -2, "id");
    pushMountId(L, ref->mount);
    lua_setfield(L, -2, "mountId");
    if (!skin->imageRef.isEmpty() && bindingFor(L).clientInterfaceActive()) {
        pushGameTextureId(L, skin->sysName.toStdString(), skin->imageRef.toStdString());
        lua_setfield(L, -2, "image");
    }
    pushWString(L, skin->name);
    lua_setfield(L, -2, "name");
    pushWString(L, skin->description);
    lua_setfield(L, -2, "description");
    pushWString(L, skin->sourceDescription);
    lua_setfield(L, -2, "sourceDescription");
    lua_pushboolean(L, skin->enabled ? 1 : 0);
    lua_setfield(L, -2, "enabled");
    return 1;
}

// One of the stable's animals singled out. Each is "ObjectId or nil", and nil is
// the honest answer for a stable that has no such animal in it.
template <std::optional<std::size_t> FixtureStable::* Which>
int mountSingledOut(lua_State* L) {
    const std::optional<std::size_t> which = mountsOf(L).stable().*Which;
    if (!which.has_value())
        return 0;
    pushMountId(L, *which);
    return 1;
}

// "ObjectId - идентификатор скина" of whatever is out of the stable now. Absent
// when nothing is ridden, or when what is ridden wears its own look.
int mountGetActiveSkin(lua_State* L) {
    const auto skin = mountsOf(L).activeSkin();
    if (!skin)
        return 0;
    pushMountSkinId(L, skin->mount, skin->skin);
    return 1;
}

int mountGetActiveSatiation(lua_State* L) {
    MountWorld& world = mountsOf(L);
    const std::optional<std::size_t> active = world.active();
    const FixtureMount* const mount = active.has_value() ? world.at(*active) : nullptr;
    // "number (integer)" with no nil in the card: nothing ridden is nothing
    // starving, which is zero rather than an absent answer.
    lua_pushnumber(L, static_cast<lua_Number>(mount != nullptr ? mount->satiationMs : 0));
    return 1;
}

int mountGetActiveTimeLeftMs(lua_State* L) {
    MountWorld& world = mountsOf(L);
    const std::optional<std::size_t> active = world.active();
    const FixtureMount* const mount = active.has_value() ? world.at(*active) : nullptr;
    if (mount == nullptr || !mount->timeActivatedLeftMs.has_value())
        return 0; // "or nil ... если у него есть срок жизни"
    lua_pushnumber(L, static_cast<lua_Number>(*mount->timeActivatedLeftMs));
    return 1;
}

// ---- the writers -----------------------------------------------------------
// Each one changes the stable and announces it. A writer that changed state
// without its event would leave every addon redrawing from a poll it does not
// make; a writer that did neither would hang the addon waiting for the event.

int mountRide(lua_State* L) {
    if (const auto ref = objectIdMountSkinAt(L, 1))
        worldOf(L).summon({.mount = ref->mount, .look = *ref});
    return 0;
}

int mountDismount(lua_State* L) {
    worldOf(L).dismount();
    return 0;
}

int mountFeed(lua_State* L) {
    if (const auto ref = objectIdMountAt(L, 1))
        worldOf(L).feedMount(ref->mount, lua_isnoneornil(L, 2) ? 1 : intArgument(L, 2));
    return 0;
}

int mountSetSkin(lua_State* L) {
    const auto ref = objectIdMountSkinAt(L, 1);
    if (!ref || !worldOf(L).setMountSkin(*ref))
        return luaL_argerror(L, 1, "expected a different available skin of the active mount");
    return 0;
}

int mountSetMetamorphSkin(lua_State* L) {
    if (const auto ref = objectIdMountSkinAt(L, 1))
        worldOf(L).setMetamorphSkin(*ref);
    return 0;
}

// ---- the talent grid --------------------------------------------------------
//
// The slot grid and choices both start at one. Talent groups start at zero.

// The talent id for `sysName`, interned so that two questions about one talent
// answer with the same resource.
void pushTalentId(lua_State* L, ResourceKind kind, const FixtureMountTalent* talent,
                  const QString& sysName) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName,
                       ResourceInfo{.name = talent != nullptr && !talent->name.isEmpty()
                                                ? talent->name
                                                : sysName,
                                    .sysName = sysName,
                                    .description = talent != nullptr ? talent->description
                                                                     : QString()}));
}

// "table or nil - список слотов под таланты(индексация с 1)". Nil for an animal
// with no grid at all, which is most of them.
int mountGetAvailableTalents(lua_State* L) {
    const FixtureMount* const mount = mountAt(L, 1);
    if (mount == nullptr || mount->talentSlots.empty())
        return 0;
    const MountWorld& world = mountsOf(L);
    lua_newtable(L);
    int at = 1;
    for (const FixtureMountTalentSlot& slot : mount->talentSlots) {
        lua_newtable(L);
        // "name: WString or nil" and "description: WString or nil": a slot the
        // client draws unlabelled says nothing rather than saying "".
        if (!slot.name.isEmpty()) {
            pushWString(L, slot.name);
            lua_setfield(L, -2, "name");
        }
        if (!slot.description.isEmpty()) {
            pushWString(L, slot.description);
            lua_setfield(L, -2, "description");
        }
        lua_pushboolean(L, slot.hasCustomRank ? 1 : 0);
        lua_setfield(L, -2, "hasCustomRank");
        lua_newtable(L);
        int talentAt = 1; // "talents ... (индексация с 1)"
        for (const QString& sysName : slot.talents) {
            pushTalentId(L, ResourceKind::MountTalent, world.talent(sysName), sysName);
            lua_rawseti(L, -2, talentAt++);
        }
        lua_setfield(L, -2, "talents");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// Keep empty slots in the one-based selection so a caller can pass it back
// to SelectTalents unchanged.
int mountGetSelectedTalents(lua_State* L) {
    const auto* mount = mountAt(L, 1);
    if (!mount || mount->talentSlots.empty())
        return 0;
    const auto& world = mountsOf(L);
    lua_newtable(L);
    for (std::size_t slot = 0; slot < mount->talentSlots.size(); ++slot) {
        const auto sysName = mount->selectedTalents.value(static_cast<qsizetype>(slot));
        if (sysName.isEmpty())
            lua_pushboolean(L, 0);
        else
            pushTalentId(L, ResourceKind::MountTalent, world.talent(sysName), sysName);
        lua_rawseti(L, -2, static_cast<int>(slot) + 1);
    }
    return 1;
}

// "CurrencyId or nil - идентификатор ресурса альтернативной валюты". Nil on a
// shard that charges nothing but ordinary money.
int mountGetTalentCurrency(lua_State* L) {
    const QString& sysName = mountsOf(L).stable().talentCurrency;
    if (sysName.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Currency,
                   worldOf(L).resources().intern(
                       ResourceKind::Currency, sysName,
                       ResourceInfo{.name = sysName, .sysName = sysName}));
    return 1;
}

// What one talent costs and what gates it. NB no name and no description: those
// are what the MountTalentId itself reports, exactly as every other resource id
// does, and repeating them here would be two places to disagree.
int mountGetTalentInfo(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::MountTalent);
    const FixtureMountTalent* const talent =
        asked != nullptr ? mountsOf(L).talent(asked->sysName) : nullptr;
    if (talent == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, talent->price);
    lua_setfield(L, -2, "price");
    if (!talent->unlock.isEmpty()) {
        pushResourceId(L, ResourceKind::Unlock,
                       worldOf(L).resources().intern(
                           ResourceKind::Unlock, talent->unlock,
                           ResourceInfo{.name = talent->unlock, .sysName = talent->unlock}));
        lua_setfield(L, -2, "unlock");
    }
    // Three lists, all "table (from 0)".
    for (const auto& [key, names, kind] :
         std::initializer_list<std::tuple<const char*, const QStringList*, ResourceKind>>{
             {"unlockItems", &talent->unlockItems, ResourceKind::Item},
             {"talentGroups", &talent->talentGroups, ResourceKind::MountTalentGroup},
             {"conflictGroups", &talent->conflictGroups, ResourceKind::MountTalentGroup}}) {
        lua_newtable(L);
        int at = 0;
        for (const QString& sysName : *names) {
            pushResourceId(L, kind,
                           worldOf(L).resources().intern(
                               kind, sysName,
                               ResourceInfo{.name = sysName, .sysName = sysName}));
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, key);
    }
    return 1;
}

// mount.SelectTalents( mountId, talents ) -- "таблица в которой ключем является
// номер слота, а значением идентификатор ресурса таланта, индексация с 1".
//
// Read whole, then handed to the world whole: a grid is one request, and the
// world refuses it as one (see MountWorld::selectTalents).
int mountSelectTalents(lua_State* L) {
    const std::optional<MountRef> ref = objectIdMountAt(L, 1);
    const FixtureMount* const mount = ref.has_value() ? mountsOf(L).at(ref->mount) : nullptr;
    if (mount == nullptr || lua_istable(L, 2) == 0)
        return 0;
    QStringList choice;
    for (std::size_t slot = 1; slot <= mount->talentSlots.size(); ++slot) {
        lua_rawgeti(L, 2, static_cast<int>(slot));
        const ResourceInfo* const talent = resourceIdAt(L, -1, ResourceKind::MountTalent);
        choice << (talent != nullptr ? talent->sysName : QString());
        lua_pop(L, 1);
    }
    if (mountsOf(L).selectTalents(ref->mount, choice) == MountWorld::TalentResult::Ok)
        worldOf(L).announceMountTalents(ref->mount);
    return 0;
}

// ---- the metamorph ----------------------------------------------------------

// "основное название ездового животного метаморфа... без имени его текущего
// облика" -- the animal's own name, and never the skin's, which is exactly what
// "без имени его текущего облика" rules out.
int mountGetMetamorphName(lua_State* L) {
    MountWorld& world = mountsOf(L);
    const std::optional<std::size_t> which = world.stable().metamorph;
    const FixtureMount* const mount = which.has_value() ? world.at(*which) : nullptr;
    if (mount == nullptr || mount->name.isEmpty())
        return 0; // "WString or nil ... если он есть"
    pushWString(L, mount->name);
    return 1;
}

// "table" with no nil in the card: a stable without a metamorph still has a
// price list, and an addon reading `info.switchCost` must not die on it.
int mountGetMetamorphBaseInfo(lua_State* L) {
    const FixtureStable& stable = mountsOf(L).stable();
    lua_newtable(L);
    lua_pushinteger(L, stable.metamorphSwitchCost);
    lua_setfield(L, -2, "switchCost");
    if (!stable.metamorphSwitchCurrency.isEmpty()) {
        pushResourceId(L, ResourceKind::Currency,
                       worldOf(L).resources().intern(
                           ResourceKind::Currency, stable.metamorphSwitchCurrency,
                           ResourceInfo{.name = stable.metamorphSwitchCurrency,
                                        .sysName = stable.metamorphSwitchCurrency}));
        // The docs spell it with a lower-case c in the middle
        // ("switchCostcurrencyId"), and the spelling IS the contract: an addon
        // reads the field the client writes, typo and all.
        lua_setfield(L, -2, "switchCostcurrencyId");
    }
    return 1;
}

int mountHasSwitchCost(lua_State* L) {
    const std::optional<MountSkinRef> ref = objectIdMountSkinAt(L, 1);
    const FixtureMount* const mount = ref.has_value() ? mountsOf(L).at(ref->mount) : nullptr;
    const FixtureMountSkin* const skin =
        mount != nullptr ? atOrNull(mount->skins, ref->skin) : nullptr;
    lua_pushboolean(L, skin != nullptr && skin->switchCost ? 1 : 0);
    return 1;
}

// ---- what somebody else is riding -------------------------------------------

// mount.GetUnitMountHealth( unitId ).
//
// It RAISES on a non-player, which is not in the card: the shipped TargetMountHP
// says so in its own comment ("выбрасывает ошибку, если объект - не Player") and
// guards every call with unit.IsPlayer because of it. An emulator that answered
// nil there would let an addon ship without the guard.
int mountGetUnitMountHealth(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    const WorldRoster::UnitSlot* const slot =
        id.has_value() ? worldOf(L).roster().find(*id) : nullptr;
    if (slot == nullptr || !slot->unit.player) {
        luaL_argerror(L, 1, "a player is expected");
        std::unreachable();
    }
    MountWorld& world = mountsOf(L);
    // The avatar's animal is a real one in the stable, with a level whose stats
    // say how much health it has; anybody else's is two numbers the fixture
    // gives their unit, because two numbers is all the client shows of it.
    if (slot->id == worldOf(L).roster().avatarId()) {
        const std::optional<std::size_t> active = world.active();
        const FixtureMount* const mount = active.has_value() ? world.at(*active) : nullptr;
        if (mount == nullptr || mount->currentLevelStats.health <= 0)
            return 0; // "если есть маунт" -- on foot is no table at all
        const int limit = mount->currentLevelStats.health;
        lua_newtable(L);
        lua_pushinteger(L, std::clamp(mount->health.value_or(limit), 0, limit));
        lua_setfield(L, -2, "health");
        lua_pushinteger(L, limit);
        lua_setfield(L, -2, "healthLimit");
        return 1;
    }
    if (slot->unit.mountHealthLimit <= 0)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, slot->unit.mountHealth);
    lua_setfield(L, -2, "health");
    lua_pushinteger(L, slot->unit.mountHealthLimit);
    lua_setfield(L, -2, "healthLimit");
    return 1;
}

// "ValuedObject - экземпляр ValuedObject" for a mount, which is what a
// ValuedText substitutes when a line of prose names the animal.
int mountGetValuedObject(lua_State* L) {
    const std::optional<MountRef> ref = objectIdMountAt(L, 1);
    if (!ref.has_value() || mountsOf(L).at(ref->mount) == nullptr)
        return 0;
    pushValuedObject(L, ValuedObjectContents{.type = ValuedObjectType::Mount, .subject = *ref});
    return 1;
}

// "nil or table of ObjectId - список[1, n]... nil если список пуст". The
// client's context actions are one list with a flag on each saying where it came
// from (avatar.GetContextActions reads the same list with `withMount`), so this
// is that list filtered rather than a second one.
int mountGetActiveContextActions(lua_State* L) {
    int at = 1;
    lua_newtable(L);
    for (const auto& action : worldOf(L).contextActions()) {
        if (!action.info.fromMount)
            continue;
        pushSheetId(L, SheetList::ContextAction, action.index);
        lua_rawseti(L, -2, at++);
    }
    if (at == 1) {
        lua_pop(L, 1);
        return 0; // "nil если список пуст"
    }
    return 1;
}

} // namespace

void installMountLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installLibrary(L, "mount",
                   {{"GetMounts", mountGetMounts},
                    {"GetInfo", mountGetInfo},
                    {"IsMountExist", mountIsMountExist},
                    {"IsStableExist", mountIsStableExist},
                    {"GetStableInfo", mountGetStableInfo},
                    {"GetMountSkins", mountGetMountSkins},
                    {"GetSkinInfo", mountGetSkinInfo},
                    {"GetActive", mountSingledOut<&FixtureStable::active>},
                    {"GetExoMount", mountSingledOut<&FixtureStable::exoMount>},
                    {"GetMetamorph", mountSingledOut<&FixtureStable::metamorph>},
                    {"GetActiveSkin", mountGetActiveSkin},
                    {"GetActiveSatiation", mountGetActiveSatiation},
                    {"GetActiveTimeLeftMs", mountGetActiveTimeLeftMs},
                    {"Ride", mountRide},
                    {"Dismount", mountDismount},
                    {"Feed", mountFeed},
                    {"SetSkin", mountSetSkin},
                    {"SetMetamorphSkin", mountSetMetamorphSkin},
                    {"GetAvailableTalents", mountGetAvailableTalents},
                    {"GetSelectedTalents", mountGetSelectedTalents},
                    {"GetActiveContextActions", mountGetActiveContextActions},
                    {"GetTalentCurrency", mountGetTalentCurrency},
                    {"GetTalentInfo", mountGetTalentInfo},
                    {"SelectTalents", mountSelectTalents},
                    {"HasSwitchCost", mountHasSwitchCost},
                    {"GetMetamorphBaseInfo", mountGetMetamorphBaseInfo},
                    {"GetMetamorphName", mountGetMetamorphName},
                    {"GetValuedObject", mountGetValuedObject},
                    {"GetUnitMountHealth", mountGetUnitMountHealth}});
}

} // namespace aoui::emu
