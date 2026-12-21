#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/client_workshop.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/text_values.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

enum class AlchemyButton : std::uint8_t {
    Edit,
    Clear,
    Name,
    Score,
    First,
    Previous,
    Next,
    Last,
    Recipe,
    Auto,
    Start,
    Empty,
    Up,
    Down,
    Result,
    Burn,
    Cancel
};

constexpr float kTubeWidth = 64.0F;
constexpr float kRecipeHeight = 54.0F;
constexpr int kLabelPriority = 300;
constexpr int kSearchLength = 80;
constexpr int kCentralSlot = 3;
constexpr int kLastSlot = 5;

[[nodiscard]] QString propertyName(const FixtureAlchemy& bench, const QString& id) {
    const auto it = std::ranges::find(bench.components, id, &FixtureComponent::sysName);
    return it == bench.components.end() ? id : it->name;
}

[[nodiscard]] QString properties(const FixtureAlchemy& bench, const FixtureAlchemyRecipe& recipe) {
    QStringList names;
    for (const auto& id : recipe.components)
        names << propertyName(bench, id);
    return names.join(QStringLiteral(" + "));
}

} // namespace

void ClientHud::setupAlchemy(Widget& form) {
    using enum AlchemyButton;
    alchemy_ = {};
    auto* const main = window(Window::Alchemy);
    auto* const body = at(main, {"Alchemy"});
    auto* const list = at(body, {"RecipeList"});
    auto* const game = at(body, {"Game"});
    if (!main || !body || !list || !game || !run_->world()->workshop())
        return;
    // Leave room for both the title and the action row on a 720p viewport.
    main->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Pos = 8.0F, .Size = 696.0F};
    body->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = 65.0F, .HighPos = 25.0F};
    show(at(main, {"QuestionCorner"}), false);
    show(at(main, {"WindowHeader", "Icon"}), false);
    markup(at(main, {"WindowHeader", "HeaderText"}), clientHeading(caption("Alchemy")));
    show(at(main, {"SkillInfo", "Progress"}), false);
    auto* const title = at(main, {"SkillInfo", "Score"});
    placeWorkshopWidget(title, -60.0F, 5.0F, 520.0F, 27.0F);
    const auto bindButton = [&](Widget* button, AlchemyButton key, int index = 0) {
        action(button, Control::Alchemy, std::to_underlying(key), static_cast<std::size_t>(index));
    };
    auto* const search = at(list, {"Search"});
    auto* const view = at(list, {"View"});
    auto* const container = at(view, {"Container"});
    const auto* const sample = at(&form, {"Recipe"});
    if (!container || !sample)
        return;
    show(at(list, {"Filter"}), false);
    show(at(search, {"Filter"}), false);
    show(at(search, {"Line", "Label"}), false);
    show(at(view, {"Resources"}), false);
    show(at(view, {"NotFound"}), false);
    placeWorkshopWidget(view, 0.0F, 61.0F, 597.0F, 490.0F);
    placeWorkshopWidget(at(search, {"Line"}), 10.0F, 14.0F, 461.0F, 30.0F);
    placeWorkshopWidget(at(search, {"Clear"}), 479.0F, 14.0F, 108.0F, 30.0F);
    alchemy_.field = at(search, {"Line", "Edit"});
    if (auto* edit = dynamic_cast<model::WidgetEditLine*>(alchemy_.field))
        edit->maxSymbolsCount = kSearchLength;
    bindButton(alchemy_.field, Edit);
    bindButton(at(search, {"Line"}), Edit);
    bindButton(at(search, {"Clear"}), Clear);
    markup(at(search, {"Clear"}), clientHeading(caption("Clear")));
    for (const auto* name : {"Name", "Score"}) {
        const auto key = name == std::string_view("Name") ? Name : Score;
        auto* const column = at(view, {"Sort", name});
        show(at(column, {"SortArrow"}), false);
        bindButton(at(column, {"SortButton"}), key);
    }
    auto* const pages = at(view, {"Pagination"});
    bindButton(at(pages, {"ButtonScrollLeftDouble"}), First);
    bindButton(at(pages, {"ButtonScrollLeft"}), Previous);
    bindButton(at(pages, {"ButtonScrollRight"}), Next);
    bindButton(at(pages, {"ButtonScrollRightDouble"}), Last);
    placeWorkshopWidget(at(pages, {"Index"}), 52.0F, 0.0F, 134.0F, 30.0F);
    for (auto&& [i, row] : std::views::enumerate(alchemy_.rows)) {
        row = copy(*container, *sample, std::format("Recipe{:02}", i + 1));
        if (!row)
            continue;
        placeWorkshopWidget(row, 10.0F, kRecipeHeight * static_cast<float>(i), 568.0F,
                            kRecipeHeight);
        show(at(row, {"Favorite"}), false);
        show(at(row, {"Components"}), false);
        placeWorkshopWidget(at(row, {"Name"}), 114.0F, 3.0F, 258.0F, 48.0F);
        auto* const description = label(*row, "Ingredients");
        description->Priority = kLabelPriority;
        placeWorkshopWidget(description, 374.0F, 3.0F, 190.0F, 48.0F);
        if (auto* slot = at(row, {"Result"}))
            alchemy_.products.at(static_cast<std::size_t>(i)) = slotWidget(*slot);
        bindButton(row, Recipe, static_cast<int>(i));
    }
    auto* const controls = at(list, {"Controls"});
    auto* const autoFill = at(controls, {"AutoFill"});
    placeWorkshopWidget(autoFill, 136.0F, 0.0F, 304.0F, 30.0F);
    placeWorkshopWidget(at(autoFill, {""}), 32.0F, 0.0F, 272.0F, 30.0F);
    bindButton(autoFill, Auto);
    bindButton(at(autoFill, {"CheckBox"}), Auto);
    bindButton(at(controls, {"StartButton"}), Start);
    markup(at(controls, {"StartButton"}), clientHeading(caption("Start")));
    auto* const gameControls = at(game, {"Controls"});
    auto* const table = at(game, {"View"});
    show(at(table, {"Recipe", "Components"}), false);
    placeWorkshopWidget(at(table, {"Recipe", "Name"}), 105.0F, 6.0F, 358.0F, 54.0F);
    if (auto* slot = at(table, {"Recipe", "Result"}))
        alchemy_.target = slotWidget(*slot);
    auto* const rolls = at(table, {"Rolls"});
    auto* const results = at(table, {"Results"});
    show(at(gameControls, {"RepeatRecipe"}), false);
    bindButton(at(gameControls, {"BurnButton"}), Burn);
    bindButton(at(gameControls, {"RecipeButton"}), Cancel);
    markup(at(gameControls, {"RecipeButton"}), clientHeading(caption("Cancel")));
    placeWorkshopWidget(at(table, {"CorrectionCount"}), 0.0F, 72.0F, 582.0F, 24.0F);
    placeWorkshopWidget(rolls, 24.0F, 100.0F, 320.0F, 440.0F);
    placeWorkshopWidget(results, 366.0F, 160.0F, 64.0F, 327.0F);
    for (int i = 0; i < WorldHost::kAlchemyColumns; ++i) {
        auto* const bar = at(rolls, {std::format("Bar{:02}", i + 1)});
        auto* const tube = at(bar, {"RollTube"});
        auto* const area = at(tube, {"RollWindow"});
        if (!area)
            continue;
        show(at(bar, {"CorrectionCount"}), false);
        if (auto* slot = at(bar, {"Component", "Slot"})) {
            auto& ingredient = alchemy_.ingredients.at(static_cast<std::size_t>(i));
            ingredient = slotWidget(*slot);
            show(ingredient.count, false);
            bindButton(slot, Empty, i);
        }
        bindButton(at(tube, {"ActionUp"}), Up, i);
        bindButton(at(tube, {"ActionDown"}), Down, i);
        for (auto* part : WidgetRegistry::childrenOf(*area))
            show(part, false);
        for (int line = -1; line <= 1; ++line) {
            auto* const row = label(*area, std::format("Line{}", line + 1));
            row->Priority = kLabelPriority;
            placeWorkshopWidget(row, 0.0F, 102.0F + 51.0F * static_cast<float>(line), 54.0F, 50.0F);
        }
    }
    for (int i = 1; i <= kLastSlot; ++i) {
        auto* const result = at(results, {std::format("Result{:02}", i)});
        if (!result)
            continue;
        if (i == 1 || i == kLastSlot) {
            show(result, false);
            continue;
        }
        auto* const info = label(*result, "Product");
        info->Priority = kLabelPriority;
        placeWorkshopWidget(info, 54.0F, 0.0F, 162.0F, 50.0F);
        const int row = kCentralSlot - i + 1;
        if (auto* slot = at(result, {"Slot"}))
            alchemy_.results.at(static_cast<std::size_t>(row)) = slotWidget(*slot);
        bindButton(result, Result, row);
    }
}

