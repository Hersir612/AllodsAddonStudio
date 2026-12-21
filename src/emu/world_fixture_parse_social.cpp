// The social-domain parsers of WorldFixture::fromJson: the account, the guild
// with its estate, the hairdresser, the calendar, the Order and mentorship.

#include "emu/world_account.h"
#include "emu/world_chargen.h"
#include "emu/world_fixture_parse.h"
#include "emu/world_items.h"
#include "emu/world_guild.h"
#include "emu/world_rules.h"
#include "emu/world_order.h"
#include "emu/world_mentor.h"

#include <algorithm>
#include <initializer_list>
#include <map>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>

using namespace Qt::Literals::StringLiterals; // "key"_L1 for the JSON keys

namespace aoui::emu {

namespace {

// The free-form table the client calls clientData. Strings both ways, because
// that is what the event field it is modelled on carries.
[[nodiscard]] std::vector<std::pair<QString, QString>> clientDataFrom(const QJsonObject& object) {
    std::vector<std::pair<QString, QString>> data;
    for (auto at = object.constBegin(); at != object.constEnd(); ++at)
        data.emplace_back(at.key(), at.value().toVariant().toString());
    return data;
}

} // namespace

// The account: the premium track, the polls, the wheels of loot and the
// lottery. Read as one block because it is one thing -- what the account knows,
// as opposed to what the mission does.
[[nodiscard]] FixtureAccount accountFrom(const QJsonObject& object) {
    FixtureAccount account;
    const QJsonObject premium = object.value("premium"_L1).toObject();
    if (!premium.isEmpty()) {
        account.premium.exists = true;
        account.premium.stage = intOr(premium, "stage"_L1, account.premium.stage);
        account.premium.bonusStages = intOr(premium, "bonusStages"_L1,
                                            account.premium.bonusStages);
        account.premium.totalStages = intOr(premium, "totalStages"_L1,
                                            account.premium.totalStages);
        account.premium.stageProgress = doubleOr(premium, "stageProgress"_L1,
                                                 account.premium.stageProgress);
        account.premium.sumToNextStage = doubleOr(premium, "sumToNextStage"_L1,
                                                  account.premium.sumToNextStage);
        account.premium.totalProgress = doubleOr(premium, "totalProgress"_L1,
                                                 account.premium.totalProgress);
        account.premium.totalSum = doubleOr(premium, "totalSum"_L1, account.premium.totalSum);
        account.premium.bonusRemoveTimeMs =
            int64Or(premium, "bonusRemoveTimeMs"_L1, account.premium.bonusRemoveTimeMs);
        for (const QJsonValue value : premium.value("stages"_L1).toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject fields = value.toObject();
            account.premium.stages.push_back(FixturePremiumStage{
                .description = stringOr(fields, "description"_L1, QString()),
                .buffs = namesFrom(fields.value("buffs"_L1).toArray())});
        }
    }
    for (const QJsonValue value : object.value("questions"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureQuestion question;
        question.sysName = stringOr(fields, "sysName"_L1, question.sysName);
        question.type = stringOr(fields, "type"_L1, question.type);
        question.text = stringOr(fields, "text"_L1, question.text);
        question.quizType = stringOr(fields, "quizType"_L1, question.quizType);
        question.isObserver = boolOr(fields, "isObserver"_L1, question.isObserver);
        if (const auto shown = memberFromName<ShowResults>(
                kShowResultsNames, stringOr(fields, "showResults"_L1, QString())))
            question.showResults = *shown;
        question.clientData = clientDataFrom(fields.value("clientData"_L1).toObject());
        question.customData = clientDataFrom(fields.value("customData"_L1).toObject());
        if (fields.contains("remainingTimeMs"_L1))
            question.remainingTimeMs = intOr(fields, "remainingTimeMs"_L1, 0);
        if (fields.contains("endTimeMs"_L1))
            question.endTimeMs = int64Or(fields, "endTimeMs"_L1, 0);
        for (const QJsonValue vote : fields.value("results"_L1).toArray()) {
            if (!vote.isObject())
                continue;
            const QJsonObject cast = vote.toObject();
            question.results.push_back(FixtureQuestionVote{
                .player = stringOr(cast, "player"_L1, QString()),
                .data = clientDataFrom(cast.value("clientData"_L1).toObject())});
        }
        account.questions.push_back(std::move(question));
    }
    for (const QJsonValue value : object.value("wheels"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureLootWheel wheel;
        wheel.id = int64Or(fields, "id"_L1, wheel.id);
        wheel.sysName = stringOr(fields, "sysName"_L1, wheel.sysName);
        wheel.lifeTimeMs = int64Or(fields, "lifeTime"_L1, wheel.lifeTimeMs);
        wheel.price = intOr(fields, "price"_L1, wheel.price);
        wheel.rollsCount = intOr(fields, "rollsCount"_L1, wheel.rollsCount);
        wheel.maxRollsCount = intOr(fields, "maxRollsCount"_L1, wheel.maxRollsCount);
        wheel.itemPrice = stringOr(fields, "itemPrice"_L1, wheel.itemPrice);
        wheel.isLoginEvent = boolOr(fields, "isLoginEvent"_L1, wheel.isLoginEvent);
        wheel.isManual = boolOr(fields, "isManual"_L1, wheel.isManual);
        wheel.rollSlots = namesFrom(fields.value("slots"_L1).toArray());
        wheel.prizes = namesFrom(fields.value("prizes"_L1).toArray());
        account.wheels.push_back(std::move(wheel));
    }
    const QJsonObject lottery = object.value("lottery"_L1).toObject();
    if (!lottery.isEmpty()) {
        account.lottery.running = boolOr(lottery, "running"_L1, true);
        account.lottery.state = intOr(lottery, "state"_L1, account.lottery.state);
        for (const QJsonValue ticket : lottery.value("tickets"_L1).toArray())
            account.lottery.tickets.push_back(ticket.toInt());
        for (const QJsonValue value : lottery.value("winners"_L1).toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject fields = value.toObject();
            account.lottery.winners.push_back(
                FixtureLotteryWinner{.ticket = intOr(fields, "ticket"_L1, 0),
                                     .prize = stringOr(fields, "prize"_L1, QString())});
        }
        account.lottery.consolationPrizes =
            namesFrom(lottery.value("consolationPrizes"_L1).toArray());
        account.lottery.maxWinners = std::max(0, intOr(lottery, "maxWinners"_L1, 0));
        account.lottery.prizes = namesFrom(lottery.value("prizes"_L1).toArray());
        account.lottery.ticketCounter =
            stringOr(lottery, "ticketCounter"_L1, account.lottery.ticketCounter);
        account.lottery.ticketResource =
            stringOr(lottery, "ticketResource"_L1, account.lottery.ticketResource);
        for (const auto& [key, into] :
             std::initializer_list<std::pair<QLatin1StringView,
                                             std::vector<FixtureLotteryDraw>*>>{
                 {"history"_L1, &account.lottery.history},
                 {"pendingHistory"_L1, &account.lottery.pendingHistory}})
            for (const QJsonValue value : lottery.value(key).toArray()) {
                if (!value.isObject())
                    continue;
                const QJsonObject fields = value.toObject();
                into->push_back(
                    FixtureLotteryDraw{.avatar = stringOr(fields, "avatar"_L1, QString()),
                                       .timeMs = int64Or(fields, "timeMs"_L1, 0),
                                       .prize = stringOr(fields, "prize"_L1, QString()),
                                       .state = intOr(fields, "state"_L1, 0)});
            }
    }
    const QJsonObject login = object.value("loginLottery"_L1).toObject();
    if (!login.isEmpty()) {
        account.loginLottery.exists = true;
        account.loginLottery.comboCounter =
            stringOr(login, "comboCounter"_L1, account.loginLottery.comboCounter);
        account.loginLottery.received = namesFrom(login.value("received"_L1).toArray());
        for (const QJsonValue value : login.value("prizes"_L1).toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject fields = value.toObject();
            account.loginLottery.prizes.push_back(FixtureLoginPrize{
                .daysToReceive = intOr(fields, "daysToReceive"_L1, 0),
                .counter = stringOr(fields, "counter"_L1, QString()),
                .prizes = namesFrom(fields.value("prizes"_L1).toArray())});
        }
    }
    return account;
}

namespace {

[[nodiscard]] FixtureGuildScore scoreFrom(const QJsonObject& object, QLatin1StringView total,
                                          QLatin1StringView month, QLatin1StringView week,
                                          QLatin1StringView day) {
    FixtureGuildScore score;
    score.total = intOr(object, total, score.total);
    score.month = intOr(object, month, score.month);
    score.week = intOr(object, week, score.week);
    score.day = intOr(object, day, score.day);
    return score;
}

[[nodiscard]] FixtureGuildMember guildMemberFrom(const QJsonObject& object) {
    FixtureGuildMember member;
    member.name = stringOr(object, "name"_L1, member.name);
    member.level = intOr(object, "level"_L1, member.level);
    member.rank = std::max(0, intOr(object, "rank"_L1, member.rank));
    member.onlineStatus = stringOr(object, "onlineStatus"_L1, member.onlineStatus);
    member.authority = scoreFrom(object, "authority"_L1, "monthAuthority"_L1,
                                 "weekAuthority"_L1, "dayAuthority"_L1);
    member.fame = scoreFrom(object, "fame"_L1, "monthFame"_L1, "weekFame"_L1, "dayFame"_L1);
    // "верность ... (1..100)" -- the range is documented, so it is enforced here
    // rather than trusted from a hand-written file.
    member.loyalty = std::clamp(intOr(object, "loyalty"_L1, member.loyalty), 1, 100);
    member.description = stringOr(object, "description"_L1, member.description);
    member.zoneName = stringOr(object, "zoneName"_L1, member.zoneName);
    member.subZoneName = stringOr(object, "subZoneName"_L1, member.subZoneName);
    member.className = stringOr(object, "class"_L1, member.className);
    member.sysClassName = stringOr(object, "sysClassName"_L1, member.sysClassName);
    member.sysTabardType = stringOr(object, "sysTabardType"_L1, member.sysTabardType);
    member.isAvatar = boolOr(object, "isAvatar"_L1, member.isAvatar);
    return member;
}

} // namespace

[[nodiscard]] FixtureGuild guildFrom(const QJsonObject& object) {
    FixtureGuild guild;
    guild.exists = boolOr(object, "exists"_L1, true);
    guild.texture = stringOr(object, "texture"_L1, QString()).toStdString();
    guild.name = stringOr(object, "name"_L1, guild.name);
    guild.id = intOr(object, "id"_L1, guild.id);
    guild.description = stringOr(object, "description"_L1, guild.description);
    guild.message = stringOr(object, "message"_L1, guild.message);
    guild.money = int64Or(object, "money"_L1, guild.money);
    guild.level = intOr(object, "level"_L1, guild.level);
    guild.membersLimit = intOr(object, "membersLimit"_L1, guild.membersLimit);
    guild.messageLimit = intOr(object, "messageLimit"_L1, guild.messageLimit);
    guild.memberDescriptionLimit =
        intOr(object, "memberDescriptionLimit"_L1, guild.memberDescriptionLimit);
    guild.descriptionLimit = intOr(object, "descriptionLimit"_L1, guild.descriptionLimit);
    const QJsonObject progress = object.value("progress"_L1).toObject();
    guild.progress.authority = intOr(progress, "authority"_L1, guild.progress.authority);
    guild.progress.monthAuthority =
        intOr(progress, "monthAuthority"_L1, guild.progress.monthAuthority);
    guild.progress.minAuthority = intOr(progress, "minAuthority"_L1, guild.progress.minAuthority);
    guild.progress.maxAuthority = intOr(progress, "maxAuthority"_L1, guild.progress.maxAuthority);
    guild.progress.unlockedLevel =
        intOr(progress, "unlockedLevel"_L1, std::max(guild.level, guild.progress.unlockedLevel));
    guild.progress.nextLevelPrice =
        int64Or(progress, "nextLevelPrice"_L1, guild.progress.nextLevelPrice);
    for (const QJsonValue rank : object.value("ranks"_L1).toArray()) {
        if (!rank.isObject())
            continue;
        const QJsonObject fields = rank.toObject();
        FixtureGuildRank one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        for (const QJsonValue right : fields.value("rights"_L1).toArray())
            if (const QString named = right.toString(); !named.isEmpty())
                one.rights.append(named);
        guild.ranks.push_back(std::move(one));
    }
    for (const QJsonValue member : object.value("members"_L1).toArray())
        if (member.isObject())
            guild.members.push_back(guildMemberFrom(member.toObject()));
    return guild;
}

// ---- the hairdresser --------------------------------------------------------

[[nodiscard]] std::map<QString, int> indexMapFrom(const QJsonObject& object) {
    std::map<QString, int> values;
    for (auto field = object.begin(); field != object.end(); ++field)
        if (field.value().isDouble())
            values.emplace(field.key(), std::max(0, field.value().toInt()));
    return values;
}

[[nodiscard]] FixtureChangeRoomCosts changeRoomCostsFrom(const QJsonObject& object) {
    FixtureChangeRoomCosts costs;
    costs.ticketCurrency = stringOr(object, "currency"_L1, costs.ticketCurrency);
    costs.sexChange = intOr(object, "sexChange"_L1, costs.sexChange);
    costs.petChange = intOr(object, "petChange"_L1, costs.petChange);
    costs.petNameChange = intOr(object, "petNameChange"_L1, costs.petNameChange);
    costs.petFacialChange = intOr(object, "petFacialChange"_L1, costs.petFacialChange);
    costs.whiteList = indexMapFrom(object.value("whiteList"_L1).toObject());
    costs.greyList = indexMapFrom(object.value("greyList"_L1).toObject());
    return costs;
}

// ---- the calendar, the Order and mentorship ---------------------------------

[[nodiscard]] FixtureTimePoint timePointFrom(const QJsonObject& object) {
    FixtureTimePoint point;
    point.year = intOr(object, "year"_L1, point.year);
    point.month = intOr(object, "month"_L1, point.month);
    point.day = intOr(object, "day"_L1, point.day);
    point.hour = intOr(object, "hour"_L1, point.hour);
    point.minute = intOr(object, "minute"_L1, point.minute);
    return point;
}

[[nodiscard]] std::vector<FixtureRuleEvent> ruleEventsFrom(const QJsonArray& array) {
    std::vector<FixtureRuleEvent> events;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureRuleEvent event;
        event.sysName = stringOr(fields, "sysName"_L1, event.sysName);
        // The resource behind the event defaults to the event's own name: one
        // name is the common case, and a fixture that needs them apart says so.
        event.resourceName = stringOr(fields, "resource"_L1, event.sysName);
        event.name = stringOr(fields, "name"_L1, event.name);
        event.description = stringOr(fields, "description"_L1, event.description);
        event.sysDebugName = stringOr(fields, "sysDebugName"_L1, event.sysDebugName);
        event.active = boolOr(fields, "active"_L1, event.active);
        event.hidden = boolOr(fields, "hidden"_L1, event.hidden);
        event.rating = intOr(fields, "rating"_L1, event.rating);
        event.level = intOr(fields, "level"_L1, event.level);
        event.zonesMap = stringOr(fields, "zonesMap"_L1, event.zonesMap);
        event.faction = stringOr(fields, "faction"_L1, event.faction);
        event.rewardMoney = int64Or(fields, "rewardMoney"_L1, event.rewardMoney);
        event.rewardExperience = int64Or(fields, "rewardExperience"_L1, event.rewardExperience);
        event.rewardLoyalty = intOr(fields, "rewardLoyalty"_L1, event.rewardLoyalty);
        event.rewardAuthority = intOr(fields, "rewardAuthority"_L1, event.rewardAuthority);
        event.counterValue = intOr(fields, "counterValue"_L1, event.counterValue);
        event.counterLimit = intOr(fields, "counterLimit"_L1, event.counterLimit);
        event.notificationText = stringOr(fields, "notificationText"_L1, event.notificationText);
        if (const auto kind = memberFromName<RuleNotification>(
                kRuleNotificationNames, stringOr(fields, "notification"_L1, QString())))
            event.notification = *kind;
        // Only the documented type names are kept: a fixture that invents one
        // would be putting a key into `types` that no script compares against.
        for (const QString& type : namesFrom(fields.value("types"_L1).toArray()))
            for (const char* const known : kRuleTypeNames)
                if (type == QLatin1StringView(known))
                    event.types << type;
        if (const QJsonValue point = fields.value("location"_L1); point.isObject())
            event.location = locationFrom(point.toObject());
        for (const QJsonValue interval : fields.value("intervals"_L1).toArray()) {
            if (!interval.isObject())
                continue;
            const QJsonObject slot = interval.toObject();
            const auto kind = memberFromName<IntervalKind>(
                kIntervalKindNames, slot.contains("kind"_L1) ? slot.value("kind"_L1).toString()
                                                             : QStringLiteral("daily"));
            if (!kind)
                continue;
            FixtureTimeInterval one;
            one.kind = *kind;
            one.start = timePointFrom(slot.value("start"_L1).toObject());
            one.finish = one.kind == IntervalKind::FromTime
                             ? one.start
                             : timePointFrom(slot.value("finish"_L1).toObject());
            one.durationMs = int64Or(slot, "durationMs"_L1, one.durationMs);
            if (one.durationMs >= 0)
                event.intervals.push_back(one);
        }
        events.push_back(std::move(event));
    }
    return events;
}

// ---- the guild's estate -----------------------------------------------------

namespace {

[[nodiscard]] std::vector<std::pair<QString, int>> countsByNameFrom(const QJsonArray& array,
                                                                   QLatin1StringView key) {
    std::vector<std::pair<QString, int>> counts;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        counts.emplace_back(stringOr(fields, key, QString()), intOr(fields, "count"_L1, 0));
    }
    return counts;
}

[[nodiscard]] std::vector<std::pair<QString, QStringList>> slotListsFrom(const QJsonArray& array) {
    // NB not `slots`: that is a Qt macro, and a local called it turns into
    // "declaration does not declare anything" with no mention of Qt anywhere.
    std::vector<std::pair<QString, QStringList>> lists;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        lists.emplace_back(stringOr(fields, "slot"_L1, QString()),
                           namesFrom(fields.value("list"_L1).toArray()));
    }
    return lists;
}

[[nodiscard]] std::vector<FixtureGuildQuest> guildQuestsFrom(const QJsonArray& array) {
    std::vector<FixtureGuildQuest> quests;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildQuest one;
        one.quest = stringOr(fields, "quest"_L1, one.quest);
        one.count = intOr(fields, "count"_L1, one.count);
        one.texture = stringOr(fields, "texture"_L1, QString()).toStdString();
        one.requiredItems = namesFrom(fields.value("requiredItems"_L1).toArray());
        quests.push_back(std::move(one));
    }
    return quests;
}

} // namespace

