#include <algorithm>
#include <cstdint>
#include <optional>
#include <ranges>
#include <utility>

#include "emu/event_payload.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"

namespace aoui::emu {
namespace {

[[nodiscard]] Ascii lootAction() {
    return {.text = QStringLiteral("ENUM_TakeItemActionType_Loot")};
}

void announceOpenState(WorldHost& world) {
    world.refreshContextActions();
    world.fireEvent("EVENT_LOOT_BAG_OPEN_STATE_CHANGED",
                    EventPayload{}.set("customFilter", std::int64_t{0}));
}

} // namespace

std::optional<SlotId> WorldHost::lootSource() const {
    if (lootOwner_)
        return roster_.exists(*lootOwner_) ? lootOwner_ : std::nullopt;
    return roster_.uniqueUnitNamed(settings().loot.source);
}

bool WorldHost::lootAvailable() const {
    if (!items_.hasLoot())
        return false;
    if (settings().loot.source.isEmpty())
        return true;
    const auto source = lootSource();
    const auto* unit = source ? roster_.find(*source) : nullptr;
    return unit != nullptr && unit->unit.dead;
}

bool WorldHost::openLootBag() {
    if (!lootAvailable() || !items_.openLootBag())
        return false;
    announceOpenState(*this);
    return true;
}

void WorldHost::closeLootBag() {
    if (items_.closeLootBag())
        announceOpenState(*this);
}

void WorldHost::announceLootAvailability() {
    refreshContextActions();
    const bool available = lootAvailable();
    if (std::exchange(lootAnnounced_, available) != available)
        fireEvent(available ? "EVENT_LOOT_BAG_APPEARED" : "EVENT_LOOT_BAG_DISAPPEARED",
                  EventPayload{}.set("lootBagId", SubjectRef{.subject = LootBagRef{}}));
}

void WorldHost::freeLoot(ItemId item) {
    if (!items_.addFreeLoot(item))
        return;
    announceLootAvailability();
    // A source-less fixture has no corpse to interact with.
    if (settings().loot.source.isEmpty() && items_.openLootBag())
        announceOpenState(*this);
    fireEvent("EVENT_LOOT_BAG_CHANGED");
    refreshContextActions();
}

void WorldHost::announceLootRemoved(std::optional<int> lootSlot) {
    // Close before delivering any receipt. The first Lua handler may itself
    // close the bag or settle another roll and put an item back in it.
    if (!items_.hasLoot())
        closeLootBag();
    announceLootAvailability();
    if (lootSlot)
        fireEvent("EVENT_LOOT_BAG_ITEM_DISAPPEARED",
                  EventPayload{}.set("index", std::int64_t{*lootSlot}));
    else
        fireEvent("EVENT_LOOT_BAG_MONEY_DISAPPEARED");
    fireEvent("EVENT_LOOT_BAG_CHANGED");
    refreshContextActions();
}

bool WorldHost::takeLootMoney() {
    const auto amount = items_.lootMoney();
    if (!items_.lootBagOpen() || !lootAvailable() || amount <= 0 || !changeMoney(amount))
        return false;
    items_.clearLootMoney();
    announceLootRemoved(std::nullopt);
    announceMoney();
    fireEvent("EVENT_AVATAR_MONEY_TAKEN",
              EventPayload{}.set("money", amount).set("actionType", lootAction()));
    return true;
}

bool WorldHost::takeLootItem(int slot) {
    if (!items_.lootBagOpen() || !lootAvailable())
        return false;
    const auto& contents = items_.lootContents();
    const auto found = contents.find(slot);
    return found != contents.end() && receiveLoot(found->second, slot);
}

bool WorldHost::awardLoot(ItemId item, SlotId winner) {
    if (!items_.find(item) || items_.placementOf(item) ||
        std::ranges::contains(items_.lootContents() | std::views::values, item))
        return false;
    if (winner == roster_.avatarId())
        return receiveLoot(item, std::nullopt);
    // A results handler can remove the winner before the receipt. The
    // award is final, but the optional ObjectId can no longer be supplied.
    EventPayload receipt;
    if (roster_.exists(winner))
        receipt.set("playerId", ObjectRef{.unit = winner});
    fireEvent("EVENT_AVATAR_ITEM_TAKEN_BY_GROUPMATE",
              receipt.set("itemObject", ValuedItem{.item = item}).set("actionType", lootAction()));
    return true;
}

bool WorldHost::receiveLoot(ItemId item, std::optional<int> lootSlot) {
    constexpr auto bag = ItemContainer::Inventory;
    constexpr auto slotType = static_cast<std::int64_t>(bag);
    const auto* entry = items_.find(item);
    const auto destination = items_.firstFreeSlot(bag);
    if (!entry || entry->count <= 0 || !destination || items_.placementOf(item) ||
        !withinOwnershipLimit(items_, *entry, entry->count))
        return false;

    // Transfer the entire stack under its original id. Snapshot the name
    // before notifying Lua, which may change the item catalogue.
    const auto sysName = entry->sysName;
    items_.place(bag, *destination, item);
    if (!lootSlot)
        refreshContextActions();
    if (lootSlot) {
        items_.removeLootItem(*lootSlot);
        announceLootRemoved(lootSlot);
    }
    fireEvent("EVENT_CONTAINER_ITEM_ADDED",
              EventPayload{}
                  .set("ownerId", ObjectRef{.unit = roster_.avatarId()})
                  .set("slotType", slotType)
                  .set("slot", std::int64_t{*destination})
                  .set("itemId", ItemObjectRef{.item = item})
                  .set("sysName", Ascii{.text = sysName})
                  .set("isNewItem", true));
    fireEvent("EVENT_CONTAINER_CHANGED", EventPayload{}.set("slotType", slotType));
    announceItems("EVENT_INVENTORY_CHANGED");
    fireEvent(
        "EVENT_AVATAR_ITEM_TAKEN",
        EventPayload{}.set("itemObject", ValuedItem{.item = item}).set("actionType", lootAction()));
    return true;
}

} // namespace aoui::emu
