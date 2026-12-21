#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include <QColor>
#include <QDate>
#include <QDateTime>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTime>
#include <QTimeZone>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/layer_colors.h"
#include "emu/text_values.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_map.h"
#include "emu/world_rules.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

enum class CalendarButton : std::uint8_t {
    Day,
    Month,
    Previous,
    Next,
    Home,
    PreviousMonth,
    NextMonth,
    Date,
    Scale,
    Edit,
    Zone,
    Reset,
    Active,
    Type,
    Sort,
    Row,
    Up,
    Down,
    Back,
    Forward,
    Close
};

constexpr std::array kViews{"Day", "Month"};
constexpr std::array kColumns{"Level", "Name", "Zone"};
constexpr std::size_t kHours = 24;
constexpr std::int64_t kDayMs = 86'400'000;
constexpr std::size_t kVisibleIntervals = 3;
constexpr float kRowHeight = 62.0F;
constexpr float kRowTop = 106.0F;
constexpr float kScaleLeft = 58.0F;
constexpr float kScaleWidth = 800.0F;
constexpr int kOverlayPriority = 20;
constexpr int kSearchLength = 80;

void box(Widget* widget, float left, float top, float width, float height) {
    if (!widget)
        return;
    widget->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = left, .Size = width};
    widget->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = top, .Size = height};
}

[[nodiscard]] QString zoneName(const MapWorld& maps, const QString& zone) {
    if (const auto id = maps.mapNamed(zone))
        if (const auto* map = maps.map(*id); map && !map->name.isEmpty())
            return map->name;
    return zone.isEmpty() ? QStringLiteral("—") : zone;
}

[[nodiscard]] QString title(const FixtureRuleEvent& event) {
    return event.name.isEmpty() ? event.sysName : event.name;
}

[[nodiscard]] QDate monthStart(QDate date) {
    return {date.year(), date.month(), 1};
}

[[nodiscard]] QDate gridStart(QDate date) {
    const auto first = monthStart(date);
    return first.addDays(1 - first.dayOfWeek());
}

[[nodiscard]] QString centre(const QString& text, const char* colour) {
    return QStringLiteral("<body alignx='center' aligny='middle' color='%1'>%2</body>")
        .arg(QString::fromLatin1(colour), text.toHtmlEscaped());
}

constexpr const char* kAccent = "0xff812211";
constexpr const char* kMuted = "0xff5d4029";
constexpr const char* kInk = "0xff321908";
constexpr const char* kActive = "0xff164120";

void scroll(std::size_t& offset, int direction, std::size_t count, std::size_t page) {
    if (direction > 0 && count > page && offset < count - page)
        ++offset;
    else if (direction < 0 && offset > 0)
        --offset;
}

[[nodiscard]] QString timeLabel(IntervalKind kind, const FixtureTimePoint& point) {
    using enum IntervalKind;
    auto time = QTime(point.hour, point.minute).toString(QStringLiteral("HH:mm"));
    switch (kind) {
    case Hourly:
        return QStringLiteral(":%1").arg(point.minute, 2, 10, QLatin1Char('0'));
    case Daily:
        return time;
    case Weekly:
    case Monthly:
    case MonthlyReverse:
        return QStringLiteral("%1 · %2").arg(point.day).arg(time);
    case Yearly:
        return QStringLiteral("%1.%2 %3")
            .arg(point.day)
            .arg(std::int64_t{point.month} + 1)
            .arg(time);
    case Once:
    case FromTime:
    case Cyclic:
        return QStringLiteral("%1.%2.%3 %4")
            .arg(point.day)
            .arg(std::int64_t{point.month} + 1)
            .arg(point.year)
            .arg(time);
    case Now:
    case Never:
        return {};
    }
    return {};
}

[[nodiscard]] QString durationLabel(std::int64_t ms) {
    constexpr auto kHourMs = kDayMs / static_cast<std::int64_t>(kHours);
    auto label = QStringLiteral("%1:").arg(ms / kHourMs, 2, 10, QLatin1Char('0'));
    const auto rest = QTime::fromMSecsSinceStartOfDay(static_cast<int>(ms % kHourMs));
    label += rest.msec() != 0     ? rest.toString(QStringLiteral("mm:ss.zzz"))
             : rest.second() != 0 ? rest.toString(QStringLiteral("mm:ss"))
                                  : rest.toString(QStringLiteral("mm"));
    return label;
}
} // namespace

