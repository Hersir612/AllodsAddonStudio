#pragma once

// The account services: the premium track, the polls the server puts to the
// player, the wheels of loot and the lottery.
//
// One file because they are one KIND of thing rather than one subsystem:
// none of them is part of the world an avatar walks around in, all four are
// answered by the account rather than by the mission, and each is small enough
// that a file of its own would be mostly its include block.

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "reflect/enum_count.h"

namespace aoui::emu {

// "ENUM_Question_ShowResultsType" -- how a poll's results are shown, in the
// docs' order. A NUMERIC enum: the card types the field as
// "Number(ENUM_Question_ShowResultsType)", so the value travels and the name is
// declared beside it.
enum class ShowResults : std::uint8_t { None, All, Anonymous };

inline constexpr std::array<const char*, 3> kShowResultsNames{
    "ENUM_Question_ShowResultsType_None", "ENUM_Question_ShowResultsType_All",
    "ENUM_Question_ShowResultsType_Anonymous"};
static_assert(reflect::namesCoverEnum<ShowResults>(kShowResultsNames), "one name per enumerator");

// One stage of the premium track.
struct FixturePremiumStage {
    QString description;
    // "buffs: table of BuffId(ResourceId) or nil - ... nil если пустой": a
    // stage that grants nothing answers no list at all.
    QStringList buffs;
};

struct FixturePremium {
    bool exists = false;
    int stage = 0;
    int bonusStages = 0;
    int totalStages = 0;
    double stageProgress = 0.0;
    double sumToNextStage = 0.0;
    double totalProgress = 0.0;
    double totalSum = 0.0;
    // When the bonus stages run out. Meaningless without them, which is why
    // GetBonusInfo answers nil when there are none.
    std::int64_t bonusRemoveTimeMs = 0;
    std::vector<FixturePremiumStage> stages;
};

// One vote already cast in a poll.
struct FixtureQuestionVote {
    // "playerId: ObjectId or nil ... playerName: wstring or nil - имя игрока,
    // если есть (голосование может быть анонимным)". Both absent is the
    // anonymous case, and it is a real one.
    QString player;
    // The answer, as the free-form table the client calls clientData.
    std::vector<std::pair<QString, QString>> data;
};

struct FixtureQuestion {
    QString sysName;
    QString type; // "type: string - идентификатор типа вопроса"
    QString text;
    QString quizType = QStringLiteral("ENUM_QuizQuestionType_UNSPECIFIC");
    bool isObserver = false;
    ShowResults showResults = ShowResults::All;
    std::vector<std::pair<QString, QString>> clientData;
    std::vector<std::pair<QString, QString>> customData;
    // "или nil - ... nil если ограничения по времени нет".
    std::optional<int> remainingTimeMs;
    std::optional<std::int64_t> endTimeMs;
    std::vector<FixtureQuestionVote> results;
    // Answered or cancelled, which is what takes it off the list.
    bool answered = false;
};

// A wheel of loot. Its identity is a NUMBER and not an ObjectId: "id: number
// (int64) - идентификатор колеса лута" in all three of its cards.
struct FixtureLootWheel {
    std::int64_t id = 0;
    QString sysName;
    std::int64_t lifeTimeMs = 0;
    int price = 0;
    int rollsCount = 0;
    int maxRollsCount = 0;
    QString itemPrice; // the item a roll is paid with, by sysName
    bool isLoginEvent = false;
    bool isManual = false;
    // What a request answered with, so the answer can carry it. NB not
    // `slots`: that is a Qt macro, and a member called it turns into
    // "declaration does not declare anything" with no mention of Qt anywhere.
    QStringList rollSlots;
    QStringList prizes;
};

// The "Лото" lottery: the tickets the avatar activated and what they won.
struct FixtureLotteryWinner {
    int ticket = 0;
    QString prize; // by item sysName
};

struct FixtureLotteryDraw {
    QString avatar;
    std::int64_t timeMs = 0;
    QString prize;
    int state = 0;
};

struct FixtureLottery {
    bool running = false;
    int state = 0;
    std::vector<int> tickets;
    std::vector<FixtureLotteryWinner> winners;
    QStringList consolationPrizes;
    // "lotteryResource: table - общая информация о лотерее", carried by both
    // the current draw and every past one, so it is stored once.
    int maxWinners = 0;
    QStringList prizes;
    QString ticketCounter;  // CurrencyId
    QString ticketResource; // the ticket item, by sysName
    // "Возвращает информацию о победителях" -- past draws, newest first. The
    // client already holds these: "при обычном сценарии использования" the
    // request below is not needed.
    std::vector<FixtureLotteryDraw> history;
    // What the server would answer a request with and the client has not seen
    // yet. That is what makes RequestLotteryHistory a real act rather than a
    // no-op: the newer draws are the ones it fetches.
    std::vector<FixtureLotteryDraw> pendingHistory;
};

// The rewards for logging in on consecutive days.
struct FixtureLoginPrize {
    int daysToReceive = 0;
    QString counter;   // CurrencyId, one per prize step
    QStringList prizes; // ItemId resources
};

struct FixtureLoginLottery {
    bool exists = false;
    QString comboCounter; // CurrencyId
    std::vector<FixtureLoginPrize> prizes;
    // Which steps have already been collected, by their counter currency.
    QStringList received;
};

struct FixtureAccount {
    FixturePremium premium;
    std::vector<FixtureQuestion> questions;
    std::vector<FixtureLootWheel> wheels;
    FixtureLottery lottery;
    FixtureLoginLottery loginLottery;
};

class AccountWorld {
public:
    explicit AccountWorld(FixtureAccount account = {}) : account_(std::move(account)) {}

    [[nodiscard]] const FixtureAccount& account() const { return account_; }

    // The polls still waiting for an answer. A question that was answered or
    // cancelled is gone from here but still in the fixture's list, because its
    // place in that list is its identity.
    [[nodiscard]] const FixtureQuestion* question(std::size_t entry) const;
    [[nodiscard]] std::vector<std::size_t> openQuestions() const;

    // Answers or cancels one. False when it is not open -- answering twice is
    // not two answers, and the client sends no second removal.
    [[nodiscard]] bool closeQuestion(std::size_t entry);

    [[nodiscard]] const FixtureLootWheel* wheel(std::int64_t id) const;

    // Collects one step of the login rewards. False for a step nothing offers
    // and for one already taken.
    [[nodiscard]] bool receiveLoginPrizes(const QString& counter);

    // Fetches the draws the server has and the client has not seen. False when
    // there are none: the client is already up to date, and asking again
    // changes nothing.
    [[nodiscard]] bool requestLotteryHistory();

private:
    FixtureAccount account_;
};

} // namespace aoui::emu
