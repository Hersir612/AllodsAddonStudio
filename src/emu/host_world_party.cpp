// The party half of the world: what group.* and raid.* redraw (members,
// ready checks), the actions a unit menu offers (create, disband, leave,
// kick), the loot scheme, and the legacy bag query
// avatar.GetInventoryItemIds. Split from
// host_world.cpp; the bodies are verbatim.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <QString>
#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/host_world_parts.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {

std::optional<SlotId> uniqueIdSlotAt(lua_State* L, int at) {
    const auto value = uniqueIdValueAt(L, at);
    if (!value || !std::in_range<std::uint32_t>(*value - 1))
        return std::nullopt;
    return static_cast<SlotId>(*value - 1);
}

namespace {

// avatar.GetInventoryItemIds() -- the pre-containerLib spelling of the bag.
// PicCastbar reads the avatar's bag with it; the client answers both spellings,
// so this is the same list containerLib.GetItems( ITEM_CONT_INVENTORY ) gives.
int avatarGetInventoryItemIds(lua_State* L) {
    const ItemWorld& items = hostOf(L).items();
    lua_newtable(L);
    int at = 0;
    for (const auto& [slot, id] : items.contentsOf(ItemContainer::Inventory)) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = id}});
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// ---- group.* / raid.* ------------------------------------------------------

// The creature a UniqueId, an ObjectId or a name refers to (defined with the
// raid functions, where the docs spell the three forms out).
[[nodiscard]] const WorldRoster::UnitSlot* memberAtImpl(lua_State* L, int at);
inline const WorldRoster::UnitSlot* memberAt(lua_State* L, int at) {
    return memberAtImpl(L, at);
}

// The avatar's own party: the fixture's group, or -- when it is in a raid --
// the raid's first subgroup, which is where the client puts the avatar. There
// is no third state in the game where a raider is also in a party of its own.
[[nodiscard]] std::vector<const WorldRoster::UnitSlot*> avatarsParty(const WorldRoster& roster) {
    return roster.raidGroupCount().has_value() ? roster.raidGroup(0)
                                               : roster.withRole(Role::Group);
}

// These indices refer to GetMembers: avatar first, then its own party.
[[nodiscard]] std::vector<const WorldRoster::UnitSlot*> groupSeats(const WorldRoster& roster) {
    auto seats = avatarsParty(roster);
    if (!seats.empty())
        seats.insert(seats.begin(), roster.find(roster.avatarId()));
    return seats;
}

int groupGetLeaderIndex(lua_State* L) {
    const auto& host = hostOf(L);
    const auto seats = groupSeats(host.roster());
    for (const auto& [at, member] : std::views::enumerate(seats))
        if (member->id == host.leaderOf(WorldHost::Party::Group)) {
            lua_pushinteger(L, static_cast<lua_Integer>(at) + 1);
            return 1;
        }
    return 0;
}

// group.GetMemberNameByIndex( index ) -- the name at a 1-based place in the
// party, without building the whole member table for one string.
int groupGetMemberNameByIndex(lua_State* L) {
    const int wanted = indexArgument(L, 1);
    const std::vector<const WorldRoster::UnitSlot*> live = groupSeats(hostOf(L).roster());
    // "1-based place": place 1 is element 0, and place 0 is nobody. The zero
    // goes first so the subtraction below cannot run off the bottom of int.
    if (wanted < 1)
        return 0;
    const WorldRoster::UnitSlot* const* const seat = atOrNull(live, wanted - 1);
    if (seat == nullptr)
        return 0;
    pushWString(L, (*seat)->unit.name);
    return 1;
}

int groupIsExist(lua_State* L) {
    lua_pushboolean(L, avatarsParty(hostOf(L).roster()).empty() ? 0 : 1);
    return 1;
}