void ClientHud::setupCalendarRows(Widget& form, Widget& area) {
    const auto* proto = at(&form, {"EventBasic"});
    const auto* interval = at(&form, {"EventBasic", "Interval"});
    if (!proto || !interval)
        return;
    // The two native timelines share their header and row geometry. Keep a
    // single pool of controls through paging, reordering and view changes.
    for (auto&& [i, cell] : std::views::enumerate(calendar_.scale)) {
        cell = label(area, std::format("Scale{:02}", i + 1));
        cell->Priority = kOverlayPriority;
        cell->PickChildrenOnly = false;
        action(cell, Control::Calendar, static_cast<int>(CalendarButton::Scale),
               static_cast<std::size_t>(i));
    }
    for (auto&& [i, row] : std::views::enumerate(calendar_.rows)) {
        auto* const root = copy(area, *proto, std::format("Row{:02}", i + 1));
        if (!root)
            continue;
        row.root = root;
        root->Priority = kOverlayPriority;
        box(root, kScaleLeft, kRowTop + static_cast<float>(i) * kRowHeight, kScaleWidth,
            kRowHeight - 2.0F);
        action(root, Control::Calendar, static_cast<int>(CalendarButton::Row),
               static_cast<std::size_t>(i));
        show(at(root, {"Interval"}), false);
        box(label(*root, "Level"), 0, 3, 70, 24);
        box(label(*root, "Name"), 70, 3, 392, 24);
        box(label(*root, "Zone"), 462, 3, 220, 24);
        box(label(*root, "State"), 682, 3, 118, 24);
        box(label(*root, "Empty"), 0, 30, kScaleWidth, 24);
        for (auto&& [j, mark] : std::views::enumerate(row.marks)) {
            mark = copy(*root, *interval, std::format("Interval{:02}", j + 1));
            for (const auto* part : {mark, at(mark, {"Detail"})})
                if (part)
                    run_->binding().colours().set(*part, LayerColors::Layer::Background,
                                                  QColor(54, 118, 91), {});
        }
    }
    auto* const empty = label(area, "NoEvents");
    box(empty, kScaleLeft, kRowTop, kScaleWidth, kRowHeight);
    empty->Priority = kOverlayPriority;
    markup(empty, centre(caption("No events found"), kInk));
}

