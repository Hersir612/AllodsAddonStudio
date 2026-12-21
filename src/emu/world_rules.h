#pragma once

// The calendar: the game events the client runs on a schedule, the notification
// each puts on the HUD, the magic lamp and the account's billing bonuses.
//
// One domain because they are one library, and because they share the thing
// that makes the library awkward -- a game event is a RESOURCE with a schedule,
// and the schedule is a list of intervals of different kinds, only one field
// of which is filled per interval.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <QDate>
#include <QString>
#include <QStringList>

#include "emu/indexing.h"
#include "emu/world_quests.h" // FixtureQuestLocation: an event has a start point
#include "reflect/enum_count.h"

namespace aoui::emu {

// "RULE_TYPE_..." -- what kind of thing an event is. An event may be several at
// once ("таблица принадлежности эвента какому либо специальному типу"), which is
// why the fixture keeps a list of names rather than one value.
inline constexpr std::array<const char*, 5> kRuleTypeNames{
    "RULE_TYPE_ACTION", "RULE_TYPE_HOLYDAY", "RULE_TYPE_SINGLE", "RULE_TYPE_GROUP",
    "RULE_TYPE_GUILD"};

// "ENUM_RuleNotificationType_..." -- what the HUD draws for it, and what a click
// on it does.
enum class RuleNotification : std::uint8_t { Default, Box, Chest, CrystalSale, PriceChanging, New };

inline constexpr std::array<const char*, 6> kRuleNotificationNames{
    "ENUM_RuleNotificationType_Default",     "ENUM_RuleNotificationType_Box",
    "ENUM_RuleNotificationType_Chest",       "ENUM_RuleNotificationType_CrystalSale",
    "ENUM_RuleNotificationType_PriceChanging", "ENUM_RuleNotificationType_New"};
static_assert(reflect::namesCoverEnum<RuleNotification>(kRuleNotificationNames), "one name per enumerator");

// The months and the days of the week, which the schedule reports by name as
// well as by number ("sysMonth: string (enum ...)"). Whoever reports one
// declares it, so these travel with the world that answers with them.
inline constexpr std::array<const char*, 12> kMonthNames{
    "ENUM_Month_January", "ENUM_Month_February", "ENUM_Month_March",     "ENUM_Month_April",
    "ENUM_Month_May",     "ENUM_Month_June",     "ENUM_Month_July",      "ENUM_Month_August",
    "ENUM_Month_September", "ENUM_Month_October", "ENUM_Month_November", "ENUM_Month_December"};

inline constexpr std::array<const char*, 7> kDayOfWeekNames{
    "ENUM_Monday", "ENUM_Tuesday", "ENUM_Wednesday", "ENUM_Thursday",
    "ENUM_Friday", "ENUM_Saturday", "ENUM_Sunday"};

// Which shape one interval of a schedule is. Exactly one field of
// the returned TimeInterval is filled, and this says which -- "так как сам
// интервал может быть только одного типа ... в этой таблице заполнено только
// одно поле".
// The queues use a subset of the same kinds for individual start times.
enum class IntervalKind : std::uint8_t {
    Hourly,
    Daily,
    Weekly,
    Monthly,
    MonthlyReverse,
    Yearly,
    Now,
    Once,
    FromTime,
    Never,
    Cyclic,
};

inline constexpr std::array<const char*, 11> kIntervalKindNames{
    "hourly", "daily", "weekly",   "monthly", "monthly_reverse", "yearly",
    "now",    "once",  "fromTime", "never",   "cyclic"};
static_assert(reflect::namesCoverEnum<IntervalKind>(kIntervalKindNames), "one name per enumerator");

// One point of a schedule. Every kind names a subset of these, and the reader
// pushes exactly the subset its card lists: a daily interval reports hour and
// minute, a yearly one adds the month and the day, a once-only one adds the year.
struct FixtureTimePoint {
    int year = 0;
    int month = 0;  // 0-based, as ENUM_Month_... is
    int day = 1;    // day of the month, or the day of the WEEK for a weekly one
    int hour = 0;
    int minute = 0;
};

struct FixtureTimeInterval {
    IntervalKind kind = IntervalKind::Daily;
    FixtureTimePoint start;
    FixtureTimePoint finish;
    std::int64_t durationMs = 0;
};

// One game event, as the calendar describes it.
struct FixtureRuleEvent {
    QString sysName;      // "нелокализуемый строковый идентификатор"
    QString resourceName; // the RuleId resource behind it; the sysName by default
    QString name;
    QString description;
    QString sysDebugName;
    bool active = true;
    bool hidden = false; // only listed when the caller asks for hidden events
    int rating = 0;
    int level = 1;
    QString zonesMap; // sysName of the interface map it happens on, or empty
    QString faction;  // sysName of the faction taking part, or empty
    // "reward: table ... Формат полей таблицы, как в avatar.GetQuestReward".
    std::int64_t rewardMoney = 0;
    std::int64_t rewardExperience = 0;
    int rewardLoyalty = 0;
    int rewardAuthority = 0;
    QStringList types; // RULE_TYPE_... names this event belongs to
    std::optional<FixtureQuestLocation> location;
    // The counter: "Для обычных эвентов максимальное значение счётчика равно 0."
    int counterValue = 0;
    int counterLimit = 0;
    // The HUD notification.
    RuleNotification notification = RuleNotification::Default;
    QString notificationText;
    std::vector<FixtureTimeInterval> intervals;
};

// Half-open intervals, clipped to one UTC day and measured from its midnight.
// Both calendar views use the same projection, independent of the server's
// current isActive flag. An empty set leaves the event's description available.
struct CalendarSpan {
    std::int64_t startMs = 0;
    std::int64_t endMs = 0;
    bool operator==(const CalendarSpan&) const = default;
};

[[nodiscard]] std::vector<CalendarSpan> calendarSpans(const FixtureRuleEvent& event, QDate date,
                                                      std::int64_t epochMs);

// One magic lamp: a multiplier on what a payment buys, and a gamble to raise it.
struct FixtureWishmaster {
    QString sysName;
    QString name;
    QString description;
    double paymentMultiplier = 1.0;
    int bonusPaymentLimit = 0;
    // The multiplying game: how much the bonus is now, how many tries are left,
    // and what a successful try multiplies it by.
    double currentBonusValue = 0.0;
    int stepsLeft = 0;
    double stepMultiplier = 1.0;
    bool previousStepSuccess = true;
};

// One bonus the ACCOUNT has, which is billing rather than game state.
struct FixtureBillingBonus {
    QString sysName;
    QString name;
    QString description;
    QString currency; // "ENUM_ItemMallCurrency_..."
    int limitTotal = 0;
    double bonusPercent = 0.0;
    bool singlePayment = false;
    // "ещё неиспользованный остаток бонуса; nil если информации нет" -- absent
    // until BillingInfoUpdate has been asked for, which is the whole reason
    // that call exists.
    std::optional<int> limitUnused;
    int loyalPart = 0;
};

// The run's calendar.
class RuleWorld {
public:
    RuleWorld() = default;
    RuleWorld(std::vector<FixtureRuleEvent> events, std::vector<FixtureWishmaster> lamps,
              std::vector<FixtureBillingBonus> bonuses);

