#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <QScopedValueRollback>
#include <QString>
#include <QStringList>

#include "base/narrow_number.h"
#include "emu/event_payload.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"

namespace aoui::emu {
namespace {
[[nodiscard]] bool hasProperties(const FixtureItem& item, const FixtureAlchemy& bench) {
    return !item.craft.components.isEmpty() &&
           std::ranges::all_of(item.craft.components, [&](const QString& name) {
               return !name.isEmpty() &&
                      std::ranges::contains(bench.components, name, &FixtureComponent::sysName);
           });
}
} // namespace

int WorldHost::alchemyColumns() const {
    const auto& bench = settings().alchemy;
    if (!bench.active || bench.drumsCount < 1 || bench.drumsCount > kAlchemyColumns ||
        std::cmp_greater(bench.drumsCount, bench.drums.size()))
        return 0;
    return bench.drumsCount;
}

std::optional<ItemId> WorldHost::alchemySlot(int drum) const {
    if (drum < 0 || drum >= alchemyColumns())
        return {};
    if (const auto it = alchemySlots_.find(drum); it != alchemySlots_.end())
        return it->second;
    // Only the old read-only fixtures name ingredients by kind. In the
    // workshop a new stack of that kind must never replace a missing stack.
    if (workshop())
        return {};
    const auto& name = settings().alchemy.drums.at(static_cast<std::size_t>(drum)).item;
    return name.isEmpty() ? std::nullopt : inventoryItem(name);
}

QStringList WorldHost::alchemyProperties(int drum) const {
    const auto id = alchemySlot(drum);
    const auto* item = id ? items_.find(*id) : nullptr;
    if (!item)
        return {};
    if (workshop())
        return item->craft.components;
    return settings().alchemy.drums.at(static_cast<std::size_t>(drum)).components;
}

QString WorldHost::alchemyProperty(int drum, int line) const {
    const auto names = alchemyProperties(drum);
    if (names.isEmpty() || line < -1 || line > 1)
        return {};
    const auto& slot = settings().alchemy.drums.at(static_cast<std::size_t>(drum));
    const auto offset = (std::int64_t{slot.position} + slot.correction + line) % names.size();
    return names.at(offset < 0 ? offset + names.size() : offset);
}

bool WorldHost::alchemyBusy() const {
    if (!alchemyActive())
        return false;
    if (settings().alchemy.reactionInited || settings().alchemy.finished)
        return true;
    for (int i = 0; i < alchemyColumns(); ++i)
        if (alchemySlot(i))
            return true;
    return false;
}

bool WorldHost::alchemyReady() const {
    std::map<ItemId, int> costs;
    const int columns = alchemyColumns();
    for (int i = 0; i < columns; ++i) {
        const auto id = alchemySlot(i);
        if (!id || !availableForCraft(items_, *id, ++costs[*id]))
            return false;
    }
    return columns > 0;
}

bool WorldHost::alchemyLineAvailable(int line) const {
    return line >= -1 && line <= 1 && alchemyActive() &&
           settings().alchemy.availableLines.contains(QString::number(line));
}

const FixtureAlchemyRecipe* WorldHost::alchemyRecipe(const QString& name) const {
    const auto& recipes = settings().alchemy.recipeDetails;
    const auto found = std::ranges::find(recipes, name, &FixtureAlchemyRecipe::sysName);
    return found == recipes.end() ? nullptr : &*found;
}

std::optional<FixtureAlchemyMatch> WorldHost::alchemyMatch(int line) const {
    const auto& bench = settings().alchemy;
    if (!alchemyLineAvailable(line))
        return {};
    if (bench.recipeDetails.empty()) {
        for (const auto& match : bench.matches)
            if (match.line == line && !match.recipe.isEmpty())
                return match;
        return {};
    }
    if (!bench.reactionInited || !alchemyReady())
        return {};
    QStringList row;
    for (int i = 0; i < alchemyColumns(); ++i)
        row.push_back(alchemyProperty(i, line));
    std::optional<FixtureAlchemyMatch> match;
    for (const auto& recipe : bench.recipeDetails) {
        if (row == recipe.components)
            return FixtureAlchemyMatch{.line = line, .recipe = recipe.sysName, .perfect = true};
        if (!match && std::ranges::is_permutation(row, recipe.components))
            match = FixtureAlchemyMatch{.line = line, .recipe = recipe.sysName};
    }
    return match;
}

int WorldHost::alchemyTurnsLeft() const {
    auto left = std::max(0, settings().alchemy.correctionCount);
    for (const auto count : alchemyTurns_)
        left = std::max(0, left - count);
    return left;
}

int WorldHost::alchemyQuantity(const FixtureAlchemyMatch& match) const {
    const auto& bench = settings().alchemy;
    const auto* recipe = alchemyRecipe(match.recipe);
    if (!recipe || recipe->components.size() != alchemyColumns() || bench.defaultResultCount < 0 ||
        bench.perComponentBonus < 0 || bench.perfectBonus < 0 || !(bench.unusedRollsBonus >= 0.0))
        return 0;
    // The card lists the bonuses but not their rounding. Award whole items only,
    // with the fractional bonus rounded down once across all unused turns.
    auto count = std::int64_t{bench.defaultResultCount} +
                 std::int64_t{bench.perComponentBonus} * alchemyColumns();
    if (match.perfect) {
        const auto unused = std::floor(bench.unusedRollsBonus * alchemyTurnsLeft());
        if (!std::isfinite(unused) || unused > std::numeric_limits<int>::max())
            return 0;
        count += std::int64_t{bench.perfectBonus} + base::saturateToInteger<int>(unused);
    }
    return std::in_range<int>(count) ? static_cast<int>(count) : 0;
}

// Deliver the same state to all addons before honoring a cancellation requested
// by one of the handlers. A handler cannot re-enter a placement or a payout.
void WorldHost::notifyAlchemy(const char* name, const EventPayload& payload) {
    {
        const QScopedValueRollback notifying(notifyingAlchemy_, true);
        fireEvent(name, payload);
    }
    if (std::exchange(pendingAlchemyCancel_, false))
        cancelAlchemy();
}

void WorldHost::openAlchemy() {
    auto& bench = roster_.settings().alchemy;
    if (notifyingAlchemy_ || bench.active || bench.skill.isEmpty() || !workshop() ||
        craft_.diceActive() || !inventoryItem(settings().alchemyTool))
        return;
    bench.active = true;
    if (alchemyColumns() == 0) {
        bench.active = false;
        return;
    }
    setWorkshopSkill(bench.skill);
    notifyAlchemy("EVENT_ALCHEMY_STARTED");
}

void WorldHost::finishAlchemy() {
    auto& bench = roster_.settings().alchemy;
    bench.active = false;
    bench.reactionInited = false;
    bench.finished = false;
    alchemyLine_.reset();
    alchemyTurns_.fill(0);
    alchemySlots_.clear();
    for (auto& drum : bench.drums) {
        drum.item.clear();
        drum.correction = 0;
    }
    if (workshopSkill() == bench.skill)
        setWorkshopSkill({});
}

void WorldHost::cancelAlchemy() {
    if (!alchemyActive())
        return;
    if (notifyingAlchemy_) {
        pendingAlchemyCancel_ = true;
        return;
    }
    finishAlchemy();
    notifyAlchemy("EVENT_ALCHEMY_CANCELED", EventPayload{}.set("isSuccess", false));
}

bool WorldHost::putAlchemyItem(int drum, std::optional<ItemId> item) {
    const auto& bench = settings().alchemy;
    if (notifyingAlchemy_ || drum < 0 || drum >= alchemyColumns() ||
        (workshop() && (bench.reactionInited || bench.finished)))
        return false;
    if (item) {
        const auto* reagent = items_.find(*item);
        if (!reagent)
            return false;
        if (workshop() && !hasProperties(*reagent, bench)) {
            notifyAlchemy("EVENT_ALCHEMY_NOT_ALCHEMY_ITEM");
            return false;
        }
        int needed = 1;
        for (int i = 0; i < alchemyColumns(); ++i)
            if (i != drum && alchemySlot(i) == item)
                ++needed;
        if (!availableForCraft(items_, *item, needed)) {
            notifyAlchemy("EVENT_ALCHEMY_NOT_AVAILABLE_RESOURCES",
                          EventPayload{}
                              .set("itemId", ItemObjectRef{.item = *item})
                              .set("slot", std::int64_t{drum}));
            return false;
        }
    }
    alchemySlots_.insert_or_assign(drum, item);
    notifyAlchemy("EVENT_ALCHEMY_ITEM_PLACED",
                  EventPayload{}.set("slot", std::int64_t{drum}).set("placed", item.has_value()));
    return true;
}

bool WorldHost::fillAlchemyRecipe(const FixtureAlchemyRecipe& recipe) {
    if (!workshop() || !alchemyActive() || settings().alchemy.reactionInited ||
        recipe.components.size() != alchemyColumns())
        return false;
    // Prefer a different reagent for each drum, then use a second unit from
    // the same stack. Existing manual choices always win.
    std::map<ItemId, int> costs;
    for (int i = 0; i < alchemyColumns(); ++i)
        if (const auto id = alchemySlot(i))
            ++costs[*id];
    // Keep at most one candidate stack per possible drum for each property.
    // Even if all other drums used distinct stacks, one of these would be free.
    // This bounds backtracking independently of an untrusted inventory size.
    std::map<int, std::vector<ItemId>> candidates;
    for (int i = 0; i < alchemyColumns(); ++i) {
        if (alchemySlot(i))
            continue;
        auto& choices = candidates[i];
        for (const auto& [slot, id] : items_.contentsOf(ItemContainer::Inventory)) {
            const auto* item = items_.find(id);
            if (!item || !item->craft.components.contains(recipe.components.at(i)) ||
                !hasProperties(*item, settings().alchemy) ||
                !availableForCraft(items_, id, costs[id] + 1))
                continue;
            choices.push_back(id);
            if (choices.size() == kAlchemyColumns)
                break;
        }
        if (choices.empty())
            return false;
    }
    std::map<int, ItemId> fill;
    const auto assign = [&](this const auto& self, int drum) -> bool {
        if (drum == alchemyColumns())
            return true;
        const auto row = candidates.find(drum);
        if (row == candidates.end())
            return self(drum + 1);
        for (const bool reuse : {false, true}) {
            for (const auto id : row->second) {
                auto& used = costs[id];
                if ((used != 0) != reuse || !availableForCraft(items_, id, used + 1))
                    continue;
                ++used;
                if (self(drum + 1)) {
                    fill.emplace(drum, id);
                    return true;
                }
                --used;
            }
        }
        return false;
    };
    if (!assign(0))
        return false;
    for (const auto& [slot, id] : fill)
        if (!putAlchemyItem(slot, id))
            return false;
    return alchemyReady();
}

void WorldHost::reactAlchemy() {
    auto& bench = roster_.settings().alchemy;
    if (notifyingAlchemy_ || !workshop() || !bench.active || bench.reactionInited ||
        bench.finished || !inventoryItem(settings().alchemyTool))
        return;
    if (!alchemyReady()) {
        notifyAlchemy("EVENT_ALCHEMY_NOT_ENOUGH_COMPONENTS");
        return;
    }
    bench.reactionInited = true;
    notifyAlchemy("EVENT_ALCHEMY_REACTION_FINISHED");
}

bool WorldHost::canTurnAlchemy(int drum) const {
    const auto& bench = settings().alchemy;
    if (!workshop() || drum < 0 || drum >= alchemyColumns() || !bench.reactionInited ||
        bench.finished || alchemyTurnsLeft() <= 0)
        return false;
    const auto index = static_cast<std::size_t>(drum);
    const auto max = bench.drums.at(index).maxCorrectionsPerColumn;
    return max == -1 || alchemyTurns_.at(index) < max;
}

void WorldHost::turnAlchemy(int drum, int direction) {
    if (notifyingAlchemy_ || !canTurnAlchemy(drum) || (direction != 1 && direction != -1))
        return;
    const auto index = static_cast<std::size_t>(drum);
    auto& correction = roster_.settings().alchemy.drums.at(index).correction;
    const auto adjusted = std::int64_t{correction} + direction;
    if (!std::in_range<int>(adjusted))
        return;
    correction = static_cast<int>(adjusted);
    ++alchemyTurns_.at(index);
}

void WorldHost::chooseAlchemyLine(int line) {
    if (notifyingAlchemy_ || !workshop() || settings().alchemy.finished)
        return;
    const auto match = alchemyMatch(line);
    if (match && alchemyQuantity(*match) > 0) {
        alchemyLine_ = line;
        roster_.settings().alchemy.finished = true;
    }
}

bool WorldHost::takeAlchemyResult() {
    if (notifyingAlchemy_ || !alchemyLine_ || !inventoryItem(settings().alchemyTool))
        return false;
    const auto match = alchemyMatch(*alchemyLine_);
    const auto* recipe = match ? alchemyRecipe(match->recipe) : nullptr;
    const auto product = recipe ? craftSample(recipe->result) : std::nullopt;
    if (!product || !match)
        return false;
    std::map<ItemId, int> costs;
    for (int i = 0; i < alchemyColumns(); ++i) {
        const auto id = alchemySlot(i);
        if (!id)
            return false;
        ++costs[*id];
    }
    if (!completeCraft(costs, *product, alchemyQuantity(*match)))
        return false;
    finishAlchemy();
    const QScopedValueRollback notifying(notifyingAlchemy_, true);
    announceItems("EVENT_INVENTORY_CHANGED");
    fireEvent("EVENT_ALCHEMY_CANCELED", EventPayload{}.set("isSuccess", true));
    return true;
}

} // namespace aoui::emu