void ClientHud::setupCalendar(Widget& form) {
    calendar_ = {};
    auto* const main = window(Window::Calendar);
    auto* const area = at(main, {"Area"});
    if (!main || !area)
        return;
    // Keep the title and the last row reachable on a 720p viewport.
    main->Placement.Y.Size = 714.0F;
    calendar_.details = at(&form, {"EventDetailed"});
    calendar_.field = at(main, {"Search", "Name", "EditLine"});
    const auto bindButton = [&](Widget* w, CalendarButton key, std::optional<std::size_t> n = {}) {
        action(w, Control::Calendar, static_cast<int>(key), n);
    };
    textValue(at(main, {"WindowHeader", "HeaderText"}), caption("Event calendar"),
              QStringLiteral("window_header"));
    show(at(main, {"Menu"}), false);
    show(at(main, {"Search", "Name", "Label"}), false);
    if (auto* edit = dynamic_cast<model::WidgetEditLine*>(calendar_.field))
        edit->maxSymbolsCount = kSearchLength;
    bindButton(calendar_.field, CalendarButton::Edit);
    bindButton(at(main, {"Search", "Name"}), CalendarButton::Edit);
    bindButton(at(main, {"Search", "Zone"}), CalendarButton::Zone);
    markup(at(main, {"Search", "NameLabel"}), clientHeading(caption("Event name")));
    markup(at(main, {"Search", "ZoneLabel"}), clientHeading(caption("Zone")));
    calendar_.zones.emplace_back(); // All zones, distinct from an unlocated event.
    QSet<QString> seen;
    for (const auto& event : run_->world()->rules().events()) {
        if (event.hidden || seen.contains(event.zonesMap))
            continue;
        seen.insert(event.zonesMap);
        calendar_.zones.push_back(event.zonesMap);
    }
    for (const auto* view : kViews) {
        auto* page = at(area, {view});
        for (const auto* name : {"Horisontal", "Vertical", "Omni"})
            show(at(page, {name}), false);
        if (auto* tab = at(area, {"Tabs", view})) {
            tab->Placement.Y.Size = 40.0F;
            tab->Priority = kOverlayPriority;
            box(at(tab, {"Label"}), 10, 5, 128, 28);
            bindButton(tab, view == kViews.front() ? CalendarButton::Day : CalendarButton::Month);
        }
        bindButton(at(page, {"Prev"}), CalendarButton::Previous);
        bindButton(at(page, {"Next"}), CalendarButton::Next);
        bindButton(at(page, {"Home"}), CalendarButton::Home);
        for (auto&& [i, key] : std::views::enumerate(kColumns)) {
            auto* header = at(page, {"Sort", key});
            bindButton(at(header, {"SortButton"}), CalendarButton::Sort,
                       static_cast<std::size_t>(i));
            show(at(header, {"SortArrow"}), false);
        }
        bindButton(at(page, {"ScrollVertical", "ScrollUp"}), CalendarButton::Up);
        bindButton(at(page, {"ScrollVertical", "ScrollDown"}), CalendarButton::Down);
        show(at(page, {"ScrollVertical", "Slider", "Slider"}), false);
    }
    if (auto* tabs = at(area, {"Tabs"})) {
        tabs->Priority = kOverlayPriority;
        tabs->PickChildrenOnly = true;
    }
    show(at(area, {"Lightmap"}), false);
    setupCalendarRows(form, *area);

    auto* const options = at(main, {"Options"});
    if (auto* clock = at(options, {"Clock"}))
        clock->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 12.0F, .Size = 36.0F};
    auto* const mini = at(options, {"Minimap"});
    bindButton(at(mini, {"Select", "Prev"}), CalendarButton::PreviousMonth);
    bindButton(at(mini, {"Select", "Next"}), CalendarButton::NextMonth);
    for (auto&& [i, cell] : std::views::enumerate(calendar_.cells)) {
        const auto index = static_cast<std::size_t>(i);
        const auto name = std::format("Day{:02}", index % kWeekDays + 1);
        cell = at(mini, {"Month", std::format("Week{:02}", index / kWeekDays + 1), name});
        bindButton(cell, CalendarButton::Date, index);
        if (index < kWeekDays)
            markup(at(mini, {"Header", name}),
                   centre(stockText("EventCalendar", kDayOfWeekNames.at(index), "", "WeekDayShort"),
                          kInk));
    }

    auto* const types = at(options, {"Type"});
    if (types)
        types->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 258.0F, .Size = 382.0F};
    show(at(types, {"Intervals"}), false);
    show(at(types, {"User", "Btn03"}), false);
    bindButton(at(types, {"User", "Btn01"}), CalendarButton::Active);
    bindButton(at(types, {"User", "Btn02"}), CalendarButton::Reset);
    show(at(types, {"User", "Btn02", "CheckBox"}), false);
    markup(at(types, {"User", "Btn02"}), centre(caption("Reset filters"), kInk));
    constexpr std::size_t kTypeButtons = 9;
    for (std::size_t i = 0; i < kTypeButtons; ++i) {
        auto* button = at(types, {"Events", std::format("Btn{:02}", i + 1)});
        show(button, i < kRuleTypeNames.size());
        bindButton(button, CalendarButton::Type, i);
    }
    if (types) {
        auto* count = label(*types, "ResultCount");
        box(count, 0, 300, 220, 30);
        auto* heading = label(*types, "EventType");
        box(heading, 0, 76, 220, 30);
        markup(heading, clientHeading(caption("Event type")));
    }

    auto* const detail = calendar_.details;
    if (!detail)
        return;
    detail->Priority = kOverlayPriority;
    bindButton(at(detail, {"GoldenCorner", "CornerCross"}), CalendarButton::Close);
    show(at(detail, {"Buttons"}), false);
    show(at(detail, {"Area", "Lightmap"}), false);
    auto* const bar = at(detail, {"Area", "ScrollVertical"});
    bindButton(at(bar, {"ScrollUp"}), CalendarButton::Back);
    bindButton(at(bar, {"ScrollDown"}), CalendarButton::Forward);
    show(at(bar, {"Slider", "Slider"}), false);
    auto* const body = at(detail, {"Area", "View", "Client"});
    if (body)
        body->Placement.Y.Size = 480.0F;
    auto* level = at(body, {"Level"});
    box(level, 0, 8, 348, 28);
    box(at(level, {"Level"}), 0, 0, 214, 26);
    box(at(level, {"Count"}), 214, 0, 134, 26);
    box(at(body, {"Zone"}), 0, 40, 348, 22);
    box(at(body, {"Type"}), 0, 66, 348, 22);
    box(at(body, {"Desc"}), 0, 98, 348, 80);
    box(at(body, {"Desc", "Desc"}), 0, 0, 348, 80);
    show(at(body, {"Desc", "Expand"}), false);
    box(at(body, {"Schedule"}), 0, 182, 348, 140);
    for (auto* node : {at(body, {"Desc", "Desc"}), at(body, {"Schedule"})})
        if (auto* view = dynamic_cast<model::WidgetTextView*>(node)) {
            view->TextStyle.multiline = true;
            view->TextStyle.wrapText = true;
            view->TextStyle.ellipsis = true;
        }
    auto* rewards = at(body, {"Rewards"});
    box(rewards, 0, 330, 348, 148);
    for (const auto* name : {"Mandatory", "Alternative", "Unlocks", "Currencies"})
        show(at(rewards, {name}), false);
    box(at(rewards, {"Money"}), 0, 40, 348, 24);
    show(at(rewards, {"Money", "Values"}), false);
    box(at(rewards, {"Money", "Label"}), 0, 0, 348, 24);
    box(at(rewards, {"Experience"}), 0, 65, 348, 24);
    box(at(rewards, {"Authority"}), 0, 90, 348, 24);
    box(at(rewards, {"Reputations"}), 0, 115, 348, 24);
}

