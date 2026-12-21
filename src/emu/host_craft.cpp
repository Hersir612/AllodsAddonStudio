#include "emu/host_craft.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_craft.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_progress.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {
int pushAlchemyRecipeInfo(lua_State* L);

[[nodiscard]] CraftWorld& craftOf(lua_State* L) { return worldOf(L).craft(); }

// Legacy worlds describe ingredients by resource. The interactive workshop
// supplies catalogue objects and keeps their IDs separate from bag stacks.
void pushCraftResource(lua_State* L, ResourceKind kind, const QString& sysName,
                       const QString& name = QString()) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName,
                       ResourceInfo{.name = name.isEmpty() ? sysName : name, .sysName = sysName}));
}

// The catalogue returns ObjectIds, including for results nobody owns yet.
// A loose item can be inspected with itemLib without appearing in a bag.
[[nodiscard]] ItemId craftCatalogueId(lua_State* L, const QString& name) {
    auto& host = worldOf(L);
    if (const auto sample = host.craftSample(name))
        return *sample;
    auto& items = host.items();
    if (const auto known = items.idBySysName(name))
        return *known;
    FixtureItem item;
    item.sysName = name;
    item.name = name;
    return items.addLoose(std::move(item));
}

void pushCraftItem(lua_State* L, const QString& name) {
    pushObjectId(L, ObjectSubject{ItemRef{.item = craftCatalogueId(L, name)}});
}

// ---- the forge catalogue ----------------------------------------------------

// "table of ForgeRecipeId or nil ... список (индексируется от 1)". The two
// catalogues are one fixture list split by a flag, because they are the same
// records read through two doors.
enum class ForgeSlots : std::uint8_t { Regular, Golden };

