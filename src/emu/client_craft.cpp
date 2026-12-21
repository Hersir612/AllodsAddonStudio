#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/client_workshop.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/text_values.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_craft.h"
#include "emu/world_items.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;
using enum WorldHost::DiceCommand;

enum class CraftAction : std::uint8_t {
    Search,
    Clear,
    Name,
    Score,
    Select,
    Component,
    Fill,
    Start,
    Cancel,
    LockDie,
    Roll,
    Inspire,
    Take,
    Repeat,
    Previous,
    Next
};

constexpr std::size_t kRows = 4;
constexpr std::size_t kSlots = 4; // The client's ComponentsPanel has four cells.
constexpr int kSearchLength = 80;
constexpr float kMainHeight = 650.0F;
constexpr float kRowHeight = 54.0F;
constexpr float kComponentWidth = 64.0F;
constexpr float kDiceWidth = 74.0F;

[[nodiscard]] QString itemName(const WorldHost& world, const QString& name) {
    const auto sample = world.craftSample(name);
    const auto* item = sample ? world.items().find(*sample) : nullptr;
    return item && !item->name.isEmpty() ? item->name : name;
}

void enable(WidgetRegistry& registry, Widget* button, bool enabled) {
    if (button && registry.alive(*button) && button->Enabled.value_or(true) != enabled) {
        button->Enabled = enabled;
        registry.touch();
    }
}

} // namespace

void ClientHud::setupCraft(Widget& form) {
    craft_ = {};
    auto* const main = window(Window::Craft);
    if (!main || !run_->world()->workshop())
        return;
    auto* recipes = at(main, {"Action", "Recipes"});
    auto* game = at(main, {"Action", "GameWindow"});
    if (!recipes || !game)
        return;
    main->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = kMainHeight};
    placeWorkshopWidget(at(main, {"Action"}), 19, 62, 597, 568);
    show(at(main, {"QuestionCorner"}), false);
    show(at(main, {"WindowHeader", "Icon"}), false);
    markup(at(main, {"WindowHeader", "HeaderText"}), clientHeading(caption("Crafting")));
    craft_.recipes = recipes;
    craft_.game = game;
    craft_.status = at(main, {"SkillInfo", "Progress"});
    setupCraftBook(form, *recipes);
    setupCraftDice(form, *game);
}

