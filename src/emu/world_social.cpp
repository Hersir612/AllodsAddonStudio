#include "emu/world_social.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace aoui::emu {

std::optional<std::size_t> SocialWorld::find(SocialList which, const QString& name) const {
    const std::vector<FixtureSocialEntry>& entries = list(which);
    const auto found = std::ranges::find(entries, name, &FixtureSocialEntry::name);
    return found == entries.end()
               ? std::nullopt
               : std::optional<std::size_t>(static_cast<std::size_t>(found - entries.begin()));
}

bool SocialWorld::add(SocialList which, FixtureSocialEntry entry) {
    if (entry.name.isEmpty() || find(which, entry.name))
        return false;
    pick(which).push_back(std::move(entry));
    ++revision_;
    return true;
}

bool SocialWorld::remove(SocialList which, std::size_t entry) {
    std::vector<FixtureSocialEntry>& entries = pick(which);
    if (entry >= entries.size())
        return false;
    // Removing DOES shift the entries after it, unlike the quest book: a list
    // an addon rebuilds from EVENT_* after every change has no id to keep
    // stable across one, and the client renumbers too.
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(entry));
    ++revision_;
    return true;
}


namespace {

// Somebody has to be a best friend for either of these to mean anything: the
// avatar teleports TO one and comes back FROM one.
[[nodiscard]] bool hasBestFriend(const std::vector<FixtureSocialEntry>& friends) {
    return std::ranges::any_of(friends,
                               [](const FixtureSocialEntry& one) { return one.bestFriend; });
}

} // namespace

bool SocialWorld::teleportToBestFriend() {
    if (away_ || !hasBestFriend(friends_))
        return false;
    away_ = true;
    ++revision_;
    return true;
}

bool SocialWorld::returnFromBestFriend() {
    if (!away_)
        return false;
    away_ = false;
    ++revision_;
    return true;
}

const SocialWorld::MountLoan* SocialWorld::loanOf(std::size_t mount) const {
    const auto found = std::ranges::find(loans_, mount, &MountLoan::mount);
    return found == loans_.end() ? nullptr : &*found;
}

bool SocialWorld::lend(std::size_t mount, const QString& borrower) {
    if (borrower.isEmpty() || loanOf(mount) != nullptr)
        return false; // a mount already out on loan cannot be lent again
    loans_.push_back(MountLoan{.mount = mount, .borrower = borrower, .lender = {}});
    return true;
}

bool SocialWorld::reclaim(std::size_t mount) {
    // "Забирает ездовое животное ГЛАВНОГО ИГРОКА у побратима" -- only one the
    // avatar lent out, never one it borrowed.
    const MountLoan* const loan = loanOf(mount);
    if (loan == nullptr || loan->borrower.isEmpty())
        return false;
    std::erase_if(loans_, [mount](const MountLoan& one) { return one.mount == mount; });
    return true;
}

bool SocialWorld::giveBack(std::size_t mount) {
    // ...and the mirror: only one the avatar borrowed.
    const MountLoan* const loan = loanOf(mount);
    if (loan == nullptr || loan->lender.isEmpty())
        return false;
    std::erase_if(loans_, [mount](const MountLoan& one) { return one.mount == mount; });
    return true;
}

} // namespace aoui::emu