template <ForgeSlots Which>
int craftForgeRecipes(lua_State* L) {
    const bool ignorePredicates = lua_toboolean(L, 1) != 0;
    lua_newtable(L);
    int at = 0;
    for (const FixtureForgeRecipe& recipe : craftOf(L).forgeRecipes()) {
        if (recipe.goldenSlots != (Which == ForgeSlots::Golden))
            continue;
        // "ignorePredicates ... если true, то будут возвращены даже недоступные
        // рецепты" -- so the DEFAULT hides what the character cannot make, and
        // an addon drawing a full book has to ask for it.
        if (!recipe.available && !ignorePredicates)
            continue;
        pushCraftResource(L, ResourceKind::ForgeRecipe, recipe.sysName, recipe.name);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

// "идентификаторы ресурсов тира ... индексация с 0".
int craftGoldenSlotsTiersOrder(lua_State* L) {
    const QStringList& tiers = craftOf(L).tierOrder();
    if (tiers.isEmpty())
        return 0; // "если доступен (иначе-nil)"
    lua_newtable(L);
    for (qsizetype at = 0; at < tiers.size(); ++at) {
        pushCraftResource(L, ResourceKind::ForgeTier, tiers.at(at));
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

void pushAltCurrencies(lua_State* L, const std::vector<FixtureForgeRecipe::AltCurrency>& costs) {
    lua_newtable(L);
    for (const auto& [at, cost] : std::views::enumerate(costs)) {
        lua_newtable(L);
        pushCraftResource(L, ResourceKind::Currency, cost.currencySysName);
        lua_setfield(L, -2, "currency");
        lua_pushinteger(L, cost.count);
        lua_setfield(L, -2, "count");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
}

int craftGetForgeRecipeInfo(lua_State* L) {
    const ResourceInfo* const named = resourceIdAt(L, 1, ResourceKind::ForgeRecipe);
    const FixtureForgeRecipe* const recipe =
        named == nullptr ? nullptr : craftOf(L).forgeRecipe(named->sysName);
    if (recipe == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, recipe->name);
    lua_setfield(L, -2, "name");
    lua_pushnumber(L, static_cast<lua_Number>(recipe->price));
    lua_setfield(L, -2, "price");
    pushPlainValuedText(L, recipe->description);
    lua_setfield(L, -2, "description");
    // "tierResource: ForgeResourceId or nil ... если доступен (иначе-nil)".
    if (!recipe->tierSysName.isEmpty()) {
        pushCraftResource(L, ResourceKind::ForgeTier, recipe->tierSysName);
        lua_setfield(L, -2, "tierResource");
    }
    if (!recipe->resultSysName.isEmpty()) {
        pushCraftItem(L, recipe->resultSysName);
        lua_setfield(L, -2, "result");
    }
    lua_newtable(L);
    for (qsizetype at = 0; at < recipe->resources.size(); ++at) {
        pushCraftItem(L, recipe->resources.at(at));
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "resources");
    lua_pushboolean(L, recipe->available ? 1 : 0);
    lua_setfield(L, -2, "available");
    // "requirements ... если available == false ... иначе nil" -- the two are
    // one statement, so an available recipe must not carry a requirement list
    // and an unavailable one must say why.
    if (!recipe->available) {
        lua_newtable(L);
        for (qsizetype at = 0; at < recipe->requirements.size(); ++at) {
            pushWString(L, recipe->requirements.at(at));
            lua_rawseti(L, -2, static_cast<int>(at) + 1);
        }
        lua_setfield(L, -2, "requirements");
    }
    pushAltCurrencies(L, recipe->altCurrencies);
    lua_setfield(L, -2, "altCurrencies");
    return 1;
}

// Each zero-based component has a one-based preference list. A stack
// already reserved for another component must still cover this one.
[[nodiscard]] bool forgeComponents(lua_State* L, const FixtureForgeRecipe& recipe,
                                   std::map<ItemId, int>& costs) {
    const auto& items = worldOf(L).items();
    if (!lua_istable(L, 3))
        return false;
    int slot = 0;
    for (const auto& name : recipe.resources) {
        lua_rawgeti(L, 3, slot++);
        bool found = false;
        if (lua_istable(L, -1)) {
            const auto count = lua_objlen(L, -1);
            for (std::size_t n = 0; n < count; ++n) {
                lua_rawgeti(L, -1, static_cast<int>(n) + 1);
                const auto id = objectIdItemAt(L, -1);
                lua_pop(L, 1);
                const auto* item = id ? items.find(*id) : nullptr;
                if (!item || item->sysName != name)
                    continue;
                const int needed = costs.contains(*id) ? costs.at(*id) + 1 : 1;
                if (!availableForCraft(items, *id, needed))
                    continue;
                costs[*id] = needed;
                found = true;
                break;
            }
        }
        lua_pop(L, 1);
        if (!found)
            return false;
    }
    return true;
}

[[nodiscard]] bool makeForge(lua_State* L) {
    const auto* tier = resourceIdAt(L, 1, ResourceKind::ForgeTier);
    const auto* id = resourceIdAt(L, 2, ResourceKind::ForgeRecipe);
    const auto* recipe = id ? craftOf(L).forgeRecipe(id->sysName) : nullptr;
    auto& host = worldOf(L);
    if (!tier || !recipe || !recipe->available || recipe->tierSysName != tier->sysName ||
        recipe->resultSysName.isEmpty() || recipe->price < 0 ||
        recipe->price > host.settings().money)
        return false;
    auto& currencies = host.roster().settings().currencies;
    std::map<QString, std::int64_t> prices;
    for (const auto& cost : recipe->altCurrencies) {
        const auto currency =
            std::ranges::find(currencies, cost.currencySysName, &FixtureCurrency::sysName);
        if (cost.count < 0 ||
            std::ranges::count(currencies, cost.currencySysName, &FixtureCurrency::sysName) != 1)
            return false;
        prices[cost.currencySysName] += cost.count;
        if (prices.at(cost.currencySysName) > currency->value)
            return false;
    }
    std::map<ItemId, int> costs;
    if (!forgeComponents(L, *recipe, costs))
        return false;
    const auto result = craftCatalogueId(L, recipe->resultSysName);
    if (!host.completeCraft(costs, result, 1))
        return false;
    // The price was checked against the balance above. completeCraft neither
    // changes money nor dispatches callbacks before this debit.
    static_cast<void>(host.changeMoney(-recipe->price));
    for (auto& currency : currencies)
        if (prices.contains(currency.sysName))
            currency.value -= static_cast<int>(prices.at(currency.sysName));
    if (recipe->price > 0)
        host.announceMoney();
    host.announceItems("EVENT_INVENTORY_CHANGED");
    return true;
}

int craftMakeForge(lua_State* L) {
    lua_pushboolean(L, makeForge(L) ? 1 : 0);
    return 1;
}

int craftIncreaseQualification(lua_State* L) {
    auto& host = worldOf(L);
    EventPayload fields;
    const auto& skill = host.workshop() ? host.settings().craftSkill : host.workshopSkill();
    if (!skill.isEmpty()) {
        const auto& info = host.resources().intern(ResourceKind::Skill, skill,
                                                   ResourceInfo{.name = skill, .sysName = skill});
        fields.set("skillId", ResourceRef{.kind = ResourceKind::Skill, .info = &info});
    }
    if (host.workshopSkill().isEmpty() ||
        host.craft().qualification() == std::numeric_limits<int>::max()) {
        fields.set("cmdType",
                   Ascii{.text = QStringLiteral("ENUM_DiceCraftCmdType_IncQualification")});
        host.fireEvent("EVENT_DICE_CRAFT_CMD_FAILED", fields);
        return 0;
    }
    host.craft().increaseQualification();
    host.fireEvent("EVENT_DICE_CRAFT_SCORE_CHANGED", fields);
    return 0;
}

// ---- the reforge sequence ---------------------------------------------------

// The item a reforge slot holds is a real bag item, unlike a recipe's
// ingredient: PutReforgeComponent is documented as taking an ObjectId out of
// the inventory.
[[nodiscard]] QString bagItemName(lua_State* L, int at) {
    const std::optional<ItemId> id = objectIdItemAt(L, at);
    const FixtureItem* const item = id.has_value() ? worldOf(L).items().find(*id) : nullptr;
    return item != nullptr ? item->sysName : QString();
}

int craftGetReforgeInfo(lua_State* L) {
    const QString item = bagItemName(L, 1);
    if (item.isEmpty())
        return 0;
    // "offenceMode - boolean" -- the second parameter picks which of the two
    // modifications to price, and they are priced differently.
    const bool offence = lua_toboolean(L, 2) != 0;
    constexpr std::int64_t kOffencePrice = 45000;
    constexpr std::int64_t kDefencePrice = 38000;
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(offence ? kOffencePrice : kDefencePrice));
    lua_setfield(L, -2, "price");
    pushCraftResource(L, ResourceKind::ReforgeResource,
                      offence ? QStringLiteral("Reforge_Offence")
                              : QStringLiteral("Reforge_Defence"));
    lua_setfield(L, -2, "recipe");
    // The resource a reforge eats is the same kind of thing whichever way it
    // goes, so both modes name it.
    lua_newtable(L);
    pushCraftItem(L, QStringLiteral("Reforge_Catalyst"));
    lua_rawseti(L, -2, 1);
    lua_setfield(L, -2, "resources");
    lua_newtable(L);
    lua_setfield(L, -2, "altCurrencies"); // nothing here costs alt currency
    return 1;
}

// "в случае, если рецепт не был установлен возвращается nil".
int craftGetReforgeRecipe(lua_State* L) {
    const CraftWorld& craft = craftOf(L);
    if (craft.reforgeStage() == ReforgeStage::Idle)
        return 0;
    lua_newtable(L);
    pushCraftResource(L, ResourceKind::ReforgeResource, craft.reforgeRecipe());
    lua_setfield(L, -2, "recipe");
    pushObjectId(L, ObjectSubject{ItemRef{.item = craft.reforgeItem()}});
    lua_setfield(L, -2, "itemId");
    return 1;
}

int craftSetReforgeRecipe(lua_State* L) {
    const ResourceInfo* const named = resourceIdAt(L, 1, ResourceKind::ReforgeResource);
    const auto item = objectIdItemAt(L, 2);
    auto& host = worldOf(L);
    auto& craft = host.craft();
    const auto previous = craft.reforgeVariants();
    const bool done = named != nullptr && item && availableForCraft(host.items(), *item, 1) &&
                      craft.setReforgeRecipe(named->sysName, *item, host.items());
    if (done)
        for (const auto id : previous)
            host.forgetItemObject(id);
    lua_pushboolean(L, done ? 1 : 0);
    return 1;
}

int craftGetReforgeComponent(lua_State* L) {
    // NB not named `slots`: Qt defines that as a macro, and the error it gives
    // ("expected unqualified-id before '='") names neither Qt nor the macro.
    const auto& filled = craftOf(L).reforgeComponents();
    const auto found = filled.find(static_cast<int>(indexArgument(L, 1)));
    if (found == filled.end())
        return 0;
    pushObjectId(L, ObjectSubject{ItemRef{.item = found->second}});
    return 1;
}

int craftPutReforgeComponent(lua_State* L) {
    // "если nil, то слот очищается" -- an absent second argument is the clear,
    // not an error.
    const auto item = objectIdItemAt(L, 2);
    const bool done =
        (lua_isnoneornil(L, 2) || (item && availableForCraft(worldOf(L).items(), *item, 1))) &&
        craftOf(L).putReforgeComponent(indexArgument(L, 1), item);
    lua_pushboolean(L, done ? 1 : 0);
    return 1;
}

int craftMakeReforge(lua_State* L) {
    auto& craft = craftOf(L);
    auto& items = worldOf(L).items();
    const auto stillAvailable = [&](const auto& entry) {
        return availableForCraft(items, entry.second, 1);
    };
    const bool done = availableForCraft(items, craft.reforgeItem(), 1) &&
                      std::ranges::all_of(craft.reforgeComponents(), stillAvailable) &&
                      craft.makeReforge(items);
    if (done)
        worldOf(L).fireEvent("EVENT_REFORGE_RESULT");
    lua_pushboolean(L, done ? 1 : 0);
    return 1;
}

// "если ошибка (результаты ещё не получены), то nil" -- so an empty list is
// never the answer here; before a roll there is nothing at all.
int craftGetReforgeVariants(lua_State* L) {
    const auto& variants = craftOf(L).reforgeVariants();
    if (variants.empty())
        return 0;
    lua_newtable(L);
    int index = 1;
    for (const auto variant : variants) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = variant}});
        lua_rawseti(L, -2, index++);
    }
    return 1;
}

