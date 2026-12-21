#include "emu/host_queue.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QLatin1StringView>
#include <QScopedValueRollback>

#include "emu/lua_string.h"
#include "emu/world_roster.h"

using namespace Qt::Literals::StringLiterals;

#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/sandbox_layout.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_battle.h"
#include "emu/world_ids.h"
#include "emu/world_queue.h"
#include "emu/world_rules.h"
#include "emu/wstring.h"
#include "model/widget.h"

namespace aoui::emu {
namespace {

[[nodiscard]] QueueWorld& queuesOf(lua_State* L) { return worldOf(L).queues(); }

// One resource of a kind this subsystem hands out by name. Interned like every
// other, so two questions about one event answer with the same object.
void pushNamedResource(lua_State* L, ResourceKind kind, const QString& sysName,
                       const QString& name = QString()) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName,
                       ResourceInfo{.name = name.isEmpty() ? sysName : name,
                                    .sysName = sysName}));
}

[[nodiscard]] std::optional<std::size_t> eventArgument(lua_State* L, int at) {
    // "eventId: ObjectId or InstancedEventResourceId or nil" -- CanJoin takes
    // either, and the rest take one or the other, so both are tried and the
    // caller decides what nothing means.
    if (const std::optional<std::size_t> which = objectIdQueueEventAt(L, at))
        return which;
    if (const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::InstancedEvent))
        return queuesOf(L).eventByResource(info->sysName);
    return std::nullopt;
}

[[nodiscard]] std::optional<std::size_t> destinationArgument(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::LfgDestination);
    return info == nullptr ? std::nullopt : queuesOf(L).destinationNamed(info->sysName);
}

[[nodiscard]] ResourceRef destinationRef(WorldHost& world, const FixtureLfgDestination& target) {
    constexpr auto kind = ResourceKind::LfgDestination;
    const auto& resource = world.resources().intern(
        kind, target.sysName,
        ResourceInfo{.name = target.name.isEmpty() ? target.sysName : target.name,
                     .sysName = target.sysName});
    return {.kind = kind, .info = &resource};
}

// ---- the two records both libraries share -----------------------------------

void pushQueueReward(lua_State* L, const FixtureQueueReward& reward) {
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"money", reward.money}, {"experience", reward.experience}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"loyalty", reward.loyalty},
             {"authority", reward.authority},
             {"mandatoryItemsCount",
              std::max(reward.mandatoryItemsCount,
                       static_cast<int>(reward.mandatoryItems.size()))}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, items] :
         std::initializer_list<std::pair<const char*, const QStringList*>>{
             {"mandatoryItems", &reward.mandatoryItems},
             {"alternativeItems", &reward.alternativeItems}}) {
        lua_newtable(L);
        for (const auto& [at, item] : std::views::enumerate(*items)) {
            if (const auto id = worldOf(L).items().idBySysName(item)) {
                pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
                lua_rawseti(L, -2, static_cast<int>(at));
            }
        }
        lua_setfield(L, -2, key);
    }
    lua_newtable(L);
    for (const auto& [at, reputation] : std::views::enumerate(reward.reputations)) {
        lua_newtable(L);
        pushWString(L, reputation.first);
        lua_setfield(L, -2, "faction");
        lua_pushinteger(L, reputation.second);
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированный с 0"
    }
    lua_setfield(L, -2, "reputations");
    lua_newtable(L);
    for (const auto& [at, currency] : std::views::enumerate(reward.currencies)) {
        lua_newtable(L);
        pushNamedResource(L, ResourceKind::Currency, currency.first);
        lua_setfield(L, -2, "currencyId");
        lua_pushinteger(L, currency.second);
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "currencies");
    lua_newtable(L);
    for (const auto& [at, unlock] : std::views::enumerate(reward.unlocks)) {
        pushNamedResource(L, ResourceKind::Unlock, unlock);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированный с 1"
    }
    lua_setfield(L, -2, "unlocks");
}

// "RequirementsTable: table of tables - индексированный с 0 список ... описаний
// требований". A fixture writes SIMPLE requirements, which are the ones a panel
// draws: the leaf that failed and why.
void pushRequirements(lua_State* L, const std::vector<FixtureRequirement>& requirements) {
    lua_newtable(L);
    lua_newtable(L);
    for (const auto& [at, one] : std::views::enumerate(requirements)) {
        lua_newtable(L);
        lua_pushboolean(L, one.success ? 1 : 0);
        lua_setfield(L, -2, "success");
        lua_pushinteger(L, one.cause);
        lua_setfield(L, -2, "cause");
        pushLuaText(L, one.sysCause);
        lua_setfield(L, -2, "sysCause");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "isInNotPredicate");
        if (!one.text.isEmpty()) {
            pushWString(L, one.text);
            lua_setfield(L, -2, "text"); // "WString or nil"
        }
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "requirements");
}

// ---- matchMaking: the events ------------------------------------------------

// The start time of an event. The same nine-kind record the calendar uses, with
// matchMaking's own field set -- and its weekly day starts at 0 where the
// calendar's starts at 1, which is why this is its own reader.
void pushStartTime(lua_State* L, const FixtureTimeInterval& interval) {
    lua_newtable(L);
    lua_newtable(L);
    const IntervalKind kind = interval.kind;
    if (kind != IntervalKind::Now && kind != IntervalKind::Never) {
        if (kind == IntervalKind::Once) {
            lua_pushinteger(L, interval.start.year);
            lua_setfield(L, -2, "year");
        }
        if (kind == IntervalKind::Yearly || kind == IntervalKind::Once) {
            const auto month = static_cast<std::size_t>(interval.start.month) % kMonthNames.size();
            lua_getglobal(L, nameAt(kMonthNames, month));
            lua_setfield(L, -2, "month");
            lua_pushstring(L, nameAt(kMonthNames, month));
            lua_setfield(L, -2, "sysMonth");
        }
        if (kind != IntervalKind::Hourly && kind != IntervalKind::Daily) {
            lua_pushinteger(L, interval.start.day);
            lua_setfield(L, -2, "day");
        }
        if (kind != IntervalKind::Hourly) {
            lua_pushinteger(L, interval.start.hour);
            lua_setfield(L, -2, "hour");
        }
        lua_pushinteger(L, interval.start.minute);
        lua_setfield(L, -2, "minute");
    }
    lua_setfield(L, -2, enumName(kIntervalKindNames, kind));
}

