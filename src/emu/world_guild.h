#pragma once

// The guild: its members, their ranks, and what the roster says about each.
//
// A domain of its own for the reason world_items and world_mounts are: it owns
// identity. Every member is an ObjectId an addon keeps as a table key -- the
// published CalcAuthority builds its whole report that way -- and a member id is
// NOT the player's own id, which is what guild.GetMemberInfo makes explicit by
// carrying both (`id` and `playerId`, the latter nil for somebody offline).

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <array>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/indexing.h"
#include "reflect/enum_count.h"

namespace aoui::emu {

// One rank of the guild's ladder. Rank 0 is the leader's, as the client counts
// them, and GetRanksCount is how many exist.
struct FixtureGuildRank {
    QString sysName;
    QString name;
    QString description;
    // The rights this rank carries, by their engine name. Read back through
    // guild.GetRights, which is indexed from 0 like the rest of the client's
    // right-hand lists.
    QStringList rights;
};

// What a member has earned. Kept together because the four periods of each are
// one measurement over different windows, and the docs list them that way.
struct FixtureGuildScore {
    int total = 0;
    int month = 0;
    int week = 0;
    int day = 0;
};

struct FixtureGuildMember {
    QString name;
    int level = 1;
    int rank = 0;
    // "ENUM_AvatarOnlineStatus_..." -- a STRING enum, so the name is the whole
    // answer, as with the creature races.
    QString onlineStatus = QStringLiteral("ENUM_AvatarOnlineStatus_Offline");
    FixtureGuildScore authority;
    FixtureGuildScore fame;
    int loyalty = 100; // "верность этого члена гильдии (1..100)"
    QString description;
    QString zoneName;
    QString subZoneName;
    QString className;    // localised
    QString sysClassName; // the engine's
    QString sysTabardType = QStringLiteral("ENUM_TabardType_None");
    // Whether this member is the avatar. Exactly one member may be, and it is
    // how guild.GetAvatarMemberId finds the id to answer with.
    bool isAvatar = false;

