#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <numbers>
#include <ranges>
#include <string_view>
#include <utility>
#include <vector>

#include <QString>
#include <QStringView>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/class_action_presets.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/transforms.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_battle.h"
#include "emu/world_queue.h"
#include "model/widget.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

enum class ScoreAction : std::uint8_t { Sort, Presence };
constexpr std::size_t kVisibleRows = 12;
constexpr float kRowHeight = 32.0F;
constexpr float kRowsTop = 56.0F;
constexpr std::int64_t kSecond = 1000;
constexpr std::int64_t kMinute = 60 * kSecond;

struct Column {
    std::string_view header{};
    std::string_view cell{};
    QStringView key{};
    const char* title{};
};

// These are the five columns of the client's ordinary battleground template.
// The order of either list of achievements (battle or participant) may differ.
constexpr std::array kColumns{
    Column{.header = "name", .cell = "Name", .key = {}, .title = "Name"},
    Column{.header = "kills", .cell = "Kills", .key = u"kills", .title = "Kills"},
    Column{.header = "deaths", .cell = "Deaths", .key = u"deaths", .title = "Deaths"},
    Column{.header = "totalDamageDone", .cell = "Damage", .key = u"damage", .title = "Damage"},
    Column{.header = "totalHealDone", .cell = "Heal", .key = u"healing", .title = "Healing"},
};

[[nodiscard]] const FixtureBattleAchievement* achievement(const FixtureInstancedEvent& battle,
                                                          const Column& column) {
    for (const auto& stat : battle.achievements) {
        auto key = QStringView(stat.sysName.isEmpty() ? stat.name : stat.sysName);
        if (key.startsWith(u"Achievement_"))
            key = key.sliced(QStringView(u"Achievement_").size());
        if (key.compare(column.key, Qt::CaseInsensitive) == 0 ||
            key.compare(QLatin1StringView(column.header), Qt::CaseInsensitive) == 0)
            return stat.showInTable ? &stat : nullptr;
    }
    return nullptr;
}

[[nodiscard]] QString clockText(std::int64_t time) {
    const auto ms = std::max<std::int64_t>(0, time);
    return QStringLiteral("%1:%2")
        .arg(ms / kMinute)
        .arg(ms % kMinute / kSecond, 2, 10, QChar(u'0'));
}

[[nodiscard]] QString participant(const FixtureBattleMember& member) {
    auto title = member.name.isEmpty() ? member.unitName : member.name;
    if (title.isEmpty())
        title = QStringLiteral("—");
    if (member.raceClass.isEmpty())
        return title;
    const auto classes = demoClasses();
    const auto match = std::ranges::find_if(
        classes, [&](const DemoClass& entry) { return entry.sysName == member.raceClass; });
    const auto profession = match == classes.end() ? member.raceClass : match->label.toString();
    return title + QStringLiteral("  ·  ") + profession;
}

[[nodiscard]] QString cellText(const QString& text, const QString& color) {
    return QStringLiteral("<body alignx='center' aligny='middle' color='%1'>%2</body>")
        .arg(color, text.toHtmlEscaped());
}

} // namespace

void ClientHud::setupScoreBoard(Widget& form) {
    // A reloaded form needs fresh row handles but must not reopen dismissed results.
    scoreBoard_ = {.resultsShown = scoreBoard_.resultsShown};
    auto* const board = window(Window::ScoreBoard);
    auto* const list = at(board, {"Scores", "Container"});
    const auto* const sample = at(&form, {"Item"});
    if (!list || !sample || !run_->world()->queues().pvpBattle())
        return;
    action(at(board, {"Leave"}), Control::ScoreBoard, std::to_underlying(ScoreAction::Presence));
    for (auto* child : WidgetRegistry::childrenOf(*list))
        show(child, child->Name == "Columns");
    for (const auto& [index, column] : std::views::enumerate(kColumns)) {
        const auto* const header = at(list, {"Columns", column.header});
        action(header, Control::ScoreBoard, std::to_underlying(ScoreAction::Sort),
               static_cast<std::size_t>(index));
    }

    auto* const header = at(board, {"Scores", "Header"});
    for (const auto* name : {"BlueStatus", "RedStatus"})
        show(at(header, {name}), false);
    if (auto* winner = at(header, {"Winner"})) {
        winner->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 250.0F};
        winner->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 17.0F, .Size = 28.0F};
    }
    if (auto* round = at(header, {"Round"}))
        round->Placement.Y.Pos = 50.0F;
    if (auto* time = at(board, {"Scores", "Time"})) {
        time->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 100.0F};
        time->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 113.0F, .Size = 28.0F};
        if (auto* scores = at(time, {"Label"}))
            scores->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = -34.0F, .Size = 28.0F};
    }
    if (auto* count = at(board, {"CountDown"}))
        count->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 14.0F, .Size = 28.0F};

    // Keep a fixed pool of Item clones. Scrolling only changes their contents.
    for (std::size_t i = 0; i < kVisibleRows; ++i) {
        auto* const row = copy(*list, *sample, std::format("Item{:02}", i + 1));
        if (!row)
            break;
        scoreBoard_.rows.push_back(row);
        row->Placement.X.Pos = 5.0F;
        row->Placement.Y.Pos = kRowsTop + static_cast<float>(i) * kRowHeight;
        show(at(row, {"Name", "Slot"}), false);
        show(at(row, {"Name", "Class"}), false);
        if (auto* online = at(row, {"Name", "Online"}))
            online->Placement.X.Pos = 5.0F;
        if (auto* title = at(row, {"Name", "Label"}))
            title->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 34.0F, .HighPos = 4.0F};
    }
}