void ClientHud::setupCraftBook(Widget& form, Widget& recipes) {
    auto* search = at(&recipes, {"Search"});
    auto* list = at(&recipes, {"RecipeList"});
    auto* container = at(list, {"RecipeContainer"});
    const auto* sample = at(&form, {"RecipePanel"});
    if (!search || !list || !container || !sample)
        return;
    const auto bind = [&](Widget* widget, CraftAction op, const QString& title) {
        action(widget, Control::Craft, std::to_underlying(op));
        markup(widget, clientHeading(title));
    };
    show(at(&recipes, {"Tags"}), false);
    show(at(&recipes, {"CraftFilter"}), false);
    show(at(search, {"TagLineContainer"}), false);
    show(at(search, {"FilterButton"}), false);
    placeWorkshopWidget(search, 0, 0, 597, 48);
    placeWorkshopWidget(at(search, {"SearchLine"}), 10, 7, 455, 30);
    placeWorkshopWidget(at(search, {"ClearButton"}), 474, 7, 110, 30);
    show(at(search, {"SearchLine", "Label"}), false);
    craft_.field = at(search, {"SearchLine", "EditLine"});
    if (auto* edit = dynamic_cast<model::WidgetEditLine*>(craft_.field))
        edit->maxSymbolsCount = kSearchLength;
    action(craft_.field, Control::Craft, std::to_underlying(CraftAction::Search));
    action(at(search, {"SearchLine"}), Control::Craft, std::to_underlying(CraftAction::Search));
    bind(at(search, {"ClearButton"}), CraftAction::Clear, caption("Clear"));
    placeWorkshopWidget(list, 0, 48, 597, 472);
    placeWorkshopWidget(container, 12, 49, 573, kRowHeight * kRows);
    // Client templates contain no concrete recipes. Use a small reusable pool.
    for (auto* child : WidgetRegistry::childrenOf(*container))
        child->TransparentInput = true;
    for (const auto* key : {"Name", "Score"})
        show(at(list, {"Sort", key, "SortArrow"}), false);
    bind(at(list, {"Sort", "Name", "SortButton"}), CraftAction::Name, caption("Recipe"));
    bind(at(list, {"Sort", "Score", "SortButton"}), CraftAction::Score, caption("Skill"));
    for (std::size_t i = 0; i < kRows; ++i) {
        auto* row = copy(*container, *sample, std::format("Recipe{:02}", i + 1));
        auto* content = at(row, {"RecipeMain"});
        auto* icon = at(content, {"Results", "DefaultItem"});
        if (!row || !content || !icon)
            break;
        placeWorkshopWidget(row, 0, static_cast<float>(i) * kRowHeight, 568, kRowHeight);
        show(at(row, {"RecipeRelated"}), false);
        for (const auto* part : {"Favorite", "Components"})
            show(at(content, {part}), false);
        for (const auto* part : {"ResultItem1", "ResultItem2", "ResultItem3"})
            show(at(content, {"Results", part}), false);
        placeWorkshopWidget(at(content, {"Score"}), 12, 7, 84, 40);
        placeWorkshopWidget(at(content, {"Results"}), 104, 0, 48, 54);
        placeWorkshopWidget(at(content, {"Name"}), 162, 5, 394, 44);
        action(content, Control::Craft, std::to_underlying(CraftAction::Select), i);
        craft_.rows.push_back({.root = row, .result = slotWidget(*icon)});
    }
    auto* pages = at(list, {"Pagination"});
    placeWorkshopWidget(pages, 174, 273, 240, 30);
    placeWorkshopWidget(at(pages, {"Pages"}), 32, 0, 176, 30);
    for (const auto* key : {"ButtonScrollLeftDouble", "ButtonScrollRightDouble"})
        show(at(pages, {key}), false);
    action(at(pages, {"ButtonScrollLeft"}), Control::Craft,
           std::to_underlying(CraftAction::Previous));
    action(at(pages, {"ButtonScrollRight"}), Control::Craft, std::to_underlying(CraftAction::Next));
    placeWorkshopWidget(label(*list, "Details"), 10, 308, 575, 32);
    placeWorkshopWidget(label(*list, "Materials"), 10, 345, 575, 32);
    placeWorkshopWidget(label(*list, "Hint"), 10, 433, 575, 28);
    auto* panel = at(list, {"ComponentsPanel"});
    // The native plate paints four fixed sockets and an unnamed caption.
    // Our cells are centred for the actual number of ingredients.
    if (panel) {
        panel->BackLayer = {};
        panel->FrontLayer = {};
        show(at(panel, {""}), false);
    }
    placeWorkshopWidget(panel, 0, 380, 597, 48);
    for (std::size_t i = 0; i < kSlots; ++i) {
        auto* cell = at(panel, {std::format("ComponentItem{}", i)});
        if (!cell)
            break;
        show(at(cell, {"ContextBuy"}), false);
        action(cell, Control::Craft, std::to_underlying(CraftAction::Component), i);
        craft_.components.push_back(slotWidget(*cell));
    }
    // Use the stock text button skin for Auto Fill so its action is explicit.
    auto* const start = at(&recipes, {"StartButton"});
    show(at(&recipes, {"AutoFill"}), false);
    if (start) {
        auto* fill = copy(recipes, *start, "Fill");
        placeWorkshopWidget(fill, 204, 530, 190, 30);
        bind(fill, CraftAction::Fill, caption("Auto fill"));
    }
    placeWorkshopWidget(start, 442, 530, 145, 30);
    bind(start, CraftAction::Start, caption("Start"));
    placeWorkshopWidget(at(&recipes, {"HelpButton"}), 10, 530, 145, 30);
    bind(at(&recipes, {"HelpButton"}), CraftAction::Cancel, caption("Cancel"));
}

