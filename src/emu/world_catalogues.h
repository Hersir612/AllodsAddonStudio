#pragma once

// The catalogues: the auction house, the wardrobe, the medal case, the tutorial
// index and the bulletin board.
//
// Five lists an addon browses rather than acts on. They share a file because
// they share a shape -- a flat list of records the player reads and filters --
// and not one of them owns geometry, combat state or a clock. What differs is
// which fields each record carries, which is why each is its own struct rather
// than one generic entry with a tag.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/indexing.h"

namespace aoui::emu {

class WorldHost;

// A lot identifies a resource, not a bag slot: the bidder need not own it.
// A named fixture lot can omit the key when its sysName identifies one resource.
struct FixtureAuctionLot {
    QString itemSysName;
    QString itemResourceId{}; // always set when listed from a concrete stack
    QString itemName;
    QString sellerName;
    QString bidderName;
    std::int64_t currentBid = 0;
    std::int64_t startPrice = 0;
    std::int64_t buyoutPrice = 0;
    // "ENUM_AuctionDescriptorParticipationStatus_..." -- a STRING enum, so the
    // name is the whole answer, as with the creature races.
    QString participationStatus = QStringLiteral("ENUM_AuctionDescriptorParticipationStatus_NONE");
    QString auction{};
    QString itemType{};
    std::optional<std::int64_t> expiresAtMs{};
};

// One outfit piece kept in the wardrobe. Grouped by collection, and collections
// by category, which is the three-level tree checkroomLib walks.
struct FixtureCheckroomItem {
    QString sysName;
    QString name;
    bool equipped = false;
    // What GetSortedItemsInfo adds over the bare id list: the fields a wardrobe
    // panel needs to draw a row without asking itemLib about every piece.
    QString icon;
    QString quality = QStringLiteral("ITEM_QUALITY_COMMON");
    QString dressSlot; // "DRESS_SLOT_..."; empty for a piece that is not worn
    bool hideNotLearned = false;
};

// A wardrobe collection holds outfit pieces OR spells -- the auras and the
// mount-summons live in the same tree the cloaks do, which is why checkroomLib
// has both GetItems and GetSpells taking the same collection id. A collection
// with both is legal; the client just draws two groups.
struct FixtureCheckroomSpell {
    QString sysName;
    QString name;
    // "true, если заклинание нужно скрывать в коллекции пока оно не изучено"
    bool hideWhileNotLearned = false;
};

struct FixtureCheckroomCollection {
    QString sysName;
    QString name;
    std::vector<FixtureCheckroomItem> items;
    std::vector<FixtureCheckroomSpell> spells;
};

struct FixtureCheckroomCategory {
    QString sysName;
    QString name;
    std::vector<FixtureCheckroomCollection> collections;
};

// One rank of one medal. Ranks are the RESOURCE half of an achievement -- the
// search answers with rank ids, not medal ids -- while the medal itself is the
// object the avatar holds a copy of.
struct FixtureMedalRank {
    QString sysName;
    QString name;
    QString description;
    // "reward: table - награда, таблица с полями: description" -- one field, so
    // one string; an absent one is a rank that gives nothing but the score.
    QString rewardDescription;
    int completeProgress = 0;
    int score = 0;
};

struct FixtureMedal {
    QString sysName;
    QString name;
    QString description;
    QString rankSysName;
    int categoryIndex = 0;
    // Where the achievement window files it. Two levels, both by NAME: the
    // client's own tree is built out of these, and a medal that names neither
    // is filed nowhere and shows up in no category.
    QString category;
    QString subCategory;
    std::vector<FixtureMedalRank> ranks;
    // "finishDate: Number(int64)" -- when it was earned. Zero for one still in
    // progress, which is what an addon greys out.
    std::int64_t finishDate = 0;
    bool canLink = true;
};

// One popup a tutorial paints over the interface while it plays.
struct FixtureTutorialPopUp {
    QString text;
    QString target; // "системное имя целевого виджета"
};

struct FixtureTutorial {
    QString sysName;
    QString name;
    QString categorySysName;
    int minLevel = 1;
    int maxLevel = 0; // 0 = no ceiling
    bool forced = false;
    bool unlearnable = false;
    // What the tutorial SAYS, which GetTutorialContent hands over: the prose,
    // the short form, the external link and the key it teaches. All optional --
    // the card makes every one of them "or nil".
    QString text;
    QString shortText;
    QString link;
    QString bindSection;
    QString bindName;
    std::vector<FixtureTutorialPopUp> popUps;
};

// A category of the tutorial book. Named apart from the tutorials because
// GetCategoryInfo answers a name and a hidden flag that no tutorial carries,
// and a category derived from its members could not have either.
struct FixtureTutorialCategory {
    QString sysName;
    QString name;
    bool hidden = false;
};

struct FixtureBulletinPost {
    QString sectionSysName;
    QString name;      // the poster's character name
    QString guildName; // empty when they are in none
    QString text;
    bool premium = false;
    bool online = false;
    // The poster, as the board shows them. Both are documented without an "or
    // nil" -- a board entry that names neither is one an addon cannot sort or
    // filter, which is most of what a board addon does.
    int level = 1;
    QString zoneName;
};

struct FixtureBulletinSection {
    QString sysName;
    QString name;
    QString description;
    // How long a post in this section may be. A per-section rule, which is why
    // it lives on the section rather than as one board-wide constant.
    int lengthLimit = 256;
};

class CatalogueWorld {
public:
    CatalogueWorld(std::vector<FixtureAuctionLot> lots,
                   std::vector<FixtureCheckroomCategory> wardrobe,
                   std::vector<FixtureMedal> medals, std::vector<FixtureTutorial> tutorials,
                   std::vector<FixtureBulletinSection> sections,
                   std::vector<FixtureBulletinPost> posts)
        : lots_(std::move(lots)), wardrobe_(std::move(wardrobe)), medals_(std::move(medals)),
          tutorials_(std::move(tutorials)), sections_(std::move(sections)),
          posts_(std::move(posts)) {}

