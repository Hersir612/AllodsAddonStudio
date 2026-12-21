#include "emu/host_account.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <ranges>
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
#include "emu/world_account.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] const FixtureAccount& accountOf(lua_State* L) {
    return worldOf(L).accounts().account();
}

void pushAccountResource(lua_State* L, ResourceKind kind, const QString& sysName) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName, ResourceInfo{.name = sysName, .sysName = sysName}));
}

// An item the account names, as the ObjectId of whatever instance the run
// holds. Nothing when it holds none: a prize the avatar has never seen is not
// an object it can be handed an id for.
[[nodiscard]] bool pushAccountItem(lua_State* L, const QString& sysName) {
    const std::optional<ItemId> item = worldOf(L).items().idBySysName(sysName);
    if (!item.has_value())
        return false;
    pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
    return true;
}

// A list of item ObjectIds, skipping the ones this run has no instance of.
void pushAccountItems(lua_State* L, const QStringList& names, int first) {
    lua_newtable(L);
    int at = first;
    for (const QString& name : names)
        if (pushAccountItem(L, name))
            lua_rawseti(L, -2, at++);
}

// The free-form table the client calls clientData: "таблица, аналогичная полю
// values события EVENT_CLIENT_MESSAGE". Strings both ways, which is what that
// field carries.
void pushClientData(lua_State* L, const std::vector<std::pair<QString, QString>>& data) {
    lua_newtable(L);
    for (const auto& [key, value] : data) {
        pushLuaText(L, value);
        lua_setfield(L, -2, key.toUtf8().constData());
    }
}

// ---- premiumLib.* -----------------------------------------------------------

// "table - таблица с ячейками" -- always a table, unlike the other three here.
int premiumGetInfo(lua_State* L) {
    const FixturePremium& premium = accountOf(L).premium;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"stageNumber", premium.stage},
             {"bonusStageNumber", premium.bonusStages},
             {"totalStages", premium.totalStages}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"stageProgress", premium.stageProgress},
             {"sumToNextStage", premium.sumToNextStage},
             {"totalProgress", premium.totalProgress},
             {"totalSum", premium.totalSum}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "Number(int) or nil - номер следующей стадии если есть" -- the last stage has
// none after it, and that is the nil.
int premiumGetNextStage(lua_State* L) {
    const FixturePremium& premium = accountOf(L).premium;
    if (!premium.exists || premium.stage >= premium.totalStages)
        return 0;
    lua_pushinteger(L, premium.stage + 1);
    return 1;
}

// "table or nil - таблица с ячейками или nil если стадия не найдена". Stages
// are numbered from 1 in the card's own example.
int premiumGetStageInfo(lua_State* L) {
    const FixturePremium& premium = accountOf(L).premium;
    // The "< 1" half stays outside the lookup: the stage is one-based, and
    // subtracting from an int the addon chose is only safe once it is positive.
    const int stage = indexArgument(L, 1);
    const FixturePremiumStage* const one =
        stage < 1 ? nullptr : atOrNull(premium.stages, stage - 1);
    if (one == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, one->description);
    lua_setfield(L, -2, "description");
    // "buffs: ... or nil - список эффектов, nil если пустой".
    if (one->buffs.isEmpty())
        return 1;
    lua_newtable(L);
    for (const auto& [at, buff] : std::views::enumerate(one->buffs)) {
        pushAccountResource(L, ResourceKind::Buff, buff);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "buffs");
    return 1;
}

// "table or nil ... или nil если бонусных ступеней нет".
int premiumGetBonusInfo(lua_State* L) {
    const FixturePremium& premium = accountOf(L).premium;
    if (premium.bonusStages <= 0)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, premium.bonusStages);
    lua_setfield(L, -2, "bonus");
    pushFullDateTime(L, premium.bonusRemoveTimeMs);
    lua_setfield(L, -2, "removeTime");
    return 1;
}

// ---- questionLib.* ----------------------------------------------------------

[[nodiscard]] const FixtureQuestion* questionAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = objectIdQuestionAt(L, at);
    if (!which.has_value())
        return nullptr;
    const FixtureQuestion* const question = worldOf(L).accounts().question(*which);
    // "должен быть одним из списка, получаемого посредством GetQuestions()" --
    // and a question already answered is not on that list any more.
    return question != nullptr && !question->answered ? question : nullptr;
}