void ClientHud::setupCraftDice(Widget& form, Widget& game) {
    placeWorkshopWidget(&game, 65, 0, 466, 556);
    auto* board = at(&game, {"GamePanel"});
    auto* tray = at(board, {"GameDicePanel"});
    const auto* sample = at(&form, {"GameDice"});
    if (!board || !tray || !sample)
        return;
    for (const auto* name :
         {"QualificationPanel", "SourceDicePanel", "LockDicePanel", "Foreground", "ResultsPanel"})
        show(at(board, {name}), false);
    placeWorkshopWidget(board, 0, 0, 466, 510);
    placeWorkshopWidget(at(board, {"Background"}), 0, 0, 466, 510);
    placeWorkshopWidget(at(board, {"ResultInfo"}), 28, 124, 410, 78);
    if (auto* icon = at(board, {"ResultInfo", "Icon"}))
        craft_.result = slotWidget(*icon);
    placeWorkshopWidget(label(*board, "Possible"), 8, 77, 450, 32);
    placeWorkshopWidget(label(*board, "LockHint"), 8, 212, 450, 32);
    placeWorkshopWidget(label(*board, "Attempts"), 16, 344, 434, 32);
    placeWorkshopWidget(tray, 0, 250, 466, 88);
    for (std::size_t i = 0; i < kSlots; ++i) {
        auto* cell = copy(*tray, *sample, std::format("Die{}", i));
        if (!cell)
            break;
        // The padlock belongs below the value, outside the numeral's line.
        placeWorkshopWidget(at(cell, {"Border"}), 0, 0, 47, 62);
        placeWorkshopWidget(at(cell, {"Lock"}), 3, 48, 40, 39);
        auto* number = label(*cell, "Value");
        placeWorkshopWidget(number, 0, 0, 47, 58);
        number->Priority = 300;
        action(cell, Control::Craft, std::to_underlying(CraftAction::LockDie), i);
        craft_.dice.push_back(cell);
    }
    auto* insight = at(board, {"InsightPanel"});
    show(at(insight, {"InspirationReplicContextBuy"}), false);
    show(at(insight, {"Progress"}), false);
    show(at(insight, {"Text"}), true);
    placeWorkshopWidget(at(insight, {"Text"}), 12, 8, 390, 32);
    action(at(insight, {"InsightButton"}), Control::Craft,
           std::to_underlying(CraftAction::Inspire));
    auto* tools = at(board, {"Toolbar"});
    placeWorkshopWidget(tools, 110, 385, 246, 40);
    show(at(tools, {"RerollCount"}), false);
    action(at(tools, {"RerollButton"}), Control::Craft, std::to_underlying(CraftAction::Roll));
    auto* take = at(board, {"TakeButton"});
    placeWorkshopWidget(take, 140, 450, 186, 36);
    markup(take, clientHeading(caption("Take result")));
    action(take, Control::Craft, std::to_underlying(CraftAction::Take));
    auto* bottom = at(&game, {"BottomPanel"});
    placeWorkshopWidget(bottom, 0, 519, 466, 32);
    placeWorkshopWidget(at(bottom, {"RepeatRecipe"}), 8, 0, 254, 32);
    markup(at(bottom, {"RepeatRecipe", "Text"}), clientHeading(caption("Repeat recipe")));
    action(at(bottom, {"RepeatRecipe"}), Control::Craft, std::to_underlying(CraftAction::Repeat));
    markup(at(bottom, {"HelpButton"}), clientHeading(caption("Cancel")));
    action(at(bottom, {"HelpButton"}), Control::Craft, std::to_underlying(CraftAction::Cancel));
}