    [[nodiscard]] const std::vector<FixtureAuctionLot>& lots() const { return lots_; }
    [[nodiscard]] const std::vector<FixtureCheckroomCategory>& wardrobe() const {
        return wardrobe_;
    }
    [[nodiscard]] const std::vector<FixtureMedal>& medals() const { return medals_; }
    [[nodiscard]] const std::vector<FixtureTutorial>& tutorials() const { return tutorials_; }
    [[nodiscard]] const std::vector<FixtureBulletinSection>& sections() const {
        return sections_;
    }
    [[nodiscard]] const std::vector<FixtureBulletinPost>& posts() const { return posts_; }

    // ---- the tutorial book's own categories ----
    // Set after construction rather than through the constructor, which already
    // takes six lists.
    void setTutorialCategories(std::vector<FixtureTutorialCategory> categories) {
        tutorialCategories_ = std::move(categories);
    }
    [[nodiscard]] const std::vector<FixtureTutorialCategory>& tutorialCategories() const {
        return tutorialCategories_;
    }

    // ---- the bulletin board's own state ----
    struct BoardRules {
        // How many posts one character may have in one section at a time.
        int postLimit = 0;
        // What a paid post costs, and in what. An empty currency is a board
        // that charges nothing, which is the card's "table or nil".
        QString postCurrency;
        int postPrice = 0;
        // Whether a post is being written, edited or deleted right now. A
        // fixture field because the call that STARTS one is not in the
        // documented API at all (the CanAddText card's own example calls an
        // undocumented bulletinBoard.AddText), so nothing a run can do would
        // set it.
        bool operationInProgress = false;
    };
    void setBoardRules(BoardRules rules) { board_ = std::move(rules); }
    [[nodiscard]] const BoardRules& boardRules() const { return board_; }

    // "Если информации еще нет на клиенте, то отправляется запрос на сервер и
    // возвращается nil" -- so the FIRST read of a section answers nothing and
    // asks. Answers whether this call was the one that asked.
    [[nodiscard]] bool requestSection(const QString& sysName) {
        return readSections_.insert(sysName).second;
    }

    [[nodiscard]] const FixtureAuctionLot* lot(std::size_t index) const {
        return atOrNull(lots_, index);
    }

    enum class AuctionOperation : std::uint8_t { Properties, Search, Create, Bid, Discard };
    using AuctionRequestKey = std::pair<AuctionOperation, std::size_t>;
    using AuctionResponse = std::move_only_function<void(WorldHost&)>;
    void requestAuction(AuctionRequestKey key, AuctionResponse response);
    [[nodiscard]] bool auctionPending(AuctionRequestKey key) const {
        return pendingAuctions_.contains(key);
    }
    [[nodiscard]] std::size_t auctionRequestCount() const { return auctionRequests_.size(); }
    void finishAuctionRequests(WorldHost& world, std::size_t count);
    void clearAuctionSearch() { setSearch({}, 0); }
    [[nodiscard]] bool auctionPropertiesReady() const { return auctionPropertiesReady_; }
    [[nodiscard]] std::int64_t auctionPropertiesRetryAt() const { return auctionPropertiesRetryAt_; }
    void completeAuctionProperties(std::int64_t nowMs, int failures);
    [[nodiscard]] std::size_t auctionHouseIndex(const QString& name);

