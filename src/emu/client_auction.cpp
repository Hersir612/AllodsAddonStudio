#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_catalogues.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/layer_textures.h"
#include "emu/text_values.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_catalogues.h"
#include "emu/world_items.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using Operation = CatalogueWorld::AuctionOperation;

constexpr std::int64_t kGold = 10'000;
constexpr std::int64_t kSilver = 100;
constexpr std::int64_t kMinute = 60'000;
constexpr std::array kCoins{"Gold", "Silver", "Copper"};
constexpr std::array kColumns{"name", "rarity", "level", "time", "bid", "buyOut"};
constexpr std::array kOrder{AuctionOrder::Name, AuctionOrder::Quality, AuctionOrder::Level,
                            AuctionOrder::Time, AuctionOrder::Bid,     AuctionOrder::Buyout};
constexpr std::array kTabs{"TabAll", "TabBids", "TabOwner"};
constexpr std::array kFilters{"DressSlot", "Class", "RarityMin", "RarityMax"};
constexpr std::array kPrices{"BidMin", "BidMax", "BuyOutMin", "BuyOutMax"};
constexpr std::size_t kRows = 8;
enum class AuctionButton : std::uint8_t {
    Search,
    Reset,
    Tab,
    Sort,
    Filter,
    Row,
    Edit,
    Bid,
    Buyout,
    Create,
    Discard,
    Time,
    First,
    Previous,
    Next,
    Last
};

[[nodiscard]] int pages(const CatalogueWorld& hall) {
    return static_cast<int>((hall.searchMatches().size() + kSearchPageSize - 1) / kSearchPageSize);
}

[[nodiscard]] std::span<const std::size_t> currentPage(const CatalogueWorld& hall) {
    const auto all = std::span{hall.searchMatches()};
    if (hall.searchPage() < 1 || hall.searchPage() > pages(hall))
        return {};
    const auto first = static_cast<std::size_t>(hall.searchPage() - 1) * kSearchPageSize;
    return all.subspan(first, std::min<std::size_t>(kSearchPageSize, all.size() - first));
}

[[nodiscard]] const FixtureItem* listing(const ItemWorld& items, const FixtureAuctionLot& lot) {
    return lot.itemResourceId.isEmpty() ? items.uniqueResourceBySysName(lot.itemSysName)
                                        : items.findByResourceId(lot.itemResourceId);
}

[[nodiscard]] QString fieldValue(const WidgetBinding& binding, const Widget* field) {
    return field ? binding.textValues().value(*field, {}).value_or(QString{}).trimmed() : QString{};
}

void setField(const WidgetBinding& binding, Widget* field, const QString& value) {
    if (!field)
        return;
    binding.textValues().set(*field, {}, value);
    binding.registry().setCursorPos(*field, static_cast<int>(value.size()));
    binding.registry().touch();
}

[[nodiscard]] std::optional<std::int64_t> number(const QString& value, std::int64_t limit) {
    if (value.isEmpty())
        return {};
    bool ok = false;
    const auto amount = value.toLongLong(&ok);
    return ok && amount >= 0 && amount <= limit ? amount : -1;
}

[[nodiscard]] std::optional<std::int64_t> price(const WidgetBinding& binding, const Widget* money) {
    if (!money)
        return {};
    bool entered = false;
    std::int64_t total = 0;
    for (const auto* child : WidgetRegistry::childrenOf(*money)) {
        const auto token = std::ranges::find(kCoins, child->Name);
        if (token == kCoins.end())
            continue;
        const auto value = number(fieldValue(binding, child),
                                  child->Name == "Gold" ? kMaxAuctionPrice / kGold : kSilver - 1);
        if (!value)
            continue;
        if (*value < 0)
            return -1;
        entered = true;
        const auto multiplier = child->Name == "Gold"     ? kGold
                                : child->Name == "Silver" ? kSilver
                                                          : 1;
        total = base::addSaturating(total, *value * multiplier);
    }
    return entered ? std::optional{total} : std::nullopt;
}