int craftFinishReforge(lua_State* L) {
    auto& host = worldOf(L);
    auto& craft = host.craft();
    const int choice = indexArgument(L, 1);
    const auto source = craft.reforgeItem();
    const auto variants = craft.reforgeVariants();
    const auto* variant = choice > 0 ? atOrNull(variants, choice - 1) : nullptr;
    auto& items = host.items();
    if (variant == nullptr) {
        const bool cancelled = craft.finishReforge(choice, items);
        if (cancelled)
            for (const auto id : variants)
                host.forgetItemObject(id);
        lua_pushboolean(L, cancelled ? 1 : 0);
        return 1;
    }
    const auto selected = *variant;
    const auto place = items.placementOf(source);
    const auto* held = items.find(source);
    const auto* preview = items.find(selected);
    // A preview represents the entire stack at roll time. A split or merge
    // must not mint or destroy units when the player confirms the roll.
    const bool valid = place && place->slot && held != nullptr && preview != nullptr &&
                       held->count == preview->count && availableForCraft(items, source, 1);
    const bool done = craft.finishReforge(valid ? choice : 0, items) && valid;
    for (const auto id : variants)
        if (!done || id != selected)
            host.forgetItemObject(id);
    if (done) {
        items.detach(source);
        items.place(place->container, *place->slot, selected);
        host.announceItems("EVENT_INVENTORY_CHANGED");
        host.fireEvent("EVENT_REFORGE_RESULT_READY",
                       EventPayload{}.set("itemId", ItemObjectRef{.item = selected}));
    } else {
        host.fireEvent("EVENT_REFORGE_RESULT_FAIL");
    }
    lua_pushboolean(L, done ? 1 : 0);
    return 1;
}

// ---- the dice mini-game -----------------------------------------------------

// Legacy worlds make their recipe book available from the beginning of a
// run. In the interactive workshop preparation and cancellation delimit it.
[[nodiscard]] bool craftingMode(lua_State* L) {
    return worldOf(L).workshop() ? craftOf(L).diceActive() : !craftOf(L).diceRecipes().empty();
}

void pushDiceItem(lua_State* L, const QString& name) {
    if (!worldOf(L).workshop()) {
        pushCraftItem(L, name);
    } else if (const auto sample = worldOf(L).craftSample(name)) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *sample}});
    } else {
        lua_pushnil(L);
    }
}

int diceState(lua_State* L) {
    if (!craftingMode(L))
        return 0;
    const CraftWorld& craft = craftOf(L);
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"maxLockedDices", craft.maxLockedDices()},
             {"maxRecipeLevel", craft.maxRecipeLevel()},
             {"rerolls", craft.diceRerolls()}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushboolean(L, craft.diceGameStarted() ? 1 : 0);
    lua_setfield(L, -2, "inGame");
    // "currentDicesNumber: number (int) или nil" -- there are no dice before
    // the game starts, which is what the nil is for.
    if (craft.diceGameStarted()) {
        lua_pushinteger(L, static_cast<lua_Integer>(craft.diceCurrentDices().size()));
        lua_setfield(L, -2, "currentDicesNumber");
        lua_pushinteger(L, craft.rerollsLeft());
        lua_setfield(L, -2, "rerollsLeft");
    }
    return 1;
}