// The value the docs describe for one group member: a table, not a bare id.
// Getting this wrong is invisible until an addon indexes it -- ModernUI's party
// frame reads `m.id` off every member -- and then it is an error inside a
// handler, far from the cause.
void pushGroupMember(lua_State* L, SlotId slot, const FixtureUnit& unit) {
    lua_newtable(L);
    pushWString(L, unit.name);
    lua_setfield(L, -2, "name");
    const auto* state = unit.farFromParty ? "GROUP_MEMBER_STATE_FAR"
                        : unit.afk        ? "GROUP_MEMBER_STATE_AFK"
                                          : "GROUP_MEMBER_STATE_NEAR";
    lua_getglobal(L, unit.player ? state : "GROUP_MEMBER_STATE_MERC");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushnumber(L, 0);
    }
    lua_setfield(L, -2, "state");
    lua_pushboolean(L, unit.inCombat ? 1 : 0);
    lua_setfield(L, -2, "isInCombat");
    pushObjectId(L, slot);
    lua_setfield(L, -2, "id");
    if (unit.player) {
        pushUniqueId(L, slot);
        lua_setfield(L, -2, "uniqueId");
    }
    // The rest of GroupGetMemberInfo.md's card, which the raid's already had.
    // Without className a meter colours nobody: TetraMeter maps it to its
    // class palette and painted the whole group UNKNOWN grey. "string or nil"
    // -- a unit the fixture gives no class has none, rather than an empty one.
    lua_pushinteger(L, unit.level);
    lua_setfield(L, -2, "level");
    if (!unit.className.isEmpty()) {
        pushLuaText(L, unit.className);
        lua_setfield(L, -2, "className");
    }
    if (!unit.classLabel.isEmpty()) {
        pushWString(L, unit.classLabel);
        lua_setfield(L, -2, "classLocalName");
    }
}