bool ClientHud::editingAlchemy() const {
    return live(alchemy_.field) && run_->focusedWidget() == alchemy_.field;
}

void ClientHud::updateAlchemy() {
    auto* const main = window(Window::Alchemy);
    if (!shown(main))
        return;
    const auto& world = *run_->world();
    if (!world.alchemyActive()) {
        alchemy_.playing = false;
        alchemy_.status.clear();
        closeWindow(Window::Alchemy);
        return;
    }
    if (world.alchemyBusy()) {
        alchemy_.playing = true;
        if (editingAlchemy()) {
            run_->binding().setFocused(nullptr);
            if (!shown(main))
                return;
        }
    }
    auto* const list = at(main, {"Alchemy", "RecipeList"});
    auto* const game = at(main, {"Alchemy", "Game"});
    show(list, !alchemy_.playing);
    show(game, alchemy_.playing);
    if (alchemy_.playing && game) {
        updateAlchemyGame(*game);
    } else if (list) {
        updateAlchemyRecipes(*list);
    }
    markup(at(main, {"SkillInfo", "Score"}), workshopCaption(alchemy_.status));
}

void ClientHud::updateAlchemyRecipes(Widget& list) {
    auto& state = alchemy_;
    const auto& binding = run_->binding();
    const auto& world = *run_->world();
    const auto& bench = world.settings().alchemy;
    const auto& recipes = bench.recipeDetails;
    if (live(state.field)) {
        const auto query =
            binding.textValues().value(*state.field, {}).value_or(QString{}).trimmed();
        if (query != state.query) {
            state.query = query;
            state.offset = 0;
        }
    }
    state.order.clear();
    for (const auto& [i, recipe] : std::views::enumerate(recipes))
        if (recipe.name.contains(state.query, Qt::CaseInsensitive) ||
            properties(bench, recipe).contains(state.query, Qt::CaseInsensitive))
            state.order.push_back(static_cast<std::size_t>(i));
    std::ranges::stable_sort(state.order, [&](std::size_t a, std::size_t b) {
        const auto& left = recipes.at(state.descending ? b : a);
        const auto& right = recipes.at(state.descending ? a : b);
        return state.byName ? left.name.compare(right.name, Qt::CaseInsensitive) < 0
                            : left.score < right.score;
    });
    if (!state.selected || !std::ranges::contains(state.order, *state.selected))
        state.selected = state.order.empty() ? std::nullopt : std::optional{state.order.front()};
    auto* const view = at(&list, {"View"});
    for (const auto* key : {"Name", "Score"}) {
        const bool name = key == std::string_view("Name");
        auto title = name ? caption("Recipe") : caption("Skill");
        if (state.byName == name)
            title += state.descending ? QStringLiteral(" ↓") : QStringLiteral(" ↑");
        markup(at(view, {"Sort", key, "SortButton"}), clientHeading(title));
    }
    for (const auto& [i, row] : std::views::enumerate(state.rows)) {
        if (!live(row))
            continue;
        const auto* index = atOrNull(state.order, state.offset + static_cast<std::size_t>(i));
        show(row, index != nullptr);
        if (!index)
            continue;
        const auto& recipe = recipes.at(*index);
        const int variant = state.selected == *index ? 1 : 0;
        if (const auto* button = at(row, {"Button"});
            button && binding.registry().variantOf(*button) != variant)
            binding.registry().setVariant(*button, variant);
        markup(at(row, {"Score"}), workshopCaption(QString::number(recipe.score)));
        markup(at(row, {"Name"}), workshopCaption(recipe.name));
        markup(at(row, {"Ingredients"}), workshopCaption(properties(bench, recipe)));
        updateSlot(state.products.at(static_cast<std::size_t>(i)),
                   world.craftSample(recipe.result));
    }
    const auto pages =
        std::max(std::size_t{1}, (state.order.size() + state.rows.size() - 1) / state.rows.size());
    markup(at(view, {"Pagination", "Index"}),
           workshopCaption(
               QStringLiteral("%1 / %2").arg(state.offset / state.rows.size() + 1).arg(pages)));
    const int autoFill = state.autoFill ? 1 : 0;
    if (const auto* box = at(&list, {"Controls", "AutoFill", "CheckBox"});
        box && binding.registry().variantOf(*box) != autoFill)
        binding.registry().setVariant(*box, autoFill);
    if (auto* start = at(&list, {"Controls", "StartButton"}))
        start->Enabled = state.selected.has_value();
    state.status =
        state.selected ? recipes.at(*state.selected).description : caption("No recipes found");
}