[[nodiscard]] std::array<std::int64_t, 3> coins(std::int64_t amount) {
    return {amount / kGold, amount / kSilver % kSilver, amount % kSilver};
}

void editPrice(const WidgetBinding& binding, Widget* money, std::int64_t amount) {
    if (!money)
        return;
    for (auto* child : WidgetRegistry::childrenOf(*money)) {
        const auto token = std::ranges::find(kCoins, child->Name);
        if (token == kCoins.end())
            continue;
        const auto value = coins(amount).at(static_cast<std::size_t>(token - kCoins.begin()));
        setField(binding, child, value > 0 ? QString::number(value) : QString{});
    }
}
void cycleFilter(const WorldHost& world, std::size_t index, std::optional<DressSlot>& dress,
                 QString& itemClass) {
    std::vector<DressSlot> dresses;
    QStringList classes;
    for (const auto& lot : world.catalogues().lots()) {
        const auto* item = listing(world.items(), lot);
        if (!item)
            continue;
        if (item->dressSlot && !std::ranges::contains(dresses, *item->dressSlot))
            dresses.push_back(*item->dressSlot);
        if (!item->itemClassSysName.isEmpty() && !classes.contains(item->itemClassSysName))
            classes.append(item->itemClassSysName);
    }
    if (index == 0) {
        auto it = std::ranges::find(dresses, dress);
        if (!dress)
            it = dresses.begin();
        else if (it != dresses.end())
            ++it;
        dress = it == dresses.end() ? std::nullopt : std::optional{*it};
    } else {
        const auto next = classes.indexOf(itemClass) + 1;
        itemClass = next < classes.size() ? classes.at(next) : QString{};
    }
}
} // namespace

