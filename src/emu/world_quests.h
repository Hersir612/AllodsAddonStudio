#pragma once

// The quest book: what the avatar has taken, how far along each is, and which
// one is being tracked.
//
// Its own domain because it owns identity twice over. A quest is a RESOURCE --
// two characters on the same quest hold the same QuestId, which is what lets an
// addon compare them -- while an objective is an OBJECT, one per quest per goal,
// and the docs keep the two apart deliberately (GetQuestInfo takes a QuestId,
// GetQuestObjectiveInfo takes an ObjectId).

#include <array>
#include <cstddef>
#include <cstdint>
#include <array>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/indexing.h"
#include "reflect/enum_count.h"

namespace aoui::emu {

// "state: number (enum QUEST_XXX)", in the order the card lists them. The names
// travel with the values because the world both REPORTS one and declares the
// globals a script compares against -- the rule the SEX_* family was fixed by.
enum class QuestState : std::uint8_t { InProgress, ReadyToReturn, Completed, Failed };

inline constexpr std::array<const char*, 4> kQuestStateNames{
    "QUEST_IN_PROGRESS", "QUEST_READY_TO_RETURN", "QUEST_COMPLETED", "QUEST_FAILED"};
static_assert(reflect::namesCoverEnum<QuestState>(kQuestStateNames), "one name per enumerator");

// "type: number (enum QUEST_COUNT_...)" -- what an objective counts.
enum class QuestCount : std::uint8_t {
    Kill, Item, Special, KillAvatar, Money, ShipUpgradeMoney, UpgradableShip, Reputation,
    AltCurrency,
};

inline constexpr std::array<const char*, 9> kQuestCountNames{
    "QUEST_COUNT_KILL",        "QUEST_COUNT_ITEM",
    "QUEST_COUNT_SPECIAL",     "QUEST_COUNT_KILL_AVATAR",
    "QUEST_COUNT_MONEY",       "QUEST_COUNT_SHIP_UPGRADE_MONEY",
    "QUEST_COUNT_UPGRADABLE_SHIP", "QUEST_COUNT_REPUTATION",
    "QUEST_COUNT_ALT_CURRENCY"};
static_assert(reflect::namesCoverEnum<QuestCount>(kQuestCountNames), "one name per enumerator");

// One point of a quest on the world map -- the QuestLocation type: where it is,
// which interface map shows it, and how big the spot is.
//
// Here rather than in world_map.h because a location belongs to the QUEST: the
// map library projects it, but the quest is what has one, and
// avatar.GetQuestObjectiveInfo reports the list whether or not anything draws a
// map.
struct FixtureQuestLocation {
    QString zonesMap; // sysName of the interface map the point is shown on
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    bool indoor = false;
    // "radius: number or nil - радиус зоны точки. nil, если радиус не указан
    // или нулевой" -- absent rather than zero, which is a different answer.
    std::optional<double> radius;
};

struct FixtureQuestObjective {
    QString name;
    QString description;
    int progress = 0;
    int required = 1;
    QuestCount type = QuestCount::Kill;
    // "счётчик внутренний, поэтому счётчик и маркер вообще не должны быть
    // показаны пользователю" -- an addon that draws a tracker skips these.
    bool internal = false;
    bool showCounterValue = true;
    bool alwaysShowMarker = false;
    // Where in the world the objective is done. Empty for an objective nothing
    // draws a marker for, which is what the counter-only ones are.
    std::vector<FixtureQuestLocation> locations;
    // The item this objective is about, by sysName. Named HERE rather than on
    // the item, because itemLib.HasRelatedQuestObjectives and
    // GetRelatedQuestObjectives are the same question twice -- one asks whether
    // the list is empty -- and an item carrying its own flag could say yes when
    // the book holds nothing.
    QString item;
    // And the creature it is about, by roster name -- the other half of the
    // same question: unit.GetRelatedQuestObjectives walks the book for this
    // where itemLib.GetRelatedQuestObjectives walks it for `item`.
    QString unit;
    // And the ship device it is done at, by device name -- the third of the
    // same family: itemLib, unit and device each ask the book "what wants
    // this?", and each reads its own field of the same objective.
    QString device;
};

struct FixtureQuest {
    QString sysName;
    QString name;
    QString goal;
    int level = 1;
    int requiredLevel = 1;
    bool hideLevel = false;
    QString plotLine;
    bool shared = false;
    bool canCancel = true;
    bool canBeSkipped = false;
    bool automatic = false;
    bool forInstance = false;
    bool pvp = false;
    QuestState state = QuestState::InProgress;
    // "nil если таймер отсутствует или неактивен": absent unless the fixture
    // gives the quest one.
    std::optional<std::int64_t> timerDurationMs;
    std::optional<std::int64_t> timerTimeLeftMs;
    // The reward, which the client reports as one record.
    std::int64_t rewardMoney = 0;
    std::int64_t rewardExperience = 0;
    int rewardLoyalty = 0;
    int rewardAuthority = 0;
    std::vector<FixtureQuestObjective> objectives;
    // Which interface map the quest belongs to, by sysName, and how it counts
    // there. cartographer.GetZonesMapQuests reports the important ones and
    // GetZonesMapLowQuests the rest ("не участвующих в прогрессе"), so a quest
    // says which list it is in rather than the map holding two lists of names
    // that could disagree with the book.
    QString zonesMap;
    bool lowQuest = false;
    // "финализирующее задание -- это такое задание, выполнение которой
    // достаточно для утверждения, что прогресс зоны выполнен". At most one per
    // map, and cartographer.IsFinalQuestCompleted reads its state rather than a
    // flag the fixture could set to something the book contradicts.
    bool finalQuest = false;
    // Where the quest is handed back in, which is the whole of what
    // cartographer.GetQuestGeodata projects.
    std::optional<FixtureQuestLocation> returnLocation;
    // The three lists a quest can be in BESIDE the book, and none of them is
    // the book: one an NPC is offering, one an NPC will take back, and one the
    // avatar finished long ago. A quest can be in the book AND returnable,
    // which is why these are flags rather than a state.
    bool offered = false;
    bool returnable = false;
    bool completed = false;
    // Whether the client will walk the avatar to it, and the picture its text
    // is written around.
    bool autoNavigation = true;
    QString imageSysName;
    // The item that hands this quest out, by item sysName. Empty for a quest an
    // NPC gives.
    QString fromItem;
};

// The run's quest book. Wraps the fixture because taking, tracking and
// abandoning a quest change it, and because a quest's place in the list IS the
// identity its QuestId carries for the length of the run.
// "QUEST_FIND_NEXT_QUEST_MODE_..." -- where FindNextQuest looks.
inline constexpr std::array<const char*, 2> kFindNextQuestModeNames{
    "QUEST_FIND_NEXT_QUEST_MODE_ZONE", "QUEST_FIND_NEXT_QUEST_MODE_ALL"};

// An invitation from another player who is sharing a quest.
struct FixtureQuestShare {
    QString sharer; // by roster name
    QString quest;  // by resource name
    bool answered = false;
};

// One component of a world secret: a line of quests inside the book.
struct FixtureSecretComponent {
    bool opened = false;
    bool closed = false;
    QString text; // "текст компоненты, ЕСЛИ ОНА РАСКРЫТА"
    int level = 1;
    // The quest of this line the avatar is on now, by resource name.
    QString currentQuest;
};

// A world secret: a book, the quest that names it, and the lines in it.
struct FixtureSecret {
    QString quest; // QuestId of the secret's own main quest
    bool finished = false;
    int level = 1;
    QString imageSysName;
    std::vector<FixtureSecretComponent> components;
};

class QuestWorld {
public:
    // "текущее количество заданий / максимальное количество заданий" -- the
    // second is the client's ceiling, the same for everyone.
    static constexpr int kQuestLimit = 25;