    [[nodiscard]] bool online() const {
        return onlineStatus.endsWith(u"_Online", Qt::CaseInsensitive) ||
               onlineStatus.endsWith(u"_OnAlt", Qt::CaseInsensitive);
    }
};

// What guild.GetProgress reports. Its own struct because the seven numbers are
// related by rules an addon checks: CalcAuthority divides by the span between
// min and max to draw a bar, so a fixture where max <= min would make it draw
// nonsense or divide by zero.
struct FixtureGuildProgress {
    int authority = 0;
    int monthAuthority = 0;
    int minAuthority = 0; // the floor of the current level
    int maxAuthority = 0; // what the next level asks for
    // "доступный уровень для гильдии" -- how far the guild MAY go, which is at
    // or above the level it has actually bought.
    int unlockedLevel = 1;
    std::int64_t nextLevelPrice = 0;
};


// ---- the estate: bank, talents, boss, hall ----------------------------------
//
// Everything below is the half of the guild that is not its roster. It arrived
// as one block because the client's own screens are one block: the bank pays for
// the talents, the talents feed the boss, and the boss lives in the hall.

// "ENUM_TabardType_..." -- the marks of distinction a guild hands out.
enum class TabardType : std::uint8_t {
    None, Common, Champion, BannerTier1, BannerTier2, BannerTier3,
};

inline constexpr std::array<const char*, 6> kTabardTypeNames{
    "ENUM_TabardType_None",       "ENUM_TabardType_Common",     "ENUM_TabardType_Champion",
    "ENUM_TabardType_BannerTier1", "ENUM_TabardType_BannerTier2", "ENUM_TabardType_BannerTier3"};
static_assert(reflect::namesCoverEnum<TabardType>(kTabardTypeNames), "one name per enumerator");

// "ENUM_TransferMoneyOperationDirection_..." -- which way a transfer between
// the avatar and the guild bank goes; zero is into the bank, the direction the
// client's own deposit button sends.
enum class MoneyDirection : std::uint8_t { IntoBank, OutOfBank };

// "ENUM_MoneyChangeReason_..." -- why the bank balance moved.
enum class MoneyChangeReason : std::uint8_t {
    Unspecified, DirectTransfer, TaxPayment, Antifraud, LevelUpPayment, MWarPayment, Taxes,
    Correction,
};

inline constexpr std::array<const char*, 8> kMoneyChangeReasonNames{
    "ENUM_MoneyChangeReason_Unspecified",    "ENUM_MoneyChangeReason_DirectTransfer",
    "ENUM_MoneyChangeReason_TaxPayment",     "ENUM_MoneyChangeReason_Antifraud",
    "ENUM_MoneyChangeReason_LevelUpPayment", "ENUM_MoneyChangeReason_MWarPayment",
    "ENUM_MoneyChangeReason_Taxes",          "ENUM_MoneyChangeReason_Correction"};
static_assert(reflect::namesCoverEnum<MoneyChangeReason>(kMoneyChangeReasonNames), "one name per enumerator");

// "ENUM_TalentType" -- which of the three trees a cell belongs to.
inline constexpr std::array<const char*, 3> kGuildTalentTypeNames{
    "ENUM_TalentType_GUILD", "ENUM_TalentType_BOSS", "ENUM_TalentType_GUILDHALL"};

// "ENUM_GuildBossAbilitySlot" -- and a STRING enum, so the name is the answer.
inline constexpr std::array<const char*, 6> kGuildBossSlotNames{
    "ENUM_GuildBossAbilitySlot_CommonPassive",    "ENUM_GuildBossAbilitySlot_CommonActive",
    "ENUM_GuildBossAbilitySlot_RarePassive",      "ENUM_GuildBossAbilitySlot_RareActive",
    "ENUM_GuildBossAbilitySlot_LegendaryPassive", "ENUM_GuildBossAbilitySlot_LegendaryActive"};

enum class HistoryType : std::uint8_t { Money, Items, Vendor };
inline constexpr std::array kHistoryTypes{
    "ENUM_GuildHistoryType_Money", "ENUM_GuildHistoryType_Items", "ENUM_GuildHistoryType_Vendor"};
static_assert(reflect::namesCoverEnum<HistoryType>(kHistoryTypes));

// The two sort orders the bank's history takes, reported so a panel can name
// what it asked for.
inline constexpr std::array<const char*, 4> kGuildHistoryOrderNames{
    "ENUM_GuildHistoryOrder_OPERATIONTIME", "ENUM_GuildHistoryOrder_OPERATIONTYPE",
    "ENUM_GuildHistoryOrder_AFFECTEDMONEY", "ENUM_GuildHistoryOrder_AVATARNAME"};

inline constexpr std::array<const char*, 5> kGuildItemsHistoryOrderNames{
    "ENUM_GuildItemsHistoryOrder_TIME", "ENUM_GuildItemsHistoryOrder_VENDOR",
    "ENUM_GuildItemsHistoryOrder_AVATAR", "ENUM_GuildItemsHistoryOrder_OPERATION",
    "ENUM_GuildItemsHistoryOrder_TAB"};

// What the bank refuses and how deep it remembers.
struct FixtureGuildBank {
    std::int64_t realMinimumTransaction = 0;
    std::int64_t minimumTransaction = 0;
    std::int64_t maximumTransaction = 0;
    std::int64_t maximumGuildMoney = 0;
    int operationHistorySize = 0;
    int moneyHistorySize = 0;
    int memberHistorySize = 0;
    int guildHistoryPageSize = 0;
    int storageTabsLimit = 0;
    int storageTabSlots = 0;
    int storageTabNameLimit = 0;
    int storageTabColorsCount = 0;
};

// One line of the bank's ledger.
struct FixtureGuildOperation {
    std::int64_t balanceChange = 0;
    QString comment{};
    MoneyChangeReason reason = MoneyChangeReason::Unspecified;
    std::int64_t timeMs = 0;
    QString actor{}; // the member who did it, by name
    QStringList members{};
    std::vector<int> ranks{};
    QStringList tabards{}; // ENUM_TabardType_... names the operation touched
};

// One line of the items ledger, which is a different list with different fields.
struct FixtureGuildItemOperation {
    std::int64_t timeMs = 0;
    QString actor;
    QString item;   // sysName of the item resource
    QString vendor; // who sold it
    int tabIndex = 0;
    QString operationType;
};

// One ability a talent cell can grant.
struct FixtureGuildAbility {
    QString sysName;
    QString name;
    QString description;
    QString shortDescription;
    int rank = 1;
    QStringList spells; // sysNames of the spells it grants
    QString sysInfo;
    std::string icon;
};

// One cell of one talent field. A grid rather than a list, because the client
// addresses it by (field, row, column) and every reader takes those three.
struct FixtureGuildTalent {
    int field = 0;
    int row = 0;
    int column = 0;
    bool start = false;
    bool locked = false;
    bool learned = false;
    QString group;
    int quality = 0;
    QString ability; // sysName of the FixtureGuildAbility, empty for a blank cell
};

struct FixtureGuildField {
    QString name;
    QString description;
    int startRow = 0;
    int startColumn = 0;
    std::string icon;
};

// The season, which is a second progress bar over the same authority.
struct FixtureGuildSeason {
    int bonusPool = 0;
    int authority = 0;
    int secureAuthority = 0;
    int maxAuthority = 0;
    int minAuthority = 0;
    int unlockedLevel = 1;
    int level = 1;
};

// One stage of the boss's growth.
struct FixtureGuildBossState {
    int experienceRequired = 0;
    int experienceLimit = 0;
    int maxAvailableAbilities = 0;
    // NB not `slots`: that is a Qt macro, and a member called it turns into
    // "declaration does not declare anything" with no mention of Qt anywhere.
    QStringList openSlots; // ENUM_GuildBossAbilitySlot_... open at this stage
};

// One kind of boss a guild may raise, offered at creation.
struct FixtureGuildBossVariation {
    QString sysName;
    QString name;
    QString description;
    std::string preview;
    std::string background;
    QStringList spells;
    QStringList abilities;
    std::vector<int> previewStates;
};

struct FixtureGuildBoss {
    bool exists = false;
    QString name;     // what the boss is called as a kind
    QString selfName; // and the name the guild gave it
    QString description;
    int experience = 0;
    int gearScore = 0;
    int maxAvailableAbilities = 0;
    int currentState = 0;
    std::vector<FixtureGuildBossState> states;
    QStringList selectedSpells;
    QStringList selectedAbilities;
    // What each slot MAY hold, keyed by the slot name.
    std::vector<std::pair<QString, QStringList>> slotSpells;
    std::vector<std::pair<QString, QStringList>> slotAbilities;
    std::vector<FixtureGuildBossVariation> variations;
};

// One quest that feeds the boss or the hall. Both libraries report the same
// four fields, so both read this.
struct FixtureGuildQuest {
    QString quest; // sysName of the quest resource
    int count = 0;
    std::string texture;
    QStringList requiredItems;
};

struct FixtureGuildHallState {
    QString description;
    int requiredExp = 0;
};

struct FixtureGuildHall {
    bool exists = false;
    bool canCreate = true;
    QString name;
    int experience = 0;
    int experienceDaily = 0;
    int currentState = 0;
    QString teleportSpell;
    std::vector<FixtureGuildHallState> states;
    std::vector<FixtureGuildQuest> quests;
};

// A reward the guild unlocks by levelling.
struct FixtureGuildReward {
    int level = 1;
    int amount = 1;
    QString name;
    QString description;
    std::string icon;
};

// A mission: a currency to gather, and what finishing it pays.
struct FixtureGuildMission {
    QString currency;
    int softCap = 0;
    QString name;
    QString description;
    std::string icon;
    std::int64_t rewardMoney = 0;
    std::int64_t rewardExperience = 0;
    int rewardLoyalty = 0;
    int rewardAuthority = 0;
};

// A mount the guild grants, and the ranks that may take it.
struct FixtureGuildMount {
    QString item;
    std::vector<int> ranks;
};

// What wearing the tabard is worth.
struct FixtureTabardBonus {
    int alchemyDurationPercent = 0;
    double characteristicBonus = 0.0;
    double characteristicPercent = 0.0;
    double reputationBonus = 0.0;
    double reputationPercent = 0.0;
};

struct FixtureGuildTab {
    int index = 0;
    int color = 0;
    int occupiedSlots = 0;
    QString name;
    std::vector<int> ranks;
    std::vector<int> viewRanks;
};

struct FixtureGuildGrantedItem {
    QString item;
    std::vector<int> ranks;
};

struct FixtureGuild {
    std::string texture;
    bool exists = false;
    QString name;
    // "guildId: number (integer)" -- what unit.GetGuildInfo reports beside the
    // name. A number and not the name, because that is what the client sends
    // and what two clients compare to decide "the same guild".
    int id = 0;
    QString description;
    QString message; // the guild news
    std::int64_t money = 0;
    int level = 1;
    // The documented limits, which an addon uses to cut a text box off at the
    // right length rather than letting the server refuse it.
    int membersLimit = 100;
    int messageLimit = 512;
    int memberDescriptionLimit = 128;
    int descriptionLimit = 512;
    FixtureGuildProgress progress;
    std::vector<FixtureGuildRank> ranks;
    std::vector<FixtureGuildMember> members;
    // ---- the estate ---------------------------------------------------------
    FixtureGuildBank bank;
    int storageActiveTab = 0;
    std::vector<FixtureGuildTab> storageTabs;
    std::vector<FixtureGuildGrantedItem> abilityItems;
    std::vector<FixtureGuildGrantedItem> spellItems;
    std::vector<FixtureGuildGrantedItem> titleItems;
    std::vector<FixtureGuildGrantedItem> lifestyleItems;
    std::vector<FixtureGuildOperation> operations;
    std::vector<FixtureGuildItemOperation> itemOperations;
    std::vector<FixtureGuildField> talentFields;
    std::vector<FixtureGuildTalent> talents;
    std::vector<FixtureGuildAbility> abilities;
    int talentRows = 0;
    int talentColumns = 0;
    QString learnTalentCurrency;
    QString dropTalentCurrency;
    std::int64_t dropTalentCost = 0;
    int talentPoints = 0;
    std::int64_t experience = 0;
    double rewardFactor = 1.0;
    FixtureGuildSeason season;
    FixtureGuildBoss boss;
    FixtureGuildHall hall;
    std::vector<FixtureGuildQuest> bossQuests;
    std::vector<FixtureGuildReward> rewards;
    std::vector<FixtureGuildMission> missions;
    std::vector<FixtureGuildMount> mounts;
    QStringList currencies;
    QStringList profitableCurrencies;
    QStringList buffs; // sysNames of the buffs the guild grants
    // How many marks of each type the guild HAS and has already handed out,
    // keyed by the ENUM_TabardType_... name.
    std::vector<std::pair<QString, int>> tabards;
    std::vector<std::pair<QString, int>> distributedTabards;
    FixtureTabardBonus tabardBonus;
    QString championTabardItem;
    QString tabardItem;
    QStringList bannerItems;
    // The two times the client reports, as Unix ms; 0 for "not available".
    std::int64_t creationTimeMs = 0;
    std::int64_t enableTimeMs = 0;
    bool needRename = false;
    bool canRename = false;
    // An invitation the avatar has been sent, which Accept and Decline answer.
    QString invitedBy;
    // What each member has in the bank, by member name.
    std::vector<std::pair<QString, std::int64_t>> balances;
};

// The run's guild. Wraps the fixture because ranks and descriptions change:
// a leader promotes somebody and the addon reads it back.
enum class GuildText : std::uint8_t { Message, Description, Member };

class GuildWorld {
public:
    explicit GuildWorld(FixtureGuild guild) : guild_(std::move(guild)) {}