void ClientHud::setupAuction() {
    auction_ = {};
    auto* main = window(Window::Auction);
    main->Placement.Y.Pos = 0;
    auto* search = at(main, {"Search"});
    auto* list = at(main, {"List"});
    auto* select = at(main, {"Selection"});
    auto* slot = at(select, {"Slot"});
    auto* page = at(list, {"PageSelect"});
    const auto bindButton = [&](Widget* widget, AuctionButton kind,
                                std::optional<std::size_t> index = {}) {
        action(widget, Control::Auction, static_cast<int>(kind), index);
    };
    const auto field = [&](Widget* widget, int limit) {
        auto* edit = dynamic_cast<model::WidgetEditLine*>(widget);
        if (!edit)
            return;
        edit->maxSymbolsCount = limit;
        bindButton(edit, AuctionButton::Edit, auction_.fields.size());
        auction_.fields.push_back(edit);
    };
    action(at(main, {"Close", "CornerCross"}), Control::WindowClose,
           static_cast<int>(Window::Auction));
    show(at(main, {"QuestionCorner"}), false);
    show(at(select, {"MoneyPawn"}), false);
    show(at(select, {"MoneyPenalty"}), false);
    show(at(slot, {"Time"}), false);
    bindButton(at(slot, {"DropDownTime"}), AuctionButton::Time);
    if (auto* preview = at(slot, {"Icon"})) {
        auction_.preview = slotWidget(*preview);
        action(preview, Control::AuctionItem);
        show(at(preview, {"StatIcon"}), false);
        show(at(preview, {"TopLeftIcon"}), false);
    }
    const auto button = [&](Widget* widget, AuctionButton kind, const QString& title) {
        bindButton(widget, kind);
        markup(widget, clientHeading(title));
    };
    button(at(search, {"ButtonSearch"}), AuctionButton::Search, caption("Search"));
    button(at(search, {"ButtonReset"}), AuctionButton::Reset, caption("Reset"));
    button(at(select, {"ButtonBid"}), AuctionButton::Bid, caption("Bid"));
    button(at(select, {"ButtonBuyOut"}), AuctionButton::Buyout, caption("Buy out"));
    button(at(select, {"ButtonCreate"}), AuctionButton::Create, caption("Create auction"));
    button(at(select, {"ButtonCancel"}), AuctionButton::Discard, caption("Cancel auction"));
    bindButton(at(page, {"Previous"}), AuctionButton::Previous);
    bindButton(at(page, {"Next"}), AuctionButton::Next);
    bindButton(at(page, {"Home"}), AuctionButton::First);
    bindButton(at(page, {"End"}), AuctionButton::Last);
    if (auto* indicator = at(page, {"PageSelect"}))
        indicator->TransparentInput = true;
    const std::array titles{caption("Search"), caption("My bids"), caption("My auctions")};
    for (std::size_t i = 0; i < kTabs.size(); ++i) {
        auto* tab = at(main, {kTabs.at(i)});
        bindButton(tab, AuctionButton::Tab, i);
        markup(tab, clientHeading(titles.at(i)));
    }
    const std::array columns{caption("Name"), caption("Quality"), caption("Lvl"),
                             caption("Time"), caption("Bid"),     caption("Buyout")};
    for (std::size_t i = 0; i < kColumns.size(); ++i) {
        auto* column = at(list, {"Categories", kColumns.at(i)});
        bindButton(column, AuctionButton::Sort, i);
        markup(column, clientHeading(columns.at(i)));
    }
    for (std::size_t i = 0; i < kRows; ++i) {
        auto* line = at(list, {std::format("SlotFrame{:02}", i + 1), "Line"});
        bindButton(line, AuctionButton::Row, i);
        if (auto* icon = at(line, {"Icon"})) {
            auction_.lines.at(i) = slotWidget(*icon);
            show(at(icon, {"StatIcon"}), false);
            show(at(icon, {"TopLeftIcon"}), false);
        }
    }
    for (std::size_t i = 0; i < kFilters.size(); ++i)
        bindButton(at(search, {kFilters.at(i)}), AuctionButton::Filter, i);
    field(at(search, {"Name", "EditLine"}), 80);
    for (const auto* key : {"LevelMin", "LevelMax"})
        field(at(search, {key, "EditLine"}), 3);
    const auto money = [&](Widget* widget) {
        field(at(widget, {"Gold"}), 8);
        field(at(widget, {"Silver"}), 2);
        field(at(widget, {"Copper"}), 2);
    };
    for (const auto* key : kPrices)
        money(at(search, {key}));
    money(at(slot, {"MoneyEditBid"}));
    money(at(slot, {"MoneyEditBuyOut"}));
}

bool ClientHud::editingAuction() const {
    const auto* focus = run_->focusedWidget();
    return live(focus) && std::ranges::contains(auction_.fields, focus);
}

void ClientHud::closeAuctionInput() {
    if (editingAuction())
        run_->binding().setFocused(nullptr);
}

void ClientHud::submitAuction() {
    if (!editingAuction())
        return;
    const auto* field = run_->focusedWidget();
    const auto* selection = at(window(Window::Auction), {"Selection"});
    const auto kind = !under(field, selection) ? AuctionButton::Search
                      : auction_.item          ? AuctionButton::Create
                                               : AuctionButton::Bid;
    auctionClick({.control = Control::Auction, .index = static_cast<int>(kind)});
}

