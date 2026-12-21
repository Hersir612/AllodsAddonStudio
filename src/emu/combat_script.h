#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>

#include <QByteArray>
#include <QString>

#include "emu/world_fixture.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"

// A fight, written down.
//
// A fixture is a still life: it says who is standing where. Three of the four
// addons this project measures itself against exist for what happens NEXT --
// a damage meter with nothing to add up, a boss mod with no boss and a battle
// text with no numbers all load perfectly and prove nothing. What they need is
// a stream of events with real fields, in an order, over time.
//
// It is DATA rather than a script in the emulator's Lua: a fight has to be
// diffable, storable next to an addon in its repository, and above all
// REPRODUCIBLE. A Lua scenario could loop and randomise, and then two runs of
// the same file would not be the same run -- which is the one property the
// whole emulator is built on. Rhythm (a boss casting every eight seconds)
// comes from a repeat clause, and spread (a hit for 1200, then 900, then 1500)
// from a list of amounts, so neither needs a language.
namespace aoui::emu {

struct CombatStep {
    // What happens. Named after what an author would call it, not after the
    // event it raises: one verb can raise two (a hit sends the damage event and
    // the health event, and a lethal one sends the death event as well).
    enum class Verb : std::uint8_t {
        Damage,
        Heal,
        BuffAdd,
        BuffRemove,
        Cast,
        Death,
        Resurrect,
        Combat,
        Target,
        Spawn,
        Despawn,
        Mana,
        UnitTarget,
        Checkpoint,
        BattleScore,
        BattleFinish,
        Variable,
        Barrier,
        Contact,
        ResurrectOffer,
        SparkCost,
        PointsAnnounce,
        ChatMessage,
        RaidLeader,
        QueueRole,
        QueueVisits,
        MatchMaking,
        LfgVote,
        LfgTerminate,
        ItemEnabled,
    };

    std::int64_t atMs = 0;
    Verb verb = Verb::Damage;
    // Participants by name, resolved when the step runs rather than when it is
    // read: a scenario may spawn somebody and then hit them. "avatar" and
    // "target" are the two names every fixture has.
    QString source;
    bool emitStart = true;
    bool isEcho = false;
    int chatType = 0;
    QString chatChannel;
    QString chatRecipient;
    QString target;
    int revealSourceAfterMs = 0; // damage/heal: delayed final attribution
    // The card specifies an integer, not how the client computes it. A fixture
    // may state the level; zero is the scenario default, not a client formula.
    int healthLevel = 0;
    static constexpr int kMaxRevealMs = 2500;
    // The numbers a step carries, cycled across its repeats -- one value means
    // every repeat is the same, three mean they take turns. This is what spread
    // looks like without a random number generator.
    std::vector<std::int64_t> amounts;
    QString ability;   // the spell or ability name shown next to a number
    bool critical = false;
    bool state = true; // Combat: in or out of it (`target`: the opponent, if not a Target)
    std::int64_t durationMs = 0; // Cast: how long the bar is; BuffAdd: how long it lasts
    bool hasGroups = false;
    bool hasGainSpells = false;
    FixtureBuff buff;  // BuffAdd / BuffRemove: which effect
    FixtureUnit unit;  // Spawn: who arrives
    QString owner{};   // Spawn: the unit a follower belongs to
    Role role = Role::Mob;
    FixtureCheckpoint checkpoint{};
    ScoreRecipient recipient = ScoreRecipient::Team;
    QString achievement{};
    QString winnerMark{};
    int barrierId = 0;
    QString resource{};
    std::vector<LfgRole> queueRoles{};
    std::optional<int> weeklyVisits{};
    QString text{};

    [[nodiscard]] std::int64_t amountAt(std::size_t repetition) const {
        return amounts.empty() ? 0
                              : std::span{amounts}.subspan(repetition % amounts.size()).front();
    }
};

struct CombatScript {
    QString name;
    QByteArray sourceJson; // Preserve the original for callers that pass only the parsed script.
    // Already flattened: a repeat clause is expanded at parse time into the
    // steps it stands for, so nothing has to remember where a loop was, a
    // scenario can be shown as a timeline, and "the step at 4200 ms" is a
    // question with one answer.
    std::vector<CombatStep> steps;

    [[nodiscard]] std::int64_t durationMs() const {
        return steps.empty() ? 0 : steps.back().atMs;
    }

    // Refuses a file it does not fully understand rather than running half of
    // it: a scenario that silently skipped a verb it could not read would be a
    // different fight wearing the same name.
    [[nodiscard]] static std::expected<CombatScript, QString> fromJson(const QByteArray& json);

    // How many steps one file may expand to. A repeat clause with a large
    // `times` is a typo away from a scenario nothing can run.
    static constexpr std::size_t kMaxSteps = 100'000;

    // And how far into a fight a step may sit. A day, which no fight in the
    // game comes near -- the point is not the ceiling but the arithmetic:
    // with both `atMs` and `everyMs` inside it, `atMs + times * everyMs` for
    // times <= kMaxSteps cannot overflow int64, and a scenario is a file
    // somebody wrote, so every number in it is untrusted.
    static constexpr std::int64_t kMaxTimeMs = 24LL * 60 * 60 * 1000;
};

} // namespace aoui::emu
