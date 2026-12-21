#pragma once

// The character sheet: the numbers a player reads about their own avatar.
//
// Stats, skills, proficiencies, the game-design variables a class mechanic runs
// on, the unlocks the account has earned, and the rates the shard is running.
// One domain because it is one screen, and because they share a shape: almost
// everything here is "a base number plus what each source adds to it", and the
// client's own record for that shape (avatar.GetInnateStats) is reused by six
// other calls verbatim.

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>

namespace aoui::emu {

// "индексы - значения множества InnateStats" -- the nine the enum has, in its
// own order (enums/InnateStats.md). Kept here rather than in the host file
// because the world both reports one of these and answers a description for it
// by name.
//
// These are the CLIENT'S nine and not a family of ours, and the count is
// checkable rather than assumed: the client's own interface script declares
// `ENUM_InnateStats_Power` as 9 and continues with Stamina and Wisdom
// (Interface/Common/Script/ScriptInnateStatsGroups.lua), so the API's own names
// occupy exactly 0..8. Those three are NOT declared here for the same reason --
// they are the script's, added on top of the API, and a run that loads the
// script gets them from it.
inline constexpr std::array<const char*, 9> kInnateStatNames{
    "ENUM_InnateStats_Plain",     "ENUM_InnateStats_Rage",
    "ENUM_InnateStats_Finisher",  "ENUM_InnateStats_Lethality",
    "ENUM_InnateStats_Vitality",  "ENUM_InnateStats_Endurance",
    "ENUM_InnateStats_Lifesteal", "ENUM_InnateStats_Will",
    "ENUM_InnateStats_CritChance"};

// The four resistances, under BOTH names the docs give them.
//
// Two arrays and not one, because the two forms are not interchangeable: the
// numeric constant a script indexes with is `RESISTANCE_DIVINE`, and the
// `sysName` the record carries is the string enum's `ENUM_EDIVINE` -- which is
// why ModernUI's inspect panel strips `^ENUM_E` off a resistance key and
// `^ENUM_InnateStats_` off a stat's (Scripts/Inspect.lua). One array serving
// both would have made the record report a name the client never sends.
inline constexpr std::array<const char*, 4> kResistanceNames{
    "RESISTANCE_ELEMENTAL", "RESISTANCE_DIVINE", "RESISTANCE_NATURE", "RESISTANCE_PHYSICAL"};

inline constexpr std::array<const char*, 4> kResistanceSysNames{
    "ENUM_EELEMENTAL", "ENUM_EDIVINE", "ENUM_ENATURE", "ENUM_EPHYSICAL"};

// "ENUM_DevelopmentTrack_..." -- which kind of progression bonus a pool is.
inline constexpr std::array<const char*, 3> kDevelopmentTrackNames{
    "ENUM_DevelopmentTrack_Experience", "ENUM_DevelopmentTrack_Reputation",
    "ENUM_DevelopmentTrack_Currency"};

// "ENUM_SpecialStatType" -- "классы специальных характеристик персонажа", and
// exactly two of them.
inline constexpr std::array<const char*, 2> kSpecialStatTypeNames{
    "ENUM_SpecialStatType_Offence", "ENUM_SpecialStatType_Defence"};

// "ENUM_GlobalScalerType_..." -- which kind of shard-wide rate a line is.
inline constexpr std::array kGlobalScalerNames{
    "ENUM_GlobalScalerType_MobExp",           "ENUM_GlobalScalerType_Authority",
    "ENUM_GlobalScalerType_QuestExp",         "ENUM_GlobalScalerType_Reputation",
    "ENUM_GlobalScalerType_QuestLoot",        "ENUM_GlobalScalerType_AstralLoot",
    "ENUM_GlobalScalerType_GoldAndTrashDrop", "ENUM_GlobalScalerType_WorldDrop",
    "ENUM_GlobalScalerType_QuestMoney",       "ENUM_GlobalScalerType_PersonalDrop"};

// One entry of a stat table.
//
// THE shape of this domain: "возвращаемые значения как в avatar.GetInnateStats"
// appears on six other cards, so the record is written once and every one of
// them answers it. `effective` is not stored -- it is base plus every source,
// and storing it would let a fixture describe a sheet that does not add up.
struct FixtureStat {
    QString sysName;
    // Special stats only: what the player reads, and what its class is.
    QString name;
    QString tooltipName;
    QString description; // ValuedText
    QString type;        // ENUM_SpecialStatType_...
    double base = 0.0;
    double talents = 0.0;
    double equipment = 0.0;
    double enchants = 0.0;
    double buffs = 0.0;
    double fairyBonus = 0.0;
    bool cursed = false;
    // "secondary: table ... current / next" -- the four derived numbers a stat's
    // description is written in terms of. `next` is the same calculation one
    // point higher, so the world derives it rather than storing it twice.
    std::array<double, 4> secondary{};
    // How much one point of the stat moves each derived number, which is what
    // makes `next` computable rather than a second thing to keep in step.
    std::array<double, 4> secondaryPerPoint{};
    bool secondaryLow = false;
    bool secondaryReduced = false;