void ClientHud::requestAuctionPage(int page) {
    auto& world = *run_->world();
    auto& state = auction_;
    state.wantedPage = std::max(1, page);
    state.refresh = true;
    state.offset = 0;
    state.selected.reset();
    state.error.clear();
    const auto& hall = world.catalogues();
    if (hall.auctionPending({Operation::Search, 0}))
        return;
    state.refresh = false;
    AuctionFilter filter{};
    filter.onlyMine = state.tab == AuctionTab::Own;
    filter.onlyMyBids = state.tab == AuctionTab::Bids;
    if (state.tab == AuctionTab::Search) {
        const auto& binding = run_->binding();
        auto* panel = at(window(Window::Auction), {"Search"});
        const auto name = fieldValue(binding, at(panel, {"Name", "EditLine"}));
        if (!name.isEmpty())
            filter.name = name;
        filter.levelMin = number(fieldValue(binding, at(panel, {"LevelMin", "EditLine"})), 999);
        filter.levelMax = number(fieldValue(binding, at(panel, {"LevelMax", "EditLine"})), 999);
        filter.bidMin = price(binding, at(panel, {"BidMin"}));
        filter.bidMax = price(binding, at(panel, {"BidMax"}));
        filter.buyoutMin = price(binding, at(panel, {"BuyOutMin"}));
        filter.buyoutMax = price(binding, at(panel, {"BuyOutMax"}));
        filter.rarityMin = state.qualities.at(0);
        filter.rarityMax = state.qualities.at(1);
        filter.dressSlot = state.dress;
        if (!state.itemClass.isEmpty())
            filter.itemClass = state.itemClass;
        if (name.size() == 1 || filter.levelMin == -1 || filter.levelMax == -1 ||
            filter.bidMin == -1 || filter.bidMax == -1 || filter.buyoutMin == -1 ||
            filter.buyoutMax == -1) {
            state.error = caption("Invalid search filter");
            return;
        }
    }
    const auto* order = atOrNull(kOrder, state.sort);
    searchAuctions(world, filter, order ? *order : AuctionOrder::None,
                   state.descending ? AuctionDirection::Descending : AuctionDirection::Ascending,
                   state.wantedPage);
}

bool ClientHud::auctionWheel(const Widget* picked, int delta) {
    auto* main = window(Window::Auction);
    if (!shown(main) || !under(picked, at(main, {"List"})))
        return false;
    const auto count = currentPage(run_->world()->catalogues()).size();
    const int limit = static_cast<int>(count > kRows ? count - kRows : 0);
    auction_.offset = std::clamp(auction_.offset + delta, 0, limit);
    updateAuction();
    return true;
}

void ClientHud::auctionDrop(ItemId item) {
    auto& world = *run_->world();
    const auto& binding = run_->binding();
    const auto location = world.items().placementOf(item);
    if (!shown(window(Window::Auction)) || !location ||
        location->container != ItemContainer::Inventory || !canAuction(world, item))
        return;
    closeAuctionInput();
    auction_.item = item;
    auction_.tab = AuctionTab::Own;
    auto* slot = at(window(Window::Auction), {"Selection", "Slot"});
    const auto* description = world.items().find(item);
    const auto starting = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(description->sellPrice) * description->count);
    editPrice(binding, at(slot, {"MoneyEditBid"}), std::min(starting, kMaxAuctionPrice));
    editPrice(binding, at(slot, {"MoneyEditBuyOut"}), 0);
    requestAuctionPage(1);
    updateAuction();
}