void pushEventTypeInfo(lua_State* L, const FixtureInstancedEvent& event) {
    lua_newtable(L);
    if (event.typeKind == EventTypeKind::Lfg) {
        lua_pushboolean(L, event.leaderDepartOnly ? 1 : 0);
        lua_setfield(L, -2, "leaderDepartOnly");
        if (!event.requiredItem.isEmpty()) {
            pushNamedResource(L, ResourceKind::Item, event.requiredItem);
            lua_setfield(L, -2, "requiredItem");
        }
        if (!event.requiredCurrency.isEmpty()) {
            pushNamedResource(L, ResourceKind::Currency, event.requiredCurrency);
            lua_setfield(L, -2, "requiredCurrency");
        }
        // The fixture provides no restriction to a single operation.
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "departOnly");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "joinOnly");
    } else if (event.typeKind == EventTypeKind::RatingPvP) {
        // Arena capacity counts the two teams together.
        lua_getglobal(L, event.capacity == 12 ? "ENUM_RatingArenaType_6x6"
                                              : "ENUM_RatingArenaType_3x3");
        lua_setfield(L, -2, "ratingType");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "isRatingShuffle");
    }
}

void pushAchievements(lua_State* L, const std::vector<FixtureBattleAchievement>& achievements) {
    lua_newtable(L);
    for (const auto& [at, one] : std::views::enumerate(achievements)) {
        lua_newtable(L);
        if (!one.sysName.isEmpty()) {
            pushLuaText(L, one.sysName);
            lua_setfield(L, -2, "sysName"); // "string или nil"
        }
        pushWString(L, one.name);
        lua_setfield(L, -2, "name");
        pushWString(L, one.description);
        lua_setfield(L, -2, "description");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"weight", one.weight}, {"finalWeight", one.finalWeight}, {"value", one.value}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_pushboolean(L, one.showInTable ? 1 : 0);
        lua_setfield(L, -2, "showInTable");
        lua_rawseti(L, -2, static_cast<int>(at)); // "начиная от 0"
    }
}

// The stock PvP tab also displays the list while open. Its visibility
// must never change a Lua addon's own ListenEvents subscription.
[[nodiscard]] bool hasEventList(lua_State* L) {
    const auto& queues = queuesOf(L);
    if (queues.events().empty())
        return false;
    if (queues.listening())
        return true;
    const auto& binding = bindingFor(L);
    if (!binding.clientInterfaceActive() || !queues.canUseMatchMaking())
        return false;
    const auto* widget = binding.stockForm("LFG");
    for (const auto* name : {"LFG", "List", "PvP"}) {
        if (!widget)
            return false;
        const auto children = WidgetRegistry::childrenOf(*widget);
        const auto found = std::ranges::find(children, name, &model::Widget::Name);
        if (found == children.end())
            return false;
        widget = *found;
    }
    return binding.layout().isShown(*widget);
}