void ClientHud::updateScoreBoard() {
    auto* const board = window(Window::ScoreBoard);
    if (!live(board))
        return;
    const auto& world = *run_->world();
    const auto& queues = world.queues();
    const auto* const battle = queues.pvpBattle();
    if (!battle) {
        scoreBoard_.resultsShown = false;
        show(board, false);
        return;
    }
    const auto& progress = queues.progress();
    if (progress.completed && !scoreBoard_.resultsShown) {
        show(board, true);
        noteWindow(Window::ScoreBoard);
        scoreBoard_.resultsShown = true;
    }
    if (!shown(board))
        return;

    const auto teams = queues.teamMarks(world.battles().avatarMark());
    auto* const header = at(board, {"Scores", "Header"});
    markup(at(board, {"WindowHeader", "HeaderText"}),
           clientHeading(battle->name.isEmpty() ? caption("Scoreboard") : battle->name));
    const auto& winner =
        progress.winnerMark.isEmpty() ? progress.winnerFaction : progress.winnerMark;
    show(at(header, {"Winner"}), progress.completed);
    markup(at(header, {"Winner"}),
           clientHeading(winner.isEmpty() ? caption("Draw")
                                          : caption("Winner: %1").arg(clientTeamName(winner))));
    markup(at(header, {"Round"}),
           clientHeading(caption("Round %1").arg(static_cast<std::int64_t>(progress.round) + 1)));
    auto* const time = at(board, {"Scores", "Time"});
    markup(time,
           clientHeading(clockText(progress.completed ? progress.durationMs : progress.elapsedMs)));
    const auto points = [&](const QString& mark) {
        return mark.isEmpty() ? QStringLiteral("—") : QString::number(queues.teamScore(mark));
    };
    markup(at(time, {"Label"}),
           clientHeading(
               QStringLiteral("%1   :   %2").arg(points(teams.front()), points(teams.back()))));

    for (const auto& [index, team] : std::views::enumerate(teams)) {
        auto* const logo = at(header, {index == 0 ? "BlueLogo" : "RedLogo"});
        auto* const data = at(header, {index == 0 ? "Blue" : "Red"});
        show(logo, !team.isEmpty());
        show(data, !team.isEmpty());
        if (team.isEmpty())
            continue;
        markup(at(logo, {"Ribbon", "Label"}), clientHeading(clientTeamName(team)));
        const auto onTeam = [&](const FixtureBattleMember& member) { return member.mark == team; };
        auto members = progress.members | std::views::filter(onTeam);
        const auto present = std::ranges::count(members, true, &FixtureBattleMember::present);
        markup(at(data, {"Count", "Label"}),
               clientHeading(
                   caption("Members: %1 / %2").arg(present).arg(std::ranges::distance(members))));
        for (const auto& column : kColumns) {
            auto* const line = at(data, {column.cell});
            if (!line)
                continue;
            const auto* const stat = achievement(*battle, column);
            show(line, stat != nullptr);
            if (!stat)
                continue;
            std::int64_t total = 0;
            for (const auto& member : members)
                total = base::addSaturating(
                    total, static_cast<std::int64_t>(queues.memberScore(member, *stat)));
            const auto title = stat->name.isEmpty() ? caption(column.title) : stat->name;
            markup(at(line, {"Label"}),
                   clientHeading(QStringLiteral("%1: %2").arg(title).arg(total)));
        }
    }

    auto* const leave = at(board, {"Leave"});
    show(leave, !progress.completed && (queues.canStepAway() || queues.canReturn()));
    markup(leave,
           clientHeading(queues.away() ? caption("Return to battle") : caption("Step away")));
    updateScoreRows(*battle);
}