void ClientHud::auctionClick(Button button) {
    auto& world = *run_->world();
    const auto& hall = world.catalogues();
    auto& state = auction_;
    if (world.npc().activeAuction().isEmpty() || state.session != world.npc().auctionSession())
        return;
    if (button.control == Control::AuctionItem) {
        state.item.reset();
        updateAuction();
        return;
    }
    const auto kind = static_cast<AuctionButton>(button.index);
    const auto index = button.objective.value_or(0);
    auto& binding = run_->binding();
    if (kind == AuctionButton::Edit) {
        if (const auto* field = atOrNull(state.fields, index); field && shown(*field)) {
            binding.setFocused(*field);
            binding.registry().setCursorPos(**field,
                                            static_cast<int>(fieldValue(binding, *field).size()));
        }
        return;
    }
    closeAuctionInput();
    auto* slot = at(window(Window::Auction), {"Selection", "Slot"});
    auto* bid = at(slot, {"MoneyEditBid"});
    const auto* buy = at(slot, {"MoneyEditBuyOut"});
    const auto page = std::max(1, hall.searchPage());
    const auto last = std::max(1, pages(hall));
    state.error.clear();
    using enum AuctionButton;
    switch (kind) {
    case Edit:
        break;
    case Tab:
        if (index >= kTabs.size())
            return;
        state.tab = static_cast<AuctionTab>(index);
        state.item.reset();
        requestAuctionPage(1);
        break;
    case Sort:
        if (index >= kOrder.size())
            return;
        state.descending = std::cmp_equal(state.sort, index) && !state.descending;
        state.sort = static_cast<int>(index);
        requestAuctionPage(1);
        break;
    case Filter:
        if (index < 2) {
            cycleFilter(world, index, state.dress, state.itemClass);
        } else if (auto* quality = atOrNull(state.qualities, index - 2)) {
            *quality =
                enumAt(*quality ? std::to_underlying(**quality) + 1 : 1, ItemQuality::Dragon);
        }
        break;
    case Reset:
        state.qualities = {};
        state.itemClass.clear();
        state.dress.reset();
        state.sort = -1;
        state.descending = false;
        for (auto* field : state.fields)
            if (live(field) && !under(field, slot))
                setField(binding, field, {});
        [[fallthrough]];
    case Search:
        requestAuctionPage(1);
        break;
    case First:
        requestAuctionPage(1);
        break;
    case Previous:
        requestAuctionPage(page - 1);
        break;
    case Next:
        requestAuctionPage(page < last ? page + 1 : last);
        break;
    case Last:
        requestAuctionPage(last);
        break;
    case Row:
        if (const auto* id = atOrNull(state.rows, index)) {
            const auto* lot = hall.lot(*id);
            if (!lot || hall.lotDiscarded(*id))
                break;
            state.selected = *id;
            state.item.reset();
            const auto step =
                base::mulSaturating<std::int64_t>(lot->currentBid, kBidStepPercent) / 100;
            const auto value =
                base::addSaturating(lot->currentBid, std::max<std::int64_t>(1, step));
            editPrice(binding, bid, std::max(value, lot->startPrice));
        }
        break;
    case Time:
        state.duration = state.duration >= 48 ? 12 : state.duration + 12;
        break;
    case Create: {
        const auto start = price(binding, bid).value_or(0);
        const auto buyout = price(binding, buy);
        if (!state.item || !canAuction(world, *state.item) || start < 1 ||
            (buyout && *buyout < start)) {
            state.error = caption("Check the item and prices");
            break;
        }
        if (hall.auctionPending({Operation::Create, 0}))
            break;
        createAuction(world, *state.item, start, buyout.value_or(-1),
                      std::chrono::hours{state.duration});
        state.item.reset();
        requestAuctionPage(1);
        break;
    }
    case Bid:
    case Buyout:
    case Discard: {
        if (!state.selected || !std::ranges::contains(currentPage(hall), *state.selected))
            break;
        const auto id = *state.selected;
        const auto* lot = hall.lot(id);
        if (!lot || hall.lotDiscarded(id))
            break;
        if (kind == Discard)
            discardAuction(world, id);
        else {
            const auto amount = kind == Buyout ? lot->buyoutPrice : price(binding, bid).value_or(0);
            if (amount <= 0 || amount > world.settings().money ||
                (kind == Bid && (amount < lot->startPrice || amount <= lot->currentBid))) {
                state.error = caption("Check the bid and balance");
                break;
            }
            bidAtAuction(world, id, amount, kind == Buyout ? BidKind::Buyout : BidKind::Offer);
        }
        requestAuctionPage(page);
        break;
    }
    }
    updateAuction();
}