int groupGetMembers(lua_State* L) {
    WorldHost& host = hostOf(L);
    const std::vector<const WorldRoster::UnitSlot*> members = avatarsParty(host.roster());
    if (members.empty()) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    int at = 0;
    // The avatar is always first, then the others in fixture order.
    pushGroupMember(L, host.roster().avatarId(), host.avatar());
    lua_rawseti(L, -2, ++at);
    for (const WorldRoster::UnitSlot* const member : members) {
        pushGroupMember(L, member->id, member->unit);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// Every lookup shares the same membership boundary and ordering as GetMembers.
// A visible target and a member of another raid subgroup both have valid ids.
[[nodiscard]] const WorldRoster::UnitSlot* groupMemberAt(lua_State* L) {
    const auto* member = memberAt(L, 1);
    return member && std::ranges::contains(groupSeats(hostOf(L).roster()), member) ? member
                                                                                   : nullptr;
}

int pushMemberInfo(lua_State* L, const WorldRoster::UnitSlot* member) {
    if (member)
        pushGroupMember(L, member->id, member->unit);
    else
        lua_pushnil(L);
    return 1;
}

int groupGetMemberInfo(lua_State* L) {
    return pushMemberInfo(L, groupMemberAt(L));
}

int groupGetMemberInfoByIndex(lua_State* L) {
    const int wanted = indexArgument(L, 1);
    if (wanted < 1 || std::cmp_greater(wanted, WorldHost::kRaidGroupSize))
        return pushMemberInfo(L, nullptr);
    const auto seats = groupSeats(hostOf(L).roster());
    const auto* seat = atOrNull(seats, wanted - 1);
    return pushMemberInfo(L, seat ? *seat : nullptr);
}

int groupIsCreatureInGroup(lua_State* L) {
    lua_pushboolean(L, groupMemberAt(L) != nullptr ? 1 : 0);
    return 1;
}

// ---- raid.* ----------------------------------------------------------------

// The state constants are numbers the API wall already declared; reading them
// back keeps one set of values in the run rather than two.
void pushStateConstant(lua_State* L, const char* name) {
    lua_getglobal(L, name);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushnumber(L, 0);
    }
}

// raid.GetMemberInfo / the entries of raid.GetMembers: the same card, field for
// field as RaidGetMemberInfo.md describes it.
void pushRaidMember(lua_State* L, const WorldRoster::UnitSlot& slot) {
    lua_newtable(L);
    pushObjectId(L, slot.id);
    lua_setfield(L, -2, "id");
    pushUniqueId(L, slot.id);
    lua_setfield(L, -2, "uniqueId");
    pushWString(L, slot.unit.name);
    lua_setfield(L, -2, "name");
    pushLuaText(L, slot.unit.className);
    lua_setfield(L, -2, "className");
    pushWString(L, slot.unit.classLabel);
    lua_setfield(L, -2, "classLocalName");
    lua_pushinteger(L, slot.unit.level);
    lua_setfield(L, -2, "level");
    pushStateConstant(L, slot.unit.farFromParty ? "RAID_MEMBER_STATE_FAR"
                         : slot.unit.afk        ? "RAID_MEMBER_STATE_AFK"
                                                : "RAID_MEMBER_STATE_NEAR");
    lua_setfield(L, -2, "state");
    lua_pushboolean(L, slot.unit.inCombat ? 1 : 0);
    lua_setfield(L, -2, "isInCombat");
}

int raidIsExist(lua_State* L) {
    lua_pushboolean(L, hostOf(L).roster().raidGroupCount().has_value() ? 1 : 0);
    return 1;
}

// "table: список групп входящих в рейд" -- a list of groups, each a list of
// member cards. Not a flat list of players: the grouping is what a raid frame
// draws, and flattening it here would make every addon invent it back.
int raidGetMembers(lua_State* L) {
    const WorldRoster& roster = hostOf(L).roster();
    const std::optional<int> groups = roster.raidGroupCount();
    if (!groups.has_value())
        return 0; // "Если аватар не состоит в рейде, то вызов считается ошибкой"
    lua_newtable(L);
    for (int group = 0; group < *groups; ++group) {
        lua_newtable(L);
        int at = 0;
        // The avatar is a raider like any other, and it is in the first group:
        // the fixture lists the others, the roster knows where it stands.
        if (group == 0) {
            pushRaidMember(L, *roster.find(roster.avatarId()));
            lua_rawseti(L, -2, ++at);
        }
        for (const WorldRoster::UnitSlot* const member : roster.raidGroup(group)) {
            pushRaidMember(L, *member);
            lua_rawseti(L, -2, ++at);
        }
        lua_rawseti(L, -2, group + 1);
    }
    return 1;
}

// "memberId: WString / UniqueId / ObjectId" -- all three forms are in use
// across the corpus, so all three resolve. Declared in host_world.h: the party
// libraries are split across two files and both take these three forms.
const WorldRoster::UnitSlot* memberAtImpl(lua_State* L, int at) {
    const WorldRoster& roster = hostOf(L).roster();
    if (const auto unit = objectIdUnitAt(L, at))
        return roster.find(*unit);
    if (const auto slot = uniqueIdSlotAt(L, at))
        return roster.find(*slot);
    if (const auto name = asText(L, at)) {
        for (const WorldRoster::UnitSlot* const slot : roster.live())
            if (slot->unit.name == *name)
                return slot;
    }
    return nullptr;
}

int raidGetMemberInfo(lua_State* L) {
    const WorldRoster::UnitSlot* const member = memberAt(L, 1);
    const auto& roster = hostOf(L).roster();
    if (!member || !roster.raidGroupCount() ||
        (member->role != Role::Raid && member->id != roster.avatarId()))
        return 0;
    pushRaidMember(L, *member);
    return 1;
}

int raidGetMaxGroupCount(lua_State* L) {
    const std::optional<int> groups = hostOf(L).roster().raidGroupCount();
    if (!groups.has_value()) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, *groups);
    return 1;
}

// ---- the actions a menu offers ---------------------------------------------
// Each one changes the roster and lets the world announce it. An addon's unit
// menu is mostly these, and until now every entry led to a stub: the branch
// that greys out "Kick" when it cannot was the only one a run ever exercised.

template <WorldHost::RaidSize Size>
int raidCreate(lua_State* L) {
    hostOf(L).createRaid(Size);
    return 0;
}

int raidDisband(lua_State* L) {
    hostOf(L).disbandRaid();
    return 0;
}

int lootCanSetScheme(lua_State* L) {
    const auto& roster = hostOf(L).roster();
    lua_pushboolean(L, !avatarsParty(roster).empty() || roster.raidGroupCount() ? 1 : 0);
    return 1;
}