void ClientHud::updateScoreRows(const FixtureInstancedEvent& battle) {
    const auto& world = *run_->world();
    const auto& queues = world.queues();
    const auto teams = queues.teamMarks(world.battles().avatarMark());
    const auto& members = queues.progress().members;
    auto* const board = window(Window::ScoreBoard);
    auto* const list = at(board, {"Scores", "Container"});
    auto& panel = scoreBoard_;

    std::array<const FixtureBattleAchievement*, kColumns.size()> stats{};
    for (const auto& [index, column] : std::views::enumerate(kColumns)) {
        const auto slot = static_cast<std::size_t>(index);
        auto* const header = at(list, {"Columns", column.header});
        const auto* const stat = slot == 0 ? nullptr : achievement(battle, column);
        stats.at(slot) = stat;
        show(header, slot == 0 || stat != nullptr);
        const auto heading = stat && !stat->name.isEmpty() ? stat->name : caption(column.title);
        markup(at(header, {"SortButton"}), clientHeading(heading));
        auto* const arrow = at(header, {"SortArrow"});
        show(arrow, slot == panel.column);
        if (slot == panel.column && live(arrow))
            run_->binding().transforms().setRotation(
                *arrow, panel.descending ? std::numbers::pi_v<float> : 0.0F);
    }

    // Sort pointers, preserving the world's member indices and fixture order for ties.
    std::vector<const FixtureBattleMember*> order;
    order.reserve(members.size());
    for (const auto& member : members)
        order.push_back(&member);
    if (panel.column) {
        const auto* const stat = stats.at(*panel.column);
        std::ranges::stable_sort(order, [&](const auto* left, const auto* right) {
            if (panel.descending)
                std::swap(left, right);
            return stat ? queues.memberScore(*left, *stat) < queues.memberScore(*right, *stat)
                        : left->name < right->name;
        });
    }
    panel.offset = std::min(panel.offset, order.size() - std::min(order.size(), panel.rows.size()));
    const auto end = std::min(order.size(), panel.offset + panel.rows.size());
    auto* const count = at(board, {"CountDown"});
    show(count, order.size() > panel.rows.size());
    markup(count,
           clientHeading(
               QStringLiteral("%1–%2 / %3").arg(panel.offset + 1).arg(end).arg(order.size())));
    for (const auto& [index, row] : std::views::enumerate(panel.rows)) {
        const auto slot = panel.offset + static_cast<std::size_t>(index);
        show(row, slot < end);
        if (slot >= end || !live(row))
            continue;
        const auto& member = *order.at(slot);
        show(at(row, {"Name", "Online"}), member.present);
        auto color = QStringLiteral("0xffffdfa1");
        if (!member.present)
            color = QStringLiteral("0xffadb2be");
        else if (!member.mark.isEmpty() && member.mark == teams.front())
            color = QStringLiteral("0xff90dafe");
        else if (!member.mark.isEmpty() && member.mark == teams.back())
            color = QStringLiteral("0xffff998b");
        markup(at(row, {"Name", "Label"}), cellText(participant(member), color));
        for (std::size_t i = 1; i < stats.size(); ++i) {
            auto* const cell = at(row, {kColumns.at(i).cell});
            const auto* const stat = stats.at(i);
            show(cell, stat != nullptr);
            if (stat)
                markup(at(cell, {"Label"}),
                       cellText(QString::number(queues.memberScore(member, *stat)), color));
        }
    }
}

bool ClientHud::scoreBoardClick(const Button& button) {
    if (!shown(window(Window::ScoreBoard)))
        return false;
    auto& world = *run_->world();
    if (std::cmp_equal(button.index, std::to_underlying(ScoreAction::Presence))) {
        world.setBattlePresence(world.queues().away() ? WorldHost::BattlePresence::Present
                                                      : WorldHost::BattlePresence::Away);
        update();
        return true;
    }
    if (!button.objective || *button.objective >= kColumns.size())
        return false;
    auto& panel = scoreBoard_;
    panel.descending =
        panel.column == button.objective ? !panel.descending : *button.objective != 0;
    panel.column = button.objective;
    panel.offset = 0;
    updateScoreBoard();
    return true;
}

bool ClientHud::scoreBoardWheel(const Widget* picked, int direction) {
    const auto* const board = window(Window::ScoreBoard);
    if (!shown(board) || !under(picked, board))
        return false;
    auto& panel = scoreBoard_;
    if (direction > 0 &&
        panel.offset + panel.rows.size() < run_->world()->queues().progress().members.size())
        ++panel.offset;
    else if (direction < 0 && panel.offset > 0)
        --panel.offset;
    updateScoreBoard();
    flushVisibility();
    return true;
}
} // namespace aoui::emu