    [[nodiscard]] double effective() const {
        return base + talents + equipment + enchants + buffs + fairyBonus;
    }
};

// One learned skill. "score = nil, если скилл не изучен игроком" -- so a skill
// the world knows about but the avatar has not learned is a real state.
struct FixtureSkill {
    QString sysName;
    std::optional<int> score;
    std::optional<int> exp; // "nil, если ... скилл прокачивается плавно"
    int maxScore = 0;       // the game's ceiling
    int currentMaxScore = 0; // the ceiling for this level
    bool crafting = false;
};

// A proficiency: "умение персонажа носить определенный класс предметов".
struct FixtureProficiency {
    QString name;
    QString description;
    QString sysInfo;
    QString imageSysName;
};

// A game-design variable a class mechanic runs on -- a mage's Ice Power.
struct FixtureVariable {
    QString sysName;
    QString name;
    int value = 0;
    int minValue = 0;
    int maxValue = 0;
    bool hasRelatedSpell = false;
};

// One unlock the account has earned.
struct FixtureUnlock {
    QString sysName;
    QString name;
    QString description;
    QString sourceGlossary; // GlossaryId, "при наличии"
    QString sysDebugName;
    QString imageSysName;
    QString category;     // UnlockCategoryId
    QString categoryName; // what the player reads for it
    // "с ограниченным сроком жизни" versus "с неограниченным": which of the two
    // lists it belongs to, and there is no third.
    bool temporary = false;
    // "будет доступна и у Перерождения (реморта)".
    bool boundToRemort = false;
    // "дата окончания действия анлока, ЕСЛИ анлок временный, иначе nil" -- so
    // this belongs to `temporary` and is meaningless without it.
    std::int64_t endTimeMs = 0;
};

// A pool of progression bonus, and a shard-wide rate.
struct FixtureBonusPool {
    QString type; // ENUM_DevelopmentTrack_...
    int total = 0;
    int left = 0;
};

struct FixtureGlobalRate {
    // "isCustom" decides which HALF of the record is written: a typed rate has
    // a type and no prose, a custom one has prose and no type. Storing both
    // would let a fixture write a rate the client cannot send.
    QString type; // ENUM_GlobalScalerType_..., empty for a custom rate
    QString title;
    QString description;
    double value = 1.0;
    std::optional<int> remainingMs;
};

// What a faction is TO THE AVATAR, which is a different question from what the
// faction is.
struct FixtureFactionStanding {
    QString sysName;
    bool same = false;
    bool friendly = false;
    bool passive = false;
};

struct FixtureSheet {
    std::vector<FixtureStat> innate;      // in kInnateStatNames order
    std::vector<FixtureStat> resistances; // in kResistanceNames order
    std::vector<FixtureStat> special;
    // The four derived numbers a sheet shows on their own, each with the same
    // record as an innate stat.
    FixtureStat power;
    FixtureStat wisdom;
    FixtureStat stamina;
    FixtureStat manaRegen;
    int manaRegenTickMs = 2000;
    // "base / effective" and nothing else: the three weapon speeds have their
    // own two-field record rather than the full one.
    double mainhandSpeed = 0.0;
    double mainhandSpeedEffective = 0.0;
    double offhandSpeed = 0.0;
    double offhandSpeedEffective = 0.0;
    double rangedSpeed = 0.0;
    double rangedSpeedEffective = 0.0;
    // The points the avatar has earmarked but not spent, which is what
    // GetImprovedInnateStats reports on top of the base.
    std::vector<int> pendingInnate;
    // The recommended stats, by tier and by dress slot.
    QStringList commonGoldStats;
    QStringList commonSilverStats;
    std::vector<std::pair<int, std::pair<QStringList, QStringList>>> slotStats;
    // The patron's bonus: how big it is, which stat it is on, and which stats
    // it may be moved to.
    bool hasFairyBonus = false;
    int fairyStatPoints = 0;
    int fairyCurrentStat = 0;
    QStringList fairyAllowedStats;
    std::vector<FixtureSkill> skills;
    QString activeCraftingSkill;
    std::vector<FixtureProficiency> proficiencies;
    std::vector<FixtureVariable> variables;
    std::vector<FixtureUnlock> unlocks;
    std::vector<FixtureBonusPool> bonusPools;
    std::vector<FixtureGlobalRate> globalRates;
    std::vector<FixtureFactionStanding> factions;
    // The account's own numbers.
    int destinyPoints = 0;
    int destinyBonus = 0;
    int shardLevelCap = 1;
    int rubyStartLevel = 0;
    int talentSelectMinLevel = 0;
    bool fastLevelUp = false;
    // "если получение следующего уровня невозможно из-за отсутствия некой
    // возможности" -- an empty name is a level nothing is blocking.
    QString nextLevelUnlockName;
    QString nextLevelUnlockDescription;
    // How many points the avatar has earned in each calendar event, by rule.
    std::vector<std::pair<QString, int>> achievements;
    // The glossary entries this run can describe.
    std::vector<std::pair<QString, QString>> glossary;
};

class SheetWorld {
public:
    explicit SheetWorld(FixtureSheet sheet = {}) : sheet_(std::move(sheet)) {}