void ClientHud::updateCraftBook() {
    auto& state = craft_;
    const auto& binding = run_->binding();
    const auto& world = *run_->world();
    const auto& book = world.craft().diceRecipes();
    if (live(state.field)) {
        const auto filter =
            binding.textValues().value(*state.field, {}).value_or(QString{}).trimmed();
        if (state.filter != filter) {
            state.filter = filter;
            state.offset = 0;
        }
    }
    state.matches.clear();
    for (const auto& [i, recipe] : std::views::enumerate(book)) {
        if (state.filter.isEmpty() || recipe.name.contains(state.filter, Qt::CaseInsensitive))
            state.matches.push_back(static_cast<std::size_t>(i));
    }
    const auto less = [&](std::size_t a, std::size_t b) {
        const auto& lhs = book.at(a);
        const auto& rhs = book.at(b);
        return state.sort == CraftSort::Score ? lhs.score < rhs.score : lhs.name < rhs.name;
    };
    if (state.sort != CraftSort::Book) {
        std::ranges::stable_sort(state.matches, [&](std::size_t a, std::size_t b) {
            return state.descending ? less(b, a) : less(a, b);
        });
    }
    if (state.selection && !std::ranges::contains(state.matches, *state.selection))
        state.selection.reset();
    if (!state.selection && !state.matches.empty())
        state.selection = state.matches.front();
    auto* list = at(state.recipes, {"RecipeList"});
    auto* pages = at(list, {"Pagination"});
    show(pages, state.matches.size() > kRows);
    markup(at(pages, {"Pages"}),
           workshopCaption(QStringLiteral("%1 / %2")
                               .arg(state.offset / kRows + 1)
                               .arg((state.matches.size() + kRows - 1) / kRows)));
    show(at(list, {"NotFound"}), state.matches.empty());
    for (auto&& [i, row] : std::views::enumerate(state.rows)) {
        const auto* index = atOrNull(state.matches, state.offset + static_cast<std::size_t>(i));
        show(row.root, index != nullptr);
        row.recipe.reset();
        if (!index)
            continue;
        row.recipe = *index;
        const auto& recipe = book.at(*index);
        auto* content = at(row.root, {"RecipeMain"});
        show(at(content, {"Current"}), state.selection == row.recipe);
        markup(at(content, {"Score"}), workshopCaption(QString::number(recipe.score)));
        markup(at(content, {"Name"}), workshopCaption(recipe.name));
        updateSlot(row.result, world.craftSample(recipe.defaultItemSysName));
    }
    const auto* selected = state.selection ? atOrNull(book, *state.selection) : nullptr;
    const auto count = selected ? selected->components.size() : 0;
    const auto& board = world.craft().dicePlacedItems();
    const bool fits = count > 0 && std::cmp_less_equal(count, state.components.size()) &&
                      count == world.craft().diceSlots();
    const bool match = fits && selected == world.craft().matchingRecipe();
    enable(binding.registry(), at(state.recipes, {"StartButton"}), match);
    enable(binding.registry(), at(state.recipes, {"Fill"}), fits && !match);
    QStringList names;
    for (auto&& [index, cell] : std::views::enumerate(state.components)) {
        const auto i = static_cast<int>(index);
        show(cell.widget, live(cell.widget) && fits && i < count);
        if (!fits || i >= count || !live(cell.widget))
            continue;
        const float x = 278.0F + (static_cast<float>(i) - (static_cast<float>(count) - 1) / 2) *
                                     kComponentWidth;
        placeWorkshopWidget(cell.widget, x, 4, 40, 40);
        const auto found = board.find(i);
        const auto item = found == board.end() ? std::nullopt : found->second.item;
        updateSlot(cell, item);
        const auto& name = selected->components.at(i);
        names.append(itemName(world, name));
        text(cell.count, item ? QString::number(found->second.count) : QStringLiteral("+"));
    }
    markup(at(list, {"Details"}), selected ? workshopCaption(selected->description) : QString{});
    markup(at(list, {"Materials"}), workshopCaption(names.join(QStringLiteral("   ·   "))));
    markup(at(list, {"Hint"}),
           workshopCaption(fits ? caption("Click a slot to place or remove a material")
                                : caption("No matching recipe")));
}