int queueGetEvents(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    // "если есть информация о существующих инстанс-ивентах, то таблица ... если
    // нет, то nil" -- and information arrives only once somebody listens.
    if (!hasEventList(L))
        return 0;
    lua_newtable(L);
    for (std::size_t at = 0; at < queues.events().size(); ++at) {
        pushQueueEventId(L, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int queueGetEventCategories(lua_State* L) {
    const QStringList categories = queuesOf(L).eventCategories();
    if (categories.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(categories)) {
        pushNamedResource(L, ResourceKind::InstancedEventCategory, category);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "type: String or nil - ... 'pvp' ... 'pve' ... nil - все сражения".
int queueGetEventsByCategory(lua_State* L) {
    const ResourceInfo* const info =
        resourceIdAt(L, 1, ResourceKind::InstancedEventCategory);
    if (info == nullptr)
        return 0;
    const char* const side = luaL_optstring(L, 2, nullptr);
    const QueueWorld& queues = queuesOf(L);
    lua_newtable(L);
    int at = 0;
    for (const auto& [which, event] : std::views::enumerate(queues.events())) {
        if (event.category != info->sysName)
            continue;
        if (side != nullptr && QLatin1StringView(side) == "pve"_L1 && !event.pve)
            continue;
        if (side != nullptr && QLatin1StringView(side) == "pvp"_L1 && event.pve)
            continue;
        pushQueueEventId(L, static_cast<std::size_t>(which));
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

int queueGetEventInfo(lua_State* L) {
    const std::optional<std::size_t> which = eventArgument(L, 1);
    const FixtureInstancedEvent* const event =
        which.has_value() ? queuesOf(L).event(*which) : nullptr;
    if (event == nullptr)
        return 0;
    lua_newtable(L);
    pushQueueEventId(L, *which);
    lua_setfield(L, -2, "id");
    pushWString(L, event->name);
    lua_setfield(L, -2, "name");
    if (!event->rawName.isEmpty() && event->rawName != event->name) {
        pushWString(L, event->rawName);
        lua_setfield(L, -2, "rawName"); // "nil если совпадает с name"
    }
    pushWString(L, event->description);
    lua_setfield(L, -2, "description");
    pushNamedResource(L, ResourceKind::InstancedEvent, event->resource, event->name);
    lua_setfield(L, -2, "resourceId");
    pushNamedResource(L, ResourceKind::InstancedEventCategory, event->category);
    lua_setfield(L, -2, "category");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isAvailable", event->available},
             {"allowQuickExit", event->allowQuickExit},
             {"hasDoubleBonus", event->hasDoubleBonus},
             {"ignoreFactions", event->ignoreFactions},
             {"leaderDepartOnly", event->leaderDepartOnly},
             {"soloMode", event->soloMode},
             {"isHighPriority", event->highPriority},
             {"isLowPriority", !event->highPriority},
             {"isPvE", event->pve},
             {"exclusive", event->exclusive},
             {"leaderOnly", event->leaderOnly},
             {"canJoinActiveEvent", event->canJoinActiveEvent},
             {"isAvatarJoined", queuesOf(L).joined(*which)}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    pushLuaText(L, event->failCause);
    lua_setfield(L, -2, "sysCause");
    for (const auto& [key, sysName] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"requiredItem", &event->requiredItem}, {"ticket", &event->ticketItem}}) {
        if (sysName->isEmpty())
            continue; // "ItemId or nil"
        pushNamedResource(L, ResourceKind::Item, *sysName);
        lua_setfield(L, -2, key);
    }
    if (!event->requiredCurrency.isEmpty()) {
        pushNamedResource(L, ResourceKind::Currency, event->requiredCurrency);
        lua_setfield(L, -2, "requiredCurrency");
    }
    lua_getglobal(L, enumName(kMatchMechanicsNames, event->mechanics));
    lua_setfield(L, -2, "mechanicsType");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"maxVisitsPerDay", event->maxVisitsPerDay},
             {"maxVisitsPerWeek", event->maxVisitsPerWeek},
             {"minAvatarLevel", event->minAvatarLevel},
             {"minAvatarsCount", event->minAvatarsCount},
             {"capacity", event->capacity},
             {"inviteTimeout", event->inviteTimeoutMs},
             {"activeEventJoinPeriod", event->activeEventJoinPeriod}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, static_cast<lua_Number>(event->durationMs));
    lua_setfield(L, -2, "duration");
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, const std::optional<int>*>>{
             {"todayVisits", &event->todayVisits}, {"weeklyVisits", &event->weeklyVisits}}) {
        if (!value->has_value())
            continue; // "если нет, то информация отсутствует"
        lua_pushinteger(L, **value);
        lua_setfield(L, -2, key);
    }
    lua_pushstring(L, enumName(kEventTypeNames, event->typeKind));
    lua_setfield(L, -2, "eventType");
    pushEventTypeInfo(L, *event);
    lua_setfield(L, -2, "eventTypeInfo");
    if (!event->startTimes.empty()) {
        pushStartTime(L, event->startTimes.front());
        lua_setfield(L, -2, "startTime");
    }
    lua_newtable(L);
    for (const auto& [at, startTime] : std::views::enumerate(event->startTimes)) {
        pushStartTime(L, startTime);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексируется от 0"
    }
    lua_setfield(L, -2, "startTimes");
    if (!event->difficultyText.isEmpty()) {
        pushWString(L, event->difficultyText);
        lua_setfield(L, -2, "difficulty"); // "wstring or nil"
    }
    const char* const difficulty = enumName(kLfgDifficultyNames, event->difficulty);
    lua_getglobal(L, difficulty);
    lua_setfield(L, -2, "difficultyMode");
    lua_pushstring(L, difficulty);
    lua_setfield(L, -2, "sysDifficultyMode");
    return 1;
}

int queueGetEventReward(lua_State* L) {
    const std::optional<std::size_t> which = eventArgument(L, 1);
    const FixtureInstancedEvent* const event =
        which.has_value() ? queuesOf(L).event(*which) : nullptr;
    if (event == nullptr)
        return 0;
    pushQueueReward(L, event->reward);
    return 1;
}

int queueGetJoinRequirements(lua_State* L) {
    const std::optional<std::size_t> which = eventArgument(L, 1);
    const FixtureInstancedEvent* const event =
        which.has_value() ? queuesOf(L).event(*which) : nullptr;
    if (event == nullptr)
        return 0;
    pushRequirements(L, event->requirements);
    return 1;
}

int queueGetEventJoinTimeEstimate(lua_State* L) {
    const std::optional<std::size_t> which = eventArgument(L, 1);
    const FixtureInstancedEvent* const event =
        which.has_value() ? queuesOf(L).event(*which) : nullptr;
    if (event == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, event->joinEstimateMinutes);
    lua_setfield(L, -2, "time");
    return 1;
}

int queueGetAutoDepartTime(lua_State* L) {
    const std::optional<std::size_t> which = eventArgument(L, 1);
    const FixtureInstancedEvent* const event =
        which.has_value() ? queuesOf(L).event(*which) : nullptr;
    if (event == nullptr || event->autoDepartMs == 0)
        return 0; // "если нет то nil"
    pushFullDateTime(L, event->autoDepartMs);
    return 1;
}

// The three questions about one event that are flags rather than records.
enum class EventFlag : std::uint8_t { Pve, Raid, FreePass, Exists };

template <EventFlag Which>
int queueEventIs(lua_State* L) {
    const std::optional<std::size_t> which = eventArgument(L, 1);
    const FixtureInstancedEvent* const event =
        which.has_value() ? queuesOf(L).event(*which) : nullptr;
    const bool answer = event != nullptr && (Which == EventFlag::Pve        ? event->pve
                                             : Which == EventFlag::Raid     ? event->raid
                                             : Which == EventFlag::FreePass ? false
                                                                            : true);
    lua_pushboolean(L, answer ? 1 : 0);
    return 1;
}

// ---- matchMaking: where the avatar stands -----------------------------------

int queueCanUseMatchMaking(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    lua_pushboolean(L, queues.canUseMatchMaking() ? 1 : 0);
    // "string ... - если первое значение false, строка с причиной": two return
    // values, and the second one only when the first says no.
    if (queues.canUseMatchMaking())
        return 1;
    pushLuaText(L, queues.matchMakingFailCause());
    return 2;
}

int queueCanJoin(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    if (!queues.canUseMatchMaking() || queues.currentBattle().has_value()) {
        lua_pushboolean(L, 0);
        return 1;
    }
    // "Если конкретный эвент не задан ... проверяет наличие возможности принять
    // участие в каком-либо эвенте."
    if (lua_isnoneornil(L, 1)) {
        bool any = false;
        for (const FixtureInstancedEvent& event : queues.events())
            any = any || event.available;
        lua_pushboolean(L, any ? 1 : 0);
        return 1;
    }
    const std::optional<std::size_t> which = eventArgument(L, 1);
    const FixtureInstancedEvent* const event =
        which.has_value() ? queues.event(*which) : nullptr;
    lua_pushboolean(L, event != nullptr && event->available && !queues.joined(*which) ? 1 : 0);
    return 1;
}

enum class QueueQuestion : std::uint8_t {
    InEvent, JoinedAny, Away, Return, ListValid, ProgressExists, RatingAvailable,
};

template <QueueQuestion Which>
int queueAsk(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    bool answer = false;
    if constexpr (Which == QueueQuestion::InEvent)
        answer = queues.currentBattle().has_value();
    else if constexpr (Which == QueueQuestion::JoinedAny)
        answer = queues.joinedAny();
    else if constexpr (Which == QueueQuestion::Away)
        answer = queues.canStepAway();
    else if constexpr (Which == QueueQuestion::Return)
        answer = queues.canReturn();
    else if constexpr (Which == QueueQuestion::ListValid)
        answer = hasEventList(L);
    else if constexpr (Which == QueueQuestion::ProgressExists)
        answer = queues.progress().exists;
    else
        answer = !queues.ratingUrl().isEmpty() || queues.rating(0) ||
                 std::ranges::any_of(worldOf(L).roster().live(), [](const auto* slot) {
                     return slot->unit.player && !slot->unit.ratings.empty();
                 });
    lua_pushboolean(L, answer ? 1 : 0);
    return 1;
}

int queueJoinedSpecific(lua_State* L) {
    const QueueWorld::Side side =
        lua_toboolean(L, 1) != 0 ? QueueWorld::Side::Pve : QueueWorld::Side::Pvp;
    lua_pushboolean(L, queuesOf(L).joinedAny(side) ? 1 : 0);
    return 1;
}

int queueGetCurrentBattleInfo(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    const std::optional<std::size_t> which = queues.currentBattle();
    const FixtureInstancedEvent* const event = which.has_value() ? queues.event(*which) : nullptr;
    if (event == nullptr)
        return 0; // "если аватар не участвует в сражении, то nil"
    lua_newtable(L);
    pushQueueEventId(L, *which);
    lua_setfield(L, -2, "id");
    pushWString(L, event->name);
    lua_setfield(L, -2, "name");
    pushWString(L, event->description);
    lua_setfield(L, -2, "description");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isCommonShard", event->commonShard},
             {"isRatingShuffle", false},
             {"isPvE", event->pve},
             {"ignoreFactions", event->ignoreFactions},
             {"allowQuickExit", event->allowQuickExit}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    lua_getglobal(L, enumName(kMatchMechanicsNames, event->mechanics));
    lua_setfield(L, -2, "mechanicsType");
    lua_pushnumber(L, static_cast<lua_Number>(event->durationMs));
    lua_setfield(L, -2, "duration");
    lua_pushinteger(L, event->winCounter);
    lua_setfield(L, -2, "winCounter");
    pushAchievements(L, event->achievements);
    lua_setfield(L, -2, "achievements");
    return 1;
}

void pushScores(lua_State* L, const std::vector<BattleScore>& scores, const char* field) {
    lua_newtable(L);
    for (const auto& [index, score] : std::views::enumerate(scores)) {
        lua_newtable(L);
        if (!score.sysName.isEmpty()) {
            pushLuaText(L, score.sysName);
            lua_setfield(L, -2, "sysName");
        }
        pushWString(L, score.name);
        lua_setfield(L, -2, "name");
        pushWString(L, score.description);
        lua_setfield(L, -2, "description");
        lua_pushinteger(L, score.amount);
        lua_setfield(L, -2, field);
        lua_rawseti(L, -2, static_cast<int>(index));
    }
}

void pushBattleClass(lua_State* L, const FixtureBattleMember& member,
                     const WorldRoster::UnitSlot* slot) {
    const auto& sys = member.raceClass;
    const auto& label = slot && !slot->unit.classLabel.isEmpty() ? slot->unit.classLabel : sys;
    const auto race = slot ? slot->unit.raceSysName : QString{};
    lua_newtable(L);
    for (const auto* key : {"name", "className", "description"}) {
        pushWString(L, label);
        lua_setfield(L, -2, key);
    }
    for (const auto* key : {"sysName", "sysClassName"}) {
        pushLuaText(L, sys);
        lua_setfield(L, -2, key);
    }
    pushLuaText(L, race);
    lua_setfield(L, -2, "sysRaceName");
    pushWString(L, race);
    lua_setfield(L, -2, "raceName");
}

int queueGetEventProgressInfo(lua_State* L) {
    const FixtureBattleProgress& progress = queuesOf(L).progress();
    if (!progress.exists)
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, progress.completed ? 1 : 0);
    lua_setfield(L, -2, "completed");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"durationMs", progress.durationMs}, {"elapsedMs", progress.elapsedMs}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    lua_pushinteger(L, progress.round);
    lua_setfield(L, -2, "round");
    // "ключи - номера раундов, значения - длительность/время старта раундов":
    // one entry per round played, the current one included.
    for (const char* const key : {"durationsByRound", "startTimesByRound"}) {
        lua_newtable(L);
        for (int round = 0; round <= progress.round; ++round) {
            lua_pushnumber(L, static_cast<lua_Number>(progress.durationMs));
            lua_rawseti(L, -2, round);
        }
        lua_setfield(L, -2, key);
    }
    if (!progress.winnerMark.isEmpty()) {
        pushNamedResource(L, ResourceKind::BattlegroundMark, progress.winnerMark);
        lua_setfield(L, -2, "winnerBattlegroundMarkId");
    }
    if (!progress.winnerFaction.isEmpty()) {
        pushNamedResource(L, ResourceKind::Faction, progress.winnerFaction);
        lua_setfield(L, -2, "winnerFactionId");
    }
    lua_newtable(L);
    for (const auto& [at, member] : std::views::enumerate(progress.members)) {
        lua_newtable(L);
        pushWString(L, member.name);
        lua_setfield(L, -2, "name");
        pushWString(L, member.shardName);
        lua_setfield(L, -2, "shardName");
        const auto& roster = worldOf(L).roster();
        const auto id = roster.uniqueUnitNamed(member.unitName);
        const auto* slot = id ? roster.find(*id) : nullptr;
        pushBattleClass(L, member, slot);
        lua_setfield(L, -2, "raceClass");
        if (slot) {
            pushObjectId(L, slot->id);
            lua_setfield(L, -2, "id"); // "ObjectId or nil (если доступен)"
        }
        if (!member.faction.isEmpty()) {
            pushNamedResource(L, ResourceKind::Faction, member.faction);
            lua_setfield(L, -2, "factionId");
        }
        lua_pushboolean(L, member.present ? 1 : 0);
        lua_setfield(L, -2, "present");
        if (!member.mark.isEmpty()) {
            pushNamedResource(L, ResourceKind::BattlegroundMark, member.mark);
            lua_setfield(L, -2, "battlegroundMarkId");
        }
        pushScores(L, member.achievements, "value");
        lua_setfield(L, -2, "achievements");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "members");
    return 1;
}

