#include "emu/host_rules.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QLatin1StringView>
#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_quests.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/world_ids.h"
#include "emu/world_map.h"
#include "emu/world_rules.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] RuleWorld& rulesOf(lua_State* L) { return worldOf(L).rules(); }

// "getHidden: Boolean or nil - ... по умолчанию false" -- the same optional
// second argument on three of the readers, read the same way in all three.
[[nodiscard]] RuleWorld::Hidden hiddenArgument(lua_State* L, int at) {
    return lua_toboolean(L, at) != 0 ? RuleWorld::Hidden::Include : RuleWorld::Hidden::Skip;
}

void pushRuleId(lua_State* L, const FixtureRuleEvent& event) {
    pushResourceId(L, ResourceKind::Rule,
                   worldOf(L).resources().intern(ResourceKind::Rule, event.resourceName,
                                                 ResourceInfo{.name = event.name,
                                                              .sysName = event.resourceName,
                                                              .description = event.description}));
}

int rulesGetEvents(lua_State* L) {
    const std::vector<std::size_t> shown = rulesOf(L).listed(hiddenArgument(L, 1));
    lua_newtable(L);
    for (const auto& [at, event] : std::views::enumerate(shown)) {
        pushRuleEventId(L, event);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    return 1;
}

// The two lookups: by the RESOURCE behind the event, and by its own system name.
// Both refuse a hidden event unless the caller asked for hidden ones, which is
// what the flag is for -- an addon that finds a hidden event by name would be
// finding something the client is deliberately not showing it.
enum class EventKey : std::uint8_t { RuleId, SysName };

template <EventKey Which>
int rulesGetEventBy(lua_State* L) {
    const RuleWorld& rules = rulesOf(L);
    std::optional<std::size_t> found;
    if constexpr (Which == EventKey::RuleId) {
        const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Rule);
        if (info != nullptr)
            found = rules.eventByResource(info->sysName);
    } else {
        found = rules.eventNamed(checkLuaText(L, 1));
    }
    if (!found.has_value())
        return 0;
    if (rules.event(*found)->hidden && hiddenArgument(L, 2) == RuleWorld::Hidden::Skip)
        return 0;
    pushRuleEventId(L, *found);
    return 1;
}

int rulesGetEventCounter(lua_State* L) {
    const std::optional<std::size_t> which = objectIdRuleEventAt(L, 1);
    const FixtureRuleEvent* const event = which.has_value() ? rulesOf(L).event(*which) : nullptr;
    if (event == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"value", event->counterValue}, {"limit", event->counterLimit}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "reward: table ... Формат полей таблицы, как в avatar.GetQuestReward( questId )".
void pushEventReward(lua_State* L, const FixtureRuleEvent& event) {
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(event.rewardMoney));
    lua_setfield(L, -2, "money");
    lua_pushnumber(L, static_cast<lua_Number>(event.rewardExperience));
    lua_setfield(L, -2, "experience");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"loyalty", event.rewardLoyalty},
             {"authority", event.rewardAuthority},
             {"mandatoryItemsCount", 0},
             {"selectableItemsCount", 0}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const char* const key : {"mandatoryItems", "selectableItems"}) {
        lua_newtable(L);
        lua_setfield(L, -2, key);
    }
    lua_setfield(L, -2, "reward");
}

int rulesGetEventInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdRuleEventAt(L, 1);
    if (!which.has_value())
        return 0;
    pushRuleEventInfo(L, *which);
    return 1;
}

int rulesGetNotificationInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdRuleEventAt(L, 1);
    const FixtureRuleEvent* const event = which.has_value() ? rulesOf(L).event(*which) : nullptr;
    if (event == nullptr)
        return 0;
    const char* const notification = enumName(kRuleNotificationNames, event->notification);
    lua_newtable(L);
    lua_getglobal(L, notification);
    lua_setfield(L, -2, "type");
    lua_pushstring(L, notification);
    lua_setfield(L, -2, "sysType");
    // "text: WString or nil - кастомный текст": absent unless the event has one,
    // which is the branch that draws the notification's own picture instead.
    if (!event->notificationText.isEmpty()) {
        pushWString(L, event->notificationText);
        lua_setfield(L, -2, "text");
    }
    return 1;
}

// ---- the schedule -----------------------------------------------------------

