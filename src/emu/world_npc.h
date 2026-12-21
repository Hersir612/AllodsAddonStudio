#pragma once

// The NPC on the other side of a conversation: what it offers, what it says,
// what it sells, and where it can send the avatar.
//
// One domain because it is one screen in the client. An interactive object is
// described by ONE record (object.GetInteractorInfo) that says at once whether
// it is a vendor, a trainer, a teleport master and a mailbox -- the client asks
// it once and lights up a row of buttons -- and the conversation, the stock and
// the teleport list all hang off whichever object the avatar is talking to.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/world_items.h"
#include "reflect/enum_count.h"

namespace aoui::emu {

// "VENDOR_..." -- what kind of trader an object is, in the docs' order. A
// NUMERIC enum, so the value travels and the name is declared beside it.
enum class VendorType : std::uint8_t {
    NoVendor, General, WeaponArmor, CraftingComponents, UsableItems, Guild, Myrrh, Rune, Badge,
};

inline constexpr std::array<const char*, 9> kVendorTypeNames{
    "VENDOR_NO_VENDOR", "VENDOR_GENERAL",     "VENDOR_WEAPON_ARMOR",
    "VENDOR_CRAFTING_COMPONENTS", "VENDOR_USABLE_ITEMS", "VENDOR_GUILD",
    "VENDOR_MYRRH",     "VENDOR_RUNE",        "VENDOR_BADGE"};
static_assert(reflect::namesCoverEnum<VendorType>(kVendorTypeNames), "one name per enumerator");

// "INTERACTION_..." -- the extra services an object may offer beyond the ones
// the record names outright. A NUMERIC enum too: the docs' example indexes the
// `extended` table by the constant.
inline constexpr std::array<const char*, 11> kInteractionNames{
    "INTERACTION_NONE",        "INTERACTION_BADGE",
    "INTERACTION_BINDING_STONE", "INTERACTION_CLASS_RELATED",
    "INTERACTION_GUILD_AUCTIONER", "INTERACTION_HERALD",
    "INTERACTION_META_BLACKSMITH", "INTERACTION_SECRET_KEEPER",
    "INTERACTION_SHIP_MASTER", "INTERACTION_SOUL_MASTER",
    "INTERACTION_ZONE_TELEPORTER"};

// One element of data attached to a line of dialogue.
//
// "Также есть набор ВЗАИМОИСКЛЮЧАЮЩИХ полей" -- money, a number, an item or a
// string, and never two of them. A sum rather than four optionals, so that a
// fixture cannot describe a line that wants both a coin and a word.
struct CueMoney {
    int amount = 0;
};
struct CueNumber {
    int value = 0;
};
// The one alternative that names a THING: the line wants an item handed over,
// and the client answers with an ObjectId the addon feeds to GetItemInfo. It
// carries the fixture's description and the id minted from it, for the reason
// FixtureVendorItem does.
struct CueItemWanted {
    FixtureItem description;
    ItemId item{};
};
struct CueText {
    QString text;
};
using CueRequirement = std::variant<std::monostate, CueMoney, CueNumber, CueItemWanted, CueText>;

struct FixtureCueData {
    QString alias;
    QString imageSysName;
    QString titlePictureSysName;
    CueRequirement wants;
};

// One line of dialogue. The answers to it are OTHER LINES: "ответ представлен
// полной информацией о следующей реплике", so a conversation is a graph of
// these and an answer is an edge.
struct FixtureCue {
    QString name; // WString: the name of the line, or of the answer that leads here
    QString text;
    bool isSpecial = false;
    std::vector<FixtureCueData> data;
    std::vector<std::size_t> answers; // places in the same list
};

// One thing on a vendor's shelf.
//
// It carries BOTH what the fixture wrote and the id the run minted for it: a
// vendor's wares are items of the world that nobody owns, and the client hands
// out ObjectIds for them exactly as it does for a bag's contents. The
// description is the fixture's; `item` is filled in by NpcWorld::load.
struct FixtureVendorItem {
    FixtureItem description;
    ItemId item{};
    int quantity = -1; // "Если -1, то количество не ограничено"
    int counter = -1;  // "-1 означает, что счётчик отсутствует"
    bool bound = false;
    int price = 0;
    QStringList requiredUnlocks;
    std::vector<std::pair<QString, int>> requiredAchievements; // rule, points
    std::vector<std::pair<QString, int>> alternativePrices;    // currency, amount
};

// A point a teleport master can send the avatar to.
struct FixtureTeleportLocation {
    QString sysName;
    QString name;
    bool highPriority = false;
    int minLevel = 0;
    int maxLevel = 0;
};

// An offer the shop is pushing at the player right now.
struct FixtureTargetSale {
    QString sysName;
    QString item;            // ItemId resource
    QString alternativeItem; // the same thing in the rarities shop
    QString text;
    QString tag; // ENUM_SaleTag
    std::int64_t endTimeMs = 0;
    // "при значениях менее 1 пользователь сам выбирает" -- an absent range is
    // the player choosing, which is not the same as a range of one.
    std::optional<std::pair<int, int>> amount;
    bool rejected = false;
};

// Everything one interactive object offers. The client asks for this ONCE and
// lights up a row of buttons from it, which is why it is one flat record and
// not a service per field.
struct FixtureInteractor {
    QString name; // whose it is, by the roster name
    bool isVendor = false;
    bool isRawVendor = false;
    bool isReputationVendor = false;
    VendorType vendorType = VendorType::NoVendor;
    bool isQuestGiver = false;
    bool isSecretFinisher = false;
    bool isTrainer = false;
    bool isMailBox = false;
    bool isAuction = false;
    QStringList auctions;
    bool isTeleportMaster = false;
    bool isRemortMaster = false;
    bool isDepositeBoxAccessor = false;
    bool isBestiary = false;
    bool isCurrencyExchanger = false;
    bool isChangeRoomMaster = false;
    bool isBattlegroundControlpoint = false;
    bool isRewardsExchange = false;
    bool canTakeRestedExp = false;
    QStringList extended; // the INTERACTION_* names that are true
    std::vector<FixtureCue> cues; // cue 0 is the root
    // The four quest lists a quest mark is computed from.
    QStringList readyToGive;
    QStringList readyToAccept;
    QStringList soonToGive;
    QStringList soonToAccept;
    // The shelf, the second-hand rack and the buyback pile. All three are
    // "получить только после" a request -- see NpcWorld::vendorKnown.
    std::vector<FixtureVendorItem> stock;
    std::vector<FixtureVendorItem> secondhand;
    std::vector<FixtureVendorItem> buyback;
    // A teleport master's points, by location name, and the one it stands in.
    QStringList teleportLocations;
    QString currentLocation;
};

struct FixtureNpc {
    std::vector<FixtureInteractor> interactors;
    std::vector<FixtureTeleportLocation> locations;
    // The points the avatar already knows, which is a different list from any
    // one master's: "известных главному игроку точек телепортации".
    QStringList knownLocations;
    std::vector<FixtureTargetSale> sales;
    // Whom the avatar is talking to when the run starts, by name. Empty means
    // nobody, which is the ordinary state.
    QString talkingTo;
};

// An NPC can offer several services. Talking to a banker does not by itself
// select the bank, nor does closing one service end the conversation.
enum class NpcService : std::uint8_t { Dialogue, Vendor, Deposit, Mail, Auction };

class NpcWorld {
public:
    // Takes the fixture and mints an ItemId for every thing on every shelf: a
    // vendor's wares are items of the world that NOBODY OWNS, and the client
    // hands out ObjectIds for them exactly as it does for a bag's contents.
    void load(ItemWorld& items, const FixtureNpc& npc);
    void enterDeathRealm(const QString& master);
    void leaveDeathRealm();