    [[nodiscard]] const std::vector<FixtureRuleEvent>& events() const { return events_; }
    [[nodiscard]] const std::vector<FixtureWishmaster>& lamps() const { return lamps_; }
    [[nodiscard]] const std::vector<FixtureBillingBonus>& bonuses() const { return bonuses_; }

    [[nodiscard]] const FixtureRuleEvent* event(std::size_t index) const {
        return atOrNull(events_, index);
    }
    [[nodiscard]] std::optional<std::size_t> eventNamed(const QString& sysName) const;
    // By the RESOURCE behind it, which is a different name from the event's own
    // ("ruleId: RuleId - идентификатор рула (ресурс эвента)").
    [[nodiscard]] std::optional<std::size_t> eventByResource(const QString& resourceName) const;
    [[nodiscard]] const FixtureWishmaster* lampNamed(const QString& sysName) const;

    // Whether hidden events are wanted. The default is false in every card that
    // takes the flag, so the enum spells out which way round it is.
    enum class Hidden : std::uint8_t { Skip, Include };
    [[nodiscard]] std::vector<std::size_t> listed(Hidden hidden) const;

    // "неиспользованный остаток обновляется только по запросу" -- fills in
    // limitUnused for every bonus, which is what BillingInfoUpdate answers with.
    void refreshBillingLimits();

    // One try at raising a lamp's bonus. Returns whether anything was left to
    // try: a lamp out of tries refuses rather than pretending to roll.
    [[nodiscard]] bool rollMultiplying(const QString& sysName, bool success);

private:
    std::vector<FixtureRuleEvent> events_;
    std::vector<FixtureWishmaster> lamps_;
    std::vector<FixtureBillingBonus> bonuses_;
};

} // namespace aoui::emu