// One end of an interval. Which fields it carries is decided by the interval's
// KIND, exactly as the card lists them: a daily one names the hour and the
// minute, a weekly one the day of the week, a yearly one the month as well, and
// a one-off one the year on top of that.
void pushTimePoint(lua_State* L, IntervalKind kind, const FixtureTimePoint& point) {
    lua_newtable(L);
    if (kind == IntervalKind::Now || kind == IntervalKind::Never)
        return; // "start: table - пустая таблица"
    const bool dated = kind == IntervalKind::Once || kind == IntervalKind::FromTime ||
                       kind == IntervalKind::Cyclic;
    if (dated) {
        lua_pushinteger(L, point.year);
        lua_setfield(L, -2, "year");
    }
    if (kind == IntervalKind::Yearly || dated) {
        const auto* month = atOrNull(kMonthNames, point.month);
        if (!month)
            return;
        lua_getglobal(L, *month);
        lua_setfield(L, -2, "month");
        lua_pushstring(L, *month);
        lua_setfield(L, -2, "sysMonth");
    }
    // A daily interval names only the hour and the minute; everything longer
    // than a day also names a day. The weekly one's `day` is a day of the WEEK
    // ("1 - понедельник") and the rest are days of the month -- one field, two
    // meanings, and the card is explicit about both.
    if (kind != IntervalKind::Hourly && kind != IntervalKind::Daily) {
        lua_pushinteger(L, point.day);
        lua_setfield(L, -2, "day");
    }
    if (kind != IntervalKind::Hourly) {
        lua_pushinteger(L, point.hour);
        lua_setfield(L, -2, "hour");
    }
    lua_pushinteger(L, point.minute);
    lua_setfield(L, -2, "minute");
}