void ClientHud::updateAuction() {
    auto* main = window(Window::Auction);
    auto& state = auction_;
    if (!live(main))
        return;
    auto& world = *run_->world();
    const auto& hall = world.catalogues();
    if (world.npc().activeAuction().isEmpty()) {
        closeAuctionInput();
        state.session.reset();
        return;
    }
    auto& binding = run_->binding();
    if (state.session != world.npc().auctionSession()) {
        // A new conversation reuses the installed widgets, but none of the last session's inputs.
        state = AuctionPanel{.session = world.npc().auctionSession(),
                             .preview = state.preview,
                             .fields = std::move(state.fields),
                             .lines = state.lines};
        for (auto* field : state.fields)
            if (live(field))
                setField(binding, field, {});
    }
    requestAuctionProperties(world);
    // A Lua handler or another HUD can already have asked for a filtered
    // page. Seed the window only while the shared session has no result.
    if ((state.refresh || hall.searchPage() == 0) && !hall.auctionPending({Operation::Search, 0}))
        requestAuctionPage(state.wantedPage);
    auto* search = at(main, {"Search"});
    auto* list = at(main, {"List"});
    auto* selection = at(main, {"Selection"});
    auto* slot = at(selection, {"Slot"});
    const auto page = currentPage(hall);
    if (state.selected &&
        (!std::ranges::contains(page, *state.selected) || hall.lotDiscarded(*state.selected)))
        state.selected.reset();
    if (state.item && !canAuction(world, *state.item))
        state.item.reset();
    markup(at(main, {"Header", "HeaderText"}),
           clientHeading(caption("Auction — %1").arg(world.npc().activeAuction())));
    selectTabs(std::array{at(main, {"TabAll"}), at(main, {"TabBids"}), at(main, {"TabOwner"})},
               std::to_underlying(state.tab));
    show(search, state.tab == AuctionTab::Search);
    for (std::size_t i = 0; i < kColumns.size(); ++i) {
        auto* marker = at(list, {"Categories", std::format("{}Icon", kColumns.at(i))});
        show(marker, std::cmp_equal(state.sort, i));
        if (live(marker))
            binding.registry().setVariant(*marker, state.descending ? 1 : 0);
    }
    text(at(search, {"DressSlot", "TextLine"}),
         state.dress ? QString::fromLatin1(kDressSlotNames.at(std::to_underlying(*state.dress)))
                     : caption("Any slot"));
    text(at(search, {"Class", "TextLine"}),
         state.itemClass.isEmpty() ? caption("Any class") : state.itemClass);
    for (std::size_t i = 0; i < state.qualities.size(); ++i) {
        const auto quality = state.qualities.at(i);
        text(at(search, {kFilters.at(i + 2), "TextLine"}),
             quality
                 ? QString::fromLatin1(kItemQualityNames.at(std::to_underlying(*quality))).mid(13)
             : i == 0 ? caption("Min quality")
                      : caption("Max quality"));
    }
    const auto money = [&](Widget* panel, std::int64_t amount) {
        const auto parts = coins(amount);
        for (std::size_t i = 0; i < kCoins.size(); ++i)
            markup(at(panel, {kCoins.at(i)}), clientHeading(QString::number(parts.at(i))));
    };
    money(at(main, {"Money"}), world.settings().money);
    const auto icon = [&](Slot& cell, const FixtureItem* item) {
        if (!live(cell.icon))
            return;
        const auto* texture = item && resolveTexture_ && !item->imageRef.isEmpty()
                                  ? resolveTexture_(item->imageRef.toStdString())
                                  : nullptr;
        binding.textures().set(*cell.icon, texture);
        show(cell.icon, texture != nullptr);
        text(cell.count, {});
    };
    state.rows.clear();
    const auto limit = page.size() > kRows ? page.size() - kRows : 0;
    state.offset = std::clamp(state.offset, 0, static_cast<int>(limit));
    const auto visible = page.subspan(static_cast<std::size_t>(state.offset));
    for (std::size_t i = 0; i < kRows; ++i) {
        auto* line = at(list, {std::format("SlotFrame{:02}", i + 1), "Line"});
        const auto* id = atOrNull(visible, i);
        const auto* lot = id ? hall.lot(*id) : nullptr;
        show(line, lot != nullptr && !hall.lotDiscarded(*id));
        if (!lot)
            continue;
        state.rows.push_back(*id);
        const auto* item = listing(world.items(), *lot);
        icon(state.lines.at(i), item);
        if (const auto* control = at(line, {"Button"}))
            binding.registry().setVariant(*control, state.selected == *id ? 1 : 0);
        text(at(line, {"Name"}), lot->itemName);
        text(at(line, {"Level"}), item ? QString::number(item->level) : QString{});
        const auto minutes = lot->expiresAtMs && *lot->expiresAtMs > world.nowMs()
                                 ? (*lot->expiresAtMs - world.nowMs()) / kMinute
                                 : 0;
        text(at(line, {"Time"}),
             lot->expiresAtMs ? caption("%1 min").arg(minutes) : QStringLiteral("—"));
        text(at(line, {"BidName"}), lot->bidderName);
        text(at(line, {"BuyOutName"}), lot->sellerName);
        money(at(line, {"MoneyBid"}), std::max(lot->startPrice, lot->currentBid));
        show(at(line, {"MoneyBuyOut"}), lot->buyoutPrice > 0);
        money(at(line, {"MoneyBuyOut"}), lot->buyoutPrice);
    }
    const auto* lot = state.selected ? hall.lot(*state.selected) : nullptr;
    const auto* item = state.item ? world.items().find(*state.item)
                       : lot      ? listing(world.items(), *lot)
                                  : nullptr;
    const bool own = lot != nullptr && lot->sellerName == world.avatar().name;
    const bool creating = state.item.has_value();
    icon(state.preview, item);
    text(at(slot, {"Name"}), lot    ? lot->itemName
                             : item ? item->name
                                    : caption("Drop a bag item here"));
    text(at(slot, {"Level"}), item ? QString::number(item->level) : QString{});
    show(at(slot, {"DropDownTime"}), creating);
    text(at(slot, {"DropDownTime", "TextLine"}), caption("%1 h").arg(state.duration));
    show(at(slot, {"MoneyEditBid"}), creating || (lot != nullptr && !own));
    show(at(slot, {"MoneyEditBuyOut"}), creating);
    if (editingAuction() && !shown(run_->focusedWidget()))
        closeAuctionInput();
    show(at(slot, {"MoneyBuyOut"}), lot != nullptr && lot->buyoutPrice > 0);
    if (lot)
        money(at(slot, {"MoneyBuyOut"}), lot->buyoutPrice);
    show(at(selection, {"ButtonCreate"}), creating);
    show(at(selection, {"ButtonCancel"}), own);
    show(at(selection, {"ButtonBid"}), lot != nullptr && !own);
    show(at(selection, {"ButtonBuyOut"}), lot != nullptr && !own && lot->buyoutPrice > 0);
    auto* indicator = at(list, {"PageSelect", "PageSelect"});
    const auto pageNumber = QStringLiteral("%1/%2").arg(hall.searchPage()).arg(pages(hall));
    if (indicator && fieldValue(binding, indicator) != pageNumber)
        setField(binding, indicator, pageNumber);
    auto status = caption("Lots found: %1").arg(hall.searchMatches().size());
    if (!hall.auctionPropertiesReady())
        status = world.nowMs() < hall.auctionPropertiesRetryAt()
                     ? caption("Retrying auction settings…")
                     : caption("Loading auction settings…");
    else if (hall.auctionPending({Operation::Search, 0}))
        status = caption("Searching…");
    if (!state.error.isEmpty())
        status = state.error;
    markup(at(list, {"StatusBar", "Label"}), clientHeading(status));
}

} // namespace aoui::emu
