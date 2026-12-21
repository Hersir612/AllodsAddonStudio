#include "emu/world_progress.h"

#include <algorithm>
#include <optional>
#include <tuple>
#include <utility>

#include "base/narrow_number.h"
#include "emu/world_fixture.h"

namespace aoui::emu {
namespace {

// The cell a fixture did not write down. It is a real cell -- inside a declared
// grid the client always has one -- with one rank named after where it sits, so
// that an addon putting a talent's name on a tab has something to put there.
[[nodiscard]] FixtureTalentCell generatedCell(const QString& label) {
    FixtureTalentCell cell;
    cell.ranks.push_back(FixtureTalentRank{
        .name = label, .description = QStringLiteral("%1 — описание из фикстуры").arg(label)});
    return cell;
}

} // namespace

void TalentWorld::load(const WorldFixture& fixture) {
    talents_ = fixture.talents;
    talents_.base.layers = std::max(0, talents_.base.layers);
    talents_.base.lines = std::max(0, talents_.base.lines);
    talents_.fields.fields = std::max(0, talents_.fields.fields);
    talents_.fields.rows = std::max(0, talents_.fields.rows);
    talents_.fields.columns = std::max(0, talents_.fields.columns);
    buildCount_ = std::max(0, fixture.buildsCount);
    viewedBuild_ = -1;
    setViewedBuild(fixture.viewedBuild);
    talentBudget_ = std::max(0, fixture.viewedFreeTalentPoints);
    rubyBudget_ = std::max(0, fixture.viewedFreeRubyPoints);
    builds_.clear();
    clearStored();
}

const TalentWorld::BuildProgress& TalentWorld::progress() const {
    static const BuildProgress kUnchanged;
    const auto it = builds_.find(viewedBuild_);
    return it == builds_.end() ? kUnchanged : it->second;
}

int TalentWorld::spentPoints() const {
    return base::addSaturating(talents_.spentPoints, progress().usedTalents);
}

std::optional<FixtureTalentCell> TalentWorld::baseCell(int layer, int line) const {
    if (viewedBuild_ < 0 || layer < 0 || line < 0 || layer >= talents_.base.layers ||
        line >= talents_.base.lines)
        return std::nullopt;
    const auto at = std::pair{layer, line};
    const auto it = talents_.base.cells.find(at);
    auto cell = it != talents_.base.cells.end()
                    ? it->second
                    : generatedCell(QStringLiteral("Талант %1:%2").arg(layer).arg(line));
    const auto& ranks = progress().baseRanks;
    if (const auto bought = ranks.find(at); bought != ranks.end())
        cell.currentRank = bought->second;
    cell.locked |= freeTalentPoints() == 0 || spentPoints() < cell.requiredSpentTP;
    return cell;
}

std::optional<FixtureTalentCell> TalentWorld::fieldCell(int field, int row, int column) const {
    if (viewedBuild_ < 0 || field < 0 || row < 0 || column < 0 || field >= talents_.fields.fields ||
        row >= talents_.fields.rows || column >= talents_.fields.columns)
        return std::nullopt;
    const auto at = std::tuple{field, row, column};
    const auto it = talents_.fields.cells.find(at);
    auto cell =
        it != talents_.fields.cells.end()
            ? it->second
            : generatedCell(QStringLiteral("Умение %1:%2:%3").arg(field).arg(row).arg(column));
    const auto& ranks = progress().fieldRanks;
    if (const auto bought = ranks.find(at); bought != ranks.end())
        cell.currentRank = bought->second;
    cell.locked |= freeRubyPoints() == 0 || spentPoints() < cell.requiredSpentTP;
    return cell;
}

bool TalentWorld::storeBase(int layer, int line) {
    const auto cell = baseCell(layer, line);
    if (!cell || !cell->canUpdate() ||
        std::cmp_greater_equal(storedBase_.size(), freeTalentPoints()))
        return false;
    storedBase_.insert(std::pair{layer, line});
    return true;
}

bool TalentWorld::storeField(int field, int row, int column) {
    const auto cell = fieldCell(field, row, column);
    if (!cell || !cell->canUpdate() ||
        std::cmp_greater_equal(storedField_.size(), freeRubyPoints()))
        return false;
    storedField_.insert(std::tuple{field, row, column});
    return true;
}

void TalentWorld::clearStored() {
    storedBase_.clear();
    storedField_.clear();
}

bool TalentWorld::applyStored() {
    if (storedCount() == 0)
        return false;
    auto& build = builds_[viewedBuild_];
    bool changed = false;
    for (const auto& [layer, line] : storedBase_) {
        const auto cell = baseCell(layer, line);
        if (cell && cell->canUpdate()) {
            build.baseRanks.insert_or_assign(std::pair{layer, line}, cell->currentRank + 1);
            ++build.usedTalents;
            changed = true;
        }
    }
    for (const auto& [field, row, column] : storedField_) {
        const auto cell = fieldCell(field, row, column);
        if (cell && cell->canUpdate()) {
            build.fieldRanks.insert_or_assign(std::tuple{field, row, column},
                                              cell->currentRank + 1);
            ++build.usedRubies;
            changed = true;
        }
    }
    clearStored();
    return changed;
}

void TalentWorld::setViewedBuild(int index) {
    if (index < 0 || index >= buildCount_ || index == viewedBuild_)
        return;
    clearStored();
    viewedBuild_ = index;
}

} // namespace aoui::emu
