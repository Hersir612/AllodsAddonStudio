#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

#include <QString>

struct lua_State;

namespace aoui::emu {

class LuaVm;
class ItemWorld;
class WorldHost;
struct FixtureItem;
struct FixtureItemBonus;
enum class SlotId : std::uint32_t;
enum class DressSlot : std::uint8_t;
enum class ItemContainer : std::uint8_t;
enum class ItemId : std::uint32_t;

void pushItemBonus(lua_State* L, const FixtureItemBonus& bonus);
void addItemBonus(FixtureItemBonus& total, const FixtureItemBonus& bonus);
[[nodiscard]] std::optional<ItemId> equipmentItem(WorldHost& world, SlotId wearer,
                                                  ItemContainer container, DressSlot slot);

[[nodiscard]] bool availableForCraft(const ItemWorld& items, ItemId id, int quantity);

struct InventoryAllocation {
    int slot = 0;
    int count = 0;
};

[[nodiscard]] bool stackable(const FixtureItem& held, const FixtureItem& incoming, int remaining);

// The output is a copy because adding the first stack can move the original.
void applyInventoryPlan(ItemWorld& items, const std::map<ItemId, int>& costs, FixtureItem output,
                        std::span<const InventoryAllocation> plan);

// Costs describe validated withdrawals that will happen before delivery.
[[nodiscard]] std::vector<InventoryAllocation>
allocateInventory(const ItemWorld& items, const FixtureItem& incoming, int count,
                  std::optional<int> destination, const std::map<ItemId, int>& costs);

[[nodiscard]] std::vector<InventoryAllocation> planCraftDelivery(const WorldHost& world,
                                                                 const std::map<ItemId, int>& costs,
                                                                 ItemId product, int quantity);

[[nodiscard]] bool canCollectDice(const WorldHost& world);

[[nodiscard]] bool withinOwnershipLimit(const ItemWorld& items, const FixtureItem& item,
                                        std::int64_t incoming);

// A reference from a catalogue, not an ObjectId. Older fixtures only name a
// kind; a reference taken from a concrete item can always supply its exact key.
struct NamedItemResource {
    QString sysName{};
    QString resourceId{};
    QString name{};
};
void pushNamedItemResourceId(lua_State* L, const NamedItemResource& ref);

// itemLib.*, containerLib.* and the item half of unit.*/avatar.*, plus the four
// enum families they report with (ITEM_CONT_..., DRESS_SLOT_...,
// ITEM_QUALITY_..., ITEM_BINDING_...).
//
// It is a file of its own rather than more of host_world.cpp for the reason the
// world file already gives: what is in a bag is a subsystem, with its own
// identities and its own enums, and the constants have to be declared by
// whatever answers with them. Called from WorldHost::install(), after the host
// pointer is in the registry and before the read guards go up.
void installItemLibraries(LuaVm& vm);

} // namespace aoui::emu
