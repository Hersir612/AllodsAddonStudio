#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <utility>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_progress.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using enum model::WidgetAlign;

struct Grid {
    int rows = 0;
    int columns = 0;
    float side = 0;
    float step = 0;
};
constexpr std::array kGrids{Grid{.rows = 10, .columns = 6, .side = 59.0F, .step = 54.0F},
                            Grid{.rows = 9, .columns = 9, .side = 36.0F, .step = 40.0F}};
constexpr float kCenterX = 230.0F;
constexpr float kCenterY = 350.0F;

[[nodiscard]] std::int64_t pages(int count, int capacity) {
    return count == 0 ? 1 : 1 + (count - 1) / capacity;
}

[[nodiscard]] std::optional<FixtureTalentCell> cellAt(const TalentWorld& world, int field, int row,
                                                      int column) {
    return field == 0 ? world.baseCell(row, column) : world.fieldCell(field - 1, row, column);
}

[[nodiscard]] bool availableToLearn(const WorldHost& world, const FixtureTalentCell& cell,
                                    int field) {
    const auto& tree = world.talents();
    return tree.viewedBuild() == world.activeBuildIndex() && cell.canUpdate() &&
           (field == 0 ? tree.unmarkedTalentPoints() : tree.unmarkedRubyPoints()) > 0;
}

[[nodiscard]] const FixtureTalentRank* nextOrCurrent(const FixtureTalentCell& cell) {
    const auto* rank = atOrNull(cell.ranks, cell.currentRank);
    return rank || cell.currentRank <= 0 ? rank : atOrNull(cell.ranks, cell.currentRank - 1);
}
// Keep illustrative art local to the installed HUD. A generated rank has no
// actual texture in Lua, especially when running without game resources.
[[nodiscard]] QString rankImage(const FixtureTalentRank* rank, std::uint64_t position) {
    if (!rank || !rank->imageRef.isEmpty())
        return rank ? rank->imageRef : QString{};
    static constexpr std::array kArtwork{
        "WarriorCleave",        "WarriorCharge",      "WarriorPowerAttack",
        "WarriorDefender",      "WarriorsForce",      "WarriorRend",
        "WarriorShieldBash",    "WarriorParry",       "WarriorDisarm",
        "WarriorBattleInsane",  "WarriorAttackCombo", "WarriorToughie",
        "WarriorFlurryOfBlows", "WarriorDamagePool",  "WarriorInnerRage",
        "WarriorWhirlwind",     "WarriorMincer",      "Fortitude",
        "WarriorDefenseCombo",  "TitanRage",          "Bodyguard",
        "WarriorShieldBlock",   "WarriorCruelty",     "MotivatedAggression"};
    const auto* icon = kArtwork.at(static_cast<std::size_t>(position % kArtwork.size()));
    return QStringLiteral("/Interface/Icons/Spells/Warrior/%1.(UITexture).xdb")
        .arg(QString::fromLatin1(icon));
}
} // namespace