void guildEstateFrom(const QJsonObject& object, FixtureGuild& guild) {
    const QJsonObject bank = object.value("bank"_L1).toObject();
    guild.bank.realMinimumTransaction =
        int64Or(bank, "realMinimumTransaction"_L1, guild.bank.realMinimumTransaction);
    guild.bank.minimumTransaction =
        int64Or(bank, "minimumTransaction"_L1, guild.bank.minimumTransaction);
    guild.bank.maximumTransaction =
        int64Or(bank, "maximumTransaction"_L1, guild.bank.maximumTransaction);
    guild.bank.maximumGuildMoney =
        int64Or(bank, "maximumGuildMoney"_L1, guild.bank.maximumGuildMoney);
    guild.bank.operationHistorySize =
        intOr(bank, "operationHistorySize"_L1, guild.bank.operationHistorySize);
    guild.bank.moneyHistorySize = intOr(bank, "moneyHistorySize"_L1, guild.bank.moneyHistorySize);
    guild.bank.memberHistorySize =
        intOr(bank, "memberHistorySize"_L1, guild.bank.memberHistorySize);
    guild.bank.guildHistoryPageSize =
        intOr(bank, "guildHistoryPageSize"_L1, guild.bank.guildHistoryPageSize);
    guild.bank.storageTabsLimit = intOr(bank, "storageTabsLimit"_L1, 0);
    guild.bank.storageTabSlots = intOr(bank, "storageTabSlots"_L1, 0);
    guild.bank.storageTabNameLimit = intOr(bank, "storageTabNameLimit"_L1, 0);
    guild.bank.storageTabColorsCount = intOr(bank, "storageTabColorsCount"_L1, 0);
    for (const QJsonValue value : object.value("balances"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        guild.balances.emplace_back(stringOr(fields, "member"_L1, QString()),
                                    int64Or(fields, "balance"_L1, 0));
    }
    for (const QJsonValue value : object.value("operations"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildOperation one;
        one.balanceChange = int64Or(fields, "balanceChange"_L1, one.balanceChange);
        one.comment = stringOr(fields, "comment"_L1, one.comment);
        if (const auto reason = memberFromName<MoneyChangeReason>(
                kMoneyChangeReasonNames, stringOr(fields, "reason"_L1, QString())))
            one.reason = *reason;
        one.timeMs = int64Or(fields, "timeMs"_L1, one.timeMs);
        one.actor = stringOr(fields, "actor"_L1, one.actor);
        one.members = namesFrom(fields.value("members"_L1).toArray());
        for (const QJsonValue rank : fields.value("ranks"_L1).toArray())
            one.ranks.push_back(rank.toInt());
        one.tabards = namesFrom(fields.value("tabards"_L1).toArray());
        guild.operations.push_back(std::move(one));
    }
    guild.storageActiveTab = intOr(object, "storageActiveTab"_L1, 0);
    for (const QJsonValue value : object.value("storageTabs"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildTab tab;
        tab.index = intOr(fields, "index"_L1, static_cast<int>(guild.storageTabs.size()) + 1);
        tab.name = stringOr(fields, "name"_L1, {});
        tab.color = intOr(fields, "color"_L1, 0);
        tab.occupiedSlots = intOr(fields, "occupiedSlots"_L1, 0);
        for (const auto rank : fields.value("ranks"_L1).toArray())
            tab.ranks.push_back(rank.toInt());
        for (const auto rank : fields.value("viewRanks"_L1).toArray())
            tab.viewRanks.push_back(rank.toInt());
        guild.storageTabs.push_back(std::move(tab));
    }
    if (guild.storageActiveTab == 0 && !guild.storageTabs.empty())
        guild.storageActiveTab = guild.storageTabs.front().index;
    for (const auto& [key, list] : {
             std::pair{"abilityItems"_L1, &guild.abilityItems}, {"spellItems"_L1, &guild.spellItems},
             {"titleItems"_L1, &guild.titleItems}, {"lifestyleItems"_L1, &guild.lifestyleItems}}) {
        for (const auto value : object.value(key).toArray()) {
            const auto fields = value.toObject();
            FixtureGuildGrantedItem item{.item = stringOr(fields, "item"_L1, {}), .ranks = {}};
            if (item.item.isEmpty())
                continue;
            for (const auto rank : fields.value("ranks"_L1).toArray())
                item.ranks.push_back(rank.toInt());
            list->push_back(std::move(item));
        }
    }
    for (const QJsonValue value : object.value("itemOperations"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        guild.itemOperations.push_back(
            FixtureGuildItemOperation{.timeMs = int64Or(fields, "timeMs"_L1, 0),
                                      .actor = stringOr(fields, "actor"_L1, QString()),
                                      .item = stringOr(fields, "item"_L1, QString()),
                                      .vendor = stringOr(fields, "vendor"_L1, QString()),
                                      .tabIndex = intOr(fields, "tabIndex"_L1, 0),
                                      .operationType = stringOr(fields, "operationType"_L1, QString())});
    }
    for (const QJsonValue value : object.value("talentFields"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        guild.talentFields.push_back(
            FixtureGuildField{.name = stringOr(fields, "name"_L1, QString()),
                              .description = stringOr(fields, "description"_L1, QString()),
                              .startRow = intOr(fields, "startRow"_L1, 0),
                              .startColumn = intOr(fields, "startColumn"_L1, 0),
                              .icon = stringOr(fields, "icon"_L1, QString()).toStdString()});
    }
    for (const QJsonValue value : object.value("abilities"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildAbility one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.shortDescription = stringOr(fields, "shortDescription"_L1, one.shortDescription);
        one.rank = intOr(fields, "rank"_L1, one.rank);
        one.spells = namesFrom(fields.value("spells"_L1).toArray());
        one.sysInfo = stringOr(fields, "sysInfo"_L1, one.sysInfo);
        one.icon = stringOr(fields, "icon"_L1, QString()).toStdString();
        guild.abilities.push_back(std::move(one));
    }
    for (const QJsonValue value : object.value("talents"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildTalent one;
        one.field = intOr(fields, "field"_L1, one.field);
        one.row = intOr(fields, "row"_L1, one.row);
        one.column = intOr(fields, "column"_L1, one.column);
        one.start = boolOr(fields, "start"_L1, one.start);
        one.locked = boolOr(fields, "locked"_L1, one.locked);
        one.learned = boolOr(fields, "learned"_L1, one.learned);
        one.group = stringOr(fields, "group"_L1, one.group);
        one.quality = intOr(fields, "quality"_L1, one.quality);
        one.ability = stringOr(fields, "ability"_L1, one.ability);
        guild.talents.push_back(std::move(one));
    }
    guild.talentRows = intOr(object, "talentRows"_L1, guild.talentRows);
    guild.talentColumns = intOr(object, "talentColumns"_L1, guild.talentColumns);
    guild.talentPoints = intOr(object, "talentPoints"_L1, guild.talentPoints);
    guild.experience = int64Or(object, "experience"_L1, guild.experience);
    guild.dropTalentCost = int64Or(object, "dropTalentCost"_L1, guild.dropTalentCost);
    guild.rewardFactor = doubleOr(object, "rewardFactor"_L1, guild.rewardFactor);
    guild.learnTalentCurrency =
        stringOr(object, "learnTalentCurrency"_L1, guild.learnTalentCurrency);
    guild.dropTalentCurrency = stringOr(object, "dropTalentCurrency"_L1, guild.dropTalentCurrency);
    const QJsonObject season = object.value("season"_L1).toObject();
    guild.season.bonusPool = intOr(season, "bonusPool"_L1, guild.season.bonusPool);
    guild.season.authority = intOr(season, "authority"_L1, guild.season.authority);
    guild.season.secureAuthority =
        intOr(season, "secureAuthority"_L1, guild.season.secureAuthority);
    guild.season.minAuthority = intOr(season, "minAuthority"_L1, guild.season.minAuthority);
    guild.season.maxAuthority = intOr(season, "maxAuthority"_L1, guild.season.maxAuthority);
    guild.season.unlockedLevel = intOr(season, "unlockedLevel"_L1, guild.season.unlockedLevel);
    guild.season.level = intOr(season, "level"_L1, guild.season.level);
    const QJsonObject boss = object.value("boss"_L1).toObject();
    guild.boss.exists = boolOr(boss, "exists"_L1, guild.boss.exists);
    guild.boss.name = stringOr(boss, "name"_L1, guild.boss.name);
    guild.boss.selfName = stringOr(boss, "selfName"_L1, guild.boss.selfName);
    guild.boss.description = stringOr(boss, "description"_L1, guild.boss.description);
    guild.boss.experience = intOr(boss, "experience"_L1, guild.boss.experience);
    guild.boss.gearScore = intOr(boss, "gearScore"_L1, guild.boss.gearScore);
    guild.boss.maxAvailableAbilities =
        intOr(boss, "maxAvailableAbilities"_L1, guild.boss.maxAvailableAbilities);
    guild.boss.currentState = intOr(boss, "currentState"_L1, guild.boss.currentState);
    guild.boss.selectedSpells = namesFrom(boss.value("selectedSpells"_L1).toArray());
    guild.boss.selectedAbilities = namesFrom(boss.value("selectedAbilities"_L1).toArray());
    guild.boss.slotSpells = slotListsFrom(boss.value("slotSpells"_L1).toArray());
    guild.boss.slotAbilities = slotListsFrom(boss.value("slotAbilities"_L1).toArray());
    for (const QJsonValue value : boss.value("states"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildBossState one;
        one.experienceRequired = intOr(fields, "experienceRequired"_L1, one.experienceRequired);
        one.experienceLimit = intOr(fields, "experienceLimit"_L1, one.experienceLimit);
        one.maxAvailableAbilities =
            intOr(fields, "maxAvailableAbilities"_L1, one.maxAvailableAbilities);
        one.openSlots = namesFrom(fields.value("openSlots"_L1).toArray());
        guild.boss.states.push_back(std::move(one));
    }
    for (const QJsonValue value : boss.value("variations"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildBossVariation one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.preview = stringOr(fields, "preview"_L1, QString()).toStdString();
        one.background = stringOr(fields, "background"_L1, QString()).toStdString();
        one.spells = namesFrom(fields.value("spells"_L1).toArray());
        one.abilities = namesFrom(fields.value("abilities"_L1).toArray());
        for (const QJsonValue state : fields.value("previewStates"_L1).toArray())
            one.previewStates.push_back(state.toInt());
        guild.boss.variations.push_back(std::move(one));
    }
    guild.bossQuests = guildQuestsFrom(object.value("bossQuests"_L1).toArray());
    const QJsonObject hall = object.value("hall"_L1).toObject();
    guild.hall.exists = boolOr(hall, "exists"_L1, guild.hall.exists);
    guild.hall.canCreate = boolOr(hall, "canCreate"_L1, guild.hall.canCreate);
    guild.hall.name = stringOr(hall, "name"_L1, guild.hall.name);
    guild.hall.experience = intOr(hall, "experience"_L1, guild.hall.experience);
    guild.hall.experienceDaily = intOr(hall, "experienceDaily"_L1, guild.hall.experienceDaily);
    guild.hall.currentState = intOr(hall, "currentState"_L1, guild.hall.currentState);
    guild.hall.teleportSpell = stringOr(hall, "teleportSpell"_L1, guild.hall.teleportSpell);
    for (const QJsonValue value : hall.value("states"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        guild.hall.states.push_back(
            FixtureGuildHallState{.description = stringOr(fields, "description"_L1, QString()),
                                  .requiredExp = intOr(fields, "requiredExp"_L1, 0)});
    }
    guild.hall.quests = guildQuestsFrom(hall.value("quests"_L1).toArray());
    for (const QJsonValue value : object.value("rewards"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        guild.rewards.push_back(
            FixtureGuildReward{.level = intOr(fields, "level"_L1, 1),
                               .amount = intOr(fields, "amount"_L1, 1),
                               .name = stringOr(fields, "name"_L1, QString()),
                               .description = stringOr(fields, "description"_L1, QString()),
                               .icon = stringOr(fields, "icon"_L1, QString()).toStdString()});
    }
    for (const QJsonValue value : object.value("missions"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildMission one;
        one.currency = stringOr(fields, "currency"_L1, one.currency);
        one.softCap = intOr(fields, "softCap"_L1, one.softCap);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.icon = stringOr(fields, "icon"_L1, QString()).toStdString();
        one.rewardMoney = int64Or(fields, "rewardMoney"_L1, one.rewardMoney);
        one.rewardExperience = int64Or(fields, "rewardExperience"_L1, one.rewardExperience);
        one.rewardLoyalty = intOr(fields, "rewardLoyalty"_L1, one.rewardLoyalty);
        one.rewardAuthority = intOr(fields, "rewardAuthority"_L1, one.rewardAuthority);
        guild.missions.push_back(std::move(one));
    }
    for (const QJsonValue value : object.value("mounts"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGuildMount one;
        one.item = stringOr(fields, "item"_L1, one.item);
        for (const QJsonValue rank : fields.value("ranks"_L1).toArray())
            one.ranks.push_back(rank.toInt());
        guild.mounts.push_back(std::move(one));
    }
    guild.currencies = namesFrom(object.value("currencies"_L1).toArray());
    guild.profitableCurrencies = namesFrom(object.value("profitableCurrencies"_L1).toArray());
    guild.buffs = namesFrom(object.value("buffs"_L1).toArray());
    guild.tabards = countsByNameFrom(object.value("tabards"_L1).toArray(), "type"_L1);
    guild.distributedTabards =
        countsByNameFrom(object.value("distributedTabards"_L1).toArray(), "type"_L1);
    const QJsonObject bonus = object.value("tabardBonus"_L1).toObject();
    guild.tabardBonus.alchemyDurationPercent =
        intOr(bonus, "alchemyDurationPercent"_L1, guild.tabardBonus.alchemyDurationPercent);
    guild.tabardBonus.characteristicBonus =
        doubleOr(bonus, "characteristicBonus"_L1, guild.tabardBonus.characteristicBonus);
    guild.tabardBonus.characteristicPercent =
        doubleOr(bonus, "characteristicPercent"_L1, guild.tabardBonus.characteristicPercent);
    guild.tabardBonus.reputationBonus =
        doubleOr(bonus, "reputationBonus"_L1, guild.tabardBonus.reputationBonus);
    guild.tabardBonus.reputationPercent =
        doubleOr(bonus, "reputationPercent"_L1, guild.tabardBonus.reputationPercent);
    guild.championTabardItem =
        stringOr(object, "championTabardItem"_L1, guild.championTabardItem);
    guild.tabardItem = stringOr(object, "tabardItem"_L1, guild.tabardItem);
    guild.bannerItems = namesFrom(object.value("bannerItems"_L1).toArray());
    guild.creationTimeMs = int64Or(object, "creationTimeMs"_L1, guild.creationTimeMs);
    guild.enableTimeMs = int64Or(object, "enableTimeMs"_L1, guild.enableTimeMs);
    guild.needRename = boolOr(object, "needRename"_L1, guild.needRename);
    guild.canRename = boolOr(object, "canRename"_L1, guild.canRename);
    guild.invitedBy = stringOr(object, "invitedBy"_L1, guild.invitedBy);
}

[[nodiscard]] std::vector<FixtureWishmaster> wishmastersFrom(const QJsonArray& array) {
    std::vector<FixtureWishmaster> lamps;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureWishmaster lamp;
        lamp.sysName = stringOr(fields, "sysName"_L1, lamp.sysName);
        lamp.name = stringOr(fields, "name"_L1, lamp.name);
        lamp.description = stringOr(fields, "description"_L1, lamp.description);
        lamp.paymentMultiplier = doubleOr(fields, "paymentMultiplier"_L1, lamp.paymentMultiplier);
        lamp.bonusPaymentLimit = intOr(fields, "bonusPaymentLimit"_L1, lamp.bonusPaymentLimit);
        lamp.currentBonusValue = doubleOr(fields, "currentBonusValue"_L1, lamp.currentBonusValue);
        lamp.stepsLeft = std::max(0, intOr(fields, "stepsLeft"_L1, lamp.stepsLeft));
        lamp.stepMultiplier = doubleOr(fields, "stepMultiplier"_L1, lamp.stepMultiplier);
        lamp.previousStepSuccess =
            boolOr(fields, "previousStepSuccess"_L1, lamp.previousStepSuccess);
        lamps.push_back(std::move(lamp));
    }
    return lamps;
}

[[nodiscard]] std::vector<FixtureBillingBonus> billingBonusesFrom(const QJsonArray& array) {
    std::vector<FixtureBillingBonus> bonuses;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureBillingBonus bonus;
        bonus.sysName = stringOr(fields, "sysName"_L1, bonus.sysName);
        bonus.name = stringOr(fields, "name"_L1, bonus.name);
        bonus.description = stringOr(fields, "description"_L1, bonus.description);
        bonus.currency = stringOr(fields, "currency"_L1, bonus.currency);
        bonus.limitTotal = intOr(fields, "limitTotal"_L1, bonus.limitTotal);
        bonus.bonusPercent = doubleOr(fields, "bonusPercent"_L1, bonus.bonusPercent);
        bonus.singlePayment = boolOr(fields, "singlePayment"_L1, bonus.singlePayment);
        bonus.loyalPart = intOr(fields, "loyalPart"_L1, bonus.loyalPart);
        // limitUnused stays absent unless the fixture states it: the card makes
        // its absence mean "not asked for yet", which BillingInfoUpdate fixes.
        if (fields.contains("limitUnused"_L1))
            bonus.limitUnused = intOr(fields, "limitUnused"_L1, 0);
        bonuses.push_back(std::move(bonus));
    }
    return bonuses;
}

[[nodiscard]] std::vector<FixtureOrderSection> orderSectionsFrom(const QJsonArray& array) {
    std::vector<FixtureOrderSection> sections;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureOrderSection section;
        section.name = stringOr(fields, "name"_L1, section.name);
        section.event = stringOr(fields, "event"_L1, section.event);
        section.previousLeader = stringOr(fields, "previousLeader"_L1, section.previousLeader);
        section.previousAchievement =
            intOr(fields, "previousAchievement"_L1, section.previousAchievement);
        section.mainPlayerAchievement =
            intOr(fields, "mainPlayerAchievement"_L1, section.mainPlayerAchievement);
        for (const QJsonValue row : fields.value("rows"_L1).toArray()) {
            if (!row.isObject())
                continue;
            const QJsonObject entry = row.toObject();
            FixtureOrderAchievement one;
            one.name = stringOr(entry, "name"_L1, one.name);
            one.guildName = stringOr(entry, "guildName"_L1, one.guildName);
            one.shardName = stringOr(entry, "shardName"_L1, one.shardName);
            one.position = intOr(entry, "position"_L1, static_cast<int>(section.rows.size()) + 1);
            one.achievement = intOr(entry, "achievement"_L1, one.achievement);
            one.mainPlayer = boolOr(entry, "mainPlayer"_L1, one.mainPlayer);
            one.raceClass = stringOr(entry, "raceClass"_L1, one.raceClass);
            section.rows.push_back(std::move(one));
        }
        sections.push_back(std::move(section));
    }
    return sections;
}

[[nodiscard]] FixtureMentorCooldowns cooldownsFrom(const QJsonObject& object) {
    FixtureMentorCooldowns cooldowns;
    cooldowns.mentorRefuseMs = int64Or(object, "mentorRefuseMs"_L1, cooldowns.mentorRefuseMs);
    cooldowns.apprenticeRefuseMs =
        int64Or(object, "apprenticeRefuseMs"_L1, cooldowns.apprenticeRefuseMs);
    cooldowns.mentorFlagMs = int64Or(object, "mentorFlagMs"_L1, cooldowns.mentorFlagMs);
    cooldowns.apprenticeFlagMs =
        int64Or(object, "apprenticeFlagMs"_L1, cooldowns.apprenticeFlagMs);
    return cooldowns;
}

} // namespace aoui::emu
