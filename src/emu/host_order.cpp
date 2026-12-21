#include "emu/host_order.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/world_ids.h"
#include "emu/world_order.h"
#include "emu/world_rules.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] OrderWorld& orderOf(lua_State* L) { return worldOf(L).order(); }

void pushBonusId(lua_State* L, const FixtureOrderBonus& bonus) {
    pushResourceId(L, ResourceKind::OrderBonus,
                   worldOf(L).resources().intern(ResourceKind::OrderBonus, bonus.sysName,
                                                 ResourceInfo{.name = bonus.name,
                                                              .sysName = bonus.sysName,
                                                              .description = bonus.description,
                                                              .imageSysName = bonus.icon}));
}

[[nodiscard]] const FixtureOrderBonus* bonusAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::OrderBonus);
    return info == nullptr ? nullptr : orderOf(L).bonusNamed(info->sysName);
}

// The rule event a section is scored on, as an ObjectId the addon hands back to
// order.GetAchievements and to matchMaking.GetEventInfo.
void pushSectionEvent(lua_State* L, const QString& sysName) {
    if (const std::optional<std::size_t> event = worldOf(L).rules().eventNamed(sysName))
        pushRuleEventId(L, *event);
    else
        lua_pushnil(L);
}

// ---- which order, and whether one can be had at all -------------------------

int orderGetMainPlayerOrder(lua_State* L) {
    const std::optional<int> joined = orderOf(L).joined();
    if (!joined.has_value())
        return 0; // "number or nil - порядковый номер"
    lua_pushinteger(L, *joined);
    return 1;
}

int orderIsOrderAvailable(lua_State* L) {
    lua_pushboolean(L, orderOf(L).isAvailable() ? 1 : 0);
    return 1;
}

int orderCanVote(lua_State* L) {
    lua_pushboolean(L, orderOf(L).canVote() ? 1 : 0);
    return 1;
}