    [[nodiscard]] const std::vector<FixtureInteractor>& interactors() const {
        return interactors_;
    }
    [[nodiscard]] const std::vector<FixtureTeleportLocation>& locations() const {
        return locations_;
    }
    [[nodiscard]] const QStringList& knownLocations() const { return knownLocations_; }
    [[nodiscard]] const std::vector<FixtureTargetSale>& sales() const { return sales_; }

    [[nodiscard]] std::optional<std::size_t> interactorNamed(const QString& name) const;
    [[nodiscard]] std::optional<std::size_t> locationNamed(const QString& sysName) const;

    // Whom the avatar is talking to, and where in the conversation it is.
    [[nodiscard]] const FixtureInteractor* interlocutor() const;
    [[nodiscard]] std::uint64_t conversation() const { return conversation_; }
    [[nodiscard]] const FixtureCue* cue() const;
    [[nodiscard]] std::size_t cueIndex() const { return cue_; }

    // "Попытка начать взаимодействовать" -- refused for somebody who offers
    // nothing, which is what the client does: talking to a rock starts nothing.
    [[nodiscard]] bool startInteract(const QString& name);
    [[nodiscard]] bool stopInteract();

    // "Попытка начала разговора ... (спросить список заданий, торговец ли он)".
    // Until this is asked, the record is not known -- and neither is the stock,
    // which has its own request.
    [[nodiscard]] bool requestInteractions();
    [[nodiscard]] bool interactionsKnown() const { return interactionsKnown_; }
    [[nodiscard]] NpcService service() const { return service_; }
    [[nodiscard]] bool selectService(NpcService service, const QString& auction = {});
    [[nodiscard]] bool vendorKnown() const { return vendorKnown_; }
    [[nodiscard]] const QString& activeAuction() const { return activeAuction_; }
    [[nodiscard]] std::uint64_t auctionSession() const { return auctionSession_; }