// "список (индексированный от 0) возможных значений" -- the faces of the die.
int diceGetDiceValues(lua_State* L) {
    if (!craftingMode(L))
        return 0;
    const std::vector<int>& faces = craftOf(L).diceValues();
    lua_newtable(L);
    for (const auto& [at, face] : std::views::enumerate(faces)) {
        lua_pushinteger(L, face);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "или список значений костей пуст" -- three separate nil cases, all of which
// come out here as the same absent answer.
int diceGetCurrentDices(lua_State* L) {
    const std::map<int, int>& dices = craftOf(L).diceCurrentDices();
    if (!craftingMode(L) || !craftOf(L).diceGameStarted() || dices.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [slot, value] : dices) {
        lua_pushinteger(L, value);
        lua_rawseti(L, -2, slot); // "таблица (начинается от 0)"
    }
    return 1;
}

int diceGetItemSlotsCount(lua_State* L) {
    if (!craftingMode(L))
        return 0;
    lua_pushinteger(L, craftOf(L).diceSlots());
    return 1;
}

int diceGetLockedSlots(lua_State* L) {
    if (!craftingMode(L))
        return 0;
    const std::vector<int>& locked = craftOf(L).diceLockedSlots();
    lua_newtable(L);
    for (const auto& [at, slot] : std::views::enumerate(locked)) {
        lua_pushinteger(L, slot);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "если слот пуст значением будет nil" -- which in a Lua table means the key is
// simply absent, so an empty board is an empty table rather than a table of
// nils.
int diceGetPlacedItems(lua_State* L) {
    if (!craftingMode(L))
        return 0;
    lua_newtable(L);
    for (const auto& [slot, part] : craftOf(L).dicePlacedItems()) {
        if (part.item)
            pushObjectId(L, ObjectSubject{ItemRef{.item = *part.item}});
        else
            pushCraftItem(L, part.sysName);
        lua_rawseti(L, -2, slot);
    }
    return 1;
}

int diceGetCurrentRecipe(lua_State* L) {
    const CraftWorld& craft = craftOf(L);
    if (!craft.diceGameStarted())
        return 0;
    pushCraftResource(L, ResourceKind::Recipe, craft.diceCurrentRecipe());
    return 1;
}

enum class DiceRecipes : std::uint8_t { All, Inspired };

template <DiceRecipes Which>
int diceGetRecipes(lua_State* L) {
    if (worldOf(L).workshop() && !craftingMode(L))
        return 0;
    lua_newtable(L);
    int at = 0;
    for (const FixtureDiceRecipe& recipe : craftOf(L).diceRecipes()) {
        if (Which == DiceRecipes::Inspired && craftOf(L).inspiration(recipe) <= 0)
            continue;
        pushCraftResource(L, ResourceKind::Recipe, recipe.sysName, recipe.name);
        lua_rawseti(L, -2, at++); // "индексируется от 0"
    }
    return 1;
}

[[nodiscard]] const FixtureDiceRecipe* diceRecipeAt(lua_State* L, int at) {
    const ResourceInfo* const named = resourceIdAt(L, at, ResourceKind::Recipe);
    return named == nullptr ? nullptr : craftOf(L).diceRecipe(named->sysName);
}

// "если есть, то величина накопленного вдохновения ... иначе nil" -- so what is
// reported is what is LEFT, and nothing at all once there is none. Never banked
// and already spent are the same answer, because the card offers only the one.
int diceGetRecipeInspiration(lua_State* L) {
    const FixtureDiceRecipe* const recipe = diceRecipeAt(L, 1);
    if (recipe == nullptr)
        return 0;
    const int left = craftOf(L).inspiration(*recipe);
    if (left <= 0)
        return 0;
    lua_pushinteger(L, left);
    return 1;
}

// "список (индексируется от 0) уровней вдохновения".
int diceGetInspirationLevels(lua_State* L) {
    lua_newtable(L);
    int at = 0;
    for (const FixtureDiceRecipe& recipe : craftOf(L).diceRecipes()) {
        if (recipe.inspiration <= 0)
            continue;
        lua_pushinteger(L, recipe.inspiration);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int avatarGetRecipeInfo(lua_State* L) {
    const ResourceInfo* const named = resourceIdAt(L, 1, ResourceKind::Recipe);
    const FixtureDiceRecipe* const recipe =
        named == nullptr ? nullptr : craftOf(L).diceRecipe(named->sysName);
    if (recipe == nullptr)
        return pushAlchemyRecipeInfo(L);
    lua_newtable(L);
    if (!worldOf(L).settings().craftSkill.isEmpty()) {
        pushCraftResource(L, ResourceKind::Skill, worldOf(L).settings().craftSkill);
        lua_setfield(L, -2, "skillId");
    }
    pushCraftResource(L, ResourceKind::Recipe, recipe->sysName, recipe->name);
    lua_setfield(L, -2, "id");
    pushWString(L, recipe->name);
    lua_setfield(L, -2, "name");
    pushPlainValuedText(L, recipe->description);
    lua_setfield(L, -2, "description");
    lua_pushinteger(L, recipe->score);
    lua_setfield(L, -2, "score");
    lua_pushinteger(L, recipe->resultQuantity);
    lua_setfield(L, -2, "resultQuantity");
    // Sample objects describe the ingredients, independently of bag contents.
    lua_newtable(L);
    for (qsizetype at = 0; at < recipe->components.size(); ++at) {
        pushDiceItem(L, recipe->components.at(at));
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "components");
    if (!recipe->defaultItemSysName.isEmpty()) {
        pushDiceItem(L, recipe->defaultItemSysName);
        lua_setfield(L, -2, "defaultItem");
    }
    // "resultItems: table of ObjectId - индексированный с 0".
    lua_newtable(L);
    for (const auto& [at, result] : std::views::enumerate(recipe->results)) {
        pushDiceItem(L, result.itemSysName);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "resultItems");
    // "qualificationPoints: CurrencyId" -- what learning the next one is paid in.
    pushCraftResource(L, ResourceKind::Currency, QStringLiteral("Currency_Qualification"));
    lua_setfield(L, -2, "qualificationPoints");
    if (const auto sample = worldOf(L).craftSample(recipe->defaultItemSysName)) {
        const auto* item = worldOf(L).items().find(*sample);
        if (item && !item->imageRef.isEmpty()) {
            pushGameTextureId(L, recipe->sysName.toStdString(), item->imageRef.toStdString());
            lua_setfield(L, -2, "image");
        }
        lua_pushboolean(L, item && item->bound ? 1 : 0);
        lua_setfield(L, -2, "bindResult");
    }
    return 1;
}

int diceGetRecipeResults(lua_State* L) {
    const FixtureDiceRecipe* const recipe = diceRecipeAt(L, 1);
    if (recipe == nullptr)
        return 0;
    lua_newtable(L);
    pushDiceItem(L, recipe->defaultItemSysName);
    lua_setfield(L, -2, "defaultItemId");
    lua_newtable(L);
    for (const auto& [at, result] : std::views::enumerate(recipe->results)) {
        lua_newtable(L);
        pushDiceItem(L, result.itemSysName);
        lua_setfield(L, -2, "itemId");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"diceValue", result.diceValue},
                 {"resultQuantity", result.resultQuantity},
                 {"bonusQuantity", result.bonusQuantity}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированный от 0"
    }
    lua_setfield(L, -2, "results");
    return 1;
}

[[nodiscard]] QString diceItemName(lua_State* L, int at) {
    const auto* named = resourceIdAt(L, at, ResourceKind::Item);
    return named ? named->sysName : bagItemName(L, at);
}

int diceIsJoker(lua_State* L) {
    lua_pushboolean(L, diceItemName(L, 1).endsWith(QLatin1String("_Joker")) ? 1 : 0);
    return 1;
}

int diceRecipeIsSameItem(lua_State* L) {
    const auto wanted = diceItemName(L, 1);
    const auto offered = diceItemName(L, 2);
    const bool same = !wanted.isEmpty() && !offered.isEmpty() &&
                      (wanted == offered ||
                       (!worldOf(L).workshop() && offered.endsWith(QLatin1String("_Joker"))));
    lua_pushboolean(L, same ? 1 : 0);
    return 1;
}

[[nodiscard]] int diceIndex(lua_State* L, int at) {
    if (lua_type(L, at) != LUA_TNUMBER)
        return -1;
    const auto index = indexArgument(L, at);
    return lua_tonumber(L, at) == index ? index : -1;
}

int dicePutItem(lua_State* L) {
    worldOf(L).playDice({.command = WorldHost::DiceCommand::PutItem,
                         .slot = diceIndex(L, 2),
                         .material = {.sysName = diceItemName(L, 1),
                                      .item = objectIdItemAt(L, 1),
                                      .count = diceIndex(L, 3)}});
    return 0;
}

int diceEmptySlot(lua_State* L) {
    worldOf(L).playDice({.command = WorldHost::DiceCommand::EmptySlot, .slot = diceIndex(L, 1)});
    return 0;
}

int diceUseInspiration(lua_State* L) {
    worldOf(L).playDice({.command = WorldHost::DiceCommand::UseInspiration});
    return 0;
}

// A resource this bench names, by system name -- a recipe, a component, a
// character class. Interned like every other, so two questions about one
// resource answer with the same id.
void pushBenchResource(lua_State* L, ResourceKind kind, const QString& sysName) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName, ResourceInfo{.name = sysName, .sysName = sysName}));
}

// ---- the talent builds ------------------------------------------------------
//
// "Может быть больше числа ДОСТУПНЫХ специализаций в случае если их число
// когда-либо было временно увеличено" -- so the two counts are separate facts
// and the first can exceed the second. A build past the unlocked count keeps
// its saved data and cannot be activated, which is exactly what SetActiveBuild
// refuses.

template <int WorldFixture::* Field>
int avatarBuildNumber(lua_State* L) {
    lua_pushinteger(L, worldOf(L).settings().*Field);
    return 1;
}

// "номер показываемой специализации ... если ошибка, то nil".
int avatarGetViewedBuild(lua_State* L) {
    const WorldHost& world = worldOf(L);
    const int viewed = world.talents().viewedBuild();
    if (viewed < 0)
        return 0;
    lua_pushinteger(L, viewed);
    return 1;
}

// "доступный диапазон - от 0 до величины, на 1 меньшей результата
// GetBuildsCount" -- and a build past the UNLOCKED count cannot be made active
// even though its data is there, which is the whole point of the two counts.
int avatarSetActiveBuild(lua_State* L) {
    const int index = indexArgument(L, 1);
    worldOf(L).setActiveBuild(index);
    return 0;
}

// "Можно ли проапдейтить (или выучить) талант" -- the cell has to exist, and it
// has to be one the avatar could still put a point in.
// Both grids use the same next-rank rule as the cell card and the writer.
[[nodiscard]] bool cellTakesAPoint(const std::optional<FixtureTalentCell>& cell) {
    return cell && cell->canUpdate();
}

int avatarCanUpdateBaseTalent(lua_State* L) {
    lua_pushboolean(L, cellTakesAPoint(worldOf(L).talents().baseCell(
                           indexArgument(L, 1), indexArgument(L, 2)))
                           ? 1
                           : 0);
    return 1;
}

int avatarCanUpdateFieldTalent(lua_State* L) {
    lua_pushboolean(L, cellTakesAPoint(worldOf(L).talents().fieldCell(
                           indexArgument(L, 1), indexArgument(L, 2), indexArgument(L, 3)))
                           ? 1
                           : 0);
    return 1;
}

// "field: number (int) - номер поля (ОТ 1)" -- unlike every other field
// argument in this library, which counts from zero.
int avatarGetCommonFieldTalentInfo(lua_State* L) {
    const int field = indexArgument(L, 1);
    const auto& names = worldOf(L).settings().fieldTalentNames;
    const auto* const named = field >= 1 ? atOrNull(names, field - 1) : nullptr;
    if (named == nullptr)
        return 0;
    const auto& [name, image] = *named;
    lua_newtable(L);
    pushWString(L, name);
    lua_setfield(L, -2, "name");
    if (!image.isEmpty()) {
        pushTextureId(L, nullptr, image.toStdString());
        lua_setfield(L, -2, "image");
    }
    return 1;
}

int avatarGetRitualActivePreset(lua_State* L);

// unit.GetRitualActivePreset( unitId ) -- the same question asked ABOUT
// somebody. This world tracks one avatar's preset, so anybody else answers the
// family's first member: what an inspected player wears is not something a
// fixture describes.
int unitGetRitualActivePreset(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    if (!unit.has_value() || *unit != worldOf(L).roster().avatarId()) {
        lua_pushinteger(L, 0);
        return 1;
    }
    lua_remove(L, 1); // the avatar's own reader takes no argument
    return avatarGetRitualActivePreset(L);
}

int avatarGetRitualActivePreset(lua_State* L) {
    const WorldHost& world = worldOf(L);
    int preset = 0;
    for (const auto& [at, dummy] : std::views::enumerate(kDummyTypeNames))
        if (world.settings().ritualPreset == QLatin1StringView(dummy))
            preset = static_cast<int>(at);
    lua_pushinteger(L, world.ritualPreset().value_or(preset));
    return 1;
}

// "Результатом УСПЕШНОЙ попытки будет событие
// EVENT_EQUIPMENT_ACTIVE_PRESET_CHANGED" -- so a preset that is already worn
// changes nothing and announces nothing.
int avatarSetRitualActivePreset(lua_State* L) {
    const int preset = indexArgument(L, 1);
    if (preset < 0 || std::cmp_greater_equal(preset, kDummyTypeNames.size()))
        return 0;
    if (!worldOf(L).setRitualPreset(preset))
        return 0;
    worldOf(L).fireEvent("EVENT_EQUIPMENT_ACTIVE_PRESET_CHANGED",
                         EventPayload{}.set("value", std::int64_t{preset}));
    return 0;
}

// ---- the class changer ------------------------------------------------------

void pushChangeItem(lua_State* L, ItemId item) {
    pushObjectId(L, ObjectSubject{ItemRef{.item = item}});
}

void pushChangeParts(lua_State* L, const FixtureClassOffer& offer) {
    const auto& items = worldOf(L).items();
    lua_newtable(L);
    int partIndex = 0;
    for (const auto& part : offer) {
        lua_newtable(L);
        int candidateIndex = 0;
        for (const auto& candidate : part) {
            const auto subst = items.idBySysName(candidate.item);
            if (!subst)
                continue;
            lua_newtable(L);
            pushChangeItem(L, *subst);
            lua_setfield(L, -2, "substItemId");
            lua_pushboolean(L, candidate.removed ? 1 : 0);
            lua_setfield(L, -2, "isRemoved");
            lua_newtable(L);
            int gemIndex = 0;
            for (const auto& [source, alternatives] : candidate.enchants) {
                const auto original = items.idBySysName(source);
                if (!original)
                    continue;
                lua_newtable(L);
                pushChangeItem(L, *original);
                lua_setfield(L, -2, "sourceEnchantItemId");
                lua_newtable(L);
                int index = 0;
                for (const auto& alternative : alternatives) {
                    if (const auto id = items.idBySysName(alternative)) {
                        pushChangeItem(L, *id);
                        lua_rawseti(L, -2, ++index);
                    }
                }
                lua_setfield(L, -2, "oneOfEnchantSubstitution");
                lua_rawseti(L, -2, ++gemIndex);
            }
            lua_setfield(L, -2, "enchantsSubstitutions");
            lua_rawseti(L, -2, ++candidateIndex);
        }
        lua_rawseti(L, -2, ++partIndex);
    }
}

[[nodiscard]] bool changingClass(lua_State* L) {
    return !worldOf(L).settings().classChangerTo.isEmpty() && !worldOf(L).classChangeCancelled();
}

int avatarGetClassChangerInfo(lua_State* L) {
    if (!changingClass(L)) {
        lua_pushnil(L);
        return 1;
    }
    const WorldFixture& settings = worldOf(L).settings();
    lua_newtable(L);
    pushBenchResource(L, ResourceKind::CharacterClass, settings.classChangerTo);
    lua_setfield(L, -2, "charClassId");
    lua_newtable(L);
    int index = 0;
    for (const auto& change : settings.classChanges) {
        const auto item = worldOf(L).items().idBySysName(change.item);
        if (!item)
            continue;
        lua_newtable(L);
        pushChangeItem(L, *item);
        lua_setfield(L, -2, "itemId");
        lua_newtable(L);
        int slot = 0;
        for (const auto& offer : change.options) {
            lua_newtable(L);
            pushChangeParts(L, offer);
            lua_setfield(L, -2, "itemSubstituteParts");
            lua_rawseti(L, -2, ++slot);
        }
        lua_setfield(L, -2, "itemSubstitutions");
        lua_rawseti(L, -2, ++index);
    }
    if (index != 0)
        lua_setfield(L, -2, "substs");
    else
        lua_pop(L, 1);
    return 1;
}

enum class ChangeRequest : std::uint8_t { Preview, Submit };
enum class BonusScope : std::uint8_t { Everything, RangedOnly };

struct ClassSelection {
    std::set<ItemId> remaining{};
    FixtureItemBonus total{};
};

// The gems contribute to the same slot as their host. Never count either a
// removed item or a candidate from another mutually exclusive offer.
[[nodiscard]] bool selectOffer(const ItemWorld& items, const FixtureClassOffer& offer,
                               ClassSelection& selection, ChangeRequest request, BonusScope scope) {
    for (const auto& part : offer) {
        bool chosen = false;
        for (const auto& candidate : part) {
            const auto id = items.idBySysName(candidate.item);
            if (!id || !selection.remaining.contains(*id))
                continue;
            selection.remaining.erase(*id);
            chosen = true;
            const auto* item = items.find(*id);
            const bool include =
                !candidate.removed && item != nullptr &&
                (scope == BonusScope::Everything || item->dressSlot == DressSlot::Ranged);
            if (include)
                addItemBonus(selection.total, item->bonus);
            for (const auto& [source, alternatives] : candidate.enchants) {
                if (!items.idBySysName(source))
                    continue;
                bool selected = false;
                for (const auto& name : alternatives) {
                    const auto gem = items.idBySysName(name);
                    if (!gem || selection.remaining.erase(*gem) == 0)
                        continue;
                    selected = true;
                    if (const auto* stone = items.find(*gem); include && stone != nullptr)
                        addItemBonus(selection.total, stone->bonus);
                    break;
                }
                if (!selected && request == ChangeRequest::Submit)
                    return false;
            }
            break;
        }
        if (!chosen && request == ChangeRequest::Submit)
            return false;
    }
    return true;
}

[[nodiscard]] std::optional<FixtureItemBonus> classChangeBonus(lua_State* L, ChangeRequest request,
                                                               BonusScope scope) {
    if (!changingClass(L) || lua_istable(L, 1) == 0)
        return std::nullopt;
    ClassSelection selection;
    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
        const auto id = objectIdItemAt(L, -1);
        if (lua_type(L, -2) != LUA_TNUMBER || !id || !selection.remaining.insert(*id).second) {
            lua_pop(L, 2);
            return std::nullopt;
        }
        lua_pop(L, 1);
    }
    const auto& items = worldOf(L).items();
    for (const auto& change : worldOf(L).settings().classChanges) {
        if (!items.idBySysName(change.item))
            continue;
        bool selected = false;
        for (const auto& offer : change.options) {
            auto attempt = selection;
            if (selectOffer(items, offer, attempt, request, scope) &&
                attempt.remaining.size() < selection.remaining.size()) {
                selection = std::move(attempt);
                selected = true;
                break;
            }
        }
        if (!selected && request == ChangeRequest::Submit)
            return std::nullopt;
    }
    if (!selection.remaining.empty())
        return std::nullopt;
    return std::move(selection.total);
}

int avatarSetClassChangerInfo(lua_State* L) {
    if (classChangeBonus(L, ChangeRequest::Submit, BonusScope::Everything))
        worldOf(L).announceSpell("EVENT_CHARACTER_CLASS_CHANGER_CHANGED");
    return 0;
}

int avatarCancelClassChanger(lua_State* L) {
    if (worldOf(L).cancelClassChange())
        worldOf(L).announceSpell("EVENT_CHARACTER_CLASS_CHANGER_CHANGED");
    return 0;
}

// "freeClassChangeSpell - spellId: заклинание для смены класса" -- one field,
// and the record is always there.
int avatarGetClassChangeData(lua_State* L) {
    lua_newtable(L);
    const QString& spell = worldOf(L).settings().freeClassChangeSpell;
    if (spell.isEmpty())
        return 1;
    pushBenchResource(L, ResourceKind::Spell, spell);
    lua_setfield(L, -2, "freeClassChangeSpell");
    return 1;
}

template <BonusScope Scope>
int avatarGetClassChangerBonusStats(lua_State* L) {
    if (const auto bonus = classChangeBonus(L, ChangeRequest::Preview, Scope))
        pushItemBonus(L, *bonus);
    else
        lua_pushnil(L);
    return 1;
}

// ---- the meta-upgrade bench -------------------------------------------------

// Which pile an item may go in. Each slot takes its own kind and nothing else,
// which is what the three Can* calls ask.
[[nodiscard]] bool inPile(lua_State* L, int at, const QStringList& pile) {
    const std::optional<ItemId> item = objectIdItemAt(L, at);
    const FixtureItem* const held = item.has_value() ? worldOf(L).items().find(*item) : nullptr;
    return held != nullptr && !held->metaConverted && pile.contains(held->sysName);
}

template <QStringList FixtureMetaUpgrade::* Pile, int At>
int avatarCanPlaceMeta(lua_State* L) {
    lua_pushboolean(L, inPile(L, At, worldOf(L).settings().metaUpgrade.*Pile) ? 1 : 0);
    return 1;
}

int avatarIsMetaEnhancerDuplicator(lua_State* L) {
    lua_pushboolean(L, inPile(L, 1, worldOf(L).settings().metaUpgrade.duplicators) ? 1 : 0);
    return 1;
}

// "стоимость улучшения мета-предмета в меди" -- per agent, so the three-item
// combination decides it and a combination that cannot be upgraded costs
// nothing.
int avatarGetMetaUpgradeCost(lua_State* L) {
    const FixtureMetaUpgrade& bench = worldOf(L).settings().metaUpgrade;
    const bool valid = inPile(L, 1, bench.sources) && inPile(L, 2, bench.enhancers) &&
                       inPile(L, 3, bench.agents);
    lua_pushinteger(L, valid ? bench.costPerAgent : 0);
    return 1;
}

// "canUpgrade ... upgradeChance: nil, ЕСЛИ ВОЗМОЖНОСТИ УЛУЧШИТЬ НЕТ" -- so the
// chance and its behaviour belong to the yes branch and are absent from the no.
int avatarGetMetaUpgradeResults(lua_State* L) {
    const FixtureMetaUpgrade& bench = worldOf(L).settings().metaUpgrade;
    const int agents = indexArgument(L, 4);
    const bool valid = inPile(L, 1, bench.sources) && inPile(L, 2, bench.enhancers) &&
                       inPile(L, 3, bench.agents) && agents > 0;
    lua_newtable(L);
    lua_pushboolean(L, valid ? 1 : 0);
    lua_setfield(L, -2, "canUpgrade");
    if (!valid)
        return 1;
    lua_pushnumber(L, bench.upgradeChance);
    lua_setfield(L, -2, "upgradeChance");
    // "что улучшается" -- the one field of a positive prediction the card puts
    // no "or nil" on. Answered by name from the global the wall declares, the
    // same way the chance behaviour below is: an addon compares it against
    // META_UPGRADE_ITEM, and a number of our own would never equal that.
    lua_getglobal(L, bench.upgradeVector.toUtf8().constData());
    lua_setfield(L, -2, "sysUpgradeVector");
    if (bench.chanceBehavior.isEmpty())
        return 1;
    lua_getglobal(L, bench.chanceBehavior.toUtf8().constData());
    lua_setfield(L, -2, "upgradeChanceBehavior");
    pushLuaText(L, bench.chanceBehavior);
    lua_setfield(L, -2, "sysUpgradeChanceBehavior");
    return 1;
}

int avatarUpgradeMetaItem(lua_State* L) {
    const FixtureMetaUpgrade& bench = worldOf(L).settings().metaUpgrade;
    if (!inPile(L, 1, bench.sources) || !inPile(L, 2, bench.enhancers) ||
        !inPile(L, 3, bench.agents) || indexArgument(L, 4) <= 0)
        return 0;
    worldOf(L).announceItems("EVENT_INVENTORY_CHANGED");
    return 0;
}

// Tools apply to concrete container items only. An ObjectId may also name a
// shop sample, a removed object or a piece of equipment.
[[nodiscard]] FixtureItem* benchItem(lua_State* L, int index) {
    auto& world = worldOf(L);
    const auto id = objectIdItemAt(L, index);
    const auto place = id ? world.items().placementOf(*id) : std::nullopt;
    if (!place || !place->slot || !world.containerOpen(place->container))
        return nullptr;
    auto* held = world.items().find(*id);
    return held != nullptr && held->enabled && !held->locked && held->count > 0 ? held : nullptr;
}

// "Конвертировать метаитем-улучшитель ... применением на нём предмета-
// инструмента" and its duplicating twin. Both check BOTH items, and both
// "иное считается ошибкой и команда игнорируется".
int useMetaTool(lua_State* L, QStringList FixtureMetaUpgrade::* tools) {
    const FixtureMetaUpgrade& bench = worldOf(L).settings().metaUpgrade;
    auto* enhancer = benchItem(L, 1);
    const auto* tool = benchItem(L, 2);
    if (enhancer == nullptr || tool == nullptr || enhancer == tool ||
        !inPile(L, 1, bench.enhancers) || !inPile(L, 2, bench.*tools))
        return 0;
    if (tools == &FixtureMetaUpgrade::duplicators) {
        auto& items = worldOf(L).items();
        const auto free = items.firstFreeSlot(ItemContainer::Inventory);
        if (!free || !withinOwnershipLimit(items, *enhancer, 1))
            return 0;
        FixtureItem copy = *enhancer;
        copy.count = 1;
        copy.kinds.copied = true;
        const auto id = items.addLoose(std::move(copy));
        items.place(ItemContainer::Inventory, *free, id);
    } else {
        enhancer->metaConverted = true;
        enhancer->metaImprovement = 0.0;
    }
    worldOf(L).announceItems("EVENT_INVENTORY_CHANGED");
    return 0;
}

template <QStringList FixtureMetaUpgrade::* Tool>
int avatarUseMetaTool(lua_State* L) {
    return useMetaTool(L, Tool);
}

// "Необходимо вызывать из скрипта при открытии/закрытии диалога" -- the client
// tracks the dialogue so it can tell the addon when it closed by itself.
int avatarShowMetaUpgradeDialog(lua_State* L) {
    worldOf(L).showMetaDialog(lua_toboolean(L, 1) != 0);
    return 0;
}

// ---- the alchemy bench ------------------------------------------------------

int avatarGetAlchemyInfo(lua_State* L) {
    const FixtureAlchemy& bench = worldOf(L).settings().alchemy;
    // "nil, если умения алхимии нет у главного игрока".
    if (bench.skill.isEmpty())
        return 0;
    lua_newtable(L);
    pushBenchResource(L, ResourceKind::Skill, bench.skill);
    lua_setfield(L, -2, "id");
    lua_newtable(L);
    for (const auto& [at, recipe] : std::views::enumerate(bench.recipes)) {
        pushBenchResource(L, ResourceKind::Recipe, recipe);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "recipes");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"correctionCount", bench.correctionCount},
             // "drumsCount ... (0, если active == false)" -- the count IS the
             // active flag, so it is derived rather than written twice.
             {"drumsCount", worldOf(L).alchemyColumns()},
             {"drumSize", bench.drumSize},
             {"perfectBonus", bench.perfectBonus},
             {"perComponentBonus", bench.perComponentBonus},
             {"defaultResultCount", bench.defaultResultCount}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, bench.unusedRollsBonus);
    lua_setfield(L, -2, "unusedRollsBonus");
    // "текущее состояние" -- where in the reaction the bench is. Three flags
    // and not one state: an addon gates a different button on each.
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"active", bench.active},
             {"reactionInited", bench.reactionInited},
             {"finished", bench.finished}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "Если барабан не используется ... то вернёт nil".
