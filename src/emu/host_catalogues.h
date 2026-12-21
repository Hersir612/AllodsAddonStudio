#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <QString>

#include "emu/world_items.h"

namespace aoui::emu {

class LuaVm;
class WorldHost;

inline constexpr int kSearchPageSize = 10;
inline constexpr int kBidStepPercent = 5;
inline constexpr std::int64_t kMaxAuctionPrice = 999'999'999'999;
enum class BidKind : std::uint8_t { Offer, Buyout };
enum class AuctionDirection : std::uint8_t { Ascending, Descending };
enum class AuctionOrder : std::uint8_t { Name, Class, Slot, Quality, Level, Type, Bid, Buyout, Time, None };

struct AuctionFilter {
    std::optional<QString> name{};
    std::optional<QString> itemClass{};
    std::optional<DressSlot> dressSlot{};
    std::optional<ItemQuality> rarityMin{};
    std::optional<ItemQuality> rarityMax{};
    std::optional<std::int64_t> levelMin{};
    std::optional<std::int64_t> levelMax{};
    std::optional<std::int64_t> bidMin{};
    std::optional<std::int64_t> bidMax{};
    std::optional<std::int64_t> buyoutMin{};
    std::optional<std::int64_t> buyoutMax{};
    bool onlyMine = false;
    bool onlyMyBids = false;
    QString rootCategory{};
    QString childCategory{};
};

void openAuctionHouse(WorldHost& world, const QString& name);
void requestAuctionProperties(WorldHost& world);
void searchAuctions(WorldHost& world, const AuctionFilter& filter, AuctionOrder order,
                    AuctionDirection direction, int page);
void bidAtAuction(WorldHost& world, std::size_t index, std::int64_t price, BidKind kind);
void discardAuction(WorldHost& world, std::size_t index);
void createAuction(WorldHost& world, ItemId id, std::int64_t start, std::int64_t buyout,
                   std::chrono::hours duration);
[[nodiscard]] bool canAuction(const WorldHost& world, ItemId id);

// auction.*, checkroomLib.*, medalsLib.*, tutorialLib.* and bulletinBoard.* --
// the five catalogues an addon browses.
//
// Installed after the honest-empty registrations they replace, so
// installLibrary's duplicate check reports the overlap rather than letting the
// stale answer win. It has caught six of those already.
void installCatalogueLibraries(LuaVm& vm);

} // namespace aoui::emu
