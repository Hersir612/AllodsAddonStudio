#include "emu/world_quests.h"

#include <optional>
#include <cstddef>
#include <ranges>

#include "emu/indexing.h"

namespace aoui::emu {

bool QuestWorld::track(std::optional<std::size_t> which) {
    if (which == current_)
        return false;
    if (which) {
        const auto* quest = at(*which);
        if (quest == nullptr || quest->offered || quest->completed)
            return false;
    }
    current_ = which;
    return true;
}

bool QuestWorld::discard(std::size_t which) {
    FixtureQuest* const quest = at(which);
    if (quest == nullptr || !quest->canCancel || quest->offered || quest->completed)
        return false;
    // Keep the resource and its stable index. In the fixture an abandoned
    // quest can be picked up again, but is no longer in the active journal.
    quest->offered = true;
    quest->returnable = false;
    quest->state = QuestState::Failed;
    // Nothing tracks a quest it just gave up on.
    if (current_ == which)
        current_.reset();
    return true;
}

std::optional<std::size_t> QuestWorld::named(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, quest] : std::views::enumerate(quests_))
        if (quest.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

bool QuestWorld::accept(std::size_t which) {
    FixtureQuest* const quest = at(which);
    if (quest == nullptr || !quest->offered || quest->completed)
        return false;
    // "текущее количество заданий / максимальное" -- a full book takes nothing.
    int held = 0;
    for (const FixtureQuest& one : quests_)
        if (!one.offered && !one.completed)
            ++held;
    if (held >= kQuestLimit)
        return false;
    quest->offered = false;
    quest->state = QuestState::InProgress;
    return true;
}

bool QuestWorld::returnQuest(std::size_t which) {
    FixtureQuest* const quest = at(which);
    if (quest == nullptr || !quest->returnable)
        return false;
    quest->returnable = false;
    quest->completed = true;
    quest->state = QuestState::Completed;
    if (current_ == which)
        current_.reset();
    return true;
}

bool QuestWorld::answerShare(std::size_t share, bool accepted) {
    FixtureQuestShare* const invitation = atOrNull(shares_, share);
    if (invitation == nullptr || invitation->answered)
        return false;
    if (accepted) {
        // A shared quest occupies a journal slot just like an NPC offer.
        const auto which = named(invitation->quest);
        if (!which || !accept(*which))
            return false;
    }
    invitation->answered = true;
    return true;
}

} // namespace aoui::emu