int avatarGetAlchemyDrumInfo(lua_State* L) {
    const FixtureAlchemy& bench = worldOf(L).settings().alchemy;
    if (lua_type(L, 1) != LUA_TNUMBER)
        return 0;
    const int drum = indexArgument(L, 1);
    if (drum < 0 || lua_tonumber(L, 1) != drum)
        return 0;
    const auto* slot = drum < worldOf(L).alchemyColumns() ? atOrNull(bench.drums, drum) : nullptr;
    if (slot == nullptr)
        return 0;
    lua_newtable(L);
    if (const auto item = worldOf(L).alchemySlot(drum)) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
        lua_setfield(L, -2, "itemId");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"maxCorrectionsPerColumn", slot->maxCorrectionsPerColumn},
             {"position", slot->position},
             {"correction", slot->correction}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    // "Пустой, пока предмет не положен в слот" -- so an empty slot answers an
    // empty list rather than none at all.
    lua_newtable(L);
    for (const auto& [at, property] : std::views::enumerate(worldOf(L).alchemyProperties(drum))) {
        pushBenchResource(L, ResourceKind::ComponentProperty, property);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "components");
    return 1;
}

// -1 is a real result line. An invalid number must not become that line
// through indexArgument, or the middle line through NaN saturation.
[[nodiscard]] std::optional<int> alchemyLineArgument(lua_State* L) {
    if (lua_type(L, 1) != LUA_TNUMBER)
        return {};
    const auto line = intArgument(L, 1);
    if (line < -1 || line > 1 || lua_tonumber(L, 1) != line)
        return {};
    return line;
}

