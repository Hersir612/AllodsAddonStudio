#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/layer_textures.h"
#include "emu/reaction_bus.h"
#include "emu/sandbox_layout.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_battle.h"
#include "emu/world_queue.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;
using enum CheckpointState;

// Leave the two imported 148-pixel gauges intact, one on either side of the points.
constexpr float kPanelWidth = 620.0F;
constexpr float kGripHeight = 22.0F;
constexpr float kPointPitch = 102.0F;
constexpr float kRowHeight = 98.0F;
constexpr std::size_t kColumns = 3;
constexpr std::size_t kMaxRows = 6;
constexpr float kGaugeWidth = 100.0F;
constexpr int kCaptionPriority = 120;

[[nodiscard]] QString countdown(std::int64_t ms) {
    constexpr std::int64_t kSecond = 1000;
    constexpr int kMinute = 60;
    const auto seconds = ms / kSecond + (ms % kSecond > 0 ? 1 : 0);
    return QStringLiteral("%1:%2")
        .arg(seconds / kMinute)
        .arg(seconds % kMinute, 2, 10, QChar(u'0'));
}

[[nodiscard]] bool underAttack(const FixtureCheckpoint& point) {
    return point.enabled && (point.state == UnderAssault || point.state == AssaultFrozen);
}

[[nodiscard]] const QString& holdingTeam(const FixtureCheckpoint& point) {
    return underAttack(point) ? point.previousOwner : point.owner;
}

[[nodiscard]] QString pointTitle(const FixtureCheckpoint& point) {
    return point.name.isEmpty() ? point.sysName : point.name;
}

[[nodiscard]] QString teamColour(const std::array<QString, 2>& teams, const QString& mark) {
    if (!mark.isEmpty() && mark == teams.front())
        return QStringLiteral("0xff80dfff");
    if (!mark.isEmpty() && mark == teams.back())
        return QStringLiteral("0xffff8777");
    return QStringLiteral("0xffffdfa1");
}

[[nodiscard]] QString legend(const QString& name,
                             const QString& colour = QStringLiteral("0xffffdfa1")) {
    return QStringLiteral("<body alignx='center' aligny='middle' shadow='1' color='%1'>%2</body>")
        .arg(colour, name.toHtmlEscaped());
}

void captionLine(Widget& label, float top, float width, float height = 20.0F) {
    label.Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = width};
    label.Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = top, .Size = height};
    label.Priority = kCaptionPriority;
    label.TransparentInput = true;
}

[[nodiscard]] const FixtureCheckpoint* linkedPoint(const BattleWorld& battle,
                                                   const FixtureCheckpoint& point) {
    const auto index = battle.checkpointNamed(point.linked);
    const auto* linked = index ? battle.checkpoint(*index) : nullptr;
    return linked == &point ? nullptr : linked;
}
} // namespace

