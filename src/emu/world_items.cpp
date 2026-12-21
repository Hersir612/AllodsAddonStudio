#include "emu/world_items.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <utility>
#include <vector>

#include "base/contracts.h"
#include "base/narrow_number.h"
#include "emu/indexing.h"
#include "emu/world_roster.h"

namespace aoui::emu {
namespace {

// One empty map, handed back for every container a fixture never mentioned, so
// that contentsOf() can return a reference and a caller can iterate it without
// asking whether the container exists first.
const std::map<int, ItemId>& noSlots() {
    static const std::map<int, ItemId> kEmpty;
    return kEmpty;
}

} // namespace

ItemId ItemWorld::add(FixtureItem item) {
    if (item.resourceId.isEmpty())
        item.resourceId = item.sysName;
    AOUI_EXPECTS(items_.size() <= nextPreview_);
    items_.push_back(std::move(item));
    return static_cast<ItemId>(items_.size() - 1);
}

std::optional<ItemId> ItemWorld::previewReforge(FixtureItem item) {
    // Leave room for a permanent catalogue entry even at the id limit.
    if (items_.size() >= nextPreview_)
        return std::nullopt;
    const auto id = static_cast<ItemId>(nextPreview_--);
    previews_.emplace(id, std::move(item));
    return id;
}

void ItemWorld::endReforge(std::optional<ItemId> selected) {
    if (selected) {
        const auto permanent = add(std::move(previews_.at(*selected)));
        // Keep both directions. The high id is public, the low index is
        // internal to entries() and must never resolve to a second identity.
        promoted_.emplace(*selected, index(permanent));
        promoted_.emplace(permanent, index(*selected));
    }
    previews_.clear();
}

void ItemWorld::load(const std::vector<FixtureContainer>& containers,
                     const std::vector<FixtureEquipment>& equipment) {
    for (const FixtureContainer& container : containers) {
        // The stated size wins over the slots, and a slot past it is still
        // stored: a fixture that contradicts itself is a fixture bug, and
        // silently dropping half of it would hide the bug rather than the
        // contradiction.
        sizes_[container.slotType] = std::max(0, container.size);
        for (const auto& [slot, item] : container.filled)
            contents_[container.slotType][slot] = add(item);
    }
    for (const FixtureEquipment& worn : equipment) {
        auto& wardrobe = worn.owner.isEmpty() ? wardrobe_ : inspectedWardrobes_[worn.owner];
        for (const auto& [slot, item] : worn.worn)
            wardrobe[worn.slotType][slot] = add(item);
    }
}

const FixtureItem* ItemWorld::find(ItemId id) const {
    if (const auto preview = previews_.find(id); preview != previews_.end())
        return &preview->second;
    const auto mapped = promoted_.find(id);
    return atOrNull(items_, mapped == promoted_.end() ? index(id) : mapped->second);
}

FixtureItem* ItemWorld::find(ItemId id) {
    if (const auto preview = previews_.find(id); preview != previews_.end())
        return &preview->second;
    const auto mapped = promoted_.find(id);
    return atOrNull(items_, mapped == promoted_.end() ? index(id) : mapped->second);
}

const FixtureItem* ItemWorld::findBySysName(const QString& sysName) const {
    const auto at = std::ranges::find(items_, sysName, &FixtureItem::sysName);
    return at == items_.end() ? nullptr : &*at;
}

const FixtureItem* ItemWorld::findByResourceId(const QString& resourceId) const {
    const auto at = std::ranges::find(items_, resourceId, &FixtureItem::resourceId);
    return at == items_.end() ? nullptr : &*at;
}

const FixtureItem* ItemWorld::uniqueResourceBySysName(const QString& sysName) const {
    const FixtureItem* first = nullptr;
    for (const FixtureItem& item : items_) {
        if (item.sysName != sysName)
            continue;
        if (first == nullptr)
            first = &item;
        else if (first->resourceId != item.resourceId)
            return nullptr;
    }
    return first;
}

std::optional<ItemId> ItemWorld::idBySysName(const QString& sysName) const {
    const auto at = std::ranges::find(items_, sysName, &FixtureItem::sysName);
    if (at == items_.end())
        return std::nullopt;
    const auto slot = static_cast<ItemId>(std::distance(items_.begin(), at));
    const auto mapped = promoted_.find(slot);
    return mapped == promoted_.end() ? slot : static_cast<ItemId>(mapped->second);
}

void ItemWorld::place(ItemContainer container, int slot, ItemId id) {
    contents_[container][slot] = id;
}

std::optional<int> ItemWorld::firstFreeSlot(ItemContainer container) const {
    // Within the container's stated size, because a bag does not grow to hold
    // one more thing -- a full bag is a real state, and the client refuses.
    const int size = sizeOf(container);
    const std::map<int, ItemId>& inside = contentsOf(container);
    for (int slot = 0; slot < size; ++slot)
        if (!inside.contains(slot))
            return slot;
    return std::nullopt;
}

int ItemWorld::sizeOf(ItemContainer container) const {
    if (container <= ItemContainer::EquipmentRitual3)
        return std::to_underlying(DressSlot::Undressable);
    const auto it = sizes_.find(container);
    return it == sizes_.end() ? 0 : it->second;
}

const std::map<int, ItemId>& ItemWorld::contentsOf(ItemContainer container) const {
    const auto it = contents_.find(container);
    return it == contents_.end() ? noSlots() : it->second;
}

int ItemWorld::countMatching(ItemContainer container,
                             std::function_ref<bool(const FixtureItem&)> matches) const {
    int total = 0;
    const auto countStack = [&](ItemId id) {
        if (const FixtureItem* const item = find(id); item != nullptr && matches(*item))
            total = base::addSaturating(total, item->count);
    };
    for (const ItemId id : contentsOf(container) | std::views::values)
        countStack(id);
    if (const auto worn = wardrobe_.find(container); worn != wardrobe_.end())
        for (const ItemId id : worn->second | std::views::values)
            countStack(id);
    return total;
}

std::optional<ItemId> ItemWorld::at(ItemContainer container, int slot) const {
    if (container <= ItemContainer::EquipmentRitual3 && slot >= 0 && slot < sizeOf(container))
        return worn(container, static_cast<DressSlot>(slot));
    const std::map<int, ItemId>& inside = contentsOf(container);
    const auto it = inside.find(slot);
    return it == inside.end() ? std::nullopt : std::optional<ItemId>(it->second);
}

std::optional<ItemId> ItemWorld::worn(ItemContainer container, DressSlot slot,
                                      const QString& owner) const {
    const auto target = inspectedWardrobes_.find(owner);
    if (!owner.isEmpty() && target == inspectedWardrobes_.end())
        return std::nullopt;
    const auto& wardrobe = owner.isEmpty() ? wardrobe_ : target->second;
    const auto byContainer = wardrobe.find(container);
    if (byContainer == wardrobe.end())
        return std::nullopt;
    const auto it = byContainer->second.find(slot);
    return it == byContainer->second.end() ? std::nullopt : std::optional<ItemId>(it->second);
}

std::optional<ItemWorld::Placement> ItemWorld::placementOf(ItemId id) const {
    for (const auto& [container, inside] : contents_)
        for (const auto& [slot, item] : inside)
            if (item == id)
                return Placement{.container = container, .slot = slot};
    for (const auto& [container, worn] : wardrobe_)
        for (const auto& [slot, item] : worn)
            if (item == id)
                return Placement{.container = container, .dress = slot};
    return std::nullopt;
}

void ItemWorld::detach(ItemId id) {
    for (auto& [container, inside] : contents_)
        std::erase_if(inside, [id](const auto& entry) { return entry.second == id; });
    for (auto& [container, worn] : wardrobe_)
        std::erase_if(worn, [id](const auto& entry) { return entry.second == id; });
}

ItemWorld::DressOutcome ItemWorld::equip(ItemId id, DressSlot slot) {
    const FixtureItem* const item = find(id);
    if (item == nullptr)
        return DressOutcome::NoSuchItem;
    // "Предмет должен находится в одном из контейнеров" -- and it must be a
    // thing that is worn at all, in the place it is worn.
    const auto fits = [](const FixtureItem& piece, DressSlot where) {
        return where != DressSlot::Undressable &&
               (piece.dressSlot == where || piece.compatibleSlots.contains(QString::fromLatin1(
                                                enumName(kDressSlotNames, where))));
    };
    const std::optional<Placement> from = placementOf(id);
    if (!from || !item->enabled || !fits(*item, slot))
        return DressOutcome::NotWearableThere;

    // Moving between compatible slots (e.g. two rings) swaps their occupants.
    // Refuse the entire move if the displaced piece cannot go back.
    const std::optional<ItemId> replaced = worn(ItemContainer::Equipment, slot);
    if (replaced && *replaced != id) {
        const auto* previous = find(*replaced);
        if (!previous || !previous->enabled || (from->dress && !fits(*previous, *from->dress)))
            return DressOutcome::NotWearableThere;
    }
    detach(id);
    wardrobe_[ItemContainer::Equipment][slot] = id;
    if (replaced && *replaced != id) {
        if (from->slot)
            contents_[from->container][*from->slot] = *replaced;
        else if (from->dress)
            wardrobe_[from->container][*from->dress] = *replaced;
    }
    return DressOutcome::Dressed;
}

bool ItemWorld::wearPowered(const QString& sysName, bool wear) {
    if (sysName.isEmpty())
        return false;
    const bool known = std::ranges::any_of(powered_.items, [&sysName](const auto& entry) {
        return entry.item == sysName || entry.inactiveItem == sysName;
    });
    if (!known)
        return false;
    const bool worn = powered_.equipped.contains(sysName);
    if (worn == wear)
        return false; // nothing changed, and the client announces nothing
    if (wear)
        powered_.equipped << sysName;
    else
        powered_.equipped.removeAll(sysName);
    return true;
}

// ---- the loot bag -----------------------------------------------------------

void ItemWorld::loadLoot(const FixtureLootBag& loot) {
    lootMoney_ = std::max<std::int64_t>(0, loot.money);
    lootSlots_ = std::max(0, loot.slotCount);
    for (const auto& [slot, item] : loot.filled) {
        // Even when slotCount was omitted, every accepted slot must be in
        // [0, slotCount) and the count must fit the API's signed int.
        if (slot < 0 || slot == std::numeric_limits<int>::max())
            continue;
        lootSlots_ = std::max(lootSlots_, slot + 1);
        loot_[slot] = add(item);
    }
    lootOpen_ = loot.open && hasLoot();
}

bool ItemWorld::openLootBag() {
    if (lootOpen_ || !hasLoot())
        return false;
    lootOpen_ = true;
    return true;
}

bool ItemWorld::addFreeLoot(ItemId item) {
    if (!find(item) || placementOf(item) || std::ranges::contains(loot_ | std::views::values, item))
        return false;
    // Fill the first hole without moving occupied slots. A sparse fixture
    // can declare INT_MAX slots, so only walk the occupied prefix.
    int slot = 0;
    for (const auto key : loot_ | std::views::keys) {
        if (key != slot)
            break;
        ++slot;
    }
    if (slot == std::numeric_limits<int>::max())
        return false;
    loot_.emplace(slot, item);
    lootSlots_ = std::max(lootSlots_, slot + 1);
    return true;
}

void ItemWorld::loadRolls(const FixtureLootRolls& rolls, const WorldRoster& roster) {
    greedNeedTimeMs_ = std::max<std::int64_t>(0, rolls.greedNeedTimeMs);
    lootGroups_ = rolls.groups;
    // A variant nothing lists is not in use, whatever the fixture says: the
    // catalogue is what SelectLootGroup may be handed, and the one in use has
    // to be one of them.
    lootGroup_ = lootGroups_.contains(rolls.group) ? rolls.group : QString();
    for (const FixtureLootRoll& roll : rolls.rolls) {
        auto item = roll.item;
        const int count = std::max(1, roll.count);
        item.count = count;
        item.stackLimit = std::max(item.stackLimit, count);
        LootRoll made{.item = addLoose(std::move(item)),
                      .count = count,
                      .greedNeed = roll.greedNeed,
                      .remainingMs = std::max<std::int64_t>(0, roll.remainingMs)};
        // Resolve names once. A second spelling of the same identity cannot
        // buy an extra roll, nor can a later spawn take a departed player's turn.
        std::set<SlotId> seen;
        for (const auto& [at, looter] : std::views::enumerate(roll.looters)) {
            const auto id = roster.uniqueUnitNamed(looter);
            if (!id || !seen.insert(*id).second)
                continue;
            const auto* member = roster.find(*id);
            if (!member || !member->unit.player)
                continue;
            const auto choice = roll.choices.value(at);
            made.looters.push_back(
                {.unit = *id,
                 .name = member->unit.name,
                 .choice = greedNeedChoiceNames().contains(choice) ? choice : QString{}});
        }
        rolls_.push_back(std::move(made));
    }
}

bool ItemWorld::selectLootGroup(const QString& sysName) {
    if (!lootGroups_.contains(sysName))
        return false;
    lootGroup_ = sysName;
    return true;
}

bool ItemWorld::closeLootBag() {
    if (!lootOpen_)
        return false;
    lootOpen_ = false;
    return true;
}

// ---- what a player does to an item ------------------------------------------

bool ItemWorld::unequip(ItemId id, std::optional<int> slot) {
    const auto* item = find(id);
    const std::optional<Placement> where = placementOf(id);
    // Only a WORN item can be taken off: one already in the bag has nowhere to
    // come from, and the client refuses.
    if (!item || !item->enabled || !where.has_value() || !where->dress.has_value())
        return false;
    // A slot outside the bag, or one already taken, is a refusal rather than a
    // swap: the card says "в указанную ячейку" and names no exchange. Checked
    // BEFORE the item is taken off, so a refusal leaves it exactly where it was
    // -- putting it back afterwards is two chances to put it back wrong.
    if (slot.has_value() && (*slot < 0 || *slot >= sizeOf(ItemContainer::Inventory) ||
                             at(ItemContainer::Inventory, *slot).has_value()))
        return false;
    // The same for "anywhere": a full bag refuses before the item comes off,
    // or it would come off into nowhere and the run would have lost it.
    const std::optional<int> into = slot.has_value() ? slot : firstFreeSlot(ItemContainer::Inventory);
    if (!into.has_value())
        return false;
    detach(id);
    place(ItemContainer::Inventory, *into, id);
    return true;
}

int ItemWorld::useItem(ItemId id, int count) {
    FixtureItem* const item = find(id);
    // Shelf and mail attachment ids can be inspected before they are owned.
    if (item == nullptr || count <= 0 || !item->canUse() || !placementOf(id))
        return 0;
    const int used = std::min(count, item->count);
    item->count -= used;
    // A stack used up is gone. Detaching rather than zeroing keeps the bag
    // honest: the client leaves an empty slot, not a stack of nothing.
    if (item->count <= 0)
        detach(id);
    return used;
}

bool ItemWorld::activate(ItemId id) {
    if (find(id) == nullptr || activated_.contains(id))
        return false;
    activated_.insert(id);
    return true;
}

bool ItemWorld::isActivated(ItemId id) const { return activated_.contains(id); }

bool ItemWorld::arrange(ItemContainer container, const std::map<int, int>& moves,
                        Packing packing) {
    // "Допустимые контейнеры: сумка, банковская ячейка" -- and nothing else,
    // which is a refusal and not a silent no-op.
    if (container != ItemContainer::Inventory && container != ItemContainer::Deposite)
        return false;
    const std::map<int, ItemId> before = contentsOf(container);
    // Two passes, and that is load-bearing: a SWAP names each slot as both a
    // source and a destination, so erasing a source inside the same loop that
    // writes destinations would clobber one of them. Every source empties
    // first, then every destination fills.
    std::map<int, ItemId> after = before;
    for (const auto& [into, from] : moves)
        after.erase(from);
    for (const auto& [into, from] : moves)
        if (const auto found = before.find(from); found != before.end())
            after[into] = found->second;
    if (packing == Packing::Compact) {
        // "производить ли компактинг ... пустых слотов": the holes close and
        // everything slides to the front, keeping the order it ended in.
        std::map<int, ItemId> packed;
        int at = 0;
        for (const auto& [slot, item] : after)
            packed[at++] = item;
        after = std::move(packed);
    }
    // Compaction can move a busy stack even if no move named its slot.
    // Check both directions to reject overwrites and duplicate sources too.
    const auto movesBusyItem = [this](const auto& from, const auto& to) {
        return std::ranges::any_of(from, [&](const auto& entry) {
            const auto* item = find(entry.second);
            if (!item || item->enabled)
                return false;
            const auto at = to.find(entry.first);
            return at == to.end() || at->second != entry.second;
        });
    };
    if (movesBusyItem(before, after) || movesBusyItem(after, before))
        return false;
    contents_[container] = std::move(after);
    return true;
}

std::int64_t ItemWorld::rollInterval(std::int64_t interval) const {
    for (const auto& roll : rolls_)
        if (!roll.resolved && roll.remainingMs > 0)
            interval = std::min(interval, roll.remainingMs);
    return interval;
}

void ItemWorld::tickTimers(std::int64_t deltaMs) {
    if (deltaMs <= 0)
        return;
    for (FixtureItem& item : items_) {
        if (item.stateCooldownMs > 0)
            item.stateCooldownMs = std::max<std::int64_t>(0, item.stateCooldownMs - deltaMs);
        if (item.temporaryRemainingMs > 0)
            item.temporaryRemainingMs =
                std::max<std::int64_t>(0, item.temporaryRemainingMs - deltaMs);
    }
    for (LootRoll& roll : rolls_)
        if (!roll.resolved && roll.remainingMs > 0)
            roll.remainingMs = std::max<std::int64_t>(0, roll.remainingMs - deltaMs);
}

} // namespace aoui::emu