int avatarGetAlchemyMatchedRecipe(lua_State* L) {
    const auto line = alchemyLineArgument(L);
    const auto match = line ? worldOf(L).alchemyMatch(*line) : std::nullopt;
    if (!match)
        return 0;
    lua_newtable(L);
    pushBenchResource(L, ResourceKind::Recipe, match->recipe);
    lua_setfield(L, -2, "recipeId");
    lua_pushboolean(L, match->perfect ? 1 : 0);
    lua_setfield(L, -2, "perfectRecipe");
    return 1;
}

int avatarIsAlchemyComponentsReady(lua_State* L) {
    lua_pushboolean(L, worldOf(L).alchemyReady() ? 1 : 0);
    return 1;
}

int avatarIsAlchemyLineAvailable(lua_State* L) {
    const auto line = alchemyLineArgument(L);
    lua_pushboolean(L, line && worldOf(L).alchemyLineAvailable(*line) ? 1 : 0);
    return 1;
}

int avatarPutAlchemyItemToSlot(lua_State* L) {
    if (lua_type(L, 2) != LUA_TNUMBER)
        return 0;
    const auto slot = indexArgument(L, 2);
    if (slot < 0 || lua_tonumber(L, 2) != slot)
        return 0;
    const auto item = objectIdItemAt(L, 1);
    if (!item && lua_isnil(L, 1) == 0)
        return 0;
    // The documented call has no return value; failures are reported through events.
    static_cast<void>(worldOf(L).putAlchemyItem(slot, item));
    return 0;
}

