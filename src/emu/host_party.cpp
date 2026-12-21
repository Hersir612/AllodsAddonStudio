#include "emu/host_party.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>
#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_vm.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

using Party = WorldHost::Party;
using RaidRight = WorldHost::RaidRight;
using RightChange = WorldHost::RightChange;

// The two rights the docs name. A STRING family in the constant list, so the
// name is what a fixture writes and what a caller compares; the number comes
// from the API wall, and the host resolves one to the other the way every
// keyed-by-constant table in this emulator does.
constexpr std::array<const char*, 2> kRaidRightNames{"RAID_MEMBER_RIGHT_LEADER_HELPER",
                                                     "RAID_MEMBER_RIGHT_LOOT_MASTER"};

// The right named by the constant at `at`, or nothing when the value is not one
// of the two. Compared by NUMBER, because that is what the caller passes: the
// card types the argument "number (enum RAID_MEMBER_RIGHT_...)".
[[nodiscard]] std::optional<RaidRight> rightAt(lua_State* L, int at) {
    if (lua_isnumber(L, at) == 0)
        return {};
    const std::int64_t asked = int64FromStack(L, at);
    for (auto right : {RaidRight::Helper, RaidRight::LootMaster}) {
        lua_getglobal(L, enumName(kRaidRightNames, right));
        const bool same = lua_isnumber(L, -1) != 0 && int64FromStack(L, -1) == asked;
        lua_pop(L, 1);
        if (same)
            return right;
    }
    return {};
}

// Whether the avatar is in a raid at all. Half of raid.* is an error outside
// one, and the client answers those by doing nothing.
[[nodiscard]] bool inRaid(lua_State* L) {
    return worldOf(L).roster().raidGroupCount().has_value();
}

[[nodiscard]] bool partyExists(const WorldRoster& roster, Party which) {
    if (roster.raidGroupCount())
        return which == Party::Raid || !roster.raidGroup(0).empty();
    return which == Party::Group && !roster.withRole(Role::Group).empty();
}

// A member of THIS party, or null. A raid call handed a group-only member is
// the same mistake as one handed a stranger, and the client does nothing for
// either.
[[nodiscard]] const WorldRoster::UnitSlot* partyMemberAt(lua_State* L, Party which, int at) {
    const WorldRoster& roster = worldOf(L).roster();
    const WorldRoster::UnitSlot* const member = memberAt(L, at);
    if (!member || !partyExists(roster, which))
        return nullptr;
    if (member->id == roster.avatarId())
        return member;
    if (which == Party::Group && roster.raidGroupCount())
        return member->role == Role::Raid && member->raidGroup == 0 ? member : nullptr;
    const Role wanted = which == Party::Group ? Role::Group : Role::Raid;
    return member->role == wanted ? member : nullptr;
}

// ---- who leads, and who may do what -----------------------------------------

template <Party Which>
int partyGetLeader(lua_State* L) {
    const WorldHost& world = worldOf(L);
    if (!partyExists(world.roster(), Which))
        return 0;
    pushUniqueId(L, world.leaderOf(Which));
    return 1;
}

template <Party Which>
int partyIsLeader(lua_State* L) {
    const auto& world = worldOf(L);
    const auto& roster = world.roster();
    const auto* member = lua_isnoneornil(L, 1) ? roster.find(roster.avatarId()) : memberAt(L, 1);
    const bool leads = member && partyExists(roster, Which) && member->id == world.leaderOf(Which);
    lua_pushboolean(L, leads ? 1 : 0);
    return 1;
}

// group.SetLeader / raid.ChangeLeader -- "будучи лидером группы назначить на
// эту роль другого персонажа ИЗ ГРУППЫ", so three things have to hold: the
// avatar leads, the new leader is in the party, and it is somebody else.
template <Party Which>
int partySetLeader(lua_State* L) {
    const WorldRoster::UnitSlot* const member = partyMemberAt(L, Which, 1);
    if (member)
        worldOf(L).changeLeader(Which, member->id);
    return 0;
}

