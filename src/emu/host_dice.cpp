#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <utility>

#include <QScopedValueRollback>
#include <QString>

#include "emu/event_payload.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/resource_ids.h"
#include "emu/world_craft.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"

namespace aoui::emu {
namespace {
using enum WorldHost::DiceCommand;
using enum ItemContainer;

// The same stack can supply several material slots. A replacement releases
// its old reservation before checking the new count.
[[nodiscard]] bool reserveMaterial(const ItemWorld& items, const CraftWorld::Material& part,
                                   std::map<ItemId, int>& costs) {
    if (!part.item || part.count <= 0)
        return false;
    const auto id = *part.item;
    const auto* held = items.find(id);
    if (!held || held->sysName != part.sysName || !availableForCraft(items, id, part.count))
        return false;
    auto& reserved = costs[id];
    if (part.count > held->count - reserved)
        return false;
    reserved += part.count;
    return true;
}

[[nodiscard]] bool fits(const WorldHost& world, int slot, const CraftWorld::Material& part) {
    std::map<ItemId, int> costs;
    for (const auto& [at, placed] : world.craft().dicePlacedItems())
        if (at != slot && placed.item == part.item &&
            !reserveMaterial(world.items(), placed, costs))
            return false;
    return reserveMaterial(world.items(), part, costs);
}

[[nodiscard]] const char* commandName(WorldHost::DiceCommand command) {
    switch (command) {
    case PutItem:
    case Place:
        return "PutItem";
    case EmptySlot:
        return "EmptySlot";
    case Open:
    case StartGame:
        return "StartGame";
    case Lock:
    case Reroll:
        return "Reroll";
    case UseInspiration:
        return "UseInspiration";
    case FinishGame:
        return "FinishGame";
    case CancelGame:
        return "CancelGame";
    }
    return "";
}
} // namespace

bool canCollectDice(const WorldHost& world) {
    if (!world.inventoryItem(world.settings().craftTool))
        return false;
    const auto& craft = world.craft();
    const auto result = craft.diceProduct();
    const auto sample = world.craftSample(result.sysName);
    std::map<ItemId, int> costs;
    for (const auto& part : craft.dicePlacedItems() | std::views::values)
        if (!reserveMaterial(world.items(), part, costs))
            return false;
    return sample && !planCraftDelivery(world, costs, *sample, result.count).empty();
}

std::optional<ItemId> WorldHost::availableMaterial(const QString& name, int slot) const {
    for (const auto& [cell, id] : items_.contentsOf(Inventory)) {
        const auto* item = items_.find(id);
        if (item && item->sysName == name && fits(*this, slot, {.sysName = name, .item = id}))
            return id;
    }
    return {};
}

void WorldHost::announceDice(const char* event, EventPayload payload) {
    const auto& skill = workshop() ? settings().craftSkill : workshopSkill();
    if (!skill.isEmpty()) {
        const auto& info = resources().intern(ResourceKind::Skill, skill,
                                              ResourceInfo{.name = skill, .sysName = skill});
        payload.set("skillId", ResourceRef{.kind = ResourceKind::Skill, .info = &info});
    }
    fireEvent(event, payload);
}

void WorldHost::announceCraftPrepared(CraftEntry entry) {
    EventPayload fields;
    fields.set("isInitial", entry == CraftEntry::Initial);
    if (const auto tool = inventoryItem(settings().craftTool))
        fields.set("tool", ItemObjectRef{.item = *tool});
    announceDice("EVENT_DICE_CRAFT_PREPARED", fields);
}

void WorldHost::openCraft() {
    playDice({.command = Open});
}
void WorldHost::cancelDice() {
    playDice({.command = CancelGame});
}

void WorldHost::playDice(DiceMove move) {
    // Defer Lua writes made during fan-out so every VM sees the same board.
    // Bound a pathological pair of handlers which place and remove forever.
    constexpr std::size_t kMaxMoves = 128;
    if (pendingDice_.size() >= kMaxMoves)
        return;
    pendingDice_.push_back(std::move(move));
    if (handlingDice_)
        return;
    const QScopedValueRollback sending(handlingDice_, true);
    for (std::size_t i = 0; i < kMaxMoves && !pendingDice_.empty(); ++i) {
        const auto current = std::move(pendingDice_.front());
        pendingDice_.pop_front();
        applyDice(current);
    }
    pendingDice_.clear();
}

void WorldHost::applyDice(const DiceMove& move) {
    const auto command = move.command;
    if (command == Open) {
        if (workshop() && !craft_.diceActive() && !craft_.diceRecipes().empty() &&
            !alchemyActive() && !settings().craftSkill.isEmpty() &&
            inventoryItem(settings().craftTool)) {
            craft_.openDice();
            setWorkshopSkill(settings().craftSkill);
            announceCraftPrepared(CraftEntry::Initial);
        }
        return;
    }
    if ((workshop() && !craft_.diceActive()) || craft_.diceRecipes().empty())
        return;

    auto reported = command;
    const auto fail = [&] {
        if (workshop())
            announceDice("EVENT_DICE_CRAFT_CMD_FAILED",
                         EventPayload{}.set(
                             "cmdType", Ascii{.text = QStringLiteral("ENUM_DiceCraftCmdType_") +
                                                      QString::fromLatin1(commandName(reported))}));
    };
    const auto slot = move.slot;
    if (command == CancelGame) {
        craft_.cancelDice();
        setWorkshopSkill({});
        announceDice("EVENT_DICE_CRAFT_CANCELED");
        return;
    }
    if (workshop() && command != EmptySlot &&
        (alchemyActive() || !inventoryItem(settings().craftTool)))
        return fail();
    if (command == UseInspiration) {
        if (!craft_.diceUseInspiration())
            fail();
        else if (!workshop())
            announceDice("EVENT_DICE_CRAFT_SCORE_CHANGED");
        return;
    }
    if (command == Lock) {
        // A lock affects the next roll only. There is no Lua failure enum for it.
        static_cast<void>(craft_.lockDie(slot, move.lock));
        return;
    }
    if (command == PutItem || command == Place || command == EmptySlot) {
        if (craft_.diceGameStarted() || slot < 0 || slot >= craft_.diceSlots())
            return fail();
        EventPayload changed;
        changed.set("slot", std::int64_t{slot});
        if (command == EmptySlot) {
            if (!craft_.dicePlacedItems().contains(slot))
                return;
            craft_.diceEmptySlot(slot);
        } else {
            const auto& part = move.material;
            if (part.sysName.isEmpty() || part.count <= 0 ||
                (workshop() && !fits(*this, slot, part)))
                return fail();
            craft_.putMaterial(slot, part);
            if (part.item)
                changed.set("itemId", ItemObjectRef{.item = *part.item});
        }
        announceDice("EVENT_DICE_CRAFT_SLOT_CHANGED", changed);
        // Keep the existing Lua path: a matching final component starts play.
        // On the native form the user explicitly presses Start.
        if (command != PutItem || !craft_.matchingRecipe())
            return;
        reported = StartGame;
        if (workshop() && !inventoryItem(settings().craftTool))
            return fail();
    }
    const auto* recipe = craft_.matchingRecipe();
    if (!recipe || (!move.recipe.isEmpty() && recipe->sysName != move.recipe) ||
        ((command == Reroll || command == FinishGame) != craft_.diceGameStarted()))
        return fail();
    std::map<ItemId, int> costs;
    if (workshop()) {
        for (const auto& part : craft_.dicePlacedItems() | std::views::values)
            if (!reserveMaterial(items_, part, costs)) {
                announceDice("EVENT_DICE_CRAFT_NOT_ENOUGH_COMPONENTS");
                return fail();
            }
    }
    if (command == FinishGame) {
        const auto result = craft_.diceProduct();
        const auto sample = craftSample(result.sysName);
        if (!sample || !completeCraft(costs, *sample, result.count))
            return fail();
        craft_.clearDice();
        announceItems("EVENT_INVENTORY_CHANGED");
        announceDice("EVENT_DICE_CRAFT_FINISHED");
        // An inventory or finish handler can put away the tool.
        if (inventoryItem(settings().craftTool))
            announceCraftPrepared(CraftEntry::Repeat);
        else
            cancelDice();
        return;
    }

    const auto& faces = craft_.diceValues();
    if (faces.empty() || !std::in_range<int>(faces.size()) ||
        (command == Reroll && (craft_.rerollsLeft() <= 0 || craft_.diceLockedSlots().size() ==
                                                                craft_.diceCurrentDices().size())))
        return fail();
    auto rolled = craft_.diceCurrentDices();
    const int last = static_cast<int>(faces.size()) - 1;
    for (int i = 0; i < craft_.diceSlots(); ++i) {
        if (std::ranges::contains(craft_.diceLockedSlots(), i))
            continue;
        const auto* face = atOrNull(faces, randomBetween(0, last));
        if (!face)
            return fail();
        rolled[i] = *face;
    }
    craft_.dealDice(*recipe, std::move(rolled));
    CraftDice dice;
    for (const int face : craft_.diceCurrentDices() | std::views::values)
        dice.values.push_back(face);
    announceDice("EVENT_DICE_CRAFT_STATUS_CHANGED",
                 EventPayload{}
                     .set("rerollsLeft", std::int64_t{craft_.rerollsLeft()})
                     .set("dices", std::move(dice))
                     .set("isCurced", false));
}
} // namespace aoui::emu
