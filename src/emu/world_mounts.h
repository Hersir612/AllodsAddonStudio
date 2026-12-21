#pragma once

// The stable: what the avatar can ride, and which skin each mount wears.
//
// A domain of its own rather than more fields on WorldFixture because it owns
// mutable state and identity -- riding changes which mount is active, feeding
// changes satiation, and every mount and skin is an ObjectId an addon uses as a
// table key for the length of the run. That is the same reason world_items and
// world_progress exist.

#include <cstdint>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/indexing.h"

namespace aoui::emu {

// One skin of one mount: the pair is the identity, exactly as a buff belongs to
// a creature. A skin index alone would collide across mounts.
struct MountSkinRef {
    std::size_t mount{};
    std::size_t skin{};
    [[nodiscard]] friend bool operator==(MountSkinRef, MountSkinRef) = default;
};

struct MountRide {
    std::size_t mount{};
    MountSkinRef look{};
    [[nodiscard]] friend bool operator==(MountRide, MountRide) = default;
};

// A mount's stats at one level. Two of these hang off every mount: what it can
// do now and what the next level would give, which is what an addon showing a
// progress tooltip subtracts.
struct FixtureMountStats {
    double speed = 0.0;
    int health = 0;
    double regen = 0.0;
    std::int64_t castTimeMs = 0;
};

// One skin of one mount. Skins are listed per mount and indexed from 0, as the
// docs' own example reads them (`skins[ 0 ]`).
struct FixtureMountSkin {
    QString sysName;
    QString imageRef{};
    QString name;
    QString description;
    QString sourceDescription;
    bool enabled = true;
    // Whether switching the METAMORPH to this look has to be paid for
    // (mount.HasSwitchCost). A property of the skin and not of the metamorph:
    // the question is asked per skin, and what it costs is one number the
    // stable answers for all of them.
    bool switchCost = false;
};

// One talent a mount can be given. A RESOURCE, keyed by sysName: two mounts
// offering the same talent offer one thing, which is why the catalogue lives on
// the stable and the slots below only name entries of it.
//
// GetTalentInfo answers the four cost-and-gating fields; the name and the
// description are what the MountTalentId itself reports, exactly as every other
// resource id does.
struct FixtureMountTalent {
    QString sysName;
    QString name;
    QString description;
    int price = 0;
    QString unlock;               // UnlockId -- what has to be open to take it
    QStringList unlockItems;      // ItemId -- what unlocks it instead
    QStringList talentGroups;     // MountTalentGroupId -- what it belongs to
    QStringList conflictGroups;   // MountTalentGroupId -- what it rules out
};

// One slot of a mount's talent grid: a choice between the talents it offers.
struct FixtureMountTalentSlot {
    QString name;
    QString description;
    bool hasCustomRank = false;
    QStringList talents; // sysNames into FixtureStable::talents
};

struct FixtureMount {
    QString sysName;
    QString imageRef{};
    QString name;
    QString description;
    int grade = 1;
    int level = 1;
    std::int64_t experience = 0;
    std::int64_t levelExperience = 0;
    std::int64_t nextLevelExperience = 0;
    std::int64_t experienceToday = 0;
    std::int64_t satiationMs = 0;
    bool canGainExperience = true;
    bool canBeFeeded = true;
    bool canBeMorphed = false;
    bool isProbe = false;
    bool isExoMount = false;
    // "or nil - если у животного есть время жизни": absent unless the fixture
    // gives the mount one, and absent is what the docs ask for.
    std::optional<std::int64_t> timeActivatedLeftMs;
    std::optional<std::int64_t> timeTotalLeftMs;
    FixtureMountStats currentLevelStats;
    FixtureMountStats nextLevelStats;
    // What is left of the animal's health right now. The LIMIT is the level's
    // own `health` stat, so only the remainder is a fact of its own; absent
    // means unhurt, which is what a mount nobody shot at has.
    std::optional<int> health;
    // The talent grid this animal offers, and what is chosen in it. Slots are
    // ordered, and the selection is one entry per slot -- an empty string where
    // a slot is left unfilled, because the client's own SelectTalents takes a
    // table with holes in it.
    std::vector<FixtureMountTalentSlot> talentSlots;
    QStringList selectedTalents;
    std::vector<FixtureMountSkin> skins;
    // Which of `skins` is worn. Absent means the mount's own look.
    std::optional<std::size_t> activeSkin;
    // The best friend this one was BORROWED from, if it is not the avatar's
    // own. Named here because it is a fact about the animal in the stable; the
    // loan itself lives with the friendship (SocialWorld::MountLoan), which is
    // the only place that knows the difference between lending and borrowing.
    QString borrowedFrom;
};

// The stable itself. Present only when the fixture describes one: "table or nil
// - если есть конюшня", and a character who never bought one has none.
struct FixtureStable {
    bool exists = false;
    std::int64_t singleFeedSatiationTime = 0;
    std::int64_t maxSatiationTime = 0;
    int maxLevel = 1;
    int maxGrade = 1;
    int slotsCount = 0;
    int foodCount = 0;
    std::int64_t maxExperienceToday = 0;
    // The talent catalogue every mount's slots draw from, and the alternative
    // currency a choice is paid in ("CurrencyId or nil"). Empty means this
    // shard charges nothing but the ordinary money for one.
    std::vector<FixtureMountTalent> talents;
    QString talentCurrency;
    // What the metamorph charges to change its look, and in what
    // (mount.GetMetamorphBaseInfo). One pair for the whole stable, because
    // there is one metamorph: "цена переключения маунта на метаморфе".
    int metamorphSwitchCost = 0;
    QString metamorphSwitchCurrency;
    std::vector<FixtureMount> mounts;
    // Which mount is out of the stable, if any, as an index into `mounts`.
    std::optional<std::size_t> active;
    // The exoskeleton and the metamorph, which the docs treat as mounts of the
    // stable that particular calls single out rather than as separate things.
    std::optional<std::size_t> exoMount;
    std::optional<std::size_t> metamorph;
};

// The run's stable. Wraps the fixture data because riding and feeding change it,
// and because "which mount is this ObjectId" has to be answered by index rather
// than by pointer -- a vector that grows would move every mount otherwise.
class MountWorld {
public:
    explicit MountWorld(FixtureStable stable) : stable_(std::move(stable)) {}