int rulesGetEventTimeIntervals(lua_State* L) {
    const std::optional<std::size_t> which = objectIdRuleEventAt(L, 1);
    const FixtureRuleEvent* const event = which.has_value() ? rulesOf(L).event(*which) : nullptr;
    lua_newtable(L);
    if (event == nullptr)
        return 1;
    for (const auto& [at, interval] : std::views::enumerate(event->intervals)) {
        lua_newtable(L);
        // Exactly ONE field of the record is filled, and its name is the kind.
        lua_newtable(L);
        pushTimePoint(L, interval.kind, interval.start);
        lua_setfield(L, -2, "start");
        pushTimePoint(L, interval.kind,
                      interval.kind == IntervalKind::FromTime ? interval.start : interval.finish);
        lua_setfield(L, -2, "finish");
        lua_pushnumber(L, static_cast<lua_Number>(interval.durationMs));
        lua_setfield(L, -2, "durationMs");
        lua_setfield(L, -2, enumName(kIntervalKindNames, interval.kind));
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    return 1;
}

// ---- the magic lamp ---------------------------------------------------------

void pushWishmasterId(lua_State* L, const FixtureWishmaster& lamp) {
    pushResourceId(L, ResourceKind::Wishmaster,
                   worldOf(L).resources().intern(ResourceKind::Wishmaster, lamp.sysName,
                                                 ResourceInfo{.name = lamp.name,
                                                              .sysName = lamp.sysName,
                                                              .description = lamp.description}));
}

// "nil ... или индексированная с 0 таблица с таблицами описания" -- a run with
// no lamps answers nothing at all rather than an empty list, which is the branch
// a panel hides itself on.
int rulesGetWishmaster(lua_State* L) {
    const std::vector<FixtureWishmaster>& lamps = rulesOf(L).lamps();
    if (lamps.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, lamp] : std::views::enumerate(lamps)) {
        lua_newtable(L);
        pushWString(L, lamp.name);
        lua_setfield(L, -2, "name");
        pushWString(L, lamp.description);
        lua_setfield(L, -2, "description");
        lua_pushnumber(L, lamp.paymentMultiplier);
        lua_setfield(L, -2, "paymentMultiplier");
        lua_pushinteger(L, lamp.bonusPaymentLimit);
        lua_setfield(L, -2, "bonusPaymentLimit");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int rulesGetWishmasterMultiplyingInfos(lua_State* L) {
    const std::vector<FixtureWishmaster>& lamps = rulesOf(L).lamps();
    lua_newtable(L);
    for (const auto& [at, lamp] : std::views::enumerate(lamps)) {
        lua_newtable(L);
        pushWString(L, lamp.name);
        lua_setfield(L, -2, "name");
        pushWString(L, lamp.description);
        lua_setfield(L, -2, "description");
        lua_pushboolean(L, lamp.previousStepSuccess ? 1 : 0);
        lua_setfield(L, -2, "isPreviousStepSuccess");
        lua_pushnumber(L, lamp.currentBonusValue);
        lua_setfield(L, -2, "currentBonusValue");
        lua_pushinteger(L, lamp.stepsLeft);
        lua_setfield(L, -2, "stepsLeft");
        lua_pushnumber(L, lamp.stepMultiplier);
        lua_setfield(L, -2, "stepMultiplier");
        pushWishmasterId(L, lamp);
        lua_setfield(L, -2, "resourceId");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// A writer that gambles, so it rolls the world's own generator rather than a
// clock: two runs of one fixture must roll the same lamp the same way, which is
// what makes an addon that draws the result testable at all.
int rulesWishmasterRoll(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Wishmaster);
    if (info == nullptr)
        return 0;
    WorldHost& world = worldOf(L);
    const bool success = world.randomBetween(0, 1) == 1;
    if (world.rules().rollMultiplying(info->sysName, success))
        world.announceWishmaster(info->sysName);
    return 0;
}

// ---- the account's billing bonuses ------------------------------------------

void pushBillingId(lua_State* L, const FixtureBillingBonus& bonus) {
    pushResourceId(L, ResourceKind::BillingBonus,
                   worldOf(L).resources().intern(ResourceKind::BillingBonus, bonus.sysName,
                                                 ResourceInfo{.name = bonus.name,
                                                              .sysName = bonus.sysName,
                                                              .description = bonus.description}));
}

// "nil если информация не получена ИЛИ список бонусов пуст".
int rulesBillingGetBonuses(lua_State* L) {
    const std::vector<FixtureBillingBonus>& bonuses = rulesOf(L).bonuses();
    if (bonuses.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, bonus] : std::views::enumerate(bonuses)) {
        pushBillingId(L, bonus);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int rulesBillingGetBonusInfo(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::BillingBonus);
    if (info == nullptr)
        return 0;
    const std::vector<FixtureBillingBonus>& bonuses = rulesOf(L).bonuses();
    const FixtureBillingBonus* found = nullptr;
    for (const FixtureBillingBonus& bonus : bonuses)
        if (bonus.sysName == info->sysName)
            found = &bonus;
    if (found == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, found->name);
    lua_setfield(L, -2, "name");
    pushWString(L, found->description);
    lua_setfield(L, -2, "description");
    pushLuaText(L, found->currency);
    lua_setfield(L, -2, "currency");
    lua_pushinteger(L, found->limitTotal);
    lua_setfield(L, -2, "limitTotal");
    lua_pushnumber(L, found->bonusPercent);
    lua_setfield(L, -2, "bonusPercent");
    lua_pushboolean(L, found->singlePayment ? 1 : 0);
    lua_setfield(L, -2, "isSinglePayment");
    lua_pushinteger(L, found->loyalPart);
    lua_setfield(L, -2, "loyalPart");
    // "limitUnused ... nil если информации нет (см. также rules.BillingInfoUpdate())":
    // absent until the update has been asked for, which is what makes that call
    // worth making.
    if (found->limitUnused.has_value()) {
        lua_pushinteger(L, *found->limitUnused);
        lua_setfield(L, -2, "limitUnused");
    }
    return 1;
}

int rulesBillingUpdate(lua_State* L) {
    WorldHost& world = worldOf(L);
    world.rules().refreshBillingLimits();
    world.fireEvent(
        "EVENT_BILLINGINFO_BONUS_STATUS_CHANGED",
        EventPayload{}.set(
            "status", Ascii{.text = QStringLiteral("ENUM_MsgGetBonusListResultResult_Success")}));
    return 0;
}

} // namespace

void pushRuleEventInfo(lua_State* L, std::size_t which) {
    const WorldHost& world = worldOf(L);
    const FixtureRuleEvent* const event = world.rules().event(which);
    if (event == nullptr) {
        lua_pushnil(L);
        return;
    }
    lua_newtable(L);
    pushRuleEventId(L, which);
    lua_setfield(L, -2, "id");
    pushRuleId(L, *event);
    lua_setfield(L, -2, "resourceId");
    pushWString(L, event->name);
    lua_setfield(L, -2, "name");
    pushWString(L, event->description);
    lua_setfield(L, -2, "description");
    pushLuaText(L, event->sysName);
    lua_setfield(L, -2, "sysName");
    if (!event->sysDebugName.isEmpty()) {
        pushLuaText(L, event->sysDebugName);
        lua_setfield(L, -2, "sysDebugName"); // "or nil для финальной версии"
    }
    lua_pushboolean(L, event->active ? 1 : 0);
    lua_setfield(L, -2, "isActive");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"rating", event->rating}, {"level", event->level}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    if (const std::optional<std::size_t> map = world.maps().mapNamed(event->zonesMap)) {
        pushMapId(L, MapList::ZonesMap, *map);
        lua_setfield(L, -2, "zonesMapId"); // "or nil - если указано"
    }
    if (!event->faction.isEmpty()) {
        pushResourceId(L, ResourceKind::Faction,
                       worldOf(L).resources().intern(
                           ResourceKind::Faction, event->faction,
                           ResourceInfo{.name = event->faction, .sysName = event->faction}));
        lua_setfield(L, -2, "factionId");
    }
    pushEventReward(L, *event);
    // "Элементы таблицы с индексами типа события (RULE_TYPE_...) содержат true,
    // остальные не заполнены" -- the type names are the KEYS, so an addon asks
    // `types[RULE_TYPE_HOLYDAY]` rather than walking a list.
    lua_newtable(L);
    for (const QString& type : event->types) {
        // "Элементы таблицы с ИНДЕКСАМИ типа события (RULE_TYPE_...)" -- the key
        // is the constant's VALUE, so an addon writes `types[RULE_TYPE_HOLYDAY]`
        // and gets true. Keying by the name would answer nil to exactly that.
        for (const auto& [at, ruleType] : std::views::enumerate(kRuleTypeNames)) {
            if (type != QLatin1StringView(ruleType))
                continue;
            lua_pushboolean(L, 1);
            lua_rawseti(L, -2, static_cast<int>(at));
        }
    }
    lua_setfield(L, -2, "types");
    if (event->location.has_value()) {
        pushQuestLocation(L, *event->location);
        lua_setfield(L, -2, "location"); // "or nil - если задана"
    }
}

void installRuleLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // Whoever reports a constant declares it: the notification type, the months
    // and the days of the week are all REPORTED by this library, and a number
    // without its name is a number no script can branch on.
    // RULE_TYPE_... is reported as the KEY of the `types` table, so this file
    // declares it too: a key nobody can name is a key nobody can look up.
    for (const auto& [at, ruleType] : std::views::enumerate(kRuleTypeNames))
        vm.declareGlobal(ruleType, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
    for (const auto& family :
         {std::span<const char* const>(kRuleNotificationNames),
          std::span<const char* const>(kMonthNames), std::span<const char* const>(kDayOfWeekNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at, first = family.data() == kDayOfWeekNames.data()](
                                       lua_State* stateL) {
                // "День недели, начиная с 1", "Месяц, начиная с 0" -- two
                // families of the same shape whose numbering the docs state
                // outright, and differently.
                lua_pushinteger(stateL, static_cast<lua_Integer>(at + (first ? 1 : 0)));
            });

    installLibrary(L, "rules",
                   {{"GetEvents", rulesGetEvents},
                    {"GetEventInfo", rulesGetEventInfo},
                    {"GetEventByRuleId", rulesGetEventBy<EventKey::RuleId>},
                    {"GetEventBySysName", rulesGetEventBy<EventKey::SysName>},
                    {"GetEventCounter", rulesGetEventCounter},
                    {"GetEventTimeIntervals", rulesGetEventTimeIntervals},
                    {"GetNotificationInfo", rulesGetNotificationInfo},
                    {"GetWishmaster", rulesGetWishmaster},
                    {"GetWishmasterMultiplyingInfos", rulesGetWishmasterMultiplyingInfos},
                    {"WishmasterRollMultiplying", rulesWishmasterRoll},
                    {"BillingInfoGetBonuses", rulesBillingGetBonuses},
                    {"BillingInfoGetBonusInfo", rulesBillingGetBonusInfo},
                    {"BillingInfoUpdate", rulesBillingUpdate}});
}

} // namespace aoui::emu