    [[nodiscard]] const FixtureSheet& sheet() const { return sheet_; }

    // Virtual time passed: every rate boost that keeps a countdown comes down
    // by `deltaMs`, quietly and to a floor of zero. A rate without one -- the
    // optional empty -- is permanent and stands still.
    void tickTimers(std::int64_t deltaMs) {
        if (deltaMs <= 0)
            return;
        for (FixtureGlobalRate& rate : sheet_.globalRates)
            if (rate.remainingMs.has_value() && *rate.remainingMs > 0)
                rate.remainingMs = static_cast<int>(
                    std::max<std::int64_t>(0, std::int64_t{*rate.remainingMs} - deltaMs));
    }

    // The skill, variable, unlock or proficiency a name or a place names.
    [[nodiscard]] const FixtureSkill* skillNamed(const QString& sysName) const;
    [[nodiscard]] std::int64_t setVariable(const QString& name, std::int64_t value);
    [[nodiscard]] const FixtureVariable* variableNamed(const QString& sysName) const;
    [[nodiscard]] std::optional<std::size_t> unlockNamed(const QString& sysName) const;
    [[nodiscard]] const FixtureUnlock* unlock(std::size_t entry) const;
    [[nodiscard]] const FixtureProficiency* proficiency(std::size_t entry) const;

    // Every unlock category the avatar holds something in, in the order it
    // first holds one. Derived rather than stored: a list beside the unlocks is
    // a second thing to keep in step with them.
    [[nodiscard]] QStringList unlockCategories() const;

    // What the avatar has earned in one calendar event.
    [[nodiscard]] int achievement(const QString& rule) const;
    [[nodiscard]] QString glossary(const QString& sysName) const;
    [[nodiscard]] const FixtureFactionStanding* faction(const QString& sysName) const;

private:
    FixtureSheet sheet_;
};

} // namespace aoui::emu
