#pragma once

// The workshop: three crafting systems that share a library and share nothing
// else.
//
//   forge    -- a catalogue. Pick a recipe, pay, get the item. No state.
//   reforge  -- a SEQUENCE. Set a recipe, fill slots, roll, choose a variant.
//               Every step refuses until the one before it happened, which is
//               the whole reason it is modelled rather than answered.
//   dicecraft-- a mini-game. Items into slots, then dice that reroll, with
//               locked slots and inspiration spent to improve the odds.
//
// They are one file because they are one library, and three structs because a
// forge recipe, a reforge sitting and a dice sitting have no field in common.

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/world_items.h"

namespace aoui::emu {

// One entry of the forge catalogue. Components are named by sysName rather than
// held as bag ids for the reason a wardrobe piece is: a recipe's ingredient is
// a KIND of item, and resolving it to something in the bag would say the player
// already has it.
struct FixtureForgeRecipe {
    QString sysName;
    QString name;
    QString description;
    QString tierSysName;   // the ForgeResourceId this recipe sits under
    QString resultSysName; // what comes out
    QStringList resources; // sysNames of what goes in
    std::int64_t price = 0;
    // "available: boolean ... requirements: RequirementsTable or nil - если
    // available == false" -- the two go together, so a recipe that is available
    // must carry no requirement and one that is not must carry at least one.
    bool available = true;
    QStringList requirements;
    // "golden slots" recipes are a second catalogue read through their own two
    // functions, not a flag on the same list -- but they are the same records,
    // so one bool keeps them in one place.
    bool goldenSlots = false;
    struct AltCurrency {
        QString currencySysName;
        int count = 0;
    };
    std::vector<AltCurrency> altCurrencies;
};

// A recipe of the dice mini-game. Its results are the interesting part: all
// slots showing the same value gives a special item, anything else gives the
// default one.
struct FixtureDiceRecipe {
    QString sysName;
    QString name;
    QString description;
    QString defaultItemSysName;
    int score = 0;          // the skill level needed to learn it
    int resultQuantity = 1;
    int inspiration = 0;    // how much has been banked for this recipe
    QStringList components; // sysNames, in slot order
    struct Result {
        int diceValue = 0;
        QString itemSysName;
        int resultQuantity = 1;
        int bonusQuantity = 0;
    };
    std::vector<Result> results;
};

// What a reforge sitting can be doing. The order is the order of the calls:
// nothing is set, then a recipe is, then a roll has produced variants waiting
// to be accepted or thrown away.
enum class ReforgeStage : std::uint8_t { Idle, RecipeSet, Rolled };

class CraftWorld {
public:
    // "slot - number (int), идентификатор слота для reforge крафта (от 0 до 7)"
    // -- the range is the docs', so a slot outside it is refused rather than
    // growing the table.
    static constexpr int kReforgeSlots = 8;

    CraftWorld(std::vector<FixtureForgeRecipe> forge, std::vector<FixtureDiceRecipe> dice,
               QStringList tierOrder, int qualification, int diceSlots, int diceRerolls,
               int maxLockedDices, int maxRecipeLevel, std::vector<int> diceValues)
        : forge_(std::move(forge)), dice_(std::move(dice)), tierOrder_(std::move(tierOrder)),
          qualification_(qualification), diceSlots_(diceSlots), diceRerolls_(diceRerolls),
          maxLockedDices_(maxLockedDices), maxRecipeLevel_(maxRecipeLevel),
          diceValues_(std::move(diceValues)) {}

    [[nodiscard]] const std::vector<FixtureForgeRecipe>& forgeRecipes() const { return forge_; }
    [[nodiscard]] const std::vector<FixtureDiceRecipe>& diceRecipes() const { return dice_; }
    [[nodiscard]] const QStringList& tierOrder() const { return tierOrder_; }
    [[nodiscard]] const std::vector<int>& diceValues() const { return diceValues_; }
    [[nodiscard]] int qualification() const { return qualification_; }
    [[nodiscard]] int diceSlots() const { return diceSlots_; }
    [[nodiscard]] int diceRerolls() const { return diceRerolls_; }
    [[nodiscard]] int maxLockedDices() const { return maxLockedDices_; }
    [[nodiscard]] int maxRecipeLevel() const { return maxRecipeLevel_; }