    [[nodiscard]] const FixtureGuild& guild() const { return guild_; }
    [[nodiscard]] FixtureGuildTab* storageTab(int index);
    void setStorageActiveTab(int index) { guild_.storageActiveTab = index; }
    [[nodiscard]] std::size_t memberCount() const { return guild_.members.size(); }

    // The member at `index`, which IS the identity an ObjectId carries: nothing
    // here removes a member from the middle of the list, so the position is
    // stable for the whole run.
    [[nodiscard]] const FixtureGuildMember* at(std::size_t index) const {
        return atOrNull(guild_.members, index);
    }
    [[nodiscard]] FixtureGuildMember* at(std::size_t index) {
        return atOrNull(guild_.members, index);
    }

    // Where the avatar sits in the list, if it is in the guild at all.
    [[nodiscard]] std::optional<std::size_t> avatarMember() const;
    // The lowest-ranked member is the leader: rank 0 is the top of the ladder.
    [[nodiscard]] std::optional<std::size_t> leader() const;
    [[nodiscard]] std::optional<std::size_t> byName(const QString& name) const;

    [[nodiscard]] const FixtureGuildRank* avatarRank() const;
    [[nodiscard]] bool canEdit(GuildText field) const;
    [[nodiscard]] int textLimit(GuildText field) const;
    [[nodiscard]] bool setText(GuildText field, const QString& text,
                               std::optional<std::size_t> member = {});
    [[nodiscard]] bool canChangeRank(std::size_t member, int rank) const;
    [[nodiscard]] std::uint64_t revision() const { return revision_; }