int avatarCancelAlchemy(lua_State* L) {
    worldOf(L).cancelAlchemy();
    return 0;
}

int avatarGetComponentInfo(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1, ResourceKind::ComponentProperty);
    if (resource == nullptr)
        return 0;
    for (const FixtureComponent& component : worldOf(L).settings().alchemy.components) {
        if (component.sysName != resource->sysName)
            continue;
        lua_newtable(L);
        pushBenchResource(L, ResourceKind::ComponentProperty, component.sysName);
        lua_setfield(L, -2, "id");
        pushWString(L, component.name);
        lua_setfield(L, -2, "name");
        pushWString(L, component.description);
        lua_setfield(L, -2, "description");
        if (!component.imageSysName.isEmpty()) {
            pushTextureId(L, nullptr, component.imageSysName.toStdString());
            lua_setfield(L, -2, "image");
        }
        return 1;
    }
    return 0;
}

// "или nil (если рецепт не найден ... или итем озарения не прописан в рецепте)"
// -- two ways to answer nothing and one to answer an item.
int avatarGetRecipeAfflatusItem(lua_State* L) {
    const ResourceInfo* const recipe = resourceIdAt(L, 1, ResourceKind::Recipe);
    if (recipe == nullptr)
        return 0;
    for (const auto& [named, item] : worldOf(L).settings().alchemy.afflatus)
        if (named == recipe->sysName && !item.isEmpty()) {
            pushBenchResource(L, ResourceKind::Item, item);
            return 1;
        }
    return 0;
}

int pushAlchemyRecipeInfo(lua_State* L) {
    const auto* named = resourceIdAt(L, 1, ResourceKind::Recipe);
    const auto* recipe = named ? worldOf(L).alchemyRecipe(named->sysName) : nullptr;
    if (!recipe)
        return 0;
    lua_newtable(L);
    pushCraftResource(L, ResourceKind::Recipe, recipe->sysName, recipe->name);
    lua_setfield(L, -2, "id");
    pushWString(L, recipe->name);
    lua_setfield(L, -2, "name");
    pushPlainValuedText(L, recipe->description);
    lua_setfield(L, -2, "description");
    const auto& bench = worldOf(L).settings().alchemy;
    pushBenchResource(L, ResourceKind::Skill, bench.skill);
    lua_setfield(L, -2, "skillId");
    lua_pushinteger(L, recipe->score);
    lua_setfield(L, -2, "score");
    lua_pushinteger(L, bench.defaultResultCount);
    lua_setfield(L, -2, "resultQuantity");
    lua_newtable(L);
    for (const auto& [at, property] : std::views::enumerate(recipe->components)) {
        pushBenchResource(L, ResourceKind::ComponentProperty, property);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "components");
    const auto product = worldOf(L).craftSample(recipe->result);
    if (product) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *product}});
        lua_setfield(L, -2, "defaultItem");
    }
    lua_newtable(L);
    if (product) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *product}});
        lua_rawseti(L, -2, 0);
    }
    lua_setfield(L, -2, "resultItems");
    const auto* item = product ? worldOf(L).items().find(*product) : nullptr;
    lua_pushboolean(L, item && item->bound ? 1 : 0);
    lua_setfield(L, -2, "bindResult");
    return 1;
}

} // namespace

