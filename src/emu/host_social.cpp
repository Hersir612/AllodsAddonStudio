#include "emu/host_social.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_mounts.h"
#include "emu/world_roster.h"
#include "emu/world_social.h"
#include "emu/wstring.h"

namespace aoui::emu {

bool canVisitBestFriend(const SocialWorld& social, std::optional<std::size_t> entry) {
    if (social.awayAtBestFriend())
        return false;
    const auto& friends = social.list(SocialList::Friends);
    const auto available = [](const FixtureSocialEntry& row) { return row.bestFriend && row.logged; };
    if (!entry)
        return std::ranges::any_of(friends, available);
    const auto* row = atOrNull(friends, *entry);
    return row != nullptr && available(*row);
}

namespace {
void announceTravel(WorldHost& world) {
    world.fireEvent("EVENT_BEST_FRIEND_TELEPORT_STATE_CHANGED");
    world.fireEvent("EVENT_BEST_FRIEND_RETURN_STATE_CHANGED");
    world.fireEvent("EVENT_FRIEND_LIST_CHANGED");
}
} // namespace

void visitBestFriend(WorldHost& world, std::optional<std::size_t> entry) {
    if (canVisitBestFriend(world.social(), entry) && world.social().teleportToBestFriend())
        announceTravel(world);
}

void returnFromBestFriend(WorldHost& world) {
    if (world.social().returnFromBestFriend())
        announceTravel(world);
}

namespace {

[[nodiscard]] SocialWorld& socialOf(lua_State* L) { return worldOf(L).social(); }

// "идентификатор друга игрока из списка друзей (ЭТО НЕ ОБЫЧНЫЙ ИДЕНТИФИКАТОР
// ИГРОКА)" -- the docs shout it, and for the same reason a guild member id is
// not a player id: an entry in your list outlives the character being online,
// and the two are different things to key a table by.
void pushFriendId(lua_State* L, std::size_t which) {
    pushObjectId(L, ObjectSubject{SocialEntryRef{.kind = SocialList::Friends, .entry = which}});
}

void pushIgnoreId(lua_State* L, std::size_t which) {
    pushObjectId(L, ObjectSubject{SocialEntryRef{.kind = SocialList::Ignored, .entry = which}});
}

template <SocialList Which>
int socialGetList(lua_State* L) {
    const std::vector<FixtureSocialEntry>& entries = socialOf(L).list(Which);
    lua_newtable(L);
    for (std::size_t at = 0; at < entries.size(); ++at) {
        // "индексированная c 0" -- both lists, unlike the group's.
        pushObjectId(L, ObjectSubject{SocialEntryRef{.kind = Which, .entry = at}});
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

[[nodiscard]] const FixtureSocialEntry* entryAt(lua_State* L, int at, SocialList which) {
    const std::optional<SocialEntryRef> ref = objectIdSocialAt(L, at);
    if (!ref.has_value() || ref->kind != which)
        return nullptr;
    const std::vector<FixtureSocialEntry>& entries = socialOf(L).list(which);
    return atOrNull(entries, ref->entry);
}

int socialGetFriendInfo(lua_State* L) {
    const std::optional<SocialEntryRef> ref = objectIdSocialAt(L, 1);
    const FixtureSocialEntry* const friendOf = entryAt(L, 1, SocialList::Friends);
    if (friendOf == nullptr)
        return 0;
    lua_newtable(L);
    pushFriendId(L, ref->entry);
    lua_setfield(L, -2, "id");
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"name", &friendOf->name},
             {"altName", &friendOf->altName},
             {"description", &friendOf->description},
             {"zoneName", &friendOf->zoneName}}) {
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    pushLuaText(L, friendOf->onlineStatus);
    lua_setfield(L, -2, "sysOnlineStatus");
    lua_pushinteger(L, friendOf->level);
    lua_setfield(L, -2, "level");
    lua_pushnumber(L, static_cast<lua_Number>(friendOf->lastOnlineTimeMs));
    lua_setfield(L, -2, "lastOnlineTimeMs");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isBestFriend", friendOf->bestFriend},
             // "isSimpleFriend" is the other half of the same choice: a best
             // friend is not also a simple one, which is what makes the pair
             // worth reporting rather than one flag.
             {"isSimpleFriend", !friendOf->bestFriend},
             {"isLogged", friendOf->logged},
             {"isAlt", friendOf->alt},
             {"isSpouse", friendOf->spouse}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    // "raceClass / sex / mapId / moodEmote: ... or nil" -- none of them is
    // something a friend list in this world carries, and absent is the answer
    // the docs give for that.
    return 1;
}

int socialGetIgnoreInfo(lua_State* L) {
    const std::optional<SocialEntryRef> ref = objectIdSocialAt(L, 1);
    const FixtureSocialEntry* const ignored = entryAt(L, 1, SocialList::Ignored);
    if (ignored == nullptr)
        return 0;
    lua_newtable(L);
    pushIgnoreId(L, ref->entry);
    lua_setfield(L, -2, "id");
    pushWString(L, ignored->name);
    lua_setfield(L, -2, "name");
    pushWString(L, ignored->description);
    lua_setfield(L, -2, "description");
    return 1;
}

int socialGetFriend(lua_State* L) {
    const std::optional<QString> name = asText(L, 1);
    if (!name.has_value())
        return 0;
    const std::optional<std::size_t> at = socialOf(L).find(SocialList::Friends, *name);
    if (!at.has_value())
        return 0;
    pushFriendId(L, *at);
    return 1;
}

// "player: ObjectId or wstring" -- either a creature in the world or a bare
// name, because an addon filtering chat has the name and nothing else.
int socialIsIgnored(lua_State* L) {
    QString name = asText(L, 1).value_or(QString());
    if (name.isEmpty())
        if (const std::optional<SlotId> id = objectIdUnitAt(L, 1))
            if (const WorldRoster::UnitSlot* const slot = worldOf(L).roster().find(*id))
                name = slot->unit.name;
    lua_pushboolean(L, !name.isEmpty() && socialOf(L).find(SocialList::Ignored, name).has_value()
                           ? 1
                           : 0);
    return 1;
}

// The writers. Each changes the list and announces it, because an addon redraws
// its friend panel from the event rather than by polling.
template <SocialList Which>
int socialAdd(lua_State* L) {
    const std::optional<QString> name = asText(L, 1);
    if (name)
        worldOf(L).addSocialEntry(Which, *name, asText(L, 2).value_or(QString{}));
    return 0;
}

template <SocialList Which>
int socialRemove(lua_State* L) {
    const std::optional<SocialEntryRef> ref = objectIdSocialAt(L, 1);
    // The client takes a name here too, which is what a context menu has.
    const std::optional<QString> name = asText(L, 1);
    const std::optional<std::size_t> at =
        ref.has_value() && ref->kind == Which ? std::optional<std::size_t>(ref->entry)
        : name.has_value()                    ? socialOf(L).find(Which, *name)
                                              : std::nullopt;
    if (at)
        worldOf(L).removeSocialEntry(Which, *at);
    return 0;
}

int socialGetFriendshipInfo(lua_State* L) {
    // Both are the client's rules rather than fixture data: the same for every
    // character, so a fixture that could disagree would describe another game.
    constexpr lua_Integer kBestFriendsLimit = 3;
    constexpr lua_Integer kMaxLendableMountGrade = 3;
    lua_newtable(L);
    lua_pushinteger(L, kBestFriendsLimit);
    lua_setfield(L, -2, "bestFriendsLimit");
    lua_pushinteger(L, kMaxLendableMountGrade);
    lua_setfield(L, -2, "maxMountGrade");
    return 1;
}

int trueAnswer(lua_State* L) {
    lua_pushboolean(L, 1);
    return 1;
}

// ---- what a best friend lets the avatar do -----------------------------------

// The friend an ObjectId names, and only when it IS a friend: "завершает дружбу
// с указанным ПОБРАТИМОМ", and an entry from the ignore list is not one.
[[nodiscard]] std::optional<std::size_t> friendAt(lua_State* L, int at) {
    const std::optional<ObjectSubject> subject = objectSubjectAt(L, at);
    if (!subject.has_value())
        return std::nullopt;
    const auto* const ref = std::get_if<SocialEntryRef>(&*subject);
    if (ref == nullptr || ref->kind != SocialList::Friends ||
        ref->entry >= socialOf(L).list(SocialList::Friends).size())
        return std::nullopt;
    return ref->entry;
}

// "Проверяет можно ли социально взаимодействовать с юнитом: добавлять в друзья
// или список игнора."
//
// Three refusals, and each is the client's: a mob is not somebody you befriend,
// the avatar cannot befriend itself, and a name already on either list has
// nowhere left to go -- SocialWorld::add refuses the same duplicate.
int socialCanSocialize(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    const WorldRoster::UnitSlot* const unit =
        id.has_value() ? worldOf(L).roster().find(*id) : nullptr;
    const SocialWorld& social = socialOf(L);
    const bool can = unit != nullptr && unit->unit.player &&
                     unit->id != worldOf(L).roster().avatarId() &&
                     !social.find(SocialList::Friends, unit->unit.name).has_value() &&
                     !social.find(SocialList::Ignored, unit->unit.name).has_value();
    lua_pushboolean(L, can ? 1 : 0);
    return 1;
}

// "Можно ли переместиться к побратиму" -- and having gone is what makes coming
// back possible, so the two questions are the same state read from either end.
int socialCanTeleport(lua_State* L) {
    lua_pushboolean(L, canVisitBestFriend(socialOf(L), std::nullopt) ? 1 : 0);
    return 1;
}

int socialCanReturn(lua_State* L) {
    lua_pushboolean(L, socialOf(L).awayAtBestFriend() ? 1 : 0);
    return 1;
}

enum class Travel : std::uint8_t { There, Back };

template <Travel Which>
int socialTravel(lua_State* L) {
    if constexpr (Which == Travel::Back) {
        returnFromBestFriend(worldOf(L));
    } else {
        // The API card also shows a no-argument call. An explicit id must name a valid friend.
        const auto entry = friendAt(L, 1);
        if (lua_gettop(L) == 0 || entry)
            visitBestFriend(worldOf(L), entry);
    }
    return 0;
}

// "Завершает дружбу главного игрока с указанным ПОБРАТИМОМ" -- with a best
// friend and not with anybody on the list, which is what the card's own example
// checks before calling.
int socialEndFriendship(lua_State* L) {
    const std::optional<std::size_t> which = friendAt(L, 1);
    const SocialWorld& social = socialOf(L);
    const FixtureSocialEntry* const friendship =
        which.has_value() ? atOrNull(social.list(SocialList::Friends), *which) : nullptr;
    if (friendship == nullptr || !friendship->bestFriend)
        return 0;
    worldOf(L).removeSocialEntry(SocialList::Friends, *which);
    return 0;
}

// ---- lending a mount ---------------------------------------------------------

// The mount an ObjectId names, "из конюшни" -- and only one the stable holds.
[[nodiscard]] std::optional<std::size_t> stableMountAt(lua_State* L, int at) {
    const std::optional<MountRef> ref = objectIdMountAt(L, at);
    if (!ref.has_value() || ref->mount >= worldOf(L).mounts().count())
        return std::nullopt;
    return ref->mount;
}

// "maxMountGrade: максимальный грейд маунта, которого можно передать" -- the
// number social.GetFriendshipInfo publishes, so the refusal a caller sees is
// the one it could have predicted.
constexpr int kMaxLendableMountGrade = 3;

int socialLendMount(lua_State* L) {
    const std::optional<std::size_t> which = friendAt(L, 1);
    const std::optional<std::size_t> mount = stableMountAt(L, 2);
    WorldHost& world = worldOf(L);
    SocialWorld& social = world.social();
    if (!which.has_value() || !mount.has_value())
        return 0;
    const FixtureSocialEntry* const friendship = atOrNull(social.list(SocialList::Friends), *which);
    if (friendship == nullptr || !friendship->bestFriend)
        return 0; // only a best friend may be handed one
    if (world.mounts().at(*mount)->grade > kMaxLendableMountGrade)
        return 0;
    if (!social.lend(*mount, friendship->name))
        return 0;
    world.fireEvent("EVENT_STABLE_MOUNT_CHANGED",
                    EventPayload{}.set("id", SubjectRef{.subject = MountRef{.mount = *mount}}));
    world.fireEvent("EVENT_MOUNT_LIST_CHANGED");
    return 0;
}

// The two ways a loan ends, and they are NOT the same call: one takes back what
// the avatar lent, the other returns what it borrowed.
enum class LoanEnd : std::uint8_t { Reclaim, GiveBack };

template <LoanEnd Which>
int socialEndLoan(lua_State* L) {
    const std::optional<std::size_t> mount = stableMountAt(L, 1);
    if (!mount.has_value())
        return 0;
    SocialWorld& social = socialOf(L);
    const bool ended =
        Which == LoanEnd::Reclaim ? social.reclaim(*mount) : social.giveBack(*mount);
    if (ended) {
        worldOf(L).fireEvent(
            "EVENT_STABLE_MOUNT_CHANGED",
            EventPayload{}.set("id", SubjectRef{.subject = MountRef{.mount = *mount}}));
        worldOf(L).fireEvent("EVENT_MOUNT_LIST_CHANGED");
    }
    return 0;
}

// "Запускать его нельзя, можно проверять кулдаун" -- so the spell is a resource
// and nothing else, which is exactly what a caller does with it.
int socialGetTeleportSpell(lua_State* L) {
    const QString& spell = worldOf(L).settings().bestFriendTeleportSpell;
    if (spell.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Spell,
                   worldOf(L).resources().intern(
                       ResourceKind::Spell, spell,
                       ResourceInfo{.name = spell, .sysName = spell}));
    return 1;
}

int socialGetRevivalRollInfo(lua_State* L) {
    lua_newtable(L);
    lua_pushinteger(L, worldOf(L).settings().revivalMaxActiveRolls);
    lua_setfield(L, -2, "maxActiveRolls");
    return 1;
}

} // namespace

void installSocialLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installLibrary(L, "social",
                   {{"GetFriendList", socialGetList<SocialList::Friends>},
                    {"GetIgnoreList", socialGetList<SocialList::Ignored>},
                    {"GetFriendInfo", socialGetFriendInfo},
                    {"GetIgnoreInfo", socialGetIgnoreInfo},
                    {"GetFriend", socialGetFriend},
                    {"IsIgnored", socialIsIgnored},
                    {"GetFriendshipInfo", socialGetFriendshipInfo},
                    {"AddFriend", socialAdd<SocialList::Friends>},
                    {"AddIgnore", socialAdd<SocialList::Ignored>},
                    {"RemoveFriend", socialRemove<SocialList::Friends>},
                    {"RemoveIgnore", socialRemove<SocialList::Ignored>},
                    // Both lists are in memory, so both are loaded the instant
                    // the run starts -- an addon that waits for the flag before
                    // drawing would wait forever on a false.
                    {"IsFriendListLoaded", trueAnswer},
                    {"IsIgnoreListLoaded", trueAnswer},
                    // Best-friend privileges: lending a mount, teleporting to
                    // each other, ending the bond.
                    {"CanSocialize", socialCanSocialize},
                    {"CanTeleport", socialCanTeleport},
                    {"CanReturn", socialCanReturn},
                    {"EndFriendship", socialEndFriendship},
                    {"LendMount", socialLendMount},
                    {"GetBackMount", socialEndLoan<LoanEnd::Reclaim>},
                    {"GiveBackMount", socialEndLoan<LoanEnd::GiveBack>},
                    {"TeleportToBestFriend", socialTravel<Travel::There>},
                    {"ReturnFromBestFriend", socialTravel<Travel::Back>},
                    {"GetTeleportSpell", socialGetTeleportSpell},
                    {"GetRevivalRollInfo", socialGetRevivalRollInfo}});