// "table: список прав (может быть пустым)", keyed by RAID_MEMBER_RIGHT_...
//
// Read from the member rather than assumed of the leader: raid.AddRight is what
// puts one there, and a hard-wired answer would have made the writer invisible.
int raidGetMemberRights(lua_State* L) {
    const WorldRoster::UnitSlot* const member = partyMemberAt(L, Party::Raid, 1);
    lua_newtable(L);
    if (member == nullptr)
        return 1;
    for (const QString& right : member->unit.raidRights) {
        lua_getglobal(L, right.toUtf8().constData());
        if (lua_isnumber(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    return 1;
}

// Everybody carrying RAID_MEMBER_RIGHT_LEADER_HELPER -- derived from the rights
// rather than kept beside them, so a helper the leader just appointed is in the
// list without anything else being told.
int raidGetLeaderHelpers(lua_State* L) {
    lua_newtable(L);
    if (!inRaid(L))
        return 1;
    int at = 0;
    for (const WorldRoster::UnitSlot* const slot : worldOf(L).roster().live()) {
        if (!worldOf(L).hasRaidRight(slot->id, RaidRight::Helper))
            continue;
        pushUniqueId(L, slot->id);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// "Уникальный идентификатор может быть ПУСТЫМ в случае отсутствия
// ответственного" -- and the loot master is whoever holds the right, for the
// same reason the helpers are.
int raidGetLootMaster(lua_State* L) {
    if (!inRaid(L))
        return 0;
    for (const WorldRoster::UnitSlot* const slot : worldOf(L).roster().live())
        if (worldOf(L).hasRaidRight(slot->id, RaidRight::LootMaster)) {
            pushUniqueId(L, slot->id);
            return 1;
        }
    return 0;
}

template <RightChange Which>
int raidChangeRight(lua_State* L) {
    const auto* member = partyMemberAt(L, Party::Raid, 1);
    const auto right = rightAt(L, 2);
    if (member && right)
        worldOf(L).changeRaidRight(member->id, *right, Which);
    return 0;
}

int raidMoveMemberToGroup(lua_State* L) {
    if (const auto* member = partyMemberAt(L, Party::Raid, 1))
        worldOf(L).moveRaidMember(member->id, indexArgument(L, 2));
    return 0;
}

int raidIsolateMember(lua_State* L) {
    const auto* member = partyMemberAt(L, Party::Raid, 1);
    auto& world = worldOf(L);
    const auto groups = world.roster().raidGroupCount().value_or(0);
    if (!member || !world.canCommand(Party::Raid))
        return 0;
    // The avatar always occupies the first subgroup.
    for (int group = 1; group < groups; ++group) {
        if (world.roster().raidGroup(group).empty()) {
            world.moveRaidMember(member->id, group, WorldHost::RaidMove::Isolate);
            break;
        }
    }
    return 0;
}

int raidSwapMembers(lua_State* L) {
    const auto* first = partyMemberAt(L, Party::Raid, 1);
    const auto* second = partyMemberAt(L, Party::Raid, 2);
    if (first && second)
        worldOf(L).swapRaidMembers(first->id, second->id);
    return 0;
}

[[nodiscard]] bool mayLeave(const WorldHost& world, Party which) {
    if (which == Party::Raid)
        return world.roster().raidGroupCount() &&
               world.leaderOf(which) !=
                   world.roster().avatarId(); // ENUM_RAID_FAILED_LEADER_CANT_LEAVE
    return !world.roster().raidGroupCount() && !world.roster().withRole(Role::Group).empty();
}

template <Party Which>
int partyCanLeave(lua_State* L) {
    lua_pushboolean(L, mayLeave(worldOf(L), Which) ? 1 : 0);
    return 1;
}

template <Party Which>
int partyLeave(lua_State* L) {
    auto& world = worldOf(L);
    if (!mayLeave(world, Which)) {
        if (Which == Party::Raid && inRaid(L))
            world.fireEvent(
                "EVENT_RAID_FAILED",
                EventPayload().set("sysReason", Ascii{.text = QStringLiteral(
                                                          "ENUM_RAID_FAILED_LEADER_CANT_LEAVE")}));
        return 0;
    }
    world.leaveParty(Which);
    return 0;
}

template <Party Which>
int partyCanKick(lua_State* L) {
    lua_pushboolean(L, worldOf(L).canCommand(Which) ? 1 : 0);
    return 1;
}

template <Party Which>
int memberKick(lua_State* L) {
    auto& world = worldOf(L);
    const auto* member = partyMemberAt(L, Which, 1);
    const bool target = member && member->id != world.roster().avatarId() && member->unit.player;
    if (target && world.canCommand(Which)) {
        world.removeMember(member->id);
        return 0;
    }
    if constexpr (Which == Party::Group) {
        const auto reason =
            !mayLeave(world, Which) ? QStringLiteral("ENUM_GROUP_KICK_FAILED_NOT_IN_GROUP")
            : !target ? QStringLiteral("ENUM_GROUP_KICK_FAILED_OTHER_PLAYER_NOT_IN_GROUP")
                      : QStringLiteral("ENUM_GROUP_KICK_FAILED_NOT_LEADER");
        world.fireEvent("EVENT_GROUP_KICK_FAILED",
                        EventPayload()
                            .set("name", Wide{.text = asText(L, 1).value_or(QString())})
                            .set("sysReason", Ascii{.text = reason}));
    } else {
        const auto reason = target ? QStringLiteral("ENUM_RAID_FAILED_NOT_ENOUGH_RIGHTS")
                                   : QStringLiteral("ENUM_RAID_FAILED_PLAYER_IS_NOT_IN_RAID");
        world.fireEvent("EVENT_RAID_FAILED",
                        EventPayload().set("sysReason", Ascii{.text = reason}));
    }
    return 0;
}

[[nodiscard]] bool hasInviteSpace(const WorldHost& world, Party which) {
    const auto& roster = world.roster();
    if (which == Party::Group)
        return roster.withRole(Role::Group).size() + 1 < WorldHost::kRaidGroupSize;
    const auto count = roster.raidGroupCount().value_or(0);
    for (int group = 0; group < count; ++group)
        if (roster.raidGroup(group).size() + (group == 0 ? 1U : 0U) < WorldHost::kRaidGroupSize)
            return true;
    return false;
}

[[nodiscard]] bool mayInvite(const WorldHost& world, Party which) {
    if (which == Party::Group && !world.roster().raidGroupCount() &&
        world.roster().withRole(Role::Group).empty())
        return true;
    return world.canCommand(which) && hasInviteSpace(world, which);
}

[[nodiscard]] bool alreadyMember(const WorldRoster::UnitSlot& slot) {
    return slot.role == Role::Avatar || slot.role == Role::Group || slot.role == Role::Raid;
}

template <Party Which>
int partyCanInvite(lua_State* L) {
    bool allowed = mayInvite(worldOf(L), Which);
    if (Which == Party::Raid && !lua_isnoneornil(L, 1)) {
        const auto* unit = memberAt(L, 1);
        allowed = allowed && unit && unit->unit.player && !alreadyMember(*unit);
    }
    lua_pushboolean(L, allowed ? 1 : 0);
    return 1;
}

int raidGetLeaderName(lua_State* L) {
    const auto& world = worldOf(L);
    pushWString(L, world.roster().find(world.leaderOf(Party::Raid))->unit.name);
    return 1;
}

int raidMapVarsSaveResponse(lua_State* L) {
    static_cast<void>(worldOf(L).answerMapVars(lua_toboolean(L, 1) != 0));
    return 0;
}

// ---- being asked, and asking ------------------------------------------------

// "Есть ли активное приглашение" plus the two names -- and the names are EMPTY
// STRINGS when there is none, not absent: the card says so, and the example
// reads `.invited` off the record without checking the record itself.
template <Party Which>
int partyGetInviteInfo(lua_State* L) {
    const FixturePartyInvite& invite = worldOf(L).inviteTo(Which);
    lua_newtable(L);
    lua_pushboolean(L, invite.inviterName.isEmpty() ? 0 : 1);
    lua_setfield(L, -2, "invited");
    pushWString(L, invite.inviterName);
    lua_setfield(L, -2, "inviterName");
    pushWString(L, invite.inviterShard);
    lua_setfield(L, -2, "inviterShardName");
    return 1;
}

// "Вызов функции в отсутствии приглашения считается ошибкой" -- and answering
// takes the invitation away, which is what makes the SECOND call that error
// rather than a second join.
enum class Answer : std::uint8_t { Accept, Decline };

template <Party Which, Answer How>
int partyAnswerInvite(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (world.inviteTo(Which).inviterName.isEmpty())
        return 0;
    world.answerInvite(Which);
    world.fireEvent(Which == Party::Group ? "EVENT_GROUP_INVITE_END" : "EVENT_RAID_INVITE_END");
    if constexpr (How == Answer::Accept)
        world.fireEvent(Which == Party::Group ? "EVENT_GROUP_CHANGED" : "EVENT_RAID_CHANGED");
    return 0;
}

// The other direction. Nothing in the API reads an outgoing invitation back --
// it lives on the other player's screen -- so the run holds it for the same
// reason it holds a selection, and refuses the two invitations the client
// refuses: one to somebody already in the party, and one to the avatar itself.
enum class InviteBy : std::uint8_t { ObjectId, Name };

template <Party Which, InviteBy How>
int partyInvite(lua_State* L) {
    WorldHost& world = worldOf(L);
    QString name;
    if constexpr (How == InviteBy::Name) {
        name = asText(L, 1).value_or(QString());
    } else if (const WorldRoster::UnitSlot* const unit = memberAt(L, 1); unit != nullptr) {
        name = unit->unit.name;
    }
    if (name.isEmpty())
        return 0;
    const WorldRoster::UnitSlot* const known = unitNamed(L, name);
    if ((known && alreadyMember(*known)) || !mayInvite(world, Which)) {
        if constexpr (Which == Party::Group) {
            const auto reason = known && known->role == Role::Avatar
                                    ? QStringLiteral("ENUM_GROUP_INVITE_FAILED_CANT_INVITE_SELF")
                                : known && alreadyMember(*known)
                                    ? QStringLiteral("ENUM_GROUP_INVITE_FAILED_ALREADY_IN")
                                : !hasInviteSpace(world, Which)
                                    ? QStringLiteral("ENUM_GROUP_INVITE_FAILED_FULL_GROUP")
                                    : QStringLiteral("ENUM_GROUP_INVITE_FAILED_NOT_LEADER");
            world.fireEvent("EVENT_GROUP_INVITE_FAILED",
                            EventPayload()
                                .set("name", Wide{.text = name})
                                .set("sysReason", Ascii{.text = reason}));
        } else if (known && alreadyMember(*known)) {
            world.fireEvent("EVENT_RAID_ALREADY_IN",
                            EventPayload().set("declinerName", Wide{.text = name}));
        } else {
            const auto reason = world.canCommand(Which)
                                    ? QStringLiteral("ENUM_RAID_FAILED_ALREADY_FULL")
                                    : QStringLiteral("ENUM_RAID_FAILED_NOT_ENOUGH_RIGHTS");
            world.fireEvent("EVENT_RAID_FAILED",
                            EventPayload().set("sysReason", Ascii{.text = reason}));
        }
        return 0;
    }
    if (known && !known->unit.player)
        return 0;
    world.inviteSent(Which, name);
    return 0;
}

// group.KickMerc -- "наемник - это NPC, взятый лидером в группу", so a player
// is not one however much the caller insists.
int groupKickMerc(lua_State* L) {
    const WorldRoster::UnitSlot* const member = partyMemberAt(L, Party::Group, 1);
    WorldHost& world = worldOf(L);
    if (member == nullptr || member->unit.player || !world.canCommand(Party::Group))
        return 0;
    world.removeMember(member->id);
    return 0;
}

template <Party Which>
int partyIsAutomatic(lua_State* L) {
    const WorldHost& world = worldOf(L);
    const bool automatic =
        Which == Party::Group ? world.settings().groupAutomatic : world.settings().raidAutomatic;
    lua_pushboolean(L, partyExists(world.roster(), Which) && automatic ? 1 : 0);
    return 1;
}

// "Согласиться на сохранение в карте рейдового инстанса В ОТВЕТ НА
// EVENT_RAID_SAVE_MAP_QUESTION" -- an answer, so it says so with the event the
// client sends back and nothing else changes in a run that is in no instance.
int raidMapSaveResponse(lua_State* L) {
    if (!lua_isboolean(L, 1) ||
        !EventBus::fromLua(L).pushResponse(L, "EVENT_RAID_SAVE_MAP_QUESTION") ||
        !lua_istable(L, -1))
        return 0;
    lua_getfield(L, -1, "accepted");
    const bool pending = lua_isnil(L, -1);
    lua_pop(L, 1);
    if (pending) {
        lua_pushvalue(L, 1);
        lua_setfield(L, -2, "accepted");
    }
    return 0;
}

} // namespace

void WorldHost::leaveParty(Party which) {
    partyChanges_.run([this, which] {
        // An earlier command may already have removed the party.
        if (!mayLeave(*this, which))
            return;
        const auto role = which == Party::Raid ? Role::Raid : Role::Group;
        std::vector<SlotId> leaving;
        for (const auto* slot : roster_.withRole(role)) {
            if (auto* delivery = protecting(slot->id)) {
                delivery->after.emplace_back([this, which] { leaveParty(which); });
                return;
            }
            leaving.push_back(slot->id);
        }
        for (const auto id : leaving)
            applyDespawn(id);
        if (which == Party::Raid) {
            raidActions_.clear();
            roster_.setRaidGroupCount(0);
            fireEvent("EVENT_RAID_DISAPPEARED");
            fireEvent("EVENT_RAID_CHANGED");
        }
    });
}

bool WorldHost::canCommand(Party which) const {
    const bool automatic =
        which == Party::Group ? settings().groupAutomatic : settings().raidAutomatic;
    return !automatic && partyExists(roster_, which) &&
           (which == Party::Raid) == roster_.raidGroupCount().has_value() &&
           leaderOf(which) == roster_.avatarId();
}

void WorldHost::changeLeader(Party which, SlotId member) {
    partyChanges_.run([this, which, member] {
        const auto* slot = roster_.find(member);
        const bool raid = which == Party::Raid;
        if (!slot || slot->role != (raid ? Role::Raid : Role::Group) || !slot->unit.player ||
            !canCommand(which))
            return;
        applyLeadership(which, member);
    });
}

void WorldHost::appointRaidLeader(SlotId member) {
    // A server assignment can restore the avatar's rights. Lua's ChangeLeader
    // still requires the caller to be the current leader.
    partyChanges_.run([this, member] {
        const auto* slot = roster_.find(member);
        if (slot && slot->unit.player && roster_.raidGroupCount() &&
            (member == roster_.avatarId() || slot->role == Role::Raid) &&
            member != leaderOf(Party::Raid))
            applyLeadership(Party::Raid, member);
    });
}

void WorldHost::applyLeadership(Party which, SlotId member) {
    const bool raid = which == Party::Raid;
    const auto former = leaderOf(which);
    setLeader(which, member);
    const auto* changed = raid ? "EVENT_RAID_MEMBER_CHANGED" : "EVENT_GROUP_MEMBER_CHANGED";
    announceMember(former, changed);
    announceMember(member, changed);
    fireEvent(raid ? "EVENT_RAID_LEADER_CHANGED" : "EVENT_GROUP_LEADER_CHANGED");
    fireEvent(raid ? "EVENT_RAID_CHANGED" : "EVENT_GROUP_CHANGED");
}

bool WorldHost::hasRaidRight(SlotId member, RaidRight right) const {
    const auto* slot = roster_.find(member);
    return slot != nullptr && (slot->role == Role::Raid || member == roster_.avatarId()) &&
           slot->unit.raidRights.contains(QLatin1StringView(enumName(kRaidRightNames, right)));
}

void WorldHost::changeRaidRight(SlotId member, RaidRight right, RightChange change) {
    auto* slot = roster_.find(member);
    const bool grant = change == RightChange::Add;
    if (!slot || (slot->role != Role::Raid && member != roster_.avatarId()) ||
        !canCommand(Party::Raid) || hasRaidRight(member, right) == grant)
        return;

    const auto key = QString::fromLatin1(enumName(kRaidRightNames, right));
    const bool loot = right == RaidRight::LootMaster;
    const auto* oldField = loot ? "oldLootMaster" : "oldLeaderHelper";
    EventPayload payload;
    if (grant) {
        // Loot has one owner. Helpers are independent grants.
        if (loot) {
            for (const auto* other : roster_.live()) {
                if (!hasRaidRight(other->id, right))
                    continue;
                payload.set(oldField, UniqueRef{.unit = other->id});
                roster_.find(other->id)->unit.raidRights.removeAll(key);
            }
        }
        slot->unit.raidRights.append(key);
        payload.set(loot ? "newLootMaster" : "newLeaderHelper", UniqueRef{.unit = member});
    } else {
        slot->unit.raidRights.removeAll(key);
        payload.set(oldField, UniqueRef{.unit = member});
    }
    fireEvent(loot ? "EVENT_RAID_LOOT_MASTER_CHANGED" : "EVENT_RAID_LEADER_HELPER_CHANGED",
              payload);
    fireEvent("EVENT_RAID_CHANGED");
}

namespace {

// raidOrder is a sort key. Removing the preceding member changes the visible
// seat even when the sort key stays the same.
struct RaidSeat {
    int group = 0;
    std::size_t position = 0;
    bool operator==(const RaidSeat&) const = default;
};

[[nodiscard]] std::optional<RaidSeat> seatOf(const WorldRoster& roster, SlotId member) {
    const auto* slot = roster.find(member);
    if (!slot || slot->role != Role::Raid || slot->raidGroup < 0 ||
        slot->raidGroup >= roster.raidGroupCount().value_or(0))
        return std::nullopt;
    const auto row = roster.raidGroup(slot->raidGroup);
    const auto at = std::ranges::find(row, slot);
    return RaidSeat{.group = slot->raidGroup,
                    .position = static_cast<std::size_t>(at - row.begin())};
}

[[nodiscard]] bool hasRoom(const WorldRoster& roster, int group, WorldHost::RaidMove how) {
    if (group < 0 || group >= roster.raidGroupCount().value_or(0))
        return false;
    const auto count = roster.raidGroup(group).size() + (group == 0 ? 1U : 0U);
    return how == WorldHost::RaidMove::Isolate ? count == 0 : count < WorldHost::kRaidGroupSize;
}

} // namespace

void WorldHost::scheduleRaidAction(std::int64_t delayMs, std::move_only_function<void()> action) {
    if (delayMs <= 0) {
        action();
        return;
    }
    raidActions_.emplace(base::addSaturating(nowMs(), delayMs), std::move(action));
}

void WorldHost::notifyRaidPlacement() {
    const auto& timing = settings().raidTiming;
    if (!timing.dropNotification)
        scheduleRaidAction(timing.notifyDelayMs, [this] { fireEvent("EVENT_RAID_CHANGED"); });
}

void WorldHost::moveRaidMember(SlotId member, int group, RaidMove how) {
    const auto seat = seatOf(roster_, member);
    if (!canCommand(Party::Raid) || !seat || seat->group == group || !hasRoom(roster_, group, how))
        return;
    scheduleRaidAction(settings().raidTiming.applyDelayMs, [this, member, seat, group, how] {
        if (!canCommand(Party::Raid) || seatOf(roster_, member) != seat ||
            !hasRoom(roster_, group, how))
            return;
        // A drop on a free seat appends to the row in its current order.
        std::uint32_t position = 0;
        for (const auto* other : roster_.raidGroup(group))
            roster_.find(other->id)->raidOrder = position++;
        auto* slot = roster_.find(member);
        slot->raidOrder = position;
        slot->raidGroup = group;
        notifyRaidPlacement();
    });
}

void WorldHost::swapRaidMembers(SlotId first, SlotId second) {
    const auto left = seatOf(roster_, first);
    const auto right = seatOf(roster_, second);
    if (!canCommand(Party::Raid) || !left || !right || left->group == right->group)
        return;
    scheduleRaidAction(settings().raidTiming.applyDelayMs, [this, first, second, left, right] {
        if (!canCommand(Party::Raid) || seatOf(roster_, first) != left ||
            seatOf(roster_, second) != right)
            return;
        auto& a = *roster_.find(first);
        auto& b = *roster_.find(second);
        std::swap(a.raidGroup, b.raidGroup);
        std::swap(a.raidOrder, b.raidOrder);
        notifyRaidPlacement();
    });
}

void installPartyLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    installLibrary(L, "group",
                   {{"GetLeader", partyGetLeader<Party::Group>},
                    {"CanKick", partyCanKick<Party::Group>},
                    {"CanKickMember", partyCanKick<Party::Group>},
                    {"CanInvite", partyCanInvite<Party::Group>},
                    {"CanLeave", partyCanLeave<Party::Group>},
                    {"Leave", partyLeave<Party::Group>},
                    {"KickMember", memberKick<Party::Group>},
                    {"IsLeader", partyIsLeader<Party::Group>},
                    {"SetLeader", partySetLeader<Party::Group>},
                    {"IsAutomatic", partyIsAutomatic<Party::Group>},
                    {"GetInviteInfo", partyGetInviteInfo<Party::Group>},
                    {"Accept", partyAnswerInvite<Party::Group, Answer::Accept>},
                    {"Decline", partyAnswerInvite<Party::Group, Answer::Decline>},
                    {"Invite", partyInvite<Party::Group, InviteBy::ObjectId>},
                    {"InviteByName", partyInvite<Party::Group, InviteBy::Name>},
                    {"KickMerc", groupKickMerc}});

    installLibrary(L, "raid",
                   {{"GetLeader", partyGetLeader<Party::Raid>},
                    {"GetLeaderName", raidGetLeaderName},
                    {"CanKick", partyCanKick<Party::Raid>},
                    {"CanInvite", partyCanInvite<Party::Raid>},
                    {"CanLeave", partyCanLeave<Party::Raid>},
                    {"Leave", partyLeave<Party::Raid>},
                    {"Kick", memberKick<Party::Raid>},
                    {"MapVarsSaveResponse", raidMapVarsSaveResponse},
                    {"IsLeader", partyIsLeader<Party::Raid>},
                    {"ChangeLeader", partySetLeader<Party::Raid>},
                    {"IsAutomatic", partyIsAutomatic<Party::Raid>},
                    {"GetInviteInfo", partyGetInviteInfo<Party::Raid>},
                    {"Accept", partyAnswerInvite<Party::Raid, Answer::Accept>},
                    {"Decline", partyAnswerInvite<Party::Raid, Answer::Decline>},
                    {"Invite", partyInvite<Party::Raid, InviteBy::ObjectId>},
                    {"InviteByName", partyInvite<Party::Raid, InviteBy::Name>},
                    {"GetMemberRights", raidGetMemberRights},
                    {"GetLeaderHelpers", raidGetLeaderHelpers},
                    {"GetLootMaster", raidGetLootMaster},
                    {"AddRight", raidChangeRight<RightChange::Add>},
                    {"RemoveRight", raidChangeRight<RightChange::Remove>},
                    {"MoveMemberToGroup", raidMoveMemberToGroup},
                    {"IsolateMember", raidIsolateMember},
                    {"SwapMembers", raidSwapMembers},
                    {"MapSaveResponse", raidMapSaveResponse}});
}

} // namespace aoui::emu