    explicit QuestWorld(std::vector<FixtureQuest> quests) : quests_(std::move(quests)) {}

    // The invitations and the world secrets. Loaded after the book because a
    // share names a quest and a secret's component names one too.
    void load(std::vector<FixtureQuestShare> shares, std::vector<FixtureSecret> secrets) {
        shares_ = std::move(shares);
        secrets_ = std::move(secrets);
    }
    [[nodiscard]] const std::vector<FixtureQuestShare>& shares() const { return shares_; }
    [[nodiscard]] const std::vector<FixtureSecret>& secrets() const { return secrets_; }

    // Which quest carries this resource name, or nothing.
    [[nodiscard]] std::optional<std::size_t> named(const QString& sysName) const;

    // "Попытка получить задание у NPC" -- the quest leaves the offered list and
    // joins the book. Refused for one nobody is offering and for a book that is
    // already full, which is a real state the client refuses too.
    [[nodiscard]] bool accept(std::size_t which);
    // "Попытка сдать задание" -- refused for a quest no NPC will take back.
    [[nodiscard]] bool returnQuest(std::size_t which);
    // Answers an invitation. Refused for one already answered: the client sends
    // no second reply.
    [[nodiscard]] bool answerShare(std::size_t share, bool accepted);

    [[nodiscard]] std::size_t count() const { return quests_.size(); }
    [[nodiscard]] const FixtureQuest* at(std::size_t index) const {
        return atOrNull(quests_, index);
    }
    [[nodiscard]] FixtureQuest* at(std::size_t index) {
        return atOrNull(quests_, index);
    }

    // Which quest the player is tracking, if any.
    [[nodiscard]] std::optional<std::size_t> current() const { return current_; }
    // Tracks one, or stops tracking. An index outside the book is refused
    // rather than clamped: it names a quest the player does not have.
    [[nodiscard]] bool track(std::optional<std::size_t> which);

    // Abandons one. The quest leaves the book, so every later index would move
    // -- which would break the promise a QuestId makes for the run. It is
    // marked failed and left in place instead, which is also what the client's
    // own history shows.
    [[nodiscard]] bool discard(std::size_t which);

private:
    std::vector<FixtureQuestShare> shares_;
    std::vector<FixtureSecret> secrets_;

    std::vector<FixtureQuest> quests_;
    std::optional<std::size_t> current_;
};

} // namespace aoui::emu