void ClientHud::updateCraftDice() {
    auto& state = craft_;
    const auto& world = *run_->world();
    const auto& craft = world.craft();
    const auto* recipe = craft.diceRecipe(craft.diceCurrentRecipe());
    if (!recipe)
        return;
    auto* board = at(state.game, {"GamePanel"});
    auto* insight = at(board, {"InsightPanel"});
    auto& registry = run_->binding().registry();
    const auto inspiration = craft.inspiration(*recipe);
    markup(at(insight, {"Text"}), clientHeading(caption("Inspiration %1").arg(inspiration)));
    enable(registry, at(insight, {"InsightButton"}), inspiration > 0);
    const auto result = craft.diceProduct();
    updateSlot(state.result, world.craftSample(result.sysName));
    markup(at(board, {"ResultInfo", "Name"}),
           clientHeading(
               QStringLiteral("%1 × %2").arg(itemName(world, result.sysName)).arg(result.count)));
    QStringList results;
    for (const auto& variant : recipe->results)
        results << QStringLiteral("%1 × %2  %3")
                       .arg(craft.diceSlots())
                       .arg(variant.diceValue)
                       .arg(itemName(world, variant.itemSysName));
    markup(at(board, {"Possible"}), clientHeading(results.join(QStringLiteral("   ·   "))));
    markup(at(board, {"LockHint"}), clientHeading(caption("Click dice to lock them (%1 / %2)")
                                                      .arg(craft.diceLockedSlots().size())
                                                      .arg(craft.maxLockedDices())));
    const auto& rolled = craft.diceCurrentDices();
    for (auto&& [index, cell] : std::views::enumerate(state.dice)) {
        const auto i = static_cast<int>(index);
        const auto die = rolled.find(i);
        show(cell, die != rolled.end());
        if (die == rolled.end() || !live(cell))
            continue;
        placeWorkshopWidget(
            cell,
            209.0F +
                (static_cast<float>(i) - (static_cast<float>(rolled.size()) - 1) / 2) * kDiceWidth,
            0, 47, 88);
        const bool held = std::ranges::contains(craft.diceLockedSlots(), i);
        show(at(cell, {"Lock"}), held);
        markup(at(cell, {"Value"}),
               QStringLiteral("<body alignx='center' aligny='middle' fontsize='26' bold='1' "
                              "outline='2' outlinecolor='0xff17110a' color='%1'>%2</body>")
                   .arg(held ? QStringLiteral("0xffffd66b") : QStringLiteral("0xffffffff"))
                   .arg(die->second));
    }
    markup(at(board, {"Attempts"}),
           clientHeading(caption("Rerolls left %1").arg(craft.rerollsLeft())));
    enable(registry, at(board, {"Toolbar", "RerollButton"}),
           craft.rerollsLeft() > 0 && craft.diceLockedSlots().size() < rolled.size());
    const auto* check = at(state.game, {"BottomPanel", "RepeatRecipe", "Checkbox"});
    const int variant = state.repeat ? 1 : 0;
    if (live(check) && registry.variantOf(*check) != variant)
        registry.setVariant(*check, variant);
}

void ClientHud::updateCraft() {
    auto* main = window(Window::Craft);
    if (!shown(main) || !live(craft_.recipes) || !live(craft_.game))
        return;
    const auto& craft = run_->world()->craft();
    if (!craft.diceActive()) {
        closeWindow(Window::Craft);
        return;
    }
    const auto playing = craft.diceGameStarted();
    show(craft_.recipes, !playing);
    show(craft_.game, playing);
    if (playing) {
        if (editingCraft())
            run_->binding().setFocused(nullptr);
        updateCraftDice();
    } else {
        updateCraftBook();
    }
    markup(at(main, {"SkillInfo", "Score"}),
           clientHeading(caption("Qualification %1").arg(craft.qualification())));
    markup(craft_.status, clientHeading(craft_.message));
}

bool ClientHud::editingCraft() const {
    return live(craft_.field) && run_->focusedWidget() == craft_.field;
}

void ClientHud::fillCraft() {
    auto& world = *run_->world();
    const auto* selected =
        craft_.selection ? atOrNull(world.craft().diceRecipes(), *craft_.selection) : nullptr;
    if (!selected || std::cmp_greater(selected->components.size(), kSlots))
        return;
    // Search may have selected a different recipe from the one on the board.
    const auto prior = world.craft().dicePlacedItems();
    for (const auto& [slot, material] : prior)
        if (selected->components.value(slot) != material.sysName)
            world.playDice({.command = EmptySlot, .slot = slot});
    for (const auto& [index, name] : std::views::enumerate(selected->components)) {
        const auto slot = static_cast<int>(index);
        const auto id = world.availableMaterial(name, slot);
        if (!id) {
            craft_.message = caption("Not enough materials");
            return;
        }
        world.playDice({.command = Place, .slot = slot, .material = {.sysName = name, .item = id}});
    }
}

bool ClientHud::craftIngredient(ItemId id) {
    auto& world = *run_->world();
    const auto* item = world.items().find(id);
    const auto* selected =
        craft_.selection ? atOrNull(world.craft().diceRecipes(), *craft_.selection) : nullptr;
    if (!selected || !item || world.craft().diceGameStarted() ||
        std::cmp_greater(selected->components.size(), kSlots))
        return false;
    for (const auto& [index, name] : std::views::enumerate(selected->components)) {
        const auto slot = static_cast<int>(index);
        if (item->sysName == name && !world.craft().dicePlacedItems().contains(slot)) {
            craft_.message.clear();
            world.playDice(
                {.command = Place, .slot = slot, .material = {.sysName = name, .item = id}});
            updateCraft();
            return true;
        }
    }
    return false;
}