// Which slice of a poll a library reports. group.GetReadyCheckInfo describes
// the avatar's own group; raid.GetReadyCheckInfo describes every raider. One
// poll underneath either way -- the client runs one at a time.
enum class CheckScope : std::uint8_t { AvatarsGroup, WholeRaid };

// The ready check as the docs describe it: isInProgress, remainingTimeMs,
// initiatorId and the members' answers, indexed from zero. Absent before the
// first poll ("nil если его не было") and readable after one ends, because an
// addon reads the answers off a finished check.
template <CheckScope Scope>
int readyCheckInfo(lua_State* L) {
    WorldHost& host = hostOf(L);
    const std::optional<WorldHost::ReadyCheck>& check = host.readyCheck();
    if (!check || (Scope == CheckScope::WholeRaid && !host.roster().raidGroupCount())) {
        lua_pushnil(L);
        return 1;
    }

    // Who this library speaks for. The avatar is in both slices.
    std::vector<const WorldRoster::UnitSlot*> mine;
    if constexpr (Scope == CheckScope::AvatarsGroup) {
        mine = avatarsParty(host.roster());
    } else {
        for (int group = 0; group < *host.roster().raidGroupCount(); ++group) {
            const std::vector<const WorldRoster::UnitSlot*> members =
                host.roster().raidGroup(group);
            mine.insert(mine.end(), members.begin(), members.end());
        }
    }
    const auto inScope = [&mine, &host](SlotId id) {
        return id == host.roster().avatarId() ||
               std::ranges::any_of(mine, [id](const WorldRoster::UnitSlot* s) {
                   return s->id == id;
               });
    };

    lua_newtable(L);
    lua_pushboolean(L, check->inProgress ? 1 : 0);
    lua_setfield(L, -2, "isInProgress");
    // Never negative: a finished poll has no time left, and an addon that
    // formats this into a countdown would print a minus sign forever.
    lua_pushinteger(L, host.readyCheckRemainingMs());
    lua_setfield(L, -2, "remainingTimeMs");
    pushUniqueId(L, check->initiator);
    lua_setfield(L, -2, "initiatorId");

    lua_newtable(L);
    int at = -1; // "таблица, индексированная [0..]"
    for (const auto& [id, answer] : check->members) {
        if (!inScope(id))
            continue;
        lua_newtable(L);
        pushUniqueId(L, id);
        lua_setfield(L, -2, "uniqueId");
        lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(answer)));
        lua_setfield(L, -2, "state");
        lua_rawseti(L, -2, ++at);
    }
    lua_setfield(L, -2, "members");
    return 1;
}

template <CheckScope Scope>
int readyCheckStart(lua_State* L) {
    if (Scope == CheckScope::AvatarsGroup || hostOf(L).roster().raidGroupCount())
        hostOf(L).startReadyCheck();
    return 0;
}

template <CheckScope Scope>
int readyCheckReport(lua_State* L) {
    if (Scope == CheckScope::WholeRaid && !hostOf(L).roster().raidGroupCount())
        return 0;
    // "ready: boolean". Anything else the client would read as false.
    hostOf(L).reportReadyCheck(lua_toboolean(L, 1) != 0 ? WorldHost::Ready::Yes
                                                        : WorldHost::Ready::No);
    return 0;
}

// The loot scheme the group is on. Kept because an addon reads back what it
// set -- a setter that forgets is worse than one that refuses.
int lootSetScheme(lua_State* L) {
    hostOf(L).setLootScheme(intArgumentOr(L, 1, 0));
    return 0;
}

int lootGetScheme(lua_State* L) {
    lua_pushinteger(L, hostOf(L).lootScheme());
    return 1;
}

int lootSetMinQuality(lua_State* L) {
    hostOf(L).setLootMinQuality(intArgumentOr(L, 1, 0));
    return 0;
}

int lootGetMinQuality(lua_State* L) {
    lua_pushinteger(L, hostOf(L).lootMinQuality());
    return 1;
}

// Whether a player is in the avatar's raid at all, and in its own subgroup.
enum class Scope : std::uint8_t { WholeRaid, AvatarsGroup };