void ClientHud::updateAlchemyGame(Widget& game) {
    const auto& world = *run_->world();
    const auto& bench = world.settings().alchemy;
    auto* const view = at(&game, {"View"});
    auto* const header = at(view, {"Recipe"});
    const auto* target =
        alchemy_.selected ? atOrNull(bench.recipeDetails, *alchemy_.selected) : nullptr;
    show(header, target != nullptr);
    if (target) {
        markup(at(header, {"Name"}), clientHeading(target->name + QStringLiteral("   ·   ") +
                                                   properties(bench, *target)));
        updateSlot(alchemy_.target, world.craftSample(target->result));
    }
    auto* const rolls = at(view, {"Rolls"});
    const auto count = world.alchemyColumns();
    for (int i = 0; i < WorldHost::kAlchemyColumns; ++i) {
        auto* const bar = at(rolls, {std::format("Bar{:02}", i + 1)});
        show(bar, i < count);
        if (!bar || i >= count)
            continue;
        bar->Placement.X.Pos =
            kTubeWidth *
            (static_cast<float>(i) + static_cast<float>(WorldHost::kAlchemyColumns - count) / 2.0F);
        updateSlot(alchemy_.ingredients.at(static_cast<std::size_t>(i)), world.alchemySlot(i));
        auto* const tube = at(bar, {"RollTube"});
        for (const auto* name : {"ActionUp", "ActionDown"})
            if (auto* button = at(tube, {name}))
                button->Enabled = world.canTurnAlchemy(i);
        for (int line = -1; line <= 1; ++line)
            markup(at(tube, {"RollWindow", std::format("Line{}", line + 1)}),
                   clientHeading(propertyName(bench, world.alchemyProperty(i, line))));
    }
    markup(at(view, {"CorrectionCount"}),
           clientHeading(caption("Turns left: %1").arg(world.alchemyTurnsLeft())));
    for (int line = -1; line <= 1; ++line) {
        auto* const result = at(view, {"Results", std::format("Result{:02}", kCentralSlot - line)});
        const auto match = world.alchemyMatch(line);
        const auto* recipe = match ? world.alchemyRecipe(match->recipe) : nullptr;
        show(result, recipe != nullptr && (!bench.finished || world.alchemySelectedLine() == line));
        const auto* slot = at(result, {"Slot"});
        if (!slot || !recipe || !match)
            continue;
        const int row = line + 1;
        auto& icon = alchemy_.results.at(static_cast<std::size_t>(row));
        updateSlot(icon, world.craftSample(recipe->result));
        const int quantity = world.alchemyQuantity(*match);
        text(icon.count, QString::number(quantity));
        markup(at(result, {"Product"}),
               clientHeading(recipe->name + (match->perfect ? QStringLiteral(" ★") : QString{})));
    }
    auto* const burn = at(&game, {"Controls", "BurnButton"});
    const auto title = bench.finished ? caption("Collect") : caption("React");
    markup(burn, clientHeading(title));
    show(burn, !bench.reactionInited || bench.finished);
    if (alchemy_.status.isEmpty())
        alchemy_.status = bench.finished         ? caption("Collect your potion")
                          : bench.reactionInited ? caption("Turn the drums and select a result")
                          : world.alchemyReady() ? caption("Start the reaction")
                                                 : caption("Right-click ingredients in your bag");
}