void installCraftLibraries(LuaVm& vm) {
    installLibrary(vm.state(), "craft",
                   {{"GetForgeRecipes", craftForgeRecipes<ForgeSlots::Regular>},
                    {"GetGoldenSlotsForgeRecipes", craftForgeRecipes<ForgeSlots::Golden>},
                    {"GetGoldenSlotsForgeTiersOrder", craftGoldenSlotsTiersOrder},
                    {"GetForgeRecipeInfo", craftGetForgeRecipeInfo},
                    {"MakeForge", craftMakeForge},
                    {"IncreaseQualification", craftIncreaseQualification},
                    {"GetReforgeInfo", craftGetReforgeInfo},
                    {"GetReforgeRecipe", craftGetReforgeRecipe},
                    {"SetReforgeRecipe", craftSetReforgeRecipe},
                    {"GetReforgeComponent", craftGetReforgeComponent},
                    {"PutReforgeComponent", craftPutReforgeComponent},
                    {"MakeReforge", craftMakeReforge},
                    {"GetReforgeVariants", craftGetReforgeVariants},
                    {"FinishReforge", craftFinishReforge},
                    {"DiceCraftState", diceState},
                    {"DiceCraftGetDiceValues", diceGetDiceValues},
                    {"DiceCraftGetCurrentDices", diceGetCurrentDices},
                    {"DiceCraftGetItemSlotsCount", diceGetItemSlotsCount},
                    {"DiceCraftGetLockedSlots", diceGetLockedSlots},
                    {"DiceCraftGetPlacedItems", diceGetPlacedItems},
                    {"DiceCraftGetCurrentRecipe", diceGetCurrentRecipe},
                    {"DiceCraftGetRecipes", diceGetRecipes<DiceRecipes::All>},
                    {"DiceCraftGetInspiredRecipes", diceGetRecipes<DiceRecipes::Inspired>},
                    {"DiceCraftGetRecipeInspiration", diceGetRecipeInspiration},
                    {"DiceCraftGetInspirationLevels", diceGetInspirationLevels},
                    {"GetDiceCraftRecipeResults", diceGetRecipeResults},
                    {"DiceCraftIsJoker", diceIsJoker},
                    {"DiceCraftRecipeIsSameItem", diceRecipeIsSameItem},
                    {"DiceCraftPutItem", dicePutItem},
                    {"DiceCraftEmptySlot", diceEmptySlot},
                    {"DiceCraftUseInspiration", diceUseInspiration}});

    // The recipe book is avatar's by name and the workshop's by content, so it
    // is registered here rather than left as a placeholder in host_avatar.cpp --
    // which is also what installLibrary's duplicate check is there to catch.
    installLibrary(vm.state(), "avatar", {{"GetRecipeInfo", avatarGetRecipeInfo}});
    installLibrary(
        vm.state(), "avatar",
        {{"GetBuildsCount", avatarBuildNumber<&WorldFixture::buildsCount>},
         {"GetBuildsUnlockedCount", avatarBuildNumber<&WorldFixture::buildsUnlocked>},
         {"GetViewedBuild", avatarGetViewedBuild},
         {"GetViewedBuildFreeRubyPoints",
          [](lua_State* state) {
              lua_pushinteger(state, worldOf(state).talents().freeRubyPoints());
              return 1;
          }},
         {"GetViewedBuildFreeStatPoints", avatarBuildNumber<&WorldFixture::viewedFreeStatPoints>},
         {"GetViewedBuildFreeTalentPoints",
          [](lua_State* state) {
              lua_pushinteger(state, worldOf(state).talents().freeTalentPoints());
              return 1;
          }},
         {"SetActiveBuild", avatarSetActiveBuild},
         {"CanUpdateBaseTalent", avatarCanUpdateBaseTalent},
         {"CanUpdateFieldTalent", avatarCanUpdateFieldTalent},
         {"GetCommonFieldTalentInfo", avatarGetCommonFieldTalentInfo},
         {"GetRitualActivePreset", avatarGetRitualActivePreset},
         {"SetRitualActivePreset", avatarSetRitualActivePreset},
         {"GetClassChangerInfo", avatarGetClassChangerInfo},
         {"SetClassChangerInfo", avatarSetClassChangerInfo},
         {"CancelClassChanger", avatarCancelClassChanger},
         {"GetClassChangeData", avatarGetClassChangeData},
         {"GetClassChangerBonusStats", avatarGetClassChangerBonusStats<BonusScope::Everything>},
         {"GetClassChangerRangeBonusStats",
          avatarGetClassChangerBonusStats<BonusScope::RangedOnly>},
         {"CanPlaceMetaUpgradeSource", avatarCanPlaceMeta<&FixtureMetaUpgrade::sources, 1>},
         {"CanPlaceMetaUpgradeEnhancer", avatarCanPlaceMeta<&FixtureMetaUpgrade::enhancers, 2>},
         {"CanPlaceMetaUpgradeAgent", avatarCanPlaceMeta<&FixtureMetaUpgrade::agents, 1>},
         {"IsMetaEnhancerDuplicator", avatarIsMetaEnhancerDuplicator},
         {"GetMetaUpgradeCost", avatarGetMetaUpgradeCost},
         {"GetMetaUpgradeResults", avatarGetMetaUpgradeResults},
         {"UpgradeMetaItem", avatarUpgradeMetaItem},
         {"ConvertMetaEnhancer", avatarUseMetaTool<&FixtureMetaUpgrade::convertors>},
         {"DuplicateMetaEnhancerItem", avatarUseMetaTool<&FixtureMetaUpgrade::duplicators>},
         {"ShowMetaUpgradeDialog", avatarShowMetaUpgradeDialog},
         {"GetAlchemyInfo", avatarGetAlchemyInfo},
         {"GetAlchemyDrumInfo", avatarGetAlchemyDrumInfo},
         {"GetAlchemyMatchedRecipe", avatarGetAlchemyMatchedRecipe},
         {"IsAlchemyComponentsReady", avatarIsAlchemyComponentsReady},
         {"IsAlchemyLineAvailable", avatarIsAlchemyLineAvailable},
         {"PutAlchemyItemToSlot", avatarPutAlchemyItemToSlot},
         {"CancelAlchemy", avatarCancelAlchemy},
         {"GetComponentInfo", avatarGetComponentInfo},
         {"GetRecipeAfflatusItem", avatarGetRecipeAfflatusItem}});
    installLibrary(vm.state(), "unit",
                   {{"GetRitualActivePreset", unitGetRitualActivePreset}});
    // Whoever reports a constant declares it.
    for (const auto& family :
         {std::span<const char* const>(kDummyTypeNames),
          std::span<const char* const>(kUpgradeChanceBehaviorNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });
    vm.declareGlobal("DUMMY_TYPE", [](lua_State* stateL) {
        // The family's own NAME, which the docs list beside its four members
        // rather than as a fifth one. Declared so that a script naming it gets
        // a number instead of the wall's.
        lua_pushinteger(stateL, 0);
    });
}

} // namespace aoui::emu
