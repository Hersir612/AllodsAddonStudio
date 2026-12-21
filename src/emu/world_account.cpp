#include "emu/world_account.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <vector>

#include "emu/indexing.h"

namespace aoui::emu {

const FixtureQuestion* AccountWorld::question(std::size_t entry) const {
    return atOrNull(account_.questions, entry);
}

std::vector<std::size_t> AccountWorld::openQuestions() const {
    std::vector<std::size_t> open;
    for (const auto& [at, question] : std::views::enumerate(account_.questions))
        if (!question.answered)
            open.push_back(static_cast<std::size_t>(at));
    return open;
}

bool AccountWorld::closeQuestion(std::size_t entry) {
    FixtureQuestion* const question = atOrNull(account_.questions, entry);
    if (question == nullptr || question->answered)
        return false;
    question->answered = true;
    return true;
}

const FixtureLootWheel* AccountWorld::wheel(std::int64_t id) const {
    const auto found = std::ranges::find(account_.wheels, id, &FixtureLootWheel::id);
    return found == account_.wheels.end() ? nullptr : &*found;
}

bool AccountWorld::requestLotteryHistory() {
    FixtureLottery& lottery = account_.lottery;
    if (lottery.pendingHistory.empty())
        return false;
    // Newest first, which is the order the reader answers in.
    lottery.history.insert(lottery.history.begin(), lottery.pendingHistory.begin(),
                           lottery.pendingHistory.end());
    lottery.pendingHistory.clear();
    return true;
}

bool AccountWorld::receiveLoginPrizes(const QString& counter) {
    if (counter.isEmpty() || account_.loginLottery.received.contains(counter))
        return false;
    const bool offered = std::ranges::any_of(
        account_.loginLottery.prizes,
        [&counter](const FixtureLoginPrize& prize) { return prize.counter == counter; });
    if (!offered)
        return false;
    account_.loginLottery.received << counter;
    return true;
}

} // namespace aoui::emu