// "список (индексируется начиная с 0) ObjectId".
int questionGetQuestions(lua_State* L) {
    lua_newtable(L);
    int at = 0;
    for (const std::size_t entry : worldOf(L).accounts().openQuestions()) {
        pushQuestionId(L, entry);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int questionGetInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdQuestionAt(L, 1);
    const FixtureQuestion* const question = questionAt(L, 1);
    if (question == nullptr)
        return 0;
    lua_newtable(L);
    pushQuestionId(L, *which);
    lua_setfield(L, -2, "id");
    lua_pushboolean(L, question->isObserver ? 1 : 0);
    lua_setfield(L, -2, "isObserver");
    pushLuaText(L, question->type);
    lua_setfield(L, -2, "type");
    lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(question->showResults)));
    lua_setfield(L, -2, "showResults");
    if (!question->clientData.empty()) {
        pushClientData(L, question->clientData);
        lua_setfield(L, -2, "clientData");
    }
    // "questionData: table - описание данных из ресурса вопроса" -- always a
    // table, with one field that may itself be absent.
    lua_newtable(L);
    if (question->type == QStringLiteral("!QuizQuestion") ||
        question->type == QStringLiteral("!ClassSelectQuestion")) {
        pushWString(L, question->text);
        lua_setfield(L, -2, "text");
        if (question->type == QStringLiteral("!QuizQuestion")) {
            pushLuaText(L, question->quizType);
            lua_setfield(L, -2, "type");
        }
    }
    if (!question->customData.empty()) {
        pushClientData(L, question->customData);
        lua_setfield(L, -2, "questionCustomData");
    }
    lua_setfield(L, -2, "questionData");
    if (question->remainingTimeMs.has_value()) {
        lua_pushinteger(L, *question->remainingTimeMs);
        lua_setfield(L, -2, "remainingTimeMs");
    }
    if (question->endTimeMs.has_value()) {
        lua_pushnumber(L, static_cast<lua_Number>(*question->endTimeMs));
        lua_setfield(L, -2, "endTimeMs");
    }
    // "results: table или nil - результат опроса" -- a poll nobody has voted in
    // yet has none, which is not the same as an empty vote.
    if (question->results.empty())
        return 1;
    lua_newtable(L);
    for (const auto& [at, vote] : std::views::enumerate(question->results)) {
        lua_newtable(L);
        // Both the id and the name are absent for an anonymous vote, and the
        // docs make that one state rather than two.
        if (!vote.player.isEmpty()) {
            if (const WorldRoster::UnitSlot* const slot = unitNamed(L, vote.player)) {
                pushObjectId(L, slot->id);
                lua_setfield(L, -2, "playerId");
            }
            pushWString(L, vote.player);
            lua_setfield(L, -2, "playerName");
        }
        pushClientData(L, vote.data);
        lua_setfield(L, -2, "clientData");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "results");
    return 1;
}

[[nodiscard]] bool validAnswer(lua_State* L, const FixtureQuestion& question) {
    if (lua_istable(L, 2) == 0)
        return false;
    if (question.type == QStringLiteral("!QuizQuestion")) {
        lua_getfield(L, 2, "choice");
        const bool valid = lua_type(L, -1) == LUA_TNUMBER &&
                           (lua_tonumber(L, -1) == 0 || lua_tonumber(L, -1) == 1);
        lua_pop(L, 1);
        return valid;
    }
    if (question.type == QStringLiteral("!ClassSelectQuestion")) {
        lua_getfield(L, 2, "characterClass");
        const bool valid = resourceIdAt(L, -1, ResourceKind::CharacterClass) != nullptr;
        lua_pop(L, 1);
        return valid;
    }
    return true;
}

// Answering and cancelling are the same act as far as the list is concerned:
// the question stops waiting, and the client says so once.
enum class QuestionEnd : std::uint8_t { Answered, Cancelled };

template <QuestionEnd How>
int questionClose(lua_State* L) {
    const std::optional<std::size_t> which = objectIdQuestionAt(L, 1);
    const auto* question = questionAt(L, 1);
    if (!which.has_value() || question == nullptr)
        return 0;
    // "result: table - таблица с информацией" -- an answer without one is not
    // an answer, and the client would have nothing to send.
    if constexpr (How == QuestionEnd::Answered)
        if (!validAnswer(L, *question))
            return 0;
    if (!worldOf(L).accounts().closeQuestion(*which))
        return 0;
    worldOf(L).announceQuestionRemoved(*which);
    return 0;
}

// ---- wheelOfLoot.* ----------------------------------------------------------
//
// The one library here whose ids are NUMBERS: "id: number (int64)" in all three
// cards, so nothing is interned and nothing is an ObjectId.

