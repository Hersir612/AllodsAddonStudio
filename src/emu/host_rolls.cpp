#include <algorithm>
#include <cstddef>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "emu/event_payload.h"
#include "emu/host_world.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"

namespace aoui::emu {
namespace {

using Roll = ItemWorld::LootRoll;
using Notice = Roll::Notice;
constexpr int kDieSides = 100;

[[nodiscard]] bool eligible(const WorldRoster& roster, SlotId id) {
    const auto* member = roster.find(id);
    return member != nullptr && member->unit.player &&
           (id == roster.avatarId() ||
            member->role == (roster.raidGroupCount() ? Role::Raid : Role::Group));
}

[[nodiscard]] SubjectRef rollId(std::size_t roll) {
    return {.subject = LootRollRef{.roll = roll}};
}

[[nodiscard]] bool activeMasterRoll(const Roll* roll) {
    return roll != nullptr && !roll->resolved && !roll->greedNeed && roll->remainingMs > 0;
}

} // namespace

bool WorldHost::isLootMaster() const {
    const auto self = roster_.avatarId();
    if (!roster_.raidGroupCount())
        return !roster_.withRole(Role::Group).empty() && leaderOf(Party::Group) == self;
    for (const auto* member : roster_.live())
        if (hasRaidRight(member->id, RaidRight::LootMaster))
            return member->id == self;
    return leaderOf(Party::Raid) == self;
}

std::vector<SlotId> WorldHost::lootCandidates(const Roll& roll) const {
    std::vector<SlotId> units;
    for (const auto& voter : roll.looters)
        if (eligible(roster_, voter.unit))
            units.push_back(voter.unit);
    return units;
}

bool WorldHost::canChooseLoot(const Roll& roll) const {
    if (roll.resolved || !roll.greedNeed || roll.remainingMs <= 0)
        return false;
    const auto voter = std::ranges::find(roll.looters, roster_.avatarId(), &Roll::Looter::unit);
    return voter != roll.looters.end() && voter->choice.isEmpty() && eligible(roster_, voter->unit);
}

void WorldHost::selectGreedNeed(std::size_t roll, int choice) {
    announceDistribution(roll);
    auto* entry = items_.rollAt(roll);
    if (!entry || !canChooseLoot(*entry) || choice < 0 ||
        std::cmp_greater_equal(choice, greedNeedChoiceNames().size()))
        return;
    const auto voter = std::ranges::find(entry->looters, roster_.avatarId(), &Roll::Looter::unit);
    // Commit before dispatch. A handler can submit the same button again.
    voter->choice = greedNeedChoiceNames().at(choice);
    announceGreedNeedSelected(roll, static_cast<std::size_t>(voter - entry->looters.begin()));
    resolveDistribution(roll);
}

void WorldHost::selectLootWinner(std::size_t roll, SlotId winner) {
    announceDistribution(roll);
    const auto* entry = items_.rollAt(roll);
    if (activeMasterRoll(entry) && isLootMaster() && eligible(roster_, winner) &&
        std::ranges::contains(entry->looters, winner, &Roll::Looter::unit))
        resolveDistribution(roll, winner);
}

void WorldHost::switchToGreedNeed(std::size_t roll) {
    announceDistribution(roll);
    auto* entry = items_.rollAt(roll);
    if (!activeMasterRoll(entry) || !isLootMaster() || lootCandidates(*entry).empty())
        return;
    entry->greedNeed = true;
    announceDistribution(roll);
    resolveDistribution(roll);
}

// Only the opening notices give Lua a roll id. A new master also needs that
// notice when responsibility changes partway through the countdown.
void WorldHost::announceDistribution(std::size_t roll) {
    auto* entry = items_.rollAt(roll);
    if (!entry || entry->resolved)
        return;
    const auto notice =
        entry->greedNeed ? Notice::GreedNeed : (isLootMaster() ? Notice::Master : Notice::Observer);
    if (std::exchange(entry->notice, notice) == notice)
        return;
    if (notice == Notice::GreedNeed) {
        announceLootForGreedNeed(roll);
    } else if (notice == Notice::Master) {
        fireEvent("EVENT_LOOT_TO_DISTRIBUTE",
                  EventPayload{}
                      .set("rollId", rollId(roll))
                      .set("itemId", ItemObjectRef{.item = entry->item})
                      .set("looters", UniqueList{.units = lootCandidates(*entry)}));
    } else {
        fireEvent("EVENT_LOOT_DISTRIBUTION_STARTED",
                  EventPayload{}.set("itemObject", ValuedItem{.item = entry->item}));
    }
}

void WorldHost::resolveDistribution(std::size_t roll, std::optional<SlotId> pick) {
    auto* entry = items_.rollAt(roll);
    if (!entry || entry->resolved)
        return;
    RollResults results;
    std::vector<std::size_t> timedOut;
    if (entry->greedNeed) {
        const auto& names = greedNeedChoiceNames();
        const auto& pass = names.at(std::to_underlying(LootChoice::Pass));
        const auto& need = names.at(std::to_underlying(LootChoice::Need));
        const auto& greed = names.at(std::to_underlying(LootChoice::Greed));
        bool needs = false;
        bool participating = false;
        for (auto&& [i, voter] : std::views::enumerate(entry->looters)) {
            if (!eligible(roster_, voter.unit))
                continue;
            participating = true;
            if (voter.choice.isEmpty()) {
                if (entry->remainingMs > 0)
                    return;
                voter.choice = pass;
                timedOut.push_back(static_cast<std::size_t>(i));
            }
            needs = needs || voter.choice == need;
        }

        // A roll without a valid participant can only end by timeout.
        if (!participating && entry->remainingMs > 0)
            return;
        int best = 0;
        for (auto& voter : entry->looters) {
            if (voter.choice != (needs ? need : greed) || !eligible(roster_, voter.unit))
                continue;
            voter.roll = randomBetween(1, kDieSides);
            results.entries.push_back({.unit = voter.unit, .name = voter.name, .roll = voter.roll});
            if (voter.roll > best) { // Ties belong to the first in fixture order.
                best = voter.roll;
                pick = voter.unit;
            }
        }
    } else if (!pick && entry->remainingMs > 0) {
        return;
    }

    // Freeze the result before Lua can re-enter. Pending inventory delivery
    // must never roll again or repeat distribution events.
    entry->resolved = true;
    entry->remainingMs = 0;
    if (pick)
        entry->winner = roster_.find(*pick)->unit.name;
    if (entry->greedNeed) {
        for (const auto voter : timedOut)
            announceGreedNeedSelected(roll, voter);
        fireEvent("EVENT_GREED_NEED_ROLLS",
                  EventPayload{}.set("rollId", rollId(roll)).set("results", std::move(results)));
    }
    if (pick)
        entry->pendingDelivery = !awardLoot(entry->item, *pick) && *pick == roster_.avatarId();
    else if (entry->greedNeed)
        freeLoot(entry->item);
    fireEvent("EVENT_DISTRIBUTION_FINISHED", EventPayload{}.set("rollId", rollId(roll)));
}

void WorldHost::advanceRolls() {
    for (std::size_t i = 0; i < items_.rolls().size(); ++i) {
        auto* entry = items_.rollAt(i);
        if (std::exchange(entry->pendingDelivery, false))
            entry->pendingDelivery = !awardLoot(entry->item, roster_.avatarId());
        if (entry->resolved)
            continue;
        announceDistribution(i);
        resolveDistribution(i);
    }
}

} // namespace aoui::emu