    // Answers the current line. The answer is an INDEX into its answers, and
    // the line it leads to becomes the current one.
    [[nodiscard]] bool selectCue(int answer);
    [[nodiscard]] bool returnToStartCue();

    // Buys `quantity` of the vendor item at `entry` of the shelf. Refused when
    // the shelf holds fewer, when nothing is being traded with, and when the
    // stock was never asked for.
    enum class Shelf : std::uint8_t { Stock, Secondhand, Buyback };
    [[nodiscard]] const std::vector<FixtureVendorItem>* shelf(Shelf which) const;
    [[nodiscard]] bool buy(Shelf which, std::size_t entry, int quantity);

    void offerBuyback(ItemId id, const FixtureItem& item);

    // Turns down a pushed offer, which takes it off the list.
    [[nodiscard]] bool rejectSale(std::size_t entry);

    // Where the teleport master sent the avatar, if anywhere yet.
    [[nodiscard]] const QString& teleportedTo() const { return teleportedTo_; }
    [[nodiscard]] bool teleportTo(std::size_t location);

    // The answer to a group-mate's teleport offer. False when nobody offered.
    [[nodiscard]] bool replyToTeleportOffer(bool accept);
    [[nodiscard]] std::optional<bool> teleportOfferAnswer() const { return offerAnswer_; }

private:
    std::vector<FixtureInteractor> interactors_;
    std::vector<FixtureInteractor> homeInteractors_;
    std::vector<FixtureTeleportLocation> locations_;
    QStringList knownLocations_;
    std::vector<FixtureTargetSale> sales_;
    std::optional<std::size_t> talking_;
    std::uint64_t conversation_ = 0;
    QString activeAuction_;
    std::uint64_t auctionSession_ = 0;
    std::size_t cue_ = 0;
    bool interactionsKnown_ = false;
    bool vendorKnown_ = false;
    NpcService service_ = NpcService::Dialogue;
    QString teleportedTo_;
    std::optional<bool> offerAnswer_;
};

} // namespace aoui::emu