void ClientHud::setupBattleGrounds(Widget& form) {
    auto* const main = at(&form, {"MainPanel"});
    battleGrounds_ = {.root = main};
    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, false);
    auto* const list = at(main, {"BattlegroundPoints"});
    auto* const scores = at(main, {"Scores"});
    if (!main || !list || !scores || !run_->world()->queues().pvpBattle())
        return;

    const auto& battle = run_->world()->battles();
    auto points = battle.listedCheckpoints();
    if (points.size() > kColumns * kMaxRows)
        points.resize(kColumns * kMaxRows);
    const auto rows = std::max<std::size_t>(1, (points.size() + kColumns - 1) / kColumns);
    main->PickChildrenOnly = true;
    // Keep the left score clear of the target portrait on the default HUD.
    main->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Pos = 110.0F, .Size = kPanelWidth};
    main->Placement.Y = {.Align = WIDGET_ALIGN_LOW,
                         .Pos = 6.0F,
                         .Size = kGripHeight + static_cast<float>(rows) * kRowHeight};
    for (const auto* name : {"DominationPoints", "CapturePoints", "Marks"})
        show(at(main, {name}), false);

    if (auto* grip = at(main, {"DND"})) {
        grip->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 128.0F};
        grip->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = kGripHeight};
        grip->PickChildrenOnly = false;
        grip->TransparentInput = false;
        captionLine(*label(*grip, "Clock"), 0.0F, 128.0F, kGripHeight);
        action(grip, Control::BattleGrounds);
        show(grip, true);
    }

    scores->PickChildrenOnly = true;
    scores->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
    scores->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = kGripHeight, .Size = 72.0F};
    show(at(scores, {"Team"}), false);
    for (const auto* name : {"Blue", "Red"}) {
        auto* const bar = at(scores, {name});
        if (!bar)
            continue;
        bar->Placement.X.Pos = 0.0F;
        bar->Placement.Y.Pos = 0.0F;
        bar->PickChildrenOnly = false;
        bar->TransparentInput = false;
        action(bar, Control::WindowToggle, std::to_underlying(Window::ScoreBoard));
        auto* const progress = at(bar, {"Progress"});
        if (progress)
            progress->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = kGaugeWidth};
        if (auto* score = at(progress, {"Label"}))
            captionLine(*score, -2.0F, kGaugeWidth);
        captionLine(*label(*bar, "Name"), -21.0F, 148.0F);
        show(at(progress, {"Gauge", "Splash"}), false);
    }

    list->PickChildrenOnly = true;
    list->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = kPointPitch * kColumns};
    list->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = kGripHeight};
    for (const auto& [order, index] : std::views::enumerate(points)) {
        const auto* point = battle.checkpoint(index);
        if (!point)
            continue;
        // The split field of AltCheckpoint shows the two sides of a linked pair.
        const bool paired = linkedPoint(battle, *point) != nullptr;
        const auto* sample = at(&form, {paired ? "AltCheckpoint" : "CheckpointBG"});
        if (!sample)
            continue;
        auto* cell = copy(*list, *sample, std::format("Checkpoint{:02}", order + 1));
        if (!cell)
            continue;
        const auto slot = static_cast<std::size_t>(order);
        const auto row = slot / kColumns;
        const auto count = std::min(points.size() - row * kColumns, kColumns);
        const auto centre = static_cast<float>(count - 1) / 2.0F;
        const float x = (static_cast<float>(slot % kColumns) - centre) * kPointPitch;
        cell->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Pos = x, .Size = kPointPitch};
        cell->Placement.Y = {.Align = WIDGET_ALIGN_LOW,
                             .Pos = static_cast<float>(row) * kRowHeight,
                             .Size = kRowHeight};
        cell->PickChildrenOnly = false;
        cell->TransparentInput = false;
        auto* const frame = at(cell, {paired ? "Field" : "Frame"});
        if (frame) {
            frame->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = paired ? 64.0F : 72.0F};
            frame->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 4.0F, .Size = 64.0F};
        }
        for (const auto* name : {"ProgressTextRight", "ProgressTextLeft", "Icon"})
            show(at(cell, {name}), false);
        auto* const field = at(frame, {"Field"});
        show(at(field, {"Texture"}), false);
        show(at(field, {"Label"}), false);
        for (const auto* side : {"AttackBlue", "AttackRed"})
            if (auto* attack = at(field, {side})) {
                attack->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
                attack->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
                attack->fade = 0.35F;
            }
        auto* const icon = paired ? at(cell, {"Icon"}) : at(field, {"Icon"});
        const auto* image =
            resolveTexture_ && !point->icon.empty() ? resolveTexture_(point->icon) : nullptr;
        if (image && icon) {
            run_->binding().textures().set(*icon, image);
            icon->Priority = 12;
            if (paired)
                icon->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 24.0F, .Size = 24.0F};
        }
        show(icon, image != nullptr);
        model::WidgetTextView* const title = label(*cell, "Name");
        captionLine(*title, 72.0F, kPointPitch);
        auto* timer = at(field, {"Timer"});
        if (!timer)
            timer = label(*cell, "Timer");
        captionLine(*timer, field ? 15.0F : 25.0F, kPointPitch);
        action(cell, Control::BattleGrounds, static_cast<int>(battleGrounds_.points.size()), index);
        battleGrounds_.points.push_back(
            {.root = cell, .name = title, .timer = timer, .index = index});
        show(cell, true);
    }
    updateBattleGrounds();
}

void ClientHud::updateBattleGrounds() {
    auto* const main = battleGrounds_.root;
    if (!live(main))
        return;
    const auto& queues = run_->world()->queues();
    const auto* battle = queues.pvpBattle();
    if (!battle || queues.away() || queues.progress().completed) {
        show(main, false);
        return;
    }
    show(main, true);
    const auto elapsed = std::max<std::int64_t>(0, queues.progress().elapsedMs);
    const auto left = battle->durationMs > 0
                          ? battle->durationMs - std::min(elapsed, battle->durationMs)
                          : elapsed;
    markup(at(main, {"DND", "Clock"}), legend(QStringLiteral("•  %1  •").arg(countdown(left))));

    const auto marks = queues.teamMarks(run_->world()->battles().avatarMark());
    for (const auto& [side, mark] : std::views::enumerate(marks)) {
        auto* const bar = at(main, {"Scores", side == 0 ? "Blue" : "Red"});
        auto* const progress = at(bar, {"Progress"});
        auto* const gauge = at(progress, {"Gauge"});
        const int score = mark.isEmpty() ? 0 : queues.teamScore(mark);
        const auto limit = battle->winCounter;
        const auto amount = !mark.isEmpty() ? QString::number(score) : QStringLiteral("—");
        const auto text = limit > 0 && !mark.isEmpty()
                              ? QStringLiteral("%1 / %2").arg(amount).arg(limit)
                              : amount;
        markup(at(progress, {"Label"}), legend(text, QStringLiteral("0xffffffff")));
        markup(at(bar, {"Name"}), legend(clientTeamName(mark), teamColour(marks, mark)));
        const auto fraction = limit <= 0 ? 0.0F
                                         : static_cast<float>(std::clamp(score, 0, limit)) /
                                               static_cast<float>(limit);
        const auto width = kGaugeWidth * fraction;
        if (live(gauge) && gauge->Placement.X.Size != width) {
            gauge->Placement.X = {.Align = side == 0 ? WIDGET_ALIGN_LOW : WIDGET_ALIGN_HIGH,
                                  .Size = width};
            run_->binding().registry().touch();
        }
        show(gauge, width > 0.0F);
    }
    for (const auto& point : battleGrounds_.points)
        updateBattlePoint(point);
}