int wheelGetList(lua_State* L) {
    const std::vector<FixtureLootWheel>& wheels = accountOf(L).wheels;
    lua_newtable(L);
    for (const auto& [at, wheel] : std::views::enumerate(wheels)) {
        lua_pushnumber(L, static_cast<lua_Number>(wheel.id));
        lua_rawseti(L, -2, static_cast<int>(at)); // indexed from 0, as the card's example is
    }
    return 1;
}

int wheelGetInfo(lua_State* L) {
    const FixtureLootWheel* const wheel = worldOf(L).accounts().wheel(int64Argument(L, 1));
    if (wheel == nullptr)
        return 0;
    lua_newtable(L);
    pushLuaText(L, wheel->sysName);
    lua_setfield(L, -2, "sysName");
    lua_pushnumber(L, static_cast<lua_Number>(wheel->lifeTimeMs));
    lua_setfield(L, -2, "lifeTime");
    lua_pushnumber(L, static_cast<lua_Number>(wheel->id));
    lua_setfield(L, -2, "wheelId");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"price", wheel->price},
             {"rollsCount", wheel->rollsCount},
             {"maxRollsCount", wheel->maxRollsCount}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isLoginEvent", wheel->isLoginEvent}, {"isManual", wheel->isManual}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    if (pushAccountItem(L, wheel->itemPrice))
        lua_setfield(L, -2, "itemPriceId");
    return 1;
}

// "В ответ на него приходит событие EVENT_WHEELOFLOOT_ITEMS" -- the items are
// the answer, and they come through the bus rather than on the stack.
int wheelRequestItems(lua_State* L) {
    const std::int64_t id = int64Argument(L, 1);
    if (worldOf(L).accounts().wheel(id) == nullptr)
        return 0;
    worldOf(L).announceWheelItems(id);
    return 0;
}

// ---- the lottery half of mission.* ------------------------------------------

// "lotteryResource: table - общая информация о лотерее" -- one record, carried
// by the running draw and by every past one, so it is written once.
void pushLotteryResource(lua_State* L, const FixtureLottery& lottery) {
    lua_newtable(L);
    lua_pushinteger(L, lottery.maxWinners);
    lua_setfield(L, -2, "maxWinners");
    pushAccountItems(L, lottery.prizes, 0);
    lua_setfield(L, -2, "prizes");
    if (!lottery.ticketCounter.isEmpty()) {
        pushAccountResource(L, ResourceKind::Currency, lottery.ticketCounter);
        lua_setfield(L, -2, "ticketCounter");
    }
    if (pushAccountItem(L, lottery.ticketResource))
        lua_setfield(L, -2, "ticketResource");
}

// "table или nil - nil, если лотерея сейчас не проводится".
int missionGetLotteryInfo(lua_State* L) {
    const FixtureLottery& lottery = accountOf(L).lottery;
    // lua_rawseti needs an int index. With both counts in that range even
    // the last position fits exactly into a Lua number (up to 2 * INT_MAX).
    if (!lottery.running || lottery.maxWinners < 0 ||
        lottery.consolationPrizes.size() > std::numeric_limits<int>::max())
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, lottery.state);
    lua_setfield(L, -2, "state");
    lua_newtable(L);
    for (const auto& [at, ticket] : std::views::enumerate(lottery.tickets)) {
        lua_pushinteger(L, ticket);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная целыми начиная с нуля"
    }
    lua_setfield(L, -2, "tickets");
    // "winners: ... каждый элемент - таблица с полями key, value" -- a pair
    // list rather than a map, because two tickets can win the same prize.
    lua_newtable(L);
    for (const auto& [at, winner] : std::views::enumerate(lottery.winners)) {
        lua_newtable(L);
        lua_pushinteger(L, winner.ticket);
        lua_setfield(L, -2, "key");
        if (pushAccountItem(L, winner.prize))
            lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "winners");
    pushLotteryResource(L, lottery);
    lua_setfield(L, -2, "lotteryResource");
    // A flat fixture entry describes one consolation place with one prize.
    lua_newtable(L);
    for (const auto& [at, prize] : std::views::enumerate(lottery.consolationPrizes)) {
        lua_newtable(L);
        const auto position = std::int64_t{lottery.maxWinners} + at + 1;
        lua_pushnumber(L, static_cast<lua_Number>(position));
        lua_setfield(L, -2, "positions");
        pushAccountItems(L, {prize}, 0);
        lua_setfield(L, -2, "prizes");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "consolationPrizes");
    return 1;
}

