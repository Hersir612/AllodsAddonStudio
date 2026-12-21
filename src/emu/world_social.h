#pragma once

// The friend and ignore lists.
//
// An entry is NOT the player it names, and the docs shout it: "идентификатор
// друга игрока из списка друзей (это не обычный идентификатор игрока)". Your
// list keeps its entry whether or not the character is online, which is why the
// two are different things to key a table by -- the same distinction the guild
// makes between a member id and a player id.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <QString>

namespace aoui::emu {

// Which of the two lists an entry belongs to. They are the same shape and must
// not share an identity: entry 0 of one is not entry 0 of the other.
enum class SocialList : std::uint8_t { Friends, Ignored };

struct FixtureSocialEntry {
    QString name{};
    QString altName{};    // the character's remort name
    QString description{}; // the player's own note about them
    QString zoneName{};
    QString onlineStatus = QStringLiteral("ENUM_AvatarOnlineStatus_Offline");
    int level = 1;
    std::int64_t lastOnlineTimeMs = 0; // 0 while they are in the game
    bool bestFriend = false;
    bool logged = false;
    bool alt = false;
    bool spouse = false;
};

class SocialWorld {
public:
    SocialWorld(std::vector<FixtureSocialEntry> friends,
                std::vector<FixtureSocialEntry> ignored)
        : friends_(std::move(friends)), ignored_(std::move(ignored)) {}

    [[nodiscard]] const std::vector<FixtureSocialEntry>& list(SocialList which) const {
        return which == SocialList::Friends ? friends_ : ignored_;
    }

    [[nodiscard]] std::optional<std::size_t> find(SocialList which, const QString& name) const;

    // Adding is refused for somebody already on the list -- the client does not
    // hold two entries for one person, and an addon that adds twice would
    // otherwise see the list grow.
    [[nodiscard]] bool add(SocialList which, FixtureSocialEntry entry);
    [[nodiscard]] std::uint64_t revision() const { return revision_; }
    [[nodiscard]] bool remove(SocialList which, std::size_t entry);

    // ---- what a best friend lets the avatar do ----
    //
    // "Нельзя вызывать, если возвращение пока не доступно" -- so having gone
    // somewhere IS the permission to come back, and the two are ONE fact rather
    // than a flag beside a flag.
    [[nodiscard]] bool awayAtBestFriend() const { return away_; }
    // Refused when there is nobody to go to, and when the avatar is already
    // there: the client sends nothing either time.
    [[nodiscard]] bool teleportToBestFriend();
    [[nodiscard]] bool returnFromBestFriend();

    // Which mounts are out on loan, and to whom.
    //
    // Kept here rather than on the mount, because it is a fact about a
    // FRIENDSHIP: the same stable holds a mount that is lent and one that was
    // borrowed, and the difference is only which side of the loan the avatar is
    // on. `lender` empty means the mount is the avatar's own, out with a
    // friend; otherwise it is the friend's, sitting in the avatar's stable.
    struct MountLoan {
        std::size_t mount = 0;
        QString borrower; // the best friend riding the avatar's mount
        QString lender;   // the best friend whose mount the avatar is riding
    };
    // The loans a fixture starts the run with. Handed over after both worlds
    // exist, because a loan names a mount AND a friend.
    void loadLoans(std::vector<MountLoan> loans) { loans_ = std::move(loans); }
    [[nodiscard]] const std::vector<MountLoan>& loans() const { return loans_; }
    [[nodiscard]] const MountLoan* loanOf(std::size_t mount) const;
    // Lends one out, takes one back, gives a borrowed one back. Each refuses
    // exactly what the client refuses; see host_social.cpp.
    [[nodiscard]] bool lend(std::size_t mount, const QString& borrower);
    [[nodiscard]] bool reclaim(std::size_t mount);
    [[nodiscard]] bool giveBack(std::size_t mount);

private:
    [[nodiscard]] std::vector<FixtureSocialEntry>& pick(SocialList which) {
        return which == SocialList::Friends ? friends_ : ignored_;
    }

    std::vector<FixtureSocialEntry> friends_;
    std::vector<FixtureSocialEntry> ignored_;
    std::vector<MountLoan> loans_;
    std::uint64_t revision_ = 0;
    bool away_ = false;
};

} // namespace aoui::emu