    // ---- the estate ---------------------------------------------------------
    [[nodiscard]] const FixtureGuildTalent* talent(int field, int row, int column) const;
    [[nodiscard]] const FixtureGuildAbility* ability(const QString& sysName) const;
    [[nodiscard]] int fieldCount() const {
        return static_cast<int>(guild_.talentFields.size());
    }
    [[nodiscard]] std::int64_t balanceOf(const QString& member) const;
    [[nodiscard]] int storedCount() const { return static_cast<int>(stored_.size()); }
    [[nodiscard]] bool isStored(int field, int row, int column) const;

    // Marks a cell for study. Refused for a cell that is not there, is already
    // learned, or is locked -- an addon reads the count back and draws it.
    [[nodiscard]] bool storeTalent(int field, int row, int column);
    // Clears one marked cell, or all of them when none is named.
    [[nodiscard]] bool clearStored(std::optional<std::array<int, 3>> cell);
    // Learns everything marked, and answers how many cells moved.
    [[nodiscard]] int applyStored();
    // Forgets one learned cell for the alternative currency.
    [[nodiscard]] bool dropTalent(int field, int row, int column);

    // The bank. Every writer answers whether the ledger moved, so the caller
    // announces exactly what happened.
    [[nodiscard]] bool transferMoney(std::int64_t sum, MoneyChangeReason reason,
                                     MoneyDirection direction,
                                     const QString& comment, const QString& actor,
                                     std::int64_t timeMs);
    [[nodiscard]] bool correctBalance(const QString& member, std::int64_t change,
                                      const QString& comment, std::int64_t timeMs);
    [[nodiscard]] bool raiseFunds(std::int64_t sum, const QString& comment,
                                  std::vector<int> ranks, QStringList tabards,
                                  const QString& actor, std::int64_t timeMs);
    [[nodiscard]] bool setMinimumTransaction(std::int64_t minimum);