bool ClientHud::craftWheel(const Widget* picked, int direction) {
    if (!shown(craft_.recipes) || !under(picked, craft_.recipes))
        return false;
    if (direction > 0 && craft_.offset + kRows < craft_.matches.size())
        ++craft_.offset;
    else if (direction < 0 && craft_.offset > 0)
        --craft_.offset;
    updateCraft();
    flushVisibility();
    return true;
}

bool ClientHud::craftClick(Button button) {
    if (!shown(window(Window::Craft)))
        return false;
    auto& state = craft_;
    auto& world = *run_->world();
    const auto& craft = world.craft();
    const auto& book = craft.diceRecipes();
    const auto index = button.objective.value_or(0);
    const auto op = static_cast<CraftAction>(button.index);
    if (op == CraftAction::Search && shown(state.field)) {
        run_->binding().setFocused(state.field);
        return true;
    }
    if (editingCraft())
        run_->binding().setFocused(nullptr);
    state.message.clear();
    const auto* selected = state.selection ? atOrNull(book, *state.selection) : nullptr;
    switch (op) {
    case CraftAction::Search:
        break;
    case CraftAction::Clear:
        if (live(state.field)) {
            run_->binding().textValues().set(*state.field, {}, QString{});
            run_->binding().registry().setCursorPos(*state.field, 0);
        }
        break;
    case CraftAction::Name:
    case CraftAction::Score: {
        const auto sort = op == CraftAction::Score ? CraftSort::Score : CraftSort::Name;
        state.descending = state.sort == sort && !state.descending;
        state.sort = sort;
        state.offset = 0;
        break;
    }
    case CraftAction::Previous:
        state.offset -= std::min(state.offset, kRows);
        break;
    case CraftAction::Next:
        if (state.offset + kRows < state.matches.size())
            state.offset += kRows;
        break;
    case CraftAction::Select:
        if (const auto* row = atOrNull(state.rows, index);
            row && row->recipe && row->recipe != state.selection) {
            state.selection = row->recipe;
            const auto prior = craft.dicePlacedItems();
            for (const auto& [slot, material] : prior)
                world.playDice({.command = EmptySlot, .slot = slot});
        }
        break;
    case CraftAction::Component:
        if (selected && index < kSlots && std::cmp_less(index, selected->components.size())) {
            const auto slot = static_cast<int>(index);
            const auto& name = selected->components.at(slot);
            if (craft.dicePlacedItems().contains(slot))
                world.playDice({.command = EmptySlot, .slot = slot});
            else if (const auto id = world.availableMaterial(name, slot))
                world.playDice(
                    {.command = Place, .slot = slot, .material = {.sysName = name, .item = id}});
            else
                state.message = caption("Not enough materials");
        }
        break;
    case CraftAction::Fill:
        fillCraft();
        break;
    case CraftAction::Start:
        if (selected) {
            world.playDice({.command = StartGame, .recipe = selected->sysName});
            if (!craft.diceGameStarted())
                state.message = caption("Not enough materials");
        }
        break;
    case CraftAction::LockDie:
        if (index < kSlots) {
            const auto slot = static_cast<int>(index);
            const auto lock = std::ranges::contains(craft.diceLockedSlots(), slot)
                                  ? CraftWorld::Lock::Clear
                                  : CraftWorld::Lock::Set;
            world.playDice({.command = Lock, .slot = slot, .lock = lock});
        }
        break;
    case CraftAction::Roll:
        world.playDice({.command = Reroll});
        break;
    case CraftAction::Inspire:
        world.playDice({.command = UseInspiration});
        break;
    case CraftAction::Repeat:
        state.repeat = !state.repeat;
        break;
    case CraftAction::Cancel:
        world.cancelDice();
        closeWindow(Window::Craft);
        return true;
    case CraftAction::Take: {
        const auto result = craft.diceProduct();
        // The finish handler may immediately start another game. The check and
        // the transaction run synchronously before any Lua handler is invoked.
        const bool ready = canCollectDice(world);
        world.playDice({.command = FinishGame});
        if (!ready)
            state.message = caption("Check your materials and bag space");
        else {
            state.message =
                QStringLiteral("%1 × %2").arg(itemName(world, result.sysName)).arg(result.count);
            if (state.repeat && craft.diceActive() && craft.dicePlacedItems().empty())
                fillCraft();
        }
        break;
    }
    }
    updateCraft();
    return true;
}
} // namespace aoui::emu