void ClientHud::setupTalents() {
    talents_ = {};
    auto* main = window(Window::Talents);
    show(at(main, {"ClassChange"}), false);
    show(at(main, {"QuestionCorner"}), false);
    show(at(main, {"CommitButtonHolder", "GreenButtonBlink"}), false);
    auto* apply = at(main, {"CommitButtonHolder", "CommitButton"});
    auto* reset = at(main, {"ResetButton"});
    auto* activate = at(main, {"Activate"});
    action(apply, Control::TalentApply);
    action(reset, Control::TalentClear);
    action(activate, Control::TalentActivate);
    markup(apply, clientHeading(caption("Apply")));
    markup(reset, clientHeading(caption("Reset")));
    markup(activate, clientHeading(caption("Activate")));
    markup(at(main, {"ActivateTips"}), clientHeading(caption("Specialization locked")));
    markup(at(main, {"WindowHeader", "HeaderText"}), clientHeading(caption("Talents")));
    if (auto* points = at(main, {"TalentPoints"}))
        points->Placement.X.Size = 320.0F;
    if (auto* heading = at(main, {"FieldName"}))
        heading->Placement.X.Size = 320.0F;

    for (auto&& [i, tab] : std::views::enumerate(talents_.builds)) {
        tab = at(main, {"Tabs", std::format("Tab{:02}", i + 1)});
        action(tab, Control::TalentBuild, static_cast<int>(i));
        markup(tab, clientHeading(QString::number(i + 1)));
        show(tab, i < run_->world()->settings().buildsCount);
    }
    const auto& tree = run_->world()->talents();
    for (auto&& [i, field] : std::views::enumerate(talents_.fields)) {
        field = at(main, {std::format("ChooseField{:02}", i)});
        action(field, Control::TalentField, static_cast<int>(i));
        show(field, i <= tree.fields().fields);
        show(at(field, {"TalentsNotifier"}), false);
        const auto sample = cellAt(tree, static_cast<int>(i), 0, 0);
        const auto* rank = sample ? nextOrCurrent(*sample) : nullptr;
        const auto image = rankImage(rank, static_cast<std::uint64_t>(i));
        for (const auto* name : {"ActiveIcon", "InactiveIcon"}) {
            auto* icon = at(field, {name});
            if (!icon || !resolveTexture_ || image.isEmpty())
                continue;
            addTextureLayer(*icon);
            run_->binding().textures().set(*icon, resolveTexture_(image.toStdString()));
        }
    }

    // The client has 10x4 base templates. Supply the missing two columns with
    // copies, then reuse a fixed number of widgets whatever size Lua reports.
    for (std::size_t kind = 0; kind < kGrids.size(); ++kind) {
        const auto& grid = kGrids.at(kind);
        auto* area = at(main, {kind == 0 ? "BaseWindow" : "TalentWindow"});
        const auto* sample = at(area, {"BasePanel11"});
        auto& cells = talents_.grids.at(kind);
        for (int row = 1; row <= grid.rows; ++row) {
            for (int col = 1; col <= grid.columns; ++col) {
                const auto name =
                    std::format("{}{}{}", kind == 0 ? "BasePanel" : "FieldButton", row, col);
                auto* root = at(area, {name});
                if (!root && area && sample)
                    root = copy(*area, *sample, name);
                auto* button = kind == 0 ? at(root, {"CurrentTalent"}) : root;
                auto* count = at(button, {"Count"});
                if (button && !count)
                    count = label(*button, "Count");
                if (count) {
                    count->Priority = 500;
                    count->TransparentInput = true;
                    count->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .HighPos = 3.0F};
                    count->Placement.Y = {
                        .Align = WIDGET_ALIGN_HIGH, .HighPos = 3.0F, .Size = 18.0F};
                }
                if (auto* icon = at(button, {"Icon"}))
                    addTextureLayer(*icon);
                action(root, Control::TalentCell, static_cast<int>(cells.size()));
                cells.push_back({.root = root, .button = button, .count = count});
            }
        }
    }
    if (reset) {
        for (const int step : {-1, 1}) {
            auto* arrow = copy(*main, *reset, step < 0 ? "Previous" : "Next");
            if (!arrow)
                continue;
            arrow->Placement.X = {
                .Align = WIDGET_ALIGN_LOW, .Pos = step < 0 ? 42.0F : 372.0F, .Size = 52.0F};
            action(arrow, Control::TalentPage, step);
            markup(arrow, clientHeading(step < 0 ? QStringLiteral("‹") : QStringLiteral("›")));
        }
    }
}

