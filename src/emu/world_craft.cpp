#include "emu/world_craft.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <utility>

#include <QString>

#include "emu/world_items.h"

namespace aoui::emu {

const FixtureForgeRecipe* CraftWorld::forgeRecipe(const QString& sysName) const {
    const auto at = std::ranges::find(forge_, sysName, &FixtureForgeRecipe::sysName);
    return at == forge_.end() ? nullptr : &*at;
}

const FixtureDiceRecipe* CraftWorld::diceRecipe(const QString& sysName) const {
    const auto at = std::ranges::find(dice_, sysName, &FixtureDiceRecipe::sysName);
    return at == dice_.end() ? nullptr : &*at;
}

// ---- the reforge sequence ---------------------------------------------------
// Each of the four steps refuses unless the one before it happened. That is not
// defensive coding, it is the answer: every one of them returns a success flag,
// and an addon that calls MakeReforge without a recipe has to be told false --
// answering true would have it wait for variants that never come.

bool CraftWorld::setReforgeRecipe(const QString& recipeSysName, ItemId item, ItemWorld& items) {
    if (recipeSysName.isEmpty())
        return false;
    // A new recipe abandons whatever was half-built, exactly as the client's
    // panel does when the player picks a different modification.
    items.endReforge(std::nullopt);
    reforge_ = ReforgeSitting{
        .stage = ReforgeStage::RecipeSet, .recipeSysName = recipeSysName, .item = item};
    return true;
}

bool CraftWorld::putReforgeComponent(int slot, std::optional<ItemId> item) {
    if (reforge_.stage != ReforgeStage::RecipeSet || slot < 0 || slot >= kReforgeSlots)
        return false;
    if (!item)
        reforge_.components.erase(slot);
    else
        reforge_.components.insert_or_assign(slot, *item);
    return true;
}

bool CraftWorld::makeReforge(ItemWorld& items) {
    if (reforge_.stage != ReforgeStage::RecipeSet || reforge_.components.empty())
        return false;
    if (!items.find(reforge_.item))
        return false;
    // The preview items are real objects, held outside inventory until chosen.
    const auto source = *items.find(reforge_.item);
    constexpr int kVariants = 3;
    reforge_.variants.clear();
    for (int at = 1; at <= kVariants; ++at) {
        auto variant = source;
        variant.sysName += QStringLiteral("_Reforged%1").arg(at);
        variant.resourceId = variant.sysName;
        variant.resourceIntId = 0;
        const auto id = items.previewReforge(std::move(variant));
        if (!id) {
            items.endReforge(std::nullopt);
            reforge_.variants.clear();
            return false;
        }
        reforge_.variants.push_back(*id);
    }
    reforge_.stage = ReforgeStage::Rolled;
    return true;
}

bool CraftWorld::finishReforge(int choice, ItemWorld& items) {
    if (reforge_.stage != ReforgeStage::Rolled)
        return false;
    // "если 0 - то отказаться от результатов" -- and any other index has to name
    // a variant that exists, or the sitting would end on a choice nobody made.
    if (choice < 0 || std::cmp_greater(choice, reforge_.variants.size()))
        return false;
    std::optional<ItemId> selected;
    if (choice > 0)
        selected = reforge_.variants.at(static_cast<std::size_t>(choice - 1));
    items.endReforge(selected);
    reforge_ = ReforgeSitting{};
    return true;
}

// ---- the dice mini-game -----------------------------------------------------

const FixtureDiceRecipe* CraftWorld::matchingRecipe() const {
    // Lua can put the components on the board without picking a row in the
    // client. Resolve the first full match in book order in both paths.
    const auto& board = dice_game_.placed;
    if (board.empty() || !std::cmp_equal(board.size(), diceSlots_))
        return nullptr;
    for (const auto& recipe : dice_) {
        if (!recipe.sysName.isEmpty() &&
            std::ranges::equal(recipe.components, board | std::views::values, {}, std::identity{},
                               &Material::sysName))
            return &recipe;
    }
    return nullptr;
}

void CraftWorld::dealDice(const FixtureDiceRecipe& recipe, std::map<int, int> rolled) {
    dice_game_.rerollsLeft =
        diceGameStarted() ? dice_game_.rerollsLeft - 1 : std::max(0, diceRerolls_);
    dice_game_.recipeSysName = recipe.sysName;
    dice_game_.dices = std::move(rolled);
}

bool CraftWorld::lockDie(int slot, Lock lock) {
    if (!dice_game_.dices.contains(slot))
        return false;
    auto& held = dice_game_.locked;
    if (lock == Lock::Clear)
        return std::erase(held, slot) != 0;
    if (std::ranges::contains(held, slot) || std::cmp_greater_equal(held.size(), maxLockedDices_))
        return false;
    held.push_back(slot);
    return true;
}

int CraftWorld::inspiration(const FixtureDiceRecipe& recipe) const {
    return spent_.contains(recipe.sysName) ? 0 : std::max(0, recipe.inspiration);
}

bool CraftWorld::diceUseInspiration() {
    const auto* recipe = diceRecipe(dice_game_.recipeSysName);
    if (!recipe || !diceGameStarted() || inspiration(*recipe) == 0)
        return false;
    spent_.insert(recipe->sysName);
    return true;
}

CraftWorld::Product CraftWorld::diceProduct() const {
    const auto* recipe = diceRecipe(dice_game_.recipeSysName);
    if (!recipe || dice_game_.dices.empty())
        return {};
    for (const auto& result : recipe->results) {
        if (!std::ranges::all_of(dice_game_.dices | std::views::values,
                                 [&](int value) { return value == result.diceValue; }))
            continue;
        const auto count =
            std::int64_t{result.resultQuantity} + (rerollsLeft() > 0 ? result.bonusQuantity : 0);
        if (result.resultQuantity <= 0 || result.bonusQuantity < 0 || !std::in_range<int>(count))
            return {};
        return {.sysName = result.itemSysName, .count = static_cast<int>(count)};
    }
    return {.sysName = recipe->defaultItemSysName, .count = recipe->resultQuantity};
}

} // namespace aoui::emu