void ClientHud::updateCalendarDates() {
    const auto& state = calendar_;
    auto* const main = window(Window::Calendar);
    auto* const area = at(main, {"Area"});
    const auto date = state.date;
    const auto month =
        stockText("EventCalendar", nameAt(kMonthNames, static_cast<std::size_t>(date.month() - 1)),
                  "", "Month");
    const auto titleMonth = QStringLiteral("%1 %2").arg(month).arg(date.year());
    auto* const mini = at(main, {"Options", "Minimap"});
    markup(at(mini, {"Select", "Label"}), centre(titleMonth, kInk));
    const auto first = gridStart(date);
    for (const auto& [i, cell] : std::views::enumerate(state.cells)) {
        const auto day = first.addDays(i);
        const auto* colour = day == state.today            ? kActive
                             : day.month() == date.month() ? kInk
                                                           : kMuted;
        markup(cell, centre(QString::number(day.day()), colour));
        show(at(cell, {"Select"}), day == date);
    }

    const bool daily = state.view == CalendarView::Day;
    for (const auto* key : kViews) {
        const bool current = (key == kViews.front()) == daily;
        auto* const tab = at(area, {"Tabs", key});
        markup(at(tab, {"Label"}),
               centre(stockText("EventCalendar", key, key), current ? kAccent : kMuted));
        show(at(area, {key}), current);
    }
    auto* const page = at(area, {daily ? "Day" : "Month"});
    const auto dayName = stockText(
        "EventCalendar", nameAt(kDayOfWeekNames, static_cast<std::size_t>(date.dayOfWeek() - 1)),
        "", "WeekDay");
    markup(at(page, {"Label"}),
           clientHeading(daily ? QStringLiteral("%1  ·  %2")
                                     .arg(dayName, date.toString(QStringLiteral("dd.MM.yyyy")))
                               : titleMonth));
    for (const auto& [i, column] : std::views::enumerate(kColumns)) {
        auto name = stockText("EventCalendar", column, column);
        if (std::cmp_equal(std::to_underlying(state.sort), i))
            name += state.descending ? QStringLiteral("  ↓") : QStringLiteral("  ↑");
        markup(at(page, {"Sort", column, "SortButton"}), clientHeading(name));
    }
    const auto columns = daily ? kHours : static_cast<std::size_t>(date.daysInMonth());
    const auto step = kScaleWidth / static_cast<float>(columns);
    for (const auto& [i, tick] : std::views::enumerate(state.scale)) {
        if (!live(tick))
            continue;
        const auto index = static_cast<std::size_t>(i);
        show(tick, index < columns);
        if (index >= columns)
            continue;
        tick->TransparentInput = daily;
        box(tick, kScaleLeft + step * static_cast<float>(i), 79, step, 26);
        const auto day = monthStart(date).addDays(i);
        const auto* colour = !daily && day == date            ? kActive
                             : !daily && day.dayOfWeek() >= 6 ? kAccent
                                                              : kInk;
        markup(tick, centre(QString::number(daily ? i : i + 1), colour));
    }
    show(at(page, {"ScrollVertical"}), state.matches.size() > kCalendarRows);
}