void ClientHud::updateTalents() {
    auto* main = window(Window::Talents);
    if (!shown(main))
        return;
    auto& world = *run_->world();
    const auto& tree = world.talents();
    const auto field = talents_.field;
    const bool base = field == 0;
    const int viewed = tree.viewedBuild();
    const bool playing = viewed >= 0 && world.activeBuildIndex() == viewed;
    const bool unlocked = world.settings().canActivateBuild(viewed);
    selectTabs(talents_.builds, static_cast<std::size_t>(viewed));
    show(at(main, {"BaseWindow"}), base);
    show(at(main, {"TalentWindow"}), !base);
    show(at(main, {"Activate"}), !playing && unlocked);
    show(at(main, {"ActivateTips"}), !unlocked);
    show(at(main, {"CommitButtonHolder"}), playing);
    show(at(main, {"ResetButton"}), playing);
    for (const auto& [i, tab] : std::views::enumerate(talents_.fields)) {
        show(at(tab, {"ActiveIcon"}), i == field);
        show(at(tab, {"InactiveIcon"}), i != field);
    }
    const auto* name = atOrNull(world.settings().fieldTalentNames, field - 1);
    auto title = base   ? caption("Base talents")
                 : name ? name->first
                        : caption("Field %1").arg(field);
    const auto kind = base ? 0U : 1U;
    const auto& grid = kGrids.at(kind);
    const int rows = base ? tree.base().layers : tree.fields().rows;
    const int cols = base ? tree.base().lines : tree.fields().columns;
    const auto across = pages(cols, grid.columns);
    talents_.lastPage = across * pages(rows, grid.rows) - 1;
    const auto page = talents_.page;
    if (talents_.lastPage > 0)
        title += QStringLiteral("   %1 / %2").arg(page + 1).arg(talents_.lastPage + 1);
    show(at(main, {"Previous"}), page > 0);
    show(at(main, {"Next"}), page < talents_.lastPage);
    markup(at(main, {"FieldName"}), clientHeading(title));
    markup(at(main, {"TalentPoints"}), clientHeading(caption("Talents %1   Rubies %2")
                                                         .arg(tree.unmarkedTalentPoints())
                                                         .arg(tree.unmarkedRubyPoints())));

    // Every offset is the start of a page inside an int-sized dimension. Add
    // the local index only after checking against the actual remaining extent.
    const auto firstRow = static_cast<int>(page / across * grid.rows);
    const auto firstCol = static_cast<int>(page % across * grid.columns);
    const int height = std::min(grid.rows, rows - firstRow);
    const int width = std::min(grid.columns, cols - firstCol);
    const float step = base ? 64.0F : grid.step;
    for (auto&& [i, slot] : std::views::enumerate(talents_.grids.at(kind))) {
        if (!live(slot.root) || !live(slot.button))
            continue;
        const int row = static_cast<int>(i) / grid.columns;
        const int col = static_cast<int>(i) % grid.columns;
        if (row >= height || col >= width) {
            show(slot.root, false);
            continue;
        }
        slot.row = firstRow + row;
        slot.column = firstCol + col;
        const auto cell = cellAt(tree, field, slot.row, slot.column);
        show(slot.root, cell && !cell->empty);
        if (!cell || cell->empty)
            continue;
        const auto x = kCenterX + static_cast<float>(2 * col + 1 - width) * step / 2.0F;
        const auto y = kCenterY + static_cast<float>(2 * row + 1 - height) * grid.step / 2.0F;
        slot.root->Placement.X = {
            .Align = WIDGET_ALIGN_LOW, .Pos = x - grid.side / 2, .Size = grid.side};
        slot.root->Placement.Y = {
            .Align = WIDGET_ALIGN_LOW, .Pos = y - grid.side / 2, .Size = grid.side};
        const bool marked = base ? tree.storedBase(slot.row, slot.column)
                                 : tree.storedField(field - 1, slot.row, slot.column);
        const bool available = availableToLearn(world, *cell, field);
        show(at(slot.button, {"IconBackDone"}), cell->currentRank > 0);
        show(at(slot.button, {"IconBackReady"}), marked);
        show(at(slot.root, {"Recommended"}), marked);
        if (auto* icon = at(slot.button, {"Icon"}); live(icon)) {
            const auto* rank = nextOrCurrent(*cell);
            const auto position =
                static_cast<std::uint64_t>(slot.row) * static_cast<unsigned>(cols) +
                static_cast<unsigned>(slot.column) + static_cast<unsigned>(field);
            const auto image = rankImage(rank, position);
            if (slot.image != image) {
                slot.image = image;
                const auto* art = resolveTexture_ && !image.isEmpty()
                                      ? resolveTexture_(image.toStdString())
                                      : nullptr;
                run_->binding().textures().set(*icon, art);
                run_->binding().registry().touch();
            }
            icon->fade = available || marked || cell->currentRank > 0 ? 1.0F : 0.35F;
        }
        const auto color = marked      ? QStringLiteral("0xff9aff87")
                           : available ? QStringLiteral("0xffffdd99")
                                       : QStringLiteral("0xffb4b4b4");
        markup(slot.count,
               QStringLiteral("<body alignx='right' color='%1' outline='1' bold='1'>%2/%3</body>")
                   .arg(color)
                   .arg(cell->currentRank + (marked ? 1 : 0))
                   .arg(cell->ranks.size()));
    }
}

