#include "emu/world_rules.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <QDate>
#include <QDateTime>
#include <QTime>
#include <QTimeZone>

#include "base/narrow_number.h"

namespace aoui::emu {
namespace {

constexpr int kHoursPerDay = 24;
constexpr std::int64_t kSecondsPerHour = 3600;
constexpr int kDaysPerWeek = 7;
constexpr int kMonthsPerYear = 12;

// Use the first of a month as the anchor. QDate::addMonths on the 31st
// would silently turn an event into a different one in a shorter month.
[[nodiscard]] QDateTime period(QDate day, IntervalKind kind, int offset) {
    using enum IntervalKind;
    switch (kind) {
    case Hourly:
        return day.startOfDay(QTimeZone::UTC).addSecs(kSecondsPerHour * offset);
    case Daily:
        return day.addDays(offset).startOfDay(QTimeZone::UTC);
    case Weekly:
        return day.addDays(1 - day.dayOfWeek() + offset * kDaysPerWeek).startOfDay(QTimeZone::UTC);
    case Monthly:
    case MonthlyReverse:
        return QDate(day.year(), day.month(), 1).addMonths(offset).startOfDay(QTimeZone::UTC);
    case Yearly:
        return QDate(day.year(), 1, 1).addYears(offset).startOfDay(QTimeZone::UTC);
    default:
        return day.startOfDay(QTimeZone::UTC);
    }
}

[[nodiscard]] std::optional<std::int64_t> atPoint(const FixtureTimePoint& point, IntervalKind kind,
                                                  const QDateTime& anchor) {
    using enum IntervalKind;
    auto date = anchor.date();
    switch (kind) {
    case Weekly:
        if (point.day < 1 || point.day > kDaysPerWeek)
            return std::nullopt;
        date = date.addDays(point.day - 1);
        break;
    case Monthly:
    case MonthlyReverse:
        date = QDate(date.year(), date.month(), point.day);
        break;
    case Yearly:
    case Cyclic:
    case FromTime:
    case Once:
        if (point.month < 0 || point.month >= kMonthsPerYear)
            return std::nullopt;
        date = QDate(kind == Yearly ? date.year() : point.year, point.month + 1, point.day);
        break;
    default:
        break;
    }
    const QTime time(kind == Hourly ? anchor.time().hour() : point.hour, point.minute);
    if (!date.isValid() || !time.isValid())
        return std::nullopt;
    const QDateTime moment(date, time, QTimeZone::UTC);
    if (!moment.isValid())
        return std::nullopt;
    return moment.toMSecsSinceEpoch();
}

[[nodiscard]] std::optional<CalendarSpan> occurrence(const FixtureTimeInterval& interval,
                                                     QDate date, int offset, std::int64_t epochMs) {
    using enum IntervalKind;
    constexpr auto kNoEnd = std::numeric_limits<std::int64_t>::max();
    const auto kind = interval.kind;
    const auto length = interval.durationMs;
    if (kind == Never || length < 0)
        return std::nullopt;
    if (kind == Now)
        return CalendarSpan{.startMs = epochMs,
                            .endMs = length == 0 ? kNoEnd : base::addSaturating(epochMs, length)};

    // Compare the fields first. A 31 Jan to 1 Feb reverse slot needs a
    // January start before it can even be expressed as a valid date.
    const auto withinPeriod = [kind](const FixtureTimePoint& point) {
        const bool hasDay = kind != Hourly && kind != Daily;
        return std::array{kind == Yearly ? point.month : 0, hasDay ? point.day : 0,
                          kind != Hourly ? point.hour : 0, point.minute};
    };
    const bool wraps = length == 0 && withinPeriod(interval.start) > withinPeriod(interval.finish);
    const auto start =
        atPoint(interval.start, kind,
                period(date, kind, wraps && kind == MonthlyReverse ? offset - 1 : offset));
    const auto end =
        atPoint(interval.finish, kind,
                period(date, kind, wraps && kind != MonthlyReverse ? offset + 1 : offset));
    if (kind == FromTime && start)
        return CalendarSpan{.startMs = *start, .endMs = kNoEnd};
    if (length > 0) {
        if (kind == MonthlyReverse) {
            if (end)
                return CalendarSpan{.startMs = base::addSaturating(*end, -length), .endMs = *end};
        } else if (start) {
            return CalendarSpan{.startMs = *start, .endMs = base::addSaturating(*start, length)};
        }
        return std::nullopt;
    }
    if (start && end && *start < *end)
        return CalendarSpan{.startMs = *start, .endMs = *end};
    return std::nullopt;
}

} // namespace

std::vector<CalendarSpan> calendarSpans(const FixtureRuleEvent& event, QDate date,
                                        std::int64_t epochMs) {
    std::vector<CalendarSpan> spans;
    const auto midnight = date.startOfDay(QTimeZone::UTC);
    const auto tomorrow = date.addDays(1).startOfDay(QTimeZone::UTC);
    if (!midnight.isValid() || !tomorrow.isValid())
        return spans;
    const auto first = midnight.toMSecsSinceEpoch();
    const auto last = tomorrow.toMSecsSinceEpoch();
    for (const auto& interval : event.intervals) {
        // Only the nearest preceding valid start can extend the leading
        // edge of a day. Feb 29 can be eight years apart over a century,
        // and a monthly rule can skip a month. Reverse rules end instead.
        // Cyclic has no repetition period in the API, only one known run.
        using enum IntervalKind;
        const auto kind = interval.kind;
        constexpr int kLeapGap = 8;
        constexpr int kMonthGap = 2;
        const int before = kind == Yearly                                      ? kLeapGap
                           : kind == Monthly                                   ? kMonthGap
                           : kind == Weekly || kind == Daily || kind == Hourly ? 1
                                                                               : 0;
        const int after = kind == Hourly           ? kHoursPerDay - 1
                          : kind == MonthlyReverse ? kMonthGap
                                                   : 0;
        for (int offset = -before; offset <= after; ++offset) {
            const auto span = occurrence(interval, date, offset, epochMs);
            if (span && span->startMs < last && span->endMs > first)
                spans.push_back({.startMs = std::max<std::int64_t>(first, span->startMs) - first,
                                 .endMs = std::min<std::int64_t>(last, span->endMs) - first});
        }
    }
    std::ranges::sort(spans, {}, &CalendarSpan::startMs);
    std::size_t count = 0;
    for (const auto& span : spans) {
        if (count != 0 && spans.at(count - 1).endMs >= span.startMs) {
            auto& tail = spans.at(count - 1);
            tail.endMs = std::max(tail.endMs, span.endMs);
        } else {
            spans.at(count++) = span;
        }
    }
    spans.resize(count);
    return spans;
}

RuleWorld::RuleWorld(std::vector<FixtureRuleEvent> events, std::vector<FixtureWishmaster> lamps,
                     std::vector<FixtureBillingBonus> bonuses)
    : events_(std::move(events)), lamps_(std::move(lamps)), bonuses_(std::move(bonuses)) {}

std::optional<std::size_t> RuleWorld::eventNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, event] : std::views::enumerate(events_))
        if (event.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> RuleWorld::eventByResource(const QString& resourceName) const {
    if (resourceName.isEmpty())
        return std::nullopt;
    for (const auto& [at, event] : std::views::enumerate(events_))
        if (event.resourceName == resourceName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

const FixtureWishmaster* RuleWorld::lampNamed(const QString& sysName) const {
    const auto found = std::ranges::find(lamps_, sysName, &FixtureWishmaster::sysName);
    return found == lamps_.end() ? nullptr : &*found;
}

std::vector<std::size_t> RuleWorld::listed(Hidden hidden) const {
    std::vector<std::size_t> shown;
    for (const auto& [at, event] : std::views::enumerate(events_))
        if (hidden == Hidden::Include || !event.hidden)
            shown.push_back(static_cast<std::size_t>(at));
    return shown;
}

void RuleWorld::refreshBillingLimits() {
    for (FixtureBillingBonus& bonus : bonuses_)
        if (!bonus.limitUnused.has_value())
            bonus.limitUnused = bonus.limitTotal;
}

bool RuleWorld::rollMultiplying(const QString& sysName, bool success) {
    const auto found = std::ranges::find(lamps_, sysName, &FixtureWishmaster::sysName);
    if (found == lamps_.end() || found->stepsLeft <= 0)
        return false;
    --found->stepsLeft;
    found->previousStepSuccess = success;
    if (success)
        found->currentBonusValue *= found->stepMultiplier;
    return true;
}

} // namespace aoui::emu