template <Scope Where>
int raidHasPlayer(lua_State* L) {
    const WorldRoster& roster = hostOf(L).roster();
    const WorldRoster::UnitSlot* const member = memberAt(L, 1);
    bool inside = member != nullptr && roster.raidGroupCount().has_value() &&
                  (member->role == Role::Raid || member->id == roster.avatarId());
    if (inside && Where == Scope::AvatarsGroup)
        inside = member->id == roster.avatarId() || member->raidGroup == 0;
    lua_pushboolean(L, inside ? 1 : 0);
    return 1;
}

} // namespace

const WorldRoster::UnitSlot* memberAt(lua_State* L, int at) { return memberAtImpl(L, at); }

void installWorldPartyLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    // NB no family.IsExist here any more: host_rest.cpp answers it from the
    // friend list, which is where the spouse actually is.
    installLibrary(L, "group",
                   {{"IsExist", groupIsExist},
                    {"GetMembers", groupGetMembers},
                    {"GetMemberInfo", groupGetMemberInfo},
                    {"GetMemberInfoByIndex", groupGetMemberInfoByIndex},
                    {"IsValid", groupIsExist},
                    {"IsCreatureInGroup", groupIsCreatureInGroup},
                    {"GetReadyCheckInfo", readyCheckInfo<CheckScope::AvatarsGroup>},
                    {"StartReadyCheck", readyCheckStart<CheckScope::AvatarsGroup>},
                    {"ReportReadyCheck", readyCheckReport<CheckScope::AvatarsGroup>}});
    installLibrary(L, "loot",
                   {{"SetLootScheme", lootSetScheme},
                    {"GetLootScheme", lootGetScheme},
                    {"CanSetLootScheme", lootCanSetScheme},
                    {"SetMinItemQualityForLootScheme", lootSetMinQuality},
                    {"GetMinItemQualityForLootScheme", lootGetMinQuality}});
    installLibrary(L, "raid",
                   {{"IsExist", raidIsExist},
                    {"GetMembers", raidGetMembers},
                    {"GetMemberInfo", raidGetMemberInfo},
                    {"GetMaxGroupCount", raidGetMaxGroupCount},
                    {"IsPlayerInAvatarsRaid", raidHasPlayer<Scope::WholeRaid>},
                    {"IsPlayerInAvatarsRaidGroup", raidHasPlayer<Scope::AvatarsGroup>},
                    {"Create", raidCreate<WorldHost::RaidSize::Full>},
                    {"CreateSmall", raidCreate<WorldHost::RaidSize::Small>},
                    {"Disband", raidDisband},
                    {"GetReadyCheckInfo", readyCheckInfo<CheckScope::WholeRaid>},
                    {"StartReadyCheck", readyCheckStart<CheckScope::WholeRaid>},
                    {"ReportReadyCheck", readyCheckReport<CheckScope::WholeRaid>}});
    // NB no matchMaking here any more: this file used to answer three of its
    // calls over "the avatar is in no battle", and host_queue.cpp answers the
    // whole library over a world that can be in one.
    // Undocumented, and real: see resources/emu/api_names_extra.txt.
    //
    // (What stood here was a sentence about the spell book not being modelled,
    // left behind when the spell registrations moved to host_spells.cpp. It
    // described no line under it any more -- host_spells.cpp is 1300 lines over
    // a real book -- so it was describing the group pair, wrongly.)
    installLibrary(L, "group", {{"GetLeaderIndex", groupGetLeaderIndex},
                                {"GetMemberNameByIndex", groupGetMemberNameByIndex}});
    // The auction house. Nothing here runs one, and every answer is what the
    // client gives a player who has not searched: no search is running, no lots
    // are listed, and no id names one. Search itself is accepted and changes
    // nothing -- a writer that refused would be a lie, and one that pretended to
    // find lots would invent a market.
    // The rest of auction.* is host_catalogues.cpp's. What stays here is the one
    // question about a round trip that is over before it began: a run has no
    // server to be waiting on, so no search is ever in progress.
    installLibrary(L, "avatar", {{"GetInventoryItemIds", avatarGetInventoryItemIds}});
}

} // namespace aoui::emu