    // The roster writers the library grew: a rank change, a description, a
    // tabard handed out, and the invitation the avatar answers.
    [[nodiscard]] bool changeRank(std::size_t member, int rank);
    [[nodiscard]] bool distributeTabard(std::size_t member, const QString& tabard);
    [[nodiscard]] bool canDistributeTabard(std::size_t member) const;
    [[nodiscard]] bool answerInvitation(bool accept);
    [[nodiscard]] bool create(const QString& name, const QString& leader, std::int64_t createdAt);
    [[nodiscard]] bool createHall(const QString& name, const QString& bossName = {},
                                  std::optional<int> bossIndex = std::nullopt);
    [[nodiscard]] bool rename(const QString& name);
    // "Осуществляет выбор заклинаний и способностей босса гильдии." Replaces
    // both lists at once, which is what one call with one table means; refused
    // for a guild with no boss to arm.
    [[nodiscard]] bool selectBossAbilities(QStringList spells, QStringList abilities);

    [[nodiscard]] const FixtureGuildRank* rank(int which) const {
        return atOrNull(guild_.ranks, which);
    }

private:
    FixtureGuild guild_;
    std::uint64_t revision_ = 0;
    // The cells marked for study but not yet learned, as (field, row, column).
    // Held apart from the grid because "stored" is a run's own state: the
    // fixture describes what the guild HAS learned.
    std::vector<std::array<int, 3>> stored_;
};

} // namespace aoui::emu