    // The queue libraries. A run is one character standing still: nothing is
    // queued, no event is running, no dungeon is being voted on and no order
    // has been joined. Every one of these is the answer the client gives then,
    // and each empty list is a branch an addon can actually reach -- which a
    // wall of stubs never lets it do.
    // matchMaking is answered by host_queue.cpp -- the events, the battle and
    // the rating ladder. Nothing is left here.

    // lfgLib is answered by host_queue.cpp too: the destinations, the roles and
    // the group a search assembles.

    // order is answered by host_order.cpp -- the orders, the daily bonuses its
    // members vote for and the two ladders. Nothing is left here.

    // mentor is answered by host_mentor.cpp -- who teaches whom, what it pays
    // and the cooldowns that gate walking away. Nothing is left here.

    // battleground, dominationLib, proceduralDungeonLib, dungeonChoice and mwar
    // are answered by host_battle.cpp -- everything that describes where a queue
    // has sent the avatar. Nothing of them is left here.





    // The dressing room, which is a CAMERA on a character rather than a place --
    // and a run has no camera (see the Widget3D note in widget_binding.h), so
    // every scene call is accepted and shows nothing.
    // changeRoom is answered by host_chargen.cpp, which already owns the scene:
    // the hairdresser and the character-creation screen are the SAME scene in
    // the client ("Одновременно (в разных аддонах) может быть только одна
    // сцена"), so seventeen of its calls are remortCreation's own.
}

} // namespace aoui::emu