void ClientHud::talentClick(Button button) {
    auto& world = *run_->world();
    auto& tree = world.talents();
    const auto field = talents_.field;
    switch (button.control) {
    case Control::TalentBuild:
        tree.setViewedBuild(button.index);
        break;
    case Control::TalentActivate:
        world.setActiveBuild(tree.viewedBuild());
        break;
    case Control::TalentField:
        talents_.field = button.index;
        talents_.page = 0;
        break;
    case Control::TalentPage:
        talents_.page =
            std::clamp<std::int64_t>(talents_.page + button.index, 0, talents_.lastPage);
        break;
    case Control::TalentCell: {
        const auto* slot = atOrNull(talents_.grids.at(field == 0 ? 0U : 1U), button.index);
        if (!slot || tree.viewedBuild() != world.activeBuildIndex())
            return;
        const bool marked = field == 0 ? tree.storeBase(slot->row, slot->column)
                                       : tree.storeField(field - 1, slot->row, slot->column);
        if (!marked)
            return;
        break;
    }
    case Control::TalentApply:
        world.applyStoredTalents();
        break;
    case Control::TalentClear:
        tree.clearStored();
        break;
    default:
        return;
    }
    update();
}

TooltipRequest ClientHud::talentTooltip(Button button) const {
    const auto& world = *run_->world();
    if (button.control == Control::TalentField) {
        const auto* field = atOrNull(talents_.fields, button.index);
        if (!field || !live(*field))
            return {};
        const auto* name = atOrNull(world.settings().fieldTalentNames, button.index - 1);
        return {.active = true,
                .name = button.index == 0 ? caption("Base talents")
                        : name            ? name->first
                                          : caption("Field %1").arg(button.index),
                .rect = run_->layout().rectOf(**field)};
    }
    const auto field = talents_.field;
    const auto* slot = atOrNull(talents_.grids.at(field == 0 ? 0U : 1U), button.index);
    if (!slot || !live(slot->root))
        return {};
    const auto cell = cellAt(world.talents(), field, slot->row, slot->column);
    const auto* rank = cell ? nextOrCurrent(*cell) : nullptr;
    if (!rank)
        return {};
    const auto status = caption("Rank %1 / %2").arg(cell->currentRank).arg(cell->ranks.size());
    const auto requirement = cell->requiredSpentTP > world.talents().spentPoints()
                                 ? caption("Requires %1 talent points").arg(cell->requiredSpentTP)
                             : availableToLearn(world, *cell, field) ? caption("Available")
                                                                     : caption("Unavailable");
    return {.active = true,
            .name = rank->name,
            .description = QStringList{rank->description, status, requirement}.join(u'\n'),
            .rect = run_->layout().rectOf(*slot->root)};
}
} // namespace aoui::emu