bool ClientHud::alchemyWheel(const Widget* picked, int direction) {
    if (alchemy_.playing || !shown(window(Window::Alchemy)) ||
        !under(picked, window(Window::Alchemy)))
        return false;
    const auto key = direction > 0 ? AlchemyButton::Next : AlchemyButton::Previous;
    return alchemyClick(Button{.control = Control::Alchemy, .index = std::to_underlying(key)});
}

bool ClientHud::alchemyIngredient(ItemId id) {
    auto& world = *run_->world();
    for (int i = 0; i < world.alchemyColumns(); ++i) {
        if (!world.alchemySlot(i)) {
            alchemy_.playing = true;
            alchemy_.status =
                world.putAlchemyItem(i, id) ? QString{} : caption("Unsuitable ingredient");
            break;
        }
    }
    return true;
}

bool ClientHud::alchemyClick(Button button) {
    using enum AlchemyButton;
    auto& state = alchemy_;
    auto& world = *run_->world();
    const auto kind = static_cast<AlchemyButton>(button.index);
    const auto index = button.objective.value_or(0);
    auto& binding = run_->binding();
    if (!shown(window(Window::Alchemy)) || !world.alchemyActive())
        return false;
    if (kind == Edit && live(state.field)) {
        binding.setFocused(state.field);
        if (live(state.field)) {
            const auto value = binding.textValues().value(*state.field, {}).value_or(QString{});
            binding.registry().setCursorPos(*state.field, static_cast<int>(value.size()));
        }
        return true;
    }
    if (editingAlchemy())
        binding.setFocused(nullptr);
    state.status.clear();
    const auto pageSize = state.rows.size();
    const auto last = state.order.empty() ? 0 : (state.order.size() - 1) / pageSize * pageSize;
    switch (kind) {
    case Edit:
        break;
    case Clear:
        if (live(state.field)) {
            binding.textValues().set(*state.field, {}, QString{});
            binding.registry().setCursorPos(*state.field, 0);
        }
        break;
    case Score:
    case Name:
        state.descending = state.byName == (kind == Name) && !state.descending;
        state.byName = kind == Name;
        state.offset = 0;
        break;
    case First:
        state.offset = 0;
        break;
    case Previous:
        state.offset = state.offset < pageSize ? 0 : state.offset - pageSize;
        break;
    case Next:
        state.offset = std::min(state.offset + pageSize, last);
        break;
    case Last:
        state.offset = last;
        break;
    case Recipe:
        if (const auto* row = atOrNull(state.order, state.offset + index))
            state.selected = *row;
        break;
    case Auto:
        state.autoFill = !state.autoFill;
        break;
    case Start:
        if (state.selected) {
            state.playing = true;
            const auto& recipe = world.settings().alchemy.recipeDetails.at(*state.selected);
            if (state.autoFill && !world.fillAlchemyRecipe(recipe))
                state.status = caption("Not enough ingredients");
        }
        break;
    case Empty:
        if (!world.settings().alchemy.reactionInited &&
            !world.putAlchemyItem(static_cast<int>(index), std::nullopt))
            return false;
        break;
    case Up:
    case Down:
        world.turnAlchemy(static_cast<int>(index), kind == Down ? 1 : -1);
        break;
    case Result:
        world.chooseAlchemyLine(static_cast<int>(index) - 1);
        break;
    case Burn:
        if (world.settings().alchemy.finished) {
            if (!world.takeAlchemyResult())
                state.status = caption("Check your bag and ingredients");
        } else {
            world.reactAlchemy();
        }
        break;
    case Cancel:
        world.cancelAlchemy();
        break;
    }
    updateAlchemy();
    return true;
}

} // namespace aoui::emu