int queueGetEventScore(lua_State* L) {
    const FixtureBattleProgress& progress = queuesOf(L).progress();
    if (!progress.exists || progress.teamScores.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, team] : std::views::enumerate(progress.teamScores)) {
        const auto& [mark, scored] = team;
        lua_newtable(L);
        if (!mark.isEmpty()) {
            pushNamedResource(L, ResourceKind::BattlegroundMark, mark);
            lua_setfield(L, -2, "teamMarkId");
        }
        pushScores(L, scored, "amount");
        lua_setfield(L, -2, "teamAchievements");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "Получить информацию о текущих боевых ролях персонажей в группе."
int queueGetMembersRoles(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    const bool specific = !lua_isnoneornil(L, 1);
    const auto index = specific ? eventArgument(L, 1) : queues.currentBattle();
    lua_newtable(L);
    if (specific && (!index || !queues.event(*index)))
        return 1;
    int at = 0;
    for (const LfgRole role : index ? queues.rolesFor(*index) : queues.roles()) {
        lua_newtable(L);
        pushObjectId(L, worldOf(L).roster().avatarId());
        lua_setfield(L, -2, "id");
        lua_getglobal(L, enumName(kLfgRoleNames, role));
        lua_setfield(L, -2, "role");
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// ---- matchMaking: the rating ladder -----------------------------------------

void pushRatingSeason(lua_State* L, const FixtureRatingSeason& season) {
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"over_game", season.games},
             {"wins", season.wins},
             {"score", season.score},
             {"top", season.top}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, static_cast<lua_Number>(season.timeSpentMs));
    lua_setfield(L, -2, "timeSpentMs");
    if (season.difficulty.isEmpty())
        return; // "difficulty: table or nil"
    lua_newtable(L);
    pushWString(L, season.difficulty);
    lua_setfield(L, -2, "name");
    lua_setfield(L, -2, "difficulty");
}

int queueGetRatingScore(lua_State* L) {
    const auto& roster = worldOf(L).roster();
    const auto unit = objectIdUnitAt(L, 2);
    const auto* slot = unit ? roster.find(*unit) : nullptr;
    const auto arena = enumAt(indexArgument(L, 1), RatingArena::Astral);
    if (!slot || !slot->unit.player || !arena)
        return 0;
    const FixtureRatingSeason* current = nullptr;
    const FixtureRatingSeason* last = nullptr;
    const auto& ratings = slot->unit.ratings;
    if (const auto found = ratings.find(*arena); found != ratings.end()) {
        current = &found->second.current;
        if (found->second.last)
            last = &*found->second.last;
    } else if (slot->id == roster.avatarId()) {
        const auto season = static_cast<std::size_t>(*arena) * 2;
        current = queuesOf(L).rating(season);
        last = queuesOf(L).rating(season + 1);
    }
    if (current == nullptr)
        return 0;
    lua_newtable(L);
    pushRatingSeason(L, *current);
    lua_setfield(L, -2, "currentSeason");
    if (last) {
        pushRatingSeason(L, *last);
        lua_setfield(L, -2, "lastSeason"); // "table or nil"
    }
    return 1;
}

int queueGetRatingURL(lua_State* L) {
    const QString& url = queuesOf(L).ratingUrl();
    if (url.isEmpty())
        return 0;
    pushWString(L, url);
    return 1;
}

// ---- matchMaking: the writers -----------------------------------------------

int queueListenEvents(lua_State* L) {
    WorldHost& world = worldOf(L);
    const bool wanted = lua_toboolean(L, 1) != 0;
    if (world.queues().listening() == wanted)
        return 0;
    world.queues().listen(wanted);
    // "получение информации ... включено и информация уже получена" -- the list
    // becomes valid, and an addon redraws from the event rather than from a poll.
    world.fireEvent("EVENT_MATCH_MAKING_EVENTS_CHANGED");
    world.fireEvent("EVENT_MATCH_MAKING_EVENT_LIST_CHANGED");
    return 0;
}

enum class LeaveBy : std::uint8_t { ObjectId, ResourceId };

template <LeaveBy Which>
int queueLeaveQueue(lua_State* L) {
    std::optional<std::size_t> which;
    if constexpr (Which == LeaveBy::ResourceId) {
        if (const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::InstancedEvent))
            which = queuesOf(L).eventByResource(info->sysName);
    } else {
        which = eventArgument(L, 1);
    }
    if (!which || !worldOf(L).leaveInstancedEventQueue(*which))
        return luaL_error(L, "matchMaking: cannot leave this queue");
    return 0;
}