void ClientHud::updateCalendarRows() {
    auto& state = calendar_;
    const auto& world = *run_->world();
    const auto date = state.date;
    const bool daily = state.view == CalendarView::Day;
    const auto dayWidth = kScaleWidth / static_cast<float>(date.daysInMonth());
    auto* const main = window(Window::Calendar);
    show(at(main, {"Area", "NoEvents"}), state.matches.empty());
    const auto last = std::min(state.offset + kCalendarRows, state.matches.size());
    const auto count = state.matches.empty() ? QStringLiteral("0")
                                             : QStringLiteral("%1–%2 / %3")
                                                   .arg(state.offset + 1)
                                                   .arg(last)
                                                   .arg(state.matches.size());
    markup(at(main, {"Options", "Type", "ResultCount"}), clientHeading(count));

    for (auto&& [i, row] : std::views::enumerate(state.rows)) {
        row.event.reset();
        const auto* eventId = atOrNull(state.matches, state.offset + static_cast<std::size_t>(i));
        const auto* event = eventId ? world.rules().event(*eventId) : nullptr;
        show(row.root, event != nullptr);
        if (!event || !live(row.root))
            continue;
        row.event = *eventId;
        auto name = title(*event);
        markup(at(row.root, {"Level"}), centre(QString::number(event->level), kInk));
        markup(at(row.root, {"Zone"}), centre(zoneName(world.maps(), event->zonesMap), kMuted));
        markup(at(row.root, {"State"}), event->active ? centre(caption("Active"), kActive)
                                                      : centre(caption("Inactive"), kMuted));
        std::size_t used = 0;
        const auto markSpan = [&](float pos, float width) {
            if (used == row.marks.size())
                return;
            auto* const mark = row.marks.at(used++);
            box(mark, pos, 30, width, 24);
            show(mark, true);
        };
        const auto& settings = world.settings();
        if (daily) {
            constexpr auto ratio = kScaleWidth / static_cast<float>(kDayMs);
            const auto spans = calendarSpans(*event, date, settings.epochMs);
            if (spans.size() > row.marks.size()) {
                // A dense schedule still covers the full day. One mark per
                // occupied hour fits the pool and the card retains exact times.
                static_assert(kHours <= kMonthDays);
                constexpr auto kHourMs = kDayMs / static_cast<std::int64_t>(kHours);
                constexpr auto kHourWidth = kScaleWidth / static_cast<float>(kHours);
                name = caption("%1 (hourly view)").arg(name);
                auto span = spans.begin();
                for (std::size_t hour = 0; hour < kHours; ++hour) {
                    const auto from = static_cast<std::int64_t>(hour) * kHourMs;
                    while (span != spans.end() && span->endMs <= from)
                        ++span;
                    if (span != spans.end() && span->startMs < from + kHourMs)
                        markSpan(kHourWidth * static_cast<float>(hour) + 1, kHourWidth - 2);
                }
            } else {
                for (const auto& span : spans) {
                    const auto x = static_cast<float>(span.startMs) * ratio;
                    const auto width = static_cast<float>(span.endMs - span.startMs) * ratio;
                    constexpr float kMinimumWidth = 3.0F;
                    markSpan(std::min(x, kScaleWidth - kMinimumWidth),
                             std::max(width, kMinimumWidth));
                }
            }
        } else {
            const auto first = monthStart(date);
            for (int day = 0; day < date.daysInMonth(); ++day)
                if (!calendarSpans(*event, first.addDays(day), settings.epochMs).empty())
                    markSpan(dayWidth * static_cast<float>(day) + 1, dayWidth - 2);
        }
        markup(at(row.root, {"Name"}), centre(name, row.event == state.selected ? kAccent : kInk));
        for (auto* mark : row.marks | std::views::drop(static_cast<std::ptrdiff_t>(used)))
            show(mark, false);
        auto* empty = at(row.root, {"Empty"});
        show(empty, used == 0);
        if (used == 0)
            markup(empty, centre(event->intervals.empty() ? caption("No schedule")
                                                          : caption("No events in this period"),
                                 kMuted));
    }
    run_->binding().registry().touch();
}