    [[nodiscard]] const FixtureForgeRecipe* forgeRecipe(const QString& sysName) const;
    [[nodiscard]] const FixtureDiceRecipe* diceRecipe(const QString& sysName) const;

    void increaseQualification() { ++qualification_; }

    // ---- the reforge sequence ----------------------------------------------

    [[nodiscard]] ReforgeStage reforgeStage() const { return reforge_.stage; }
    [[nodiscard]] const QString& reforgeRecipe() const { return reforge_.recipeSysName; }
    [[nodiscard]] ItemId reforgeItem() const { return reforge_.item; }
    [[nodiscard]] const std::map<int, ItemId>& reforgeComponents() const {
        return reforge_.components;
    }
    [[nodiscard]] const std::vector<ItemId>& reforgeVariants() const { return reforge_.variants; }

    [[nodiscard]] bool setReforgeRecipe(const QString& recipeSysName, ItemId item,
                                        ItemWorld& items);
    [[nodiscard]] bool putReforgeComponent(int slot, std::optional<ItemId> item);
    [[nodiscard]] bool makeReforge(ItemWorld& items);
    // choice 0 throws the results away; 1..n accepts one. Either way the
    // sitting ends, which is what lets the next one start.
    [[nodiscard]] bool finishReforge(int choice, ItemWorld& items);

    // ---- the dice mini-game -------------------------------------------------

    struct Material {
        QString sysName{};
        std::optional<ItemId> item{}; // older fixtures carry resource names only
        int count = 1;
    };
    struct Product {
        QString sysName{};
        int count = 0;
    };
    using Board = std::map<int, Material>;
    [[nodiscard]] bool diceActive() const { return diceActive_; }
    [[nodiscard]] bool diceGameStarted() const { return !dice_game_.recipeSysName.isEmpty(); }
    [[nodiscard]] const QString& diceCurrentRecipe() const { return dice_game_.recipeSysName; }
    [[nodiscard]] const Board& dicePlacedItems() const { return dice_game_.placed; }
    [[nodiscard]] const std::map<int, int>& diceCurrentDices() const { return dice_game_.dices; }
    [[nodiscard]] const std::vector<int>& diceLockedSlots() const { return dice_game_.locked; }
    [[nodiscard]] int rerollsLeft() const { return dice_game_.rerollsLeft; }
    [[nodiscard]] int inspiration(const FixtureDiceRecipe& recipe) const;
    [[nodiscard]] const FixtureDiceRecipe* matchingRecipe() const;
    [[nodiscard]] Product diceProduct() const;
    void openDice() { diceActive_ = true; }
    void cancelDice() {
        diceActive_ = false;
        clearDice();
    }
    void clearDice() { dice_game_ = {}; }
    void putMaterial(int slot, Material material) {
        dice_game_.placed.insert_or_assign(slot, std::move(material));
    }
    void diceEmptySlot(int slot) { dice_game_.placed.erase(slot); }
    // The host alone rolls the dice from the run's seeded random stream.
    void dealDice(const FixtureDiceRecipe& recipe, std::map<int, int> rolled);
    enum class Lock : std::uint8_t { Set, Clear };
    [[nodiscard]] bool lockDie(int slot, Lock lock);
    [[nodiscard]] bool diceUseInspiration();

private:
    struct ReforgeSitting {
        ReforgeStage stage = ReforgeStage::Idle;
        QString recipeSysName{};
        ItemId item{};
        std::map<int, ItemId> components{};
        std::vector<ItemId> variants{};
    };
    struct DiceSitting {
        QString recipeSysName{};
        Board placed{};
        std::map<int, int> dices{};
        std::vector<int> locked{};
        int rerollsLeft = 0;
    };

    std::vector<FixtureForgeRecipe> forge_;
    std::vector<FixtureDiceRecipe> dice_;
    QStringList tierOrder_;
    int qualification_ = 0;
    int diceSlots_ = 0;
    int diceRerolls_ = 0;
    int maxLockedDices_ = 0;
    int maxRecipeLevel_ = 0;
    std::vector<int> diceValues_;
    ReforgeSitting reforge_;
    DiceSitting dice_game_;
    std::set<QString> spent_;
    bool diceActive_ = false;
};

} // namespace aoui::emu