enum class BattleStep : std::uint8_t { Away, Back };

template <BattleStep Which>
int queueStep(lua_State* L) {
    WorldHost& world = worldOf(L);
    world.setBattlePresence(Which == BattleStep::Away ? WorldHost::BattlePresence::Away
                                                      : WorldHost::BattlePresence::Present);
    return 0;
}

// ---- lfgLib -----------------------------------------------------------------

int lfgIsAvailable(lua_State* L) {
    lua_pushboolean(L, queuesOf(L).lfgAvailable() ? 1 : 0);
    return 1;
}

// "индексация таблицы начинается с 1" for GetDestinations and GetRoles, and
// with 0 for the two by-category readers. The cards differ, so the readers do.
int lfgGetDestinations(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    if (queues.destinations().empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, destination] : std::views::enumerate(queues.destinations())) {
        pushNamedResource(L, ResourceKind::LfgDestination, destination.sysName, destination.name);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int lfgGetDestinationCategories(lua_State* L) {
    const QStringList categories = queuesOf(L).destinationCategories();
    if (categories.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(categories)) {
        pushNamedResource(L, ResourceKind::LfgDestinationCategory, category);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int lfgGetDestinationsInCategory(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::LfgDestinationCategory);
    if (info == nullptr)
        return 0;
    const QueueWorld& queues = queuesOf(L);
    lua_newtable(L);
    int at = 0;
    for (const FixtureLfgDestination& destination : queues.destinations()) {
        if (destination.category != info->sysName)
            continue;
        pushNamedResource(L, ResourceKind::LfgDestination, destination.sysName, destination.name);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int lfgGetCurrentDestination(lua_State* L) {
    const QueueWorld& queues = queuesOf(L);
    const std::optional<std::size_t> which = queues.currentDestination();
    if (!which.has_value())
        return 0;
    pushNamedResource(L, ResourceKind::LfgDestination, queues.destination(*which)->sysName,
                      queues.destination(*which)->name);
    return 1;
}

int lfgGetRoles(lua_State* L) {
    lua_newtable(L);
    const auto& world = worldOf(L);
    int index = 0;
    for (const auto& [at, name] : std::views::enumerate(kLfgRoleNames)) {
        if (!world.lfgRoleAvailable(static_cast<LfgRole>(at)))
            continue;
        lua_getglobal(L, name);
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

[[nodiscard]] std::optional<LfgRole> roleAt(lua_State* L, int at) {
    if (lua_type(L, at) != LUA_TNUMBER)
        return std::nullopt;
    const auto number = lua_tonumber(L, at);
    if (number != std::trunc(number))
        return std::nullopt;
    return enumAt(number, LfgRole::Any);
}

int lfgIsRoleAvailable(lua_State* L) {
    const auto role = roleAt(L, 1);
    if (!role)
        return 0;
    auto& world = worldOf(L);
    const auto& settings = world.settings();
    const QString name = QString::fromLatin1(enumName(kLfgRoleNames, *role));
    const auto builds =
        lua_toboolean(L, 2) != 0 ? WorldHost::LfgBuilds::Active : WorldHost::LfgBuilds::All;
    const bool available = world.lfgRoleAvailable(*role, builds);
    lua_newtable(L);
    lua_pushboolean(L, available ? 1 : 0);
    lua_setfield(L, -2, "success");
    const auto required = settings.lfgRoleRequiredSpells.find(name);
    if (!available && required != settings.lfgRoleRequiredSpells.end() && !required->second.empty()) {
        lua_newtable(L);
        int group = 0;
        for (const auto& combination : required->second) {
            lua_newtable(L);
            int index = 0;
            for (const auto& spell : combination) {
                pushResourceId(L, ResourceKind::Spell, world.resources().intern(
                    ResourceKind::Spell, spell, ResourceInfo{.name = spell, .sysName = spell}));
                lua_rawseti(L, -2, ++index);
            }
            lua_rawseti(L, -2, ++group);
        }
        lua_setfield(L, -2, "requiredSpell");
    }
    return 1;
}

enum class DestinationFlag : std::uint8_t { Available, DepartAvailable, FreePass };

template <DestinationFlag Which>
int lfgDestinationIs(lua_State* L) {
    const std::optional<std::size_t> which = destinationArgument(L, 1);
    const FixtureLfgDestination* const destination =
        which.has_value() ? queuesOf(L).destination(*which) : nullptr;
    const bool answer = destination != nullptr &&
                        (Which == DestinationFlag::Available         ? queuesOf(L).canSearch(*which)
                         : Which == DestinationFlag::DepartAvailable ? queuesOf(L).canDepart(*which)
                                                                     : false);
    lua_pushboolean(L, answer ? 1 : 0);
    return 1;
}

enum class Requirements : std::uint8_t { Entry, Depart };

template <Requirements Which>
int lfgGetRequirements(lua_State* L) {
    const std::optional<std::size_t> which = destinationArgument(L, 1);
    const FixtureLfgDestination* const destination =
        which.has_value() ? queuesOf(L).destination(*which) : nullptr;
    if (destination == nullptr)
        return 0;
    pushRequirements(L, Which == Requirements::Depart ? destination->departRequirements
                                                      : destination->entryRequirements);
    return 1;
}

int lfgGetDestinationReward(lua_State* L) {
    const std::optional<std::size_t> which = destinationArgument(L, 1);
    const FixtureLfgDestination* const destination =
        which.has_value() ? queuesOf(L).destination(*which) : nullptr;
    if (destination == nullptr)
        return 0;
    pushQueueReward(L, destination->reward);
    return 1;
}

int lfgGetDestinationTimers(lua_State* L) {
    const std::optional<std::size_t> which = destinationArgument(L, 1);
    const FixtureLfgDestination* const destination =
        which.has_value() ? queuesOf(L).destination(*which) : nullptr;
    if (destination == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"groupQueueTime", destination->groupQueueTimeMs},
             {"timeForDepart", destination->timeForDepartMs},
             {"groupStabilizationTime", destination->groupStabilizationTimeMs}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    return 1;
}

int lfgGetDestinationVisits(lua_State* L) {
    const std::optional<std::size_t> which = destinationArgument(L, 1);
    const FixtureLfgDestination* const destination =
        which.has_value() ? queuesOf(L).destination(*which) : nullptr;
    if (destination == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"maxVisitsPerDay", destination->maxVisitsPerDay},
             {"maxVisitsPerWeek", destination->maxVisitsPerWeek}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, const std::optional<int>*>>{
             {"todayVisits", &destination->todayVisits},
             {"weeklyVisits", &destination->weeklyVisits}}) {
        if (!value->has_value())
            continue;
        lua_pushinteger(L, **value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// The roles an argument carries, as a list of the enum's values.
[[nodiscard]] std::vector<LfgRole> rolesAt(lua_State* L, int at) {
    std::vector<LfgRole> roles;
    if (lua_type(L, at) != LUA_TTABLE)
        return roles;
    lua_pushnil(L);
    while (lua_next(L, at) != 0) {
        const auto role = roleAt(L, -1);
        if (!role) {
            lua_pop(L, 2); // both the value and the iterator key
            return {};
        }
        if (!std::ranges::contains(roles, *role))
            roles.push_back(*role);
        lua_pop(L, 1);
    }
    return roles;
}

int lfgJoin(lua_State* L) {
    worldOf(L).joinLfg(destinationArgument(L, 1), rolesAt(L, 2));
    return 0;
}

int lfgLeave(lua_State* L) {
    worldOf(L).leaveLfg();
    return 0;
}

int lfgDepart(lua_State* L) {
    worldOf(L).departLfg(destinationArgument(L, 1));
    return 0;
}

int lfgEnableReplicate(lua_State* L) {
    auto& queues = queuesOf(L);
    const bool enable = lua_toboolean(L, 1) != 0;
    if (queues.replicating() != enable) {
        queues.replicate(enable);
        if (enable && !queues.destinations().empty())
            worldOf(L).fireEvent("EVENT_LFG_DESTINATIONS_LIST_CHANGED");
    }
    return 0;
}

// An injected vote can collect a reply using EventBus::postWithResponse.
// Only the first valid answer counts. The server decides the outcome, so
// answering a vote cannot replace the roles of the current search.
enum class Vote : std::uint8_t { Yes, No };

template <Vote Answer>
int lfgVote(lua_State* L) {
    const bool withRoles = Answer == Vote::Yes && !lua_isnoneornil(L, 1);
    auto& world = worldOf(L);
    const bool injected = EventBus::fromLua(L).pushResponse(L, "EVENT_LFG_VOTE");
    if (injected) {
        if (!lua_istable(L, -1))
            return 0;
        lua_pushliteral(L, "accepted");
        lua_rawget(L, -2);
        if (!lua_isnil(L, -1))
            return 0;
        lua_pop(L, 1);
    } else if (!world.queues().vote()) {
        return 0;
    }
    std::vector<LfgRole> roles;
    if (withRoles) {
        roles = rolesAt(L, 1);
        if (roles.empty() || !std::ranges::all_of(roles, [&world](LfgRole role) {
                return world.lfgRoleAvailable(role);
            }))
            return 0;
    }
    // Scenario votes outlive the EVENT_LFG_VOTE handler. A DelayedCall can
    // answer until the server cancels the vote or the deadline is reached.
    if (!injected) {
        if constexpr (Answer == Vote::Yes)
            world.queues().answerVote(world.nowMs(), std::move(roles));
        else
            world.queues().answerVote(world.nowMs(), std::nullopt);
        return 0;
    }
    if (withRoles) {
        lua_pushliteral(L, "roles");
        EventPayload{}.whole(LfgRoles{.roles = std::move(roles)}).push(L);
        lua_rawset(L, -3);
    }
    lua_pushliteral(L, "accepted");
    lua_pushboolean(L, Answer == Vote::Yes ? 1 : 0);
    lua_rawset(L, -3);
    return 0;
}

} // namespace

void WorldHost::setBattlePresence(BattlePresence presence) {
    // A listener must not move the avatar again before the other addons see this state.
    if (announcingBattlePresence_)
        return;
    const QScopedValueRollback notifying(announcingBattlePresence_, true);
    const bool moved = presence == BattlePresence::Away ? queues_.stepAway(avatar().name)
                                                        : queues_.returnToBattle(avatar().name);
    if (moved) {
        fireEvent("EVENT_MATCH_MAKING_CURRENT_BATTLE_CHANGED");
        fireEvent("EVENT_MATCH_MAKING_BATTLE_STATE_CHANGED");
    }
}

void WorldHost::announceCheckpoint(std::size_t index) {
    const SubjectRef point{.subject =
                               BattleEntryRef{.kind = BattleList::Checkpoint, .entry = index}};
    fireEvent("EVENT_BATTLEGROUND_CHECKPOINT_STATE_CHANGED",
              EventPayload{}.set("checkpointId", point));
    fireEvent("EVENT_BATTLEGROUND_CHECKPOINTS_CHANGED");
}

void WorldHost::changeCheckpoint(const FixtureCheckpoint& change) {
    if (queues_.pvpBattle() && !queues_.progress().completed)
        if (const auto index = battles_.changeCheckpoint(change))
            announceCheckpoint(*index);
}

void WorldHost::notifyMemberScores() {
    constexpr std::int64_t kNoticeIntervalMs = 1000;
    pendingMemberNoticeMs_.reset();
    nextMemberNoticeMs_ = base::addSaturating(bus_.nowMs(), kNoticeIntervalMs);
    fireEvent("EVENT_MATCH_MAKING_PROGRESS_MEMBERS_ACHIEVEMENTS_CHANGED");
}

void WorldHost::setBattleScore(ScoreRecipient recipient, const QString& target,
                               const QString& achievement, int amount) {
    if (!queues_.setScore(recipient, target, achievement, amount))
        return;
    if (recipient == ScoreRecipient::Team) {
        fireEvent("EVENT_MATCH_MAKING_PROGRESS_ACHIEVEMENTS_CHANGED");
        return;
    }
    fireEvent("EVENT_MATCH_MAKING_EVENT_PROGRESS_MEMBER_CHANGED");
    if (bus_.nowMs() >= nextMemberNoticeMs_)
        notifyMemberScores();
    else
        pendingMemberNoticeMs_ = nextMemberNoticeMs_;
}

void WorldHost::finishBattle(const QString& winner) {
    if (!queues_.finishBattle(winner))
        return;
    fireEvent("EVENT_MATCH_MAKING_EVENT_PROGRESS_DURATION_CHANGED");
    fireEvent("EVENT_MATCH_MAKING_EVENT_PROGRESS_COMPLETED_CHANGED");
    fireEvent("EVENT_MATCH_MAKING_EVENT_PROGRESS_ADDED");
}

bool WorldHost::canLeaveInstancedEventQueue(std::size_t event) const {
    const auto* entry = queues_.event(event);
    if (!entry || !queues_.joined(event))
        return false;
    const auto party = roster_.raidGroupCount().has_value() ? Party::Raid : Party::Group;
    return !entry->leaderOnly || leaderOf(party) == roster_.avatarId();
}

void WorldHost::setMatchMakingAvailable(bool available) {
    if (queues_.canUseMatchMaking() == available)
        return;
    queues_.setMatchMakingAvailable(available);
    fireEvent("EVENT_MATCH_MAKING_EVENTS_AVAILABILITY_CHANGED",
              EventPayload{}.set("isAvailable", available));
}

void WorldHost::setQueueRoles(const QString& name, const std::vector<LfgRole>& roles) {
    const auto event = queues_.eventNamed(name);
    if (!event)
        return;
    const bool changed = queues_.rolesFor(*event) != roles;
    queues_.setRoles(*event, roles);
    if (changed)
        fireEvent(
            "EVENT_MATCH_MAKING_MEMBERS_ROLES_CHANGED",
            EventPayload{}.set("eventId", SubjectRef{.subject = QueueEventRef{.entry = *event}}));
}

void WorldHost::setQueueVisits(const QString& name, std::optional<int> visits) {
    const auto event = queues_.eventNamed(name);
    if (!event)
        return;
    // The same count can be a new week's first update. Null means the
    // server has not supplied a count yet, distinct from an explicit zero.
    queues_.setWeeklyVisits(*event, visits);
    if (queues_.listening())
        fireEvent(
            "EVENT_MATCH_MAKING_EVENT_VISITS_CHANGED",
            EventPayload{}.set("eventId", SubjectRef{.subject = QueueEventRef{.entry = *event}}));
}

void WorldHost::startLfgVote(const QString& initiator, const QString& destination,
                             std::int64_t durationMs, const std::vector<LfgRole>& roles) {
    const auto deadline = base::addSaturating(nowMs(), durationMs);
    if (deadline <= nowMs())
        return;
    EventPayload vote;
    if (!destination.isEmpty()) {
        const auto index = queues_.destinationNamed(destination);
        if (!index)
            return;
        vote.set("destination", destinationRef(*this, *queues_.destination(*index)));
    }
    vote.set("initiator", Wide{.text = initiator})
        .set("type", ConstantRef{.name = QStringLiteral("ENUM_LFGVoteType_Join")})
        .set("endTimeMs", base::addSaturating(settings().epochMs, deadline))
        .set("roles", LfgRoles{.roles = roles});
    endLfgVote();
    queues_.startVote(deadline);
    fireEvent("EVENT_LFG_VOTE", vote);
}

void WorldHost::endLfgVote() {
    if (!queues_.vote())
        return;
    const bool unanswered = !queues_.vote()->accepted.has_value();
    queues_.endVote();
    if (unanswered)
        fireEvent("EVENT_LFG_VOTE_TERMINATE");
}

bool WorldHost::leaveInstancedEventQueue(std::size_t event) {
    if (!canLeaveInstancedEventQueue(event) || !queues_.leaveQueue(event))
        return false;
    fireEvent("EVENT_MATCH_MAKING_EVENT_QUEUE_REMOVED",
              EventPayload{}.set("eventId", SubjectRef{.subject = QueueEventRef{.entry = event}}));
    fireEvent("EVENT_MATCH_MAKING_AVATAR_QUEUE_CHANGED"); // legacy emulator listeners
    return true;
}

bool WorldHost::lfgRoleAvailable(LfgRole role, LfgBuilds builds) const {
    const auto& config = settings();
    const auto name = QString::fromLatin1(enumName(kLfgRoleNames, role));
    if (name.isEmpty())
        return false;
    const auto found = config.lfgRoleBuilds.find(name);
    return found == config.lfgRoleBuilds.end() ||
           std::ranges::any_of(found->second, [&](int build) {
               return config.canActivateBuild(build) &&
                      (builds == LfgBuilds::All || build == activeBuildIndex());
           });
}

// A handler may leave during JOIN. All listeners must observe the same search
// until the entire notification has been sent. A leave cannot schedule itself
// again since the destination is already empty when its handlers run.
void WorldHost::announceLfg(std::function_ref<void()> notify) {
    {
        const QScopedValueRollback sending(announcingLfg_, true);
        notify();
    }
    if (std::exchange(pendingLfgLeave_, false))
        leaveLfg();
}

void WorldHost::rejectLfg(LfgActionFail cause) {
    announceLfg([&] {
        fireEvent("EVENT_LFG_ACTION_FAIL",
                  EventPayload{}.set("cause", std::int64_t{std::to_underlying(cause)}));
    });
}

void WorldHost::joinLfg(std::optional<std::size_t> destination, std::vector<LfgRole> roles) {
    if (announcingLfg_)
        return;
    if (!destination || !queues_.canSearch(*destination)) {
        rejectLfg(LfgActionFail::InvalidDestination);
        return;
    }
    if (roles.empty() ||
        !std::ranges::all_of(roles, [this](LfgRole role) { return lfgRoleAvailable(role); })) {
        rejectLfg(LfgActionFail::InvalidRole);
        return;
    }
    const auto previous = queues_.currentDestination();
    const bool rolesChanged = !std::ranges::is_permutation(roles, queues_.roles());
    if (!queues_.joinSearch(*destination, std::move(roles)))
        return;
    const auto id = destinationRef(*this, *queues_.destination(*destination));
    announceLfg([&] {
        if (rolesChanged)
            fireEvent("EVENT_MATCH_MAKING_MEMBERS_ROLES_CHANGED");
        if (previous != destination)
            fireEvent("EVENT_LFG_DESTINATION_CHANGED", EventPayload{}.set("destination", id));
        fireEvent(
            "EVENT_LFG_JOIN",
            EventPayload{}.set("destination", id).set("roles", LfgRoles{.roles = queues_.roles()}));
        fireEvent("EVENT_LFG_STATE_CHANGED");
    });
}

void WorldHost::leaveLfg() {
    if (announcingLfg_) {
        pendingLfgLeave_ = queues_.currentDestination().has_value();
        return;
    }
    const bool hadRoles = !queues_.roles().empty();
    if (!queues_.leaveSearch())
        return;
    announceLfg([&] {
        if (hadRoles)
            fireEvent("EVENT_MATCH_MAKING_MEMBERS_ROLES_CHANGED");
        fireEvent("EVENT_LFG_LEAVE");
        fireEvent("EVENT_LFG_STATE_CHANGED");
    });
}

void WorldHost::departLfg(std::optional<std::size_t> destination) {
    if (announcingLfg_)
        return;
    const auto previous = queues_.currentDestination();
    const bool hadRoles = !queues_.roles().empty();
    if (!destination || !queues_.depart(*destination)) {
        rejectLfg(LfgActionFail::InvalidDestination);
        return;
    }
    announceLfg([&] {
        if (hadRoles)
            fireEvent("EVENT_MATCH_MAKING_MEMBERS_ROLES_CHANGED");
        if (previous)
            fireEvent("EVENT_LFG_LEAVE");
        fireEvent("EVENT_LFG_STATE_CHANGED");
    });
}

void installQueueLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // Whoever reports a constant declares it: the mechanics type, the LFG role,
    // the difficulty, the arena type and the vote type are all reported here.
    for (const auto& family : {std::span<const char* const>(kMatchMechanicsNames),
                               std::span<const char* const>(kLfgRoleNames),
                               std::span<const char* const>(kLfgActionFailNames),
                               std::span<const char* const>(kLfgDifficultyNames),
                               std::span<const char* const>(kRatingArenaNames),
                               std::span<const char* const>(kLfgVoteTypeNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });

    installLibrary(
        L, "matchMaking",
        {{"GetEvents", queueGetEvents},
         {"GetEventCategories", queueGetEventCategories},
         {"GetEventsByCategory", queueGetEventsByCategory},
         {"GetEventInfo", queueGetEventInfo},
         {"GetEventReward", queueGetEventReward},
         {"GetJoinRequirements", queueGetJoinRequirements},
         {"GetEventJoinTimeEstimate", queueGetEventJoinTimeEstimate},
         {"GetAutoDepartTime", queueGetAutoDepartTime},
         {"GetCurrentBattleInfo", queueGetCurrentBattleInfo},
         {"GetEventProgressInfo", queueGetEventProgressInfo},
         {"GetEventScore", queueGetEventScore},
         {"GetMembersRoles", queueGetMembersRoles},
         {"GetRatingPvPScoreByUnitId", queueGetRatingScore},
         {"GetRatingURL", queueGetRatingURL},
         {"CanUseMatchMaking", queueCanUseMatchMaking},
         {"CanJoinInstancedEvent", queueCanJoin},
         {"CanAwayBattleEvent", queueAsk<QueueQuestion::Away>},
         {"CanReturnToBattle", queueAsk<QueueQuestion::Return>},
         {"IsAvatarInMatchMakingEvent", queueAsk<QueueQuestion::InEvent>},
         {"IsAvatarJoinedAnyEvent", queueAsk<QueueQuestion::JoinedAny>},
         {"IsAvatarJoinedAnySpecificEvent", queueJoinedSpecific},
         {"IsEventListValid", queueAsk<QueueQuestion::ListValid>},
         {"IsEventProgressExist", queueAsk<QueueQuestion::ProgressExists>},
         {"IsRatingPvPScoreAvailable", queueAsk<QueueQuestion::RatingAvailable>},
         {"IsEventIdExist", queueEventIs<EventFlag::Exists>},
         {"IsPvE", queueEventIs<EventFlag::Pve>},
         {"IsRaid", queueEventIs<EventFlag::Raid>},
         {"IsFreePass", queueEventIs<EventFlag::FreePass>},
         {"ListenEvents", queueListenEvents},
         {"LeaveInstancedEventQueue", queueLeaveQueue<LeaveBy::ObjectId>},
         {"LeaveInstancedEventQueueById", queueLeaveQueue<LeaveBy::ResourceId>},
         {"AwayBattleEvent", queueStep<BattleStep::Away>},
         {"ReturnToBattle", queueStep<BattleStep::Back>}});

    installLibrary(L, "lfgLib",
                   {{"IsAvailable", lfgIsAvailable},
                    {"GetDestinations", lfgGetDestinations},
                    {"GetDestinationCategories", lfgGetDestinationCategories},
                    {"GetDestinationsInCategory", lfgGetDestinationsInCategory},
                    {"GetCurrentDestination", lfgGetCurrentDestination},
                    {"GetRoles", lfgGetRoles},
                    {"IsRoleAvailable", lfgIsRoleAvailable},
                    {"IsDestinationAvailable", lfgDestinationIs<DestinationFlag::Available>},
                    {"IsDepartAvailable", lfgDestinationIs<DestinationFlag::DepartAvailable>},
                    {"IsFreePass", lfgDestinationIs<DestinationFlag::FreePass>},
                    {"GetDepartRequirements", lfgGetRequirements<Requirements::Depart>},
                    {"GetDestinationRequirements", lfgGetRequirements<Requirements::Entry>},
                    {"GetDestinationReward", lfgGetDestinationReward},
                    {"GetDestinationTimers", lfgGetDestinationTimers},
                    {"GetDestinationVisits", lfgGetDestinationVisits},
                    {"Join", lfgJoin},
                    {"Leave", lfgLeave},
                    {"Depart", lfgDepart},
                    {"EnableReplicateDestinations", lfgEnableReplicate},
                    {"VoteYes", lfgVote<Vote::Yes>},
                    {"VoteNo", lfgVote<Vote::No>}});
}

} // namespace aoui::emu