void ClientHud::updateCalendarDetails() {
    auto& state = calendar_;
    const auto& world = *run_->world();
    const auto* event = state.selected ? world.rules().event(*state.selected) : nullptr;
    auto* const detail = state.details;
    show(detail, event != nullptr);
    if (!live(detail) || !event)
        return;
    textValue(at(detail, {"WindowHeader", "HeaderText"}),
              stockText("EventCalendar", "EventDetailed", "Event"),
              QStringLiteral("window_header"));
    markup(at(detail, {"Area", "Label", "Label"}), centre(title(*event), kInk));
    auto* const body = at(detail, {"Area", "View", "Client"});
    const auto write = [this](Widget* widget, const QString& value) {
        markup(widget, clientParchmentText(value));
    };
    write(at(body, {"Level", "Level"}),
          caption("Level %1  ·  Rating %2").arg(event->level).arg(event->rating));
    const auto counter =
        event->counterLimit > 0
            ? QStringLiteral("%1 / %2").arg(event->counterValue).arg(event->counterLimit)
        : event->counterValue > 0 ? QString::number(event->counterValue)
                                  : QString{};
    markup(at(body, {"Level", "Count"}), centre(counter, kInk));
    write(at(body, {"Desc", "Desc"}), event->description);
    write(at(body, {"Zone"}), zoneName(world.maps(), event->zonesMap));
    QStringList types;
    for (const auto& key : event->types)
        types << stockText("EventCalendar", key.toStdString(), "", "RuleType");
    write(at(body, {"Type"}), types.join(QStringLiteral(" · ")));

    QStringList lines;
    for (const auto& interval :
         event->intervals | std::views::drop(static_cast<std::ptrdiff_t>(state.schedule)) |
             std::views::take(static_cast<std::ptrdiff_t>(kVisibleIntervals))) {
        const auto kind = interval.kind;
        const auto labelPoint = [&](const FixtureTimePoint& point) {
            if (kind == IntervalKind::Weekly && point.day >= 1 &&
                std::cmp_less_equal(point.day, kWeekDays))
                return QStringLiteral("%1 %2").arg(
                    stockText("EventCalendar",
                              kDayOfWeekNames.at(static_cast<std::size_t>(point.day - 1)), "",
                              "WeekDayShort"),
                    timeLabel(IntervalKind::Daily, point));
            return timeLabel(kind, point);
        };
        auto line = kind == IntervalKind::Cyclic
                        ? caption("Cycle (period unknown)")
                        : stockText("EventCalendar", enumName(kIntervalKindNames, kind), "",
                                    "IntervalType");
        if (interval.durationMs > 0 && kind != IntervalKind::Never &&
            kind != IntervalKind::FromTime) {
            const auto duration = durationLabel(interval.durationMs);
            if (kind == IntervalKind::MonthlyReverse)
                line += QStringLiteral("  ") +
                        caption("%1 before %2").arg(duration, labelPoint(interval.finish));
            else {
                if (kind != IntervalKind::Now)
                    line += QStringLiteral("  ") + labelPoint(interval.start);
                line = caption("%1 for %2").arg(line, duration);
            }
        } else if (kind != IntervalKind::Never && kind != IntervalKind::Now) {
            line += QStringLiteral("  ") + labelPoint(interval.start);
            if (kind != IntervalKind::FromTime)
                line += QStringLiteral(" – ") + labelPoint(interval.finish);
        }
        lines << line;
    }
    if (lines.isEmpty())
        lines << caption("No schedule");
    write(at(body, {"Schedule"}), lines.join(u'\n'));
    show(at(detail, {"Area", "ScrollVertical"}), event->intervals.size() > kVisibleIntervals);
    auto* const rewards = at(body, {"Rewards"});
    const bool earned = event->rewardMoney != 0 || event->rewardExperience != 0 ||
                        event->rewardAuthority != 0 || event->rewardLoyalty != 0;
    show(rewards, earned);
    markup(at(rewards, {"Label", "Label"}), centre(caption("Rewards"), kInk));
    write(at(rewards, {"Money", "Label"}), caption("Money: %1").arg(event->rewardMoney));
    write(at(rewards, {"Experience"}), caption("Experience: %1").arg(event->rewardExperience));
    write(at(rewards, {"Authority"}), caption("Authority: %1").arg(event->rewardAuthority));
    write(at(rewards, {"Reputations"}), caption("Loyalty: %1").arg(event->rewardLoyalty));
}