// "table or nil - порядковый номер и название ордена": the ordinal IS the key,
// which is what SetMainPlayerOrder takes back.
int orderGetOrdersList(lua_State* L) {
    const std::vector<FixtureOrder>& orders = orderOf(L).orders();
    if (orders.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, one] : std::views::enumerate(orders)) {
        pushWString(L, one.name);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int orderGetOrderInfo(lua_State* L) {
    const FixtureOrder* const order = orderOf(L).order(static_cast<std::size_t>(
        indexArgument(L, 1)));
    if (order == nullptr)
        return 0;
    lua_newtable(L);
    // "image: TextureId - текстура с иконкой предмета", and the card does not
    // type it "or nil": an addon puts it straight into SetBackgroundTexture,
    // which raises on nil. There is no picture for an order in a fixture, so
    // what is handed over is a TextureId with nothing behind it -- the type the
    // card promises, and a canvas that draws nothing and says so once (the same
    // bargain a texture id the group could not resolve already makes).
    pushTextureId(L, nullptr, order->sysName.toStdString());
    lua_setfield(L, -2, "image");
    pushWString(L, order->name);
    lua_setfield(L, -2, "name");
    if (!order->description.isEmpty()) {
        pushWString(L, order->description);
        lua_setfield(L, -2, "description"); // "WString or nil"
    }
    lua_pushboolean(L, order->available ? 1 : 0);
    lua_setfield(L, -2, "isAvailable");
    pushLuaText(L, order->sysName);
    lua_setfield(L, -2, "sysName");
    return 1;
}

int orderGetOrderStats(lua_State* L) {
    const OrderWorld& order = orderOf(L);
    if (!order.joined().has_value())
        return 0; // no order, no standing in one
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"orderScore", order.score()}, {"orderTopPosition", order.topPosition()}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "trainingEvent: ObjectId or nil, ratingEvent: ObjectId or nil".
int orderGetBattleEvents(lua_State* L) {
    const OrderWorld& order = orderOf(L);
    const RuleWorld& rules = worldOf(L).rules();
    const std::optional<std::size_t> training = rules.eventNamed(order.trainingEvent());
    const std::optional<std::size_t> rating = rules.eventNamed(order.ratingEvent());
    if (!training.has_value() && !rating.has_value())
        return 0;
    lua_newtable(L);
    for (const auto& [key, found] :
         std::initializer_list<std::pair<const char*, const std::optional<std::size_t>*>>{
             {"trainingEvent", &training}, {"ratingEvent", &rating}}) {
        if (!found->has_value())
            continue;
        pushRuleEventId(L, **found);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// ---- the season's bonuses and the vote --------------------------------------

int orderGetBonusVoitingList(lua_State* L) {
    const std::vector<FixtureOrderBonus>& bonuses = orderOf(L).bonuses();
    if (bonuses.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, bonus] : std::views::enumerate(bonuses)) {
        lua_newtable(L);
        pushBonusId(L, bonus);
        lua_setfield(L, -2, "id");
        pushWString(L, bonus.name);
        lua_setfield(L, -2, "name");
        pushWString(L, bonus.description);
        lua_setfield(L, -2, "description");
        lua_pushinteger(L, bonus.voteCount);
        lua_setfield(L, -2, "voteCount");
        lua_pushboolean(L, bonus.disabled ? 1 : 0);
        lua_setfield(L, -2, "disabled");
        if (!bonus.icon.empty()) {
            // The same bargain the map markers make: the run knows the NAME of
            // the picture and has none of its bytes, and an addon branches on
            // HAVING a texture rather than on being able to draw it.
            pushTextureId(L, nullptr, bonus.icon);
            lua_setfield(L, -2, "image");
        }
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// The bonus in force today, and the list of the ones that have been voted in.
int orderGetOrderBonus(lua_State* L) {
    const FixtureOrderBonus* const bonus = orderOf(L).bonusNamed(orderOf(L).activeBonus());
    if (bonus == nullptr)
        return 0;
    pushBonusId(L, *bonus);
    return 1;
}

int orderGetVotedBonuses(lua_State* L) {
    const std::vector<FixtureOrderBonus>& bonuses = orderOf(L).bonuses();
    lua_newtable(L);
    int at = 0;
    for (const FixtureOrderBonus& bonus : bonuses) {
        // A bonus that is disabled is one already in force for the day, which is
        // exactly what "ежедневные бонусы ордена" lists.
        if (!bonus.disabled)
            continue;
        pushBonusId(L, bonus);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int orderGetOrderBonusInfo(lua_State* L) {
    const FixtureOrderBonus* const bonus = bonusAt(L, 1);
    if (bonus == nullptr)
        return 0;
    lua_newtable(L);
    pushBonusId(L, *bonus);
    lua_setfield(L, -2, "id");
    pushWString(L, bonus->name);
    lua_setfield(L, -2, "name");
    if (!bonus->icon.empty()) {
        pushTextureId(L, nullptr, bonus->icon);
        lua_setfield(L, -2, "image");
    }
    if (!bonus->description.isEmpty()) {
        pushWString(L, bonus->description);
        lua_setfield(L, -2, "description"); // "WString or nil"
    }
    return 1;
}

int orderGetBonusDuration(lua_State* L) {
    lua_pushinteger(L, orderOf(L).bonusDurationDays());
    return 1;
}

int orderGetMainPlayerVoteWeight(lua_State* L) {
    const OrderWorld& order = orderOf(L);
    if (!order.joined().has_value())
        return 0; // "number or nil": no order, no vote to weigh
    lua_pushinteger(L, order.voteWeight());
    return 1;
}

int orderGetMaxAvatarVotesCount(lua_State* L) {
    const OrderWorld& order = orderOf(L);
    if (!order.joined().has_value())
        return 0;
    lua_pushinteger(L, order.maxVotes());
    return 1;
}

// ---- the ladders ------------------------------------------------------------

enum class Ladder : std::uint8_t { Prestige, Rating };

template <Ladder Which>
int orderGetSections(lua_State* L) {
    const OrderWorld& order = orderOf(L);
    const std::vector<FixtureOrderSection>& sections =
        Which == Ladder::Prestige ? order.prestige() : order.rating();
    if (sections.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, section] : std::views::enumerate(sections)) {
        lua_newtable(L);
        pushWString(L, section.name);
        lua_setfield(L, -2, "name");
        pushSectionEvent(L, section.event);
        lua_setfield(L, -2, "raitingEventId"); // "raiting" (sic), as the card spells it
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

[[nodiscard]] const FixtureOrderSection* sectionAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = objectIdRuleEventAt(L, at);
    if (!which.has_value())
        return nullptr;
    const FixtureRuleEvent* const event = worldOf(L).rules().event(*which);
    return event == nullptr ? nullptr : orderOf(L).sectionOf(event->sysName);
}

int orderGetAchievements(lua_State* L) {
    const FixtureOrderSection* const section = sectionAt(L, 1);
    if (section == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, section->mainPlayerAchievement);
    lua_setfield(L, -2, "mainPlayerAchievement");
    // "table or nil - список индексированный с 1" -- the rows hang off the same
    // record, which is why the ladder is one table with a number beside a list.
    for (const auto& [at, row] : std::views::enumerate(section->rows)) {
        lua_newtable(L);
        lua_pushinteger(L, row.position);
        lua_setfield(L, -2, "position");
        for (const auto& [key, text] :
             std::initializer_list<std::pair<const char*, const QString*>>{
                 {"name", &row.name}, {"guildName", &row.guildName},
                 {"shardName", &row.shardName}}) {
            pushWString(L, *text);
            lua_setfield(L, -2, key);
        }
        lua_pushinteger(L, row.achievement);
        lua_setfield(L, -2, "achievement");
        lua_pushboolean(L, row.mainPlayer ? 1 : 0);
        lua_setfield(L, -2, "isMainPlayer");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int orderGetPreviousAchievementTop(lua_State* L) {
    const FixtureOrderSection* const section = sectionAt(L, 1);
    if (section == nullptr || section->previousLeader.isEmpty())
        return 0;
    lua_newtable(L);
    pushWString(L, section->previousLeader);
    lua_setfield(L, -2, "name");
    lua_pushinteger(L, section->previousAchievement);
    lua_setfield(L, -2, "achievement");
    return 1;
}

// "d, m, month, y, sysMonth" -- the season's first day, with the month twice
// over because the card asks for it both ways round.
int orderGetSeasonStartDate(lua_State* L) {
    const std::span<const int> start{orderOf(L).seasonStart()};
    if (start.size() < 3)
        return 0;
    const int year = start.front();
    const int month = start.subspan(1).front(); // 1..12, as a player reads it
    const int day = start.subspan(2).front();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"d", day}, {"m", month}, {"month", month - 1}, {"y", year}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    constexpr auto kMonths = static_cast<int>(kMonthNames.size());
    const auto at = static_cast<std::size_t>(((month - 1) % kMonths + kMonths) % kMonths);
    lua_pushstring(L, nameAt(kMonthNames, at));
    lua_setfield(L, -2, "sysMonth");
    return 1;
}

// ---- the writers ------------------------------------------------------------

void announceMembership(WorldHost& world, bool couldVote) {
    world.fireEvent("EVENT_ORDER_CHANGED");
    world.fireEvent("EVENT_AVAILABLE_ORDERS_CHANGED");
    if (couldVote != world.order().canVote())
        world.fireEvent("EVENT_ORDER_CAN_VOTE_CHANGED",
                        EventPayload{}.set("canVote", world.order().canVote()));
}

int orderSetMainPlayerOrder(lua_State* L) {
    WorldHost& world = worldOf(L);
    const bool couldVote = world.order().canVote();
    const int number = indexArgument(L, 1);
    if (lua_type(L, 1) == LUA_TNUMBER && lua_tonumber(L, 1) == number && world.order().join(number))
        announceMembership(world, couldVote);
    return 0;
}

int orderLeaveOrder(lua_State* L) {
    WorldHost& world = worldOf(L);
    const bool couldVote = world.order().canVote();
    if (world.order().leave())
        announceMembership(world, couldVote);
    return 0;
}

// "Отправить голоса за бонусы. Результат голосования приходит в
// EventOrderVoteAnswer." A refusal is an answer too, and the event carries which
// it was -- so a panel that waits for the answer gets one either way.
int orderSendBonusVotes(lua_State* L) {
    std::vector<QString> wanted;
    if (lua_type(L, 1) == LUA_TTABLE) {
        lua_pushnil(L);
        while (lua_next(L, 1) != 0) {
            if (const ResourceInfo* const info =
                    resourceIdAt(L, -1, ResourceKind::OrderBonus))
                wanted.push_back(info->sysName);
            lua_pop(L, 1);
        }
    }
    WorldHost& world = worldOf(L);
    const OrderWorld::VoteResult result = world.order().vote(wanted);
    world.announceOrderVote(result.accepted, result.reason);
    if (result.accepted) {
        world.fireEvent("EVENT_ORDER_CAN_VOTE_CHANGED", EventPayload{}.set("canVote", false));
        world.fireEvent("EVENT_ORDER_INFO_CHANGED");
    }
    return 0;
}

// The three requests. A run has no server to ask, and the data is already here,
// so each one announces that it arrived -- which is what an addon waits for
// before reading, and doing nothing at all would hang exactly those addons.
//
// Which event is named by an enumerator and not by a `const char*` template
// argument: an array of characters passed as a template argument decays into a
// pointer at every substitution (ES.42), while a literal picked here does not.
enum class OrderRequest : std::uint8_t { Info, Achievements };

template <OrderRequest Which>
int orderRequest(lua_State* L) {
    worldOf(L).fireEvent(Which == OrderRequest::Info ? "EVENT_ORDER_INFO_CHANGED"
                                                     : "EVENT_ORDER_ACHIEVEMENTS_CHANGED");
    return 0;
}

} // namespace

void installOrderLibraries(LuaVm& vm) {
    installLibrary(
        vm.state(), "order",
        {{"GetMainPlayerOrder", orderGetMainPlayerOrder},
         {"IsOrderAvailable", orderIsOrderAvailable},
         {"CanVote", orderCanVote},
         {"GetOrdersList", orderGetOrdersList},
         {"GetOrderInfo", orderGetOrderInfo},
         {"GetOrderStats", orderGetOrderStats},
         {"GetBattleEvents", orderGetBattleEvents},
         {"GetBonusVoitingList", orderGetBonusVoitingList},
         {"GetOrderBonus", orderGetOrderBonus},
         {"GetVotedBonuses", orderGetVotedBonuses},
         {"GetOrderBonusInfo", orderGetOrderBonusInfo},
         {"GetBonusDuration", orderGetBonusDuration},
         {"GetMainPlayerVoteWeight", orderGetMainPlayerVoteWeight},
         {"GetMaxAvatarVotesCount", orderGetMaxAvatarVotesCount},
         {"GetPrestigeSections", orderGetSections<Ladder::Prestige>},
         {"GetRatingSections", orderGetSections<Ladder::Rating>},
         {"GetAchievements", orderGetAchievements},
         {"GetPreviousAchievementTop", orderGetPreviousAchievementTop},
         {"GetSeasonStartDate", orderGetSeasonStartDate},
         {"SetMainPlayerOrder", orderSetMainPlayerOrder},
         {"LeaveOrder", orderLeaveOrder},
         {"SendBonusVotes", orderSendBonusVotes},
         {"RequestOrderInfo", orderRequest<OrderRequest::Info>},
         {"RequestPrestigeAchivements", orderRequest<OrderRequest::Achievements>},
         {"RequestRatingAchivements", orderRequest<OrderRequest::Achievements>}});
}

} // namespace aoui::emu
