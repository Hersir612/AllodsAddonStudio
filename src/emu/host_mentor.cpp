#include "emu/host_mentor.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_world.h"
#include "emu/lua_vm.h"
#include "emu/world_ids.h"
#include "emu/world_map.h"
#include "emu/world_mentor.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] MentorWorld& mentorsOf(lua_State* L) { return worldOf(L).mentors(); }

} // namespace

namespace {

int mentorGetManagerInfo(lua_State* L) {
    const MentorWorld& mentors = mentorsOf(L);
    lua_newtable(L);
    // Three seats, each present only when the avatar actually holds it: the
    // mentor it is apprenticed to, the subject it is AS a mentor, and the
    // subject it is as an apprentice. An addon branches on exactly this.
    if (const std::optional<std::size_t> teacher = mentors.mentorOfAvatar()) {
        pushMentorId(L, *teacher);
        lua_setfield(L, -2, "apprenticeMentorId");
    }
    if (const std::optional<std::size_t> asMentor = mentors.asMentor()) {
        pushMentorId(L, *asMentor);
        lua_setfield(L, -2, "mentorId");
    }
    if (const std::optional<std::size_t> asApprentice = mentors.asApprentice()) {
        pushMentorId(L, *asApprentice);
        lua_setfield(L, -2, "avatarApprenticeId");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"apprenticeFlag", mentors.apprenticeFlag()},
             {"mentorFlag", mentors.mentorFlag()},
             {"canBeMentor", mentors.canBeMentor()},
             {"canBeApprentice", mentors.canBeApprentice()}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int mentorGetApprentices(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMentorAt(L, 1);
    lua_newtable(L);
    if (!which.has_value())
        return 1;
    const std::vector<std::size_t> pupils = mentorsOf(L).apprenticesOf(*which);
    for (const auto& [at, pupil] : std::views::enumerate(pupils)) {
        pushMentorId(L, pupil);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    return 1;
}

int mentorGetPlayerInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMentorAt(L, 1);
    const MentorWorld& mentors = mentorsOf(L);
    const FixtureMentorPlayer* const player =
        which.has_value() ? mentors.player(*which) : nullptr;
    if (player == nullptr)
        return 0;
    lua_newtable(L);
    pushMentorId(L, *which);
    lua_setfield(L, -2, "id");
    lua_pushboolean(L, player->online ? 1 : 0);
    lua_setfield(L, -2, "isOnline");
    // "playerId ... nil - если в оффлайне или вне репликации": the creature is
    // reported exactly when the roster holds one AND the subject is online.
    if (const WorldRoster::UnitSlot* const slot =
            player->online ? unitNamed(L, player->unitName) : nullptr) {
        pushObjectId(L, slot->id);
        lua_setfield(L, -2, "playerId"); // "or nil - если он в онлайне"
    }
    // "mentorId ... Если nil, то субъект - ментор".
    if (const std::optional<std::size_t> teacher = mentors.playerNamed(player->mentorName)) {
        pushMentorId(L, *teacher);
        lua_setfield(L, -2, "mentorId");
    }
    // "canRefuse: ... просто проверяет, что это ученик главного игрока".
    const std::optional<std::size_t> asMentor = mentors.asMentor();
    const FixtureMentorPlayer* const avatarAsMentor =
        asMentor.has_value() ? mentors.player(*asMentor) : nullptr;
    lua_pushboolean(L, avatarAsMentor != nullptr && player->mentorName == avatarAsMentor->name ? 1
                                                                                              : 0);
    lua_setfield(L, -2, "canRefuse");
    // "offlineInfo: table - ВСЕГДА доступная, оффлайновая информация".
    lua_newtable(L);
    pushWString(L, player->name);
    lua_setfield(L, -2, "name");
    if (!player->guild.isEmpty()) {
        pushWString(L, player->guild);
        lua_setfield(L, -2, "guild"); // "or nil - гильдия игрока, если есть"
    }
    lua_pushinteger(L, player->level);
    lua_setfield(L, -2, "level");
    if (const std::optional<std::size_t> map = worldOf(L).maps().mapNamed(player->zonesMap)) {
        pushMapId(L, MapList::ZonesMap, *map);
        lua_setfield(L, -2, "zoneId");
    }
    if (player->startTimeMs > 0) {
        pushFullDateTime(L, player->startTimeMs);
        lua_setfield(L, -2, "startTime");
    }
    if (player->lastOnlineMs > 0) {
        pushFullDateTime(L, player->lastOnlineMs);
        lua_setfield(L, -2, "lastOnlineTime");
    }
    lua_setfield(L, -2, "offlineInfo");
    return 1;
}

// "если ... субъект действительно ученик, то таблица" -- a mentor pays nobody,
// so asking about one answers nothing rather than a reward of zeroes.
int mentorGetPlayerReward(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMentorAt(L, 1);
    const FixtureMentorPlayer* const player =
        which.has_value() ? mentorsOf(L).player(*which) : nullptr;
    if (player == nullptr || player->mentorName.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"moneyPercent", player->moneyPercent}, {"realMoney", player->realMoney}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_newtable(L);
    for (const auto& [at, reward] : std::views::enumerate(player->rewards)) {
        lua_newtable(L);
        if (const auto id = worldOf(L).items().idBySysName(reward.itemName)) {
            pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
            lua_setfield(L, -2, "itemId");
        }
        lua_pushinteger(L, reward.percent);
        lua_setfield(L, -2, "percent");
        lua_pushinteger(L, reward.realCount);
        lua_setfield(L, -2, "realCount");
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    lua_setfield(L, -2, "items");
    return 1;
}

enum class Cooldowns : std::uint8_t { Remaining, Predicted };

template <Cooldowns Which>
int mentorGetCooldowns(lua_State* L) {
    const MentorWorld& mentors = mentorsOf(L);
    const FixtureMentorCooldowns& cooldowns =
        Which == Cooldowns::Remaining ? mentors.cooldowns() : mentors.predicted();
    lua_newtable(L);
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"mentorRefuseRemainingMs", cooldowns.mentorRefuseMs},
             {"apprenticeRefuseRemainingMs", cooldowns.apprenticeRefuseMs},
             {"mentorFlagRemainingMs", cooldowns.mentorFlagMs},
             {"apprenticeFlagRemainingMs", cooldowns.apprenticeFlagMs}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    return 1;
}

int mentorGetMessage(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMentorAt(L, 1);
    const MentorWorld& mentors = mentorsOf(L);
    if (!which.has_value() || mentors.player(*which) == nullptr)
        return 0;
    // The message belongs to the MENTOR, and this world holds the avatar's own;
    // asking about anybody else's answers the empty string the client answers
    // for a mentor who has written none.
    pushWString(L, mentors.asMentor() == which ? mentors.message() : QString());
    return 1;
}

// ---- the writers ------------------------------------------------------------

int mentorSetMessage(lua_State* L) {
    WorldHost& world = worldOf(L);
    const std::optional<std::size_t> asMentor = world.mentors().asMentor();
    if (world.mentors().setMessage(asText(L, 1).value_or(QString())) && asMentor.has_value())
        world.announceMentorMessage(*asMentor);
    return 0;
}

template <MentorWorld::Seat Seat>
int mentorSetFlag(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (world.mentors().setFlag(Seat, lua_toboolean(L, 1) != 0))
        world.fireEvent("EVENT_MENTOR_DATA_CHANGED");
    return 0;
}

int mentorRefuseApprentice(lua_State* L) {
    const std::optional<std::size_t> which = objectIdMentorAt(L, 1);
    if (!which.has_value())
        return 0;
    WorldHost& world = worldOf(L);
    const std::optional<std::size_t> mentor = world.mentors().asMentor();
    if (world.mentors().refuseApprentice(*which).has_value() && mentor.has_value()) {
        world.announceApprenticeGone(*mentor, *which);
        world.fireEvent("EVENT_MENTOR_PLAYER_INFO_CHANGED",
                        EventPayload{}.set("mentorPlayerId",
                                           SubjectRef{.subject = MentorRef{.entry = *which}}));
    }
    return 0;
}

int mentorRefuseMentor(lua_State* L) {
    WorldHost& world = worldOf(L);
    const std::optional<std::size_t> apprentice = world.mentors().asApprentice();
    if (const auto teacher = world.mentors().refuseMentor(); teacher && apprentice) {
        world.announceApprenticeGone(*teacher, *apprentice);
        world.fireEvent("EVENT_APPRENTICE_MENTOR_CHANGED");
        world.fireEvent("EVENT_MENTOR_PLAYER_INFO_CHANGED",
                        EventPayload{}.set("mentorPlayerId",
                                           SubjectRef{.subject = MentorRef{.entry = *apprentice}}));
    }
    return 0;
}

} // namespace

void installMentorLibraries(LuaVm& vm) {
    installLibrary(vm.state(), "mentor",
                   {{"GetManagerInfo", mentorGetManagerInfo},
                    {"GetApprentices", mentorGetApprentices},
                    {"GetPlayerInfo", mentorGetPlayerInfo},
                    {"GetPlayerReward", mentorGetPlayerReward},
                    {"GetCooldownsInfo", mentorGetCooldowns<Cooldowns::Remaining>},
                    {"GetPredictedCooldownsInfo", mentorGetCooldowns<Cooldowns::Predicted>},
                    {"GetMessage", mentorGetMessage},
                    {"SetMessage", mentorSetMessage},
                    {"SetMentorFlag", mentorSetFlag<MentorWorld::Seat::Mentor>},
                    {"SetApprenticeFlag", mentorSetFlag<MentorWorld::Seat::Apprentice>},
                    {"RefuseApprentice", mentorRefuseApprentice},
                    {"RefuseMentor", mentorRefuseMentor}});
}

} // namespace aoui::emu