void ClientHud::updateCalendar() {
    auto& state = calendar_;
    auto* const main = window(Window::Calendar);
    if (!shown(main)) {
        if (state.selected || editingCalendar())
            closeCalendar();
        return;
    }
    const auto& world = *run_->world();
    const auto now = QDateTime::fromMSecsSinceEpoch(
        base::addSaturating(world.settings().epochMs, world.nowMs()), QTimeZone::UTC);
    if (!now.isValid())
        return;
    markup(at(main, {"Options", "Clock"}),
           clientHeading(now.toString(QStringLiteral("dd.MM.yyyy  ·  HH:mm"))));
    if (now.date() != state.today) {
        state.today = now.date();
        if (state.follow)
            state.date = state.today;
        state.dirty = true;
    }
    if (live(state.field)) {
        const auto value =
            run_->binding().textValues().value(*state.field, {}).value_or(QString{}).trimmed();
        if (state.query != value) {
            state.query = value;
            state.offset = 0;
            state.dirty = true;
        }
    }
    if (!std::exchange(state.dirty, false) || !state.date.isValid() || state.zones.empty())
        return;

    const auto& rules = world.rules();
    const auto& zone = state.zones.at(state.zone);
    const auto& maps = world.maps();
    const auto zoneLabel = state.zone == 0  ? stockText("EventCalendar", "ZoneAll", "All zones")
                           : zone.isEmpty() ? stockText("EventCalendar", "ZoneNone", "—")
                                            : zoneName(maps, zone);
    text(at(main, {"Search", "Zone", "Label"}), zoneLabel);
    auto* const controls = at(main, {"Options", "Type"});
    auto* const active = at(controls, {"User", "Btn01"});
    markup(active, centre(stockText("EventCalendar", "active", "Active", "UserFilter"),
                          state.activeOnly ? kActive : kInk));
    show(at(active, {"CheckBox"}), state.activeOnly);
    for (const auto& [i, key] : std::views::enumerate(kRuleTypeNames)) {
        auto* const button = at(controls, {"Events", std::format("Btn{:02}", i + 1)});
        const bool selected = state.type == static_cast<std::size_t>(i);
        markup(button,
               centre(stockText("EventCalendar", key, "", "RuleType"), selected ? kActive : kInk));
        show(at(button, {"CheckBox"}), selected);
    }
    state.matches = rules.listed(RuleWorld::Hidden::Skip);
    std::erase_if(state.matches, [&](std::size_t id) {
        const auto* event = rules.event(id);
        return !event || (state.activeOnly && !event->active) ||
               (state.zone != 0 && event->zonesMap != zone) ||
               (state.type &&
                !event->types.contains(QString::fromLatin1(kRuleTypeNames.at(*state.type)))) ||
               !title(*event).contains(state.query, Qt::CaseInsensitive);
    });
    const auto less = [&](std::size_t a, std::size_t b) {
        const auto& left = rules.events().at(a);
        const auto& right = rules.events().at(b);
        if (state.sort == CalendarSort::Level)
            return left.level < right.level;
        if (state.sort == CalendarSort::Zone)
            return zoneName(maps, left.zonesMap) < zoneName(maps, right.zonesMap);
        return title(left).compare(title(right), Qt::CaseInsensitive) < 0;
    };
    std::ranges::stable_sort(state.matches, [&](std::size_t a, std::size_t b) {
        return state.descending ? less(b, a) : less(a, b);
    });
    if (state.selected && !std::ranges::contains(state.matches, *state.selected))
        state.selected.reset();
    updateCalendarDates();
    updateCalendarRows();
    updateCalendarDetails();
}

bool ClientHud::editingCalendar() const {
    return live(calendar_.field) && run_->focusedWidget() == calendar_.field;
}

void ClientHud::closeCalendar() {
    if (editingCalendar())
        run_->binding().setFocused(nullptr);
    calendar_.selected.reset();
    calendar_.dirty = true;
    show(calendar_.details, false);
}

bool ClientHud::calendarEscape() {
    if (editingCalendar()) {
        run_->binding().setFocused(nullptr);
        return true;
    }
    if (!shown(calendar_.details))
        return false;
    closeCalendar();
    updateCalendar();
    return true;
}