    [[nodiscard]] const FixtureStable& stable() const { return stable_; }
    [[nodiscard]] std::size_t count() const { return stable_.mounts.size(); }

    // The mount at `index`, or null when nothing is there. Index IS the identity
    // an ObjectId carries, so it must stay stable for the whole run: nothing
    // here removes a mount from the middle.
    [[nodiscard]] const FixtureMount* at(std::size_t index) const {
        return atOrNull(stable_.mounts, index);
    }
    [[nodiscard]] FixtureMount* at(std::size_t index) {
        return atOrNull(stable_.mounts, index);
    }

    [[nodiscard]] std::optional<std::size_t> active() const { return stable_.active; }

    [[nodiscard]] const FixtureMountSkin* skin(MountSkinRef ref) const;
    [[nodiscard]] std::optional<MountSkinRef> worn(std::size_t mount) const;
    [[nodiscard]] std::optional<MountSkinRef> activeSkin() const;
    [[nodiscard]] std::optional<MountRide> preferred(std::size_t mount) const;
    [[nodiscard]] bool available(MountRide ride) const;
    [[nodiscard]] QString image(MountRide ride) const;
    [[nodiscard]] bool ride(std::optional<MountRide> ride);
    [[nodiscard]] bool wear(MountSkinRef skin);
    [[nodiscard]] bool morph(MountSkinRef skin);
    [[nodiscard]] int feedLimit(std::size_t index) const;
    [[nodiscard]] int feed(std::size_t index, int amount);

    // The talent catalogue entry under `sysName`, or null when there is none.
    [[nodiscard]] const FixtureMountTalent* talent(const QString& sysName) const;

    // Puts `choice` on a mount -- one entry per slot, in slot order, empty
    // where a slot is left unfilled.
    //
    // All or nothing: a refusal changes NOTHING, because the client sends one
    // request for the whole grid and the server either takes it or does not.
    // Half a grid would be a state the client cannot be in.
    enum class TalentResult : std::uint8_t {
        Ok,
        NoSuchMount,
        NoTalents,   // this animal has no grid to fill
        NotOffered,  // a talent that is not among its slot's own choices
        Conflict,    // two of the chosen ones rule each other out
    };
    [[nodiscard]] TalentResult selectTalents(std::size_t mount, const QStringList& choice);

private:
    FixtureStable stable_;
    std::optional<MountSkinRef> borrowedLook_;
};

} // namespace aoui::emu