    // ---- the auction hall ----
    //
    // "Если запрос не был произведён, вернёт ПУСТУЮ таблицу" -- so what
    // auction.GetAuctions hands out is the SEARCH RESULT and not the catalogue
    // of every lot in the world. `page` is zero until somebody searches, and
    // "страницы нумеруются с 1" after.
    //
    // The matches are kept whole rather than one page at a time, because three
    // readers ask three different questions of them: this page, how many
    // matches there are, and how many pages that is.
    [[nodiscard]] const std::vector<std::size_t>& searchMatches() const { return matches_; }
    [[nodiscard]] int searchPage() const { return page_; }
    void setSearch(std::vector<std::size_t> matches, int page) {
        matches_ = std::move(matches);
        page_ = page;
    }

    // "Попытаться отменить аукцион" -- refused for a lot already cancelled,
    // which is what the card's own example checks before calling.
    [[nodiscard]] bool discardLot(std::size_t index);
    [[nodiscard]] bool lotDiscarded(std::size_t index) const {
        return discarded_.contains(index);
    }

    // A bid, and the two rules it has to clear: the step the hall charges and
    // the bid already standing. Answers whether it was taken.
    [[nodiscard]] bool bidOnLot(std::size_t index, std::int64_t price, const QString& bidder);

    // A lot the avatar just put up. Appended, so ids already handed out keep
    // meaning what they meant -- the same promise every other list here makes.
    [[nodiscard]] std::size_t addLot(FixtureAuctionLot lot);
    [[nodiscard]] const FixtureMedal* medal(std::size_t index) const {
        return atOrNull(medals_, index);
    }

    // Whether an outfit piece with this sysName is kept in the wardrobe at all,
    // which is the question checkroomLib.IsItemInCheckroom asks of a bag item.
    [[nodiscard]] bool holds(const QString& sysName) const;

    // Where a piece sits in the three-level tree. Every member may be null, and
    // they are null together: GetItemCategories has to answer with BOTH the
    // category and the collection or with nothing at all.
    struct WardrobePlace {
        const FixtureCheckroomCategory* category = nullptr;
        const FixtureCheckroomCollection* collection = nullptr;
        const FixtureCheckroomItem* item = nullptr;
    };
    [[nodiscard]] WardrobePlace locate(const QString& sysName) const;
    [[nodiscard]] const FixtureCheckroomCollection* collection(const QString& sysName) const;
    [[nodiscard]] const FixtureCheckroomSpell* spell(const QString& sysName) const;

    // Puts a wardrobe piece on. Answers whether anything changed, so the caller
    // can fire EVENT_CHECKROOM_CHANGED once for a batch rather than per piece.
    [[nodiscard]] bool equip(const QString& sysName);

    // The wardrobe window. A run never stands at one, so it starts closed and
    // only checkroomLib.Open/Close move it -- which is what makes those two
    // writers rather than the no-ops they would otherwise be.
    enum class Window : std::uint8_t { Closed, Open };
    [[nodiscard]] Window window() const { return window_; }
    void setWindow(Window state) { window_ = state; }

private:
    struct AuctionRequest {
        AuctionRequestKey key{};
        AuctionResponse response{};
    };
    std::deque<AuctionRequest> auctionRequests_;
    std::set<AuctionRequestKey> pendingAuctions_;
    QStringList auctionHouses_;
    std::int64_t auctionPropertiesRetryAt_ = 0;
    int auctionPropertiesAttempts_ = 0;
    bool auctionPropertiesReady_ = false;
    std::vector<FixtureAuctionLot> lots_;
    std::vector<std::size_t> matches_;
    std::set<std::size_t> discarded_;
    int page_ = 0;
    std::vector<FixtureCheckroomCategory> wardrobe_;
    std::vector<FixtureMedal> medals_;
    std::vector<FixtureTutorial> tutorials_;
    std::vector<FixtureBulletinSection> sections_;
    std::vector<FixtureBulletinPost> posts_;
    std::vector<FixtureTutorialCategory> tutorialCategories_;
    BoardRules board_;
    // Which sections the client has already been sent. See requestSection.
    std::set<QString> readSections_;
    Window window_ = Window::Closed;
};

} // namespace aoui::emu