void ClientHud::updateBattlePoint(const BattlePoint& point) {
    const auto& battle = run_->world()->battles();
    const auto* info = battle.checkpoint(point.index);
    if (!info || !live(point.root))
        return;
    const auto marks = run_->world()->queues().teamMarks(battle.avatarMark());
    const auto* linked = linkedPoint(battle, *info);
    const auto* focus = linked && underAttack(*linked) && !underAttack(*info) ? linked : info;
    const bool attacking = underAttack(*focus);
    const auto& owner = holdingTeam(*info);
    const auto colour = teamColour(marks, owner);
    markup(point.name, legend(pointTitle(*info), colour));

    if (linked) {
        const auto& partner = holdingTeam(*linked);
        show(at(point.root, {"Field", "LeftBack", "Progress"}),
             !owner.isEmpty() && owner == marks.front());
        show(at(point.root, {"Field", "RightBack", "Progress"}),
             !partner.isEmpty() && partner == marks.back());
        show(at(point.root, {"IconFlare"}), attacking);
    } else {
        auto* const field = at(point.root, {"Frame", "Field"});
        show(at(field, {"Attacked"}), false);
        show(at(field, {"AttackBlue"}),
             attacking && !info->owner.isEmpty() && info->owner == marks.front());
        show(at(field, {"AttackRed"}),
             attacking && !info->owner.isEmpty() && info->owner == marks.back());
    }
    QString detail;
    if (!focus->enabled)
        detail = caption("Disabled");
    else if (attacking) {
        if (focus->capturedTimeMs)
            detail = countdown(std::max(0, *focus->capturedTimeMs));
        if (focus->state == AssaultFrozen)
            detail = caption("Frozen") + u' ' + detail;
        else
            detail = QStringLiteral("▶ %1").arg(detail);
    } else {
        detail = owner.isEmpty() ? caption("Neutral") : clientTeamName(owner);
    }
    markup(point.timer, legend(detail, attacking ? teamColour(marks, focus->owner) : colour));
}

TooltipRequest ClientHud::battleGroundsTooltip(const Button& button) const {
    const auto* point = atOrNull(battleGrounds_.points, button.index);
    if (!point || button.objective != point->index || !shown(point->root))
        return {};
    const auto& battle = run_->world()->battles();
    const auto* info = battle.checkpoint(point->index);
    if (!info)
        return {};
    QStringList details;
    const auto count = [](std::optional<int> value) {
        return value ? QString::number(std::max(0, *value)) : QStringLiteral("—");
    };
    details << caption("Attackers: %1").arg(count(info->attackersCount))
            << caption("Defenders: %1").arg(count(info->defendersCount));
    if (const auto* linked = linkedPoint(battle, *info)) {
        const auto& mark = holdingTeam(*linked);
        const auto owner = mark.isEmpty() ? caption("Neutral") : clientTeamName(mark);
        details << caption("Linked checkpoint: %1").arg(pointTitle(*linked)) +
                       QStringLiteral(" (%1)").arg(owner);
        if (underAttack(*linked)) {
            const auto time =
                linked->capturedTimeMs ? countdown(*linked->capturedTimeMs) : QStringLiteral("—");
            const auto state =
                linked->state == AssaultFrozen ? caption("Frozen") : caption("Under attack");
            details
                << QStringLiteral("%1 · %2 · %3").arg(state, clientTeamName(linked->owner), time);
        }
    }
    return {.active = true,
            .name = pointTitle(*info),
            .description = details.join(u'\n'),
            .rect = run_->layout().rectOf(*point->root)};
}

bool ClientHud::battleGroundsClick(const Button& button, float vx, float vy) {
    auto* const main = battleGrounds_.root;
    if (button.objective || !shown(main))
        return false;
    const auto rect = run_->layout().rectOf(*main);
    if (!rect)
        return false;
    frameDrag_ = FrameDrag{.widget = main, .offset = {.x = vx - rect->x, .y = vy - rect->y}};
    return true;
}
} // namespace aoui::emu