bool ClientHud::calendarWheel(const Widget* picked, int direction) {
    auto* const main = window(Window::Calendar);
    if (!shown(main))
        return false;
    auto& state = calendar_;
    if (shown(state.details) && under(picked, state.details)) {
        const auto* event =
            state.selected ? run_->world()->rules().event(*state.selected) : nullptr;
        if (!event)
            return false;
        scroll(state.schedule, direction, event->intervals.size(), kVisibleIntervals);
        updateCalendarDetails();
    } else if (under(picked, at(main, {"Area"}))) {
        scroll(state.offset, direction, state.matches.size(), kCalendarRows);
        updateCalendarRows();
    } else {
        return false;
    }
    flushVisibility();
    return true;
}

bool ClientHud::calendarClick(const Button& button) {
    using enum CalendarButton;
    auto& state = calendar_;
    if (!shown(window(Window::Calendar)) || !state.date.isValid() || state.zones.empty())
        return false;
    const auto kind = static_cast<CalendarButton>(button.index);
    const auto index = button.objective.value_or(0);
    auto& binding = run_->binding();
    if (kind == Edit) {
        auto* const field = state.field;
        if (!shown(field))
            return false;
        binding.setFocused(field);
        if (live(field)) {
            const auto value = binding.textValues().value(*field, {}).value_or(QString{});
            binding.registry().setCursorPos(*field, static_cast<int>(value.size()));
        }
        return true;
    }
    if (editingCalendar()) {
        binding.setFocused(nullptr);
        if (!shown(window(Window::Calendar)) || state.zones.empty())
            return false;
    }
    const auto move = [&](QDate date) {
        if (date.isValid() && date.startOfDay(QTimeZone::UTC).isValid()) {
            state.date = date;
            state.follow = false;
        }
    };
    switch (kind) {
    case Edit:
        break;
    case Day:
    case Month:
        state.view = kind == Day ? CalendarView::Day : CalendarView::Month;
        break;
    case Home:
        state.date = state.today;
        state.follow = true;
        break;
    case Previous:
    case Next:
        if (state.view == CalendarView::Day)
            move(state.date.addDays(kind == Next ? 1 : -1));
        else
            move(state.date.addMonths(kind == Next ? 1 : -1));
        break;
    case PreviousMonth:
    case NextMonth:
        move(state.date.addMonths(kind == NextMonth ? 1 : -1));
        break;
    case Date:
        if (index >= state.cells.size())
            return false;
        move(gridStart(state.date).addDays(static_cast<qint64>(index)));
        state.view = CalendarView::Day;
        break;
    case Scale:
        if (state.view != CalendarView::Month ||
            std::cmp_greater_equal(index, state.date.daysInMonth()))
            return false;
        move(monthStart(state.date).addDays(static_cast<qint64>(index)));
        state.view = CalendarView::Day;
        break;
    case Type:
        if (index >= kRuleTypeNames.size())
            return false;
        state.type = state.type == index ? std::nullopt : std::optional{index};
        state.offset = 0;
        break;
    case Active:
        state.activeOnly = !state.activeOnly;
        state.offset = 0;
        break;
    case Zone:
        state.zone = (state.zone + 1) % state.zones.size();
        state.offset = 0;
        break;
    case Reset:
        state.type.reset();
        state.zone = 0;
        state.offset = 0;
        state.activeOnly = false;
        if (live(state.field)) {
            binding.textValues().set(*state.field, {}, QString{});
            binding.registry().setCursorPos(*state.field, 0);
        }
        break;
    case Sort:
        if (index >= kColumns.size())
            return false;
        state.descending = state.sort == static_cast<CalendarSort>(index) && !state.descending;
        state.sort = static_cast<CalendarSort>(index);
        state.offset = 0;
        break;
    case Row: {
        const auto* row = atOrNull(state.rows, index);
        if (!row || !row->event || !shown(row->root))
            return false;
        state.selected = row->event;
        state.schedule = 0;
        break;
    }
    case Close:
        state.selected.reset();
        break;
    case Up:
    case Down:
        scroll(state.offset, kind == Down ? 1 : -1, state.matches.size(), kCalendarRows);
        break;
    case Back:
    case Forward:
        if (state.selected) {
            const auto* event = run_->world()->rules().event(*state.selected);
            if (event)
                scroll(state.schedule, kind == Forward ? 1 : -1, event->intervals.size(),
                       kVisibleIntervals);
        }
        break;
    }
    state.dirty = true;
    updateCalendar();
    return true;
}

} // namespace aoui::emu