// "Возвращает информацию о победителях" -- past draws, and a LIST of them: the
// card's own example reads info[0]["avatar"].
int missionGetLotteryHistory(lua_State* L) {
    const FixtureLottery& lottery = accountOf(L).lottery;
    lua_newtable(L);
    for (const auto& [at, draw] : std::views::enumerate(lottery.history)) {
        lua_newtable(L);
        pushWString(L, draw.avatar);
        lua_setfield(L, -2, "avatar");
        lua_pushnumber(L, static_cast<lua_Number>(draw.timeMs));
        lua_setfield(L, -2, "lotteryTime");
        lua_pushinteger(L, draw.state);
        lua_setfield(L, -2, "state");
        if (pushAccountItem(L, draw.prize))
            lua_setfield(L, -2, "prize");
        pushLotteryResource(L, lottery);
        lua_setfield(L, -2, "lotteryResource");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "Запрашивает с сервера актуальный список победителей. При обычном сценарии
// использования не нужен." -- so the client already holds the history and this
// only fetches what is newer than what it holds.
int missionRequestLotteryHistory(lua_State* L) {
    static_cast<void>(worldOf(L).accounts().requestLotteryHistory());
    return 0;
}

// The login rewards, which GetLoginLotteryInfo and LoginLotteryReceivePrizes
// both answer with -- the same record, and the second one collects a step
// first.
int pushLoginLottery(lua_State* L) {
    const FixtureLoginLottery& login = accountOf(L).loginLottery;
    if (!login.exists)
        return 0;
    lua_newtable(L);
    if (!login.comboCounter.isEmpty()) {
        pushAccountResource(L, ResourceKind::Currency, login.comboCounter);
        lua_setfield(L, -2, "comboCounter");
    }
    lua_newtable(L);
    for (const auto& [at, prize] : std::views::enumerate(login.prizes)) {
        lua_newtable(L);
        lua_pushinteger(L, prize.daysToReceive);
        lua_setfield(L, -2, "daysToReceive");
        pushAccountResource(L, ResourceKind::Currency, prize.counter);
        lua_setfield(L, -2, "counter");
        // "значения - ItemId предметов, аналогичных призовым" -- resources and
        // not objects: the prize is a KIND of item, not one the avatar holds.
        lua_newtable(L);
        for (const auto& [item, sysName] : std::views::enumerate(prize.prizes)) {
            pushAccountResource(L, ResourceKind::Item, sysName);
            lua_rawseti(L, -2, static_cast<int>(item)); // "начиная от 0"
        }
        lua_setfield(L, -2, "prizes");
        lua_rawseti(L, -2, static_cast<int>(at)); // "начиная с 0"
    }
    lua_setfield(L, -2, "prizes");
    return 1;
}

int missionGetLoginLotteryInfo(lua_State* L) { return pushLoginLottery(L); }

int missionLoginLotteryReceivePrizes(lua_State* L) {
    const ResourceInfo* const counter = resourceIdAt(L, 1, ResourceKind::Currency);
    if (counter != nullptr)
        static_cast<void>(worldOf(L).accounts().receiveLoginPrizes(counter->sysName));
    // The record comes back whether or not anything was collected: the card
    // gives it the same shape as GetLoginLotteryInfo and no way to say "no".
    return pushLoginLottery(L);
}

} // namespace

void installAccountLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // Whoever reports a constant declares it.
    for (const auto& [at, name] : std::views::enumerate(kShowResultsNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });

    installLibrary(L, "premiumLib",
                   {{"GetInfo", premiumGetInfo},
                    {"GetNextStage", premiumGetNextStage},
                    {"GetStageInfo", premiumGetStageInfo},
                    {"GetBonusInfo", premiumGetBonusInfo}});

    installLibrary(L, "questionLib",
                   {{"GetQuestions", questionGetQuestions},
                    {"GetInfo", questionGetInfo},
                    {"SendData", questionClose<QuestionEnd::Answered>},
                    {"Cancel", questionClose<QuestionEnd::Cancelled>}});

    installLibrary(L, "wheelOfLoot",
                   {{"GetList", wheelGetList},
                    {"GetInfo", wheelGetInfo},
                    {"RequestItems", wheelRequestItems}});

    installLibrary(L, "mission",
                   {{"GetLotteryInfo", missionGetLotteryInfo},
                    {"GetLotteryHistory", missionGetLotteryHistory},
                    {"RequestLotteryHistory", missionRequestLotteryHistory},
                    {"GetLoginLotteryInfo", missionGetLoginLotteryInfo},
                    {"LoginLotteryReceivePrizes", missionLoginLotteryReceivePrizes}});
}

} // namespace aoui::emu
