#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <vector>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/widget_registry.h"
#include "emu/world_quests.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr float kQuestHeight = 26.0F;
constexpr float kCounterHeight = 22.0F;

bool belongsToZone(const FixtureQuest& quest, const FixtureZonesMap* zone) {
    if (!zone)
        return false;
    const auto here = [&](const FixtureQuestLocation& location) {
        return location.zonesMap == zone->sysName;
    };
    return quest.zonesMap == zone->sysName ||
           (quest.returnLocation && here(*quest.returnLocation)) ||
           std::ranges::any_of(quest.objectives, [&](const auto& objective) {
               return std::ranges::any_of(objective.locations, here);
           });
}

void sizeRow(Widget& row, float top, float height, WidgetRegistry& registry) {
    auto& axis = row.Placement.Y;
    if (axis.Align == WIDGET_ALIGN_LOW && axis.Pos == top && axis.Size == height)
        return;
    axis = {.Align = WIDGET_ALIGN_LOW, .Pos = top, .Size = height};
    registry.touch();
}

void passThroughDecorations(const Widget& list) {
    // CTS containers may include an anonymous panel as both a child and their border.
    for (auto* child : WidgetRegistry::childrenOf(list))
        if (dynamic_cast<model::WidgetPanel*>(child) && child->Name.empty())
            child->TransparentInput = true;
}

constexpr auto kSelectedColour = "0xffffd477";
constexpr auto kCompleteColour = "0xff8fc78b";
constexpr auto kObjectiveColour = "0xffdedede";

QString coloured(const QString& value, const char* colour) {
    return QStringLiteral("<body color=\"%1\">%2</body>")
        .arg(QString::fromLatin1(colour), value.toHtmlEscaped());
}
} // namespace

bool ClientHud::trackerClick(Button button, const Widget* picked) {
    switch (button.control) {
    case Control::TrackerFilter:
        switch (questFilter_) {
        case QuestFilter::Zone:
            questFilter_ = QuestFilter::World;
            break;
        case QuestFilter::World:
            questFilter_ = QuestFilter::Current;
            break;
        case QuestFilter::Current:
            questFilter_ = QuestFilter::Zone;
            break;
        }
        updateTracker(TrackerView::Screen);
        break;
    case Control::TrackerHide:
        trackerCollapsed_ = !trackerCollapsed_;
        show(screenTracker_.list, !trackerCollapsed_);
        updateTracker(TrackerView::Screen);
        break;
    case Control::TrackerSelect:
    case Control::TrackerExpand: {
        const auto quest = static_cast<std::size_t>(button.index);
        if (button.control == Control::TrackerExpand ||
            (!button.objective && under(picked, mapTracker_.list))) {
            if (expandedQuests_.erase(quest) == 0)
                expandedQuests_.insert(quest);
        }
        selectTrackerQuest(quest, button.objective);
        updateWindows();
        break;
    }
    case Control::TrackerCurrent:
        if (trackerQuest_)
            toggleCurrentQuest(*trackerQuest_);
        break;
    case Control::TrackerJournal:
        if (trackerQuest_)
            openQuestJournal(*trackerQuest_);
        break;
    case Control::MapZones:
        if (live(zoneMenu_) && live(zoneLabel_)) {
            const auto bar = run_->layout().rectOf(*zoneLabel_);
            const auto main = run_->layout().rectOf(*window(Window::Map));
            if (bar && main) {
                zoneMenu_->Placement.X.Pos = bar->x - main->x;
                zoneMenu_->Placement.Y.Pos = bar->y + bar->h - main->y;
                show(zoneMenu_, !shown(zoneMenu_));
            }
        }
        break;
    case Control::MapZone:
        worldMapOverride_ = static_cast<std::size_t>(button.index);
        show(zoneMenu_, false);
        updateWorldMap();
        break;
    default:
        return false;
    }
    flushVisibility();
    return true;
}

void ClientHud::setupMapZones(Widget& form, Widget* toolbar) {
    auto* const bar = at(toolbar, {"DropdownBarL2"});
    zoneLabel_ = at(bar, {"DropdownBarText"});
    zoneMenu_ = nullptr;
    const auto* menu = at(&form, {"DropdownMenu"});
    const auto* item = at(&form, {"DropdownItem"});
    if (!bar || !menu || !item)
        return;
    for (auto* child : WidgetRegistry::childrenOf(*toolbar))
        show(child, child == bar);
    toolbar->Priority = 80;
    toolbar->PickChildrenOnly = true;
    bar->Placement.X.Pos = 0.0F;
    action(bar, Control::MapZones);
    if (zoneLabel_)
        zoneLabel_->TransparentInput = true;
    zoneMenu_ = copy(*window(Window::Map), *menu, "ZoneMenu");
    auto* const container = at(zoneMenu_, {"DropdownContainer"});
    if (!container)
        return;
    if (auto* content = at(container, {"DropdownContent"}))
        content->TransparentInput = true;
    constexpr float height = 26.0F;
    std::size_t count = 0;
    for (const auto& [i, zone] : std::views::enumerate(run_->world()->maps().maps())) {
        if (!zone.showInList)
            continue;
        auto* const row =
            copy(*container, *item, std::format("Zone{}", i + 1), ChildPlacement::Element);
        if (!row)
            break;
        row->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        row->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = height};
        text(at(row, {"DropdownItemText"}), zone.name);
        action(row, Control::MapZone, static_cast<int>(i));
        show(row, true);
        ++count;
    }
    zoneMenu_->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Size = bar->Placement.X.Size};
    zoneMenu_->Placement.Y = {.Align = WIDGET_ALIGN_LOW,
                              .Size = 20.0F +
                                      height * static_cast<float>(std::min(count, std::size_t{8}))};
    show(zoneMenu_, false);
}

void ClientHud::setTrackerVariant(Widget* widget, int variant) {
    auto& registry = run_->binding().registry();
    if (live(widget) && registry.variantOf(*widget) != variant)
        registry.setVariant(*widget, variant);
}

void ClientHud::setupTracker(TrackerView view, Widget& form, Widget* root) {
    auto& list = view == TrackerView::Screen ? screenTracker_ : mapTracker_;
    list = {.root = root,
            .list = at(root, {"PanelContainer"}),
            .rowTemplate = at(&form, {"QuestPanel"}),
            .counterTemplate = at(&form, {"CounterPanel"}),
            .toolbar = at(root, {"ToolbarPanel"})};
    if (!list.list || !list.toolbar || !list.rowTemplate || !list.counterTemplate)
        return;
    root->PickChildrenOnly = true;
    list.toolbar->PickChildrenOnly = true;
    list.list->PickChildrenOnly = true;
    passThroughDecorations(*list.list);
    list.content = panel(*list.list, "Quests");
    list.content->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
    addElement(*list.list, *list.content);
    for (auto* button : WidgetRegistry::childrenOf(*list.toolbar))
        show(button, false);
    const auto enable = [&](const char* name, Control control) {
        auto* button = at(list.toolbar, {name});
        action(button, control);
        show(button, true);
    };
    if (view == TrackerView::Screen) {
        show(at(root, {"DailyQuestPanel"}), false);
        show(list.list, !trackerCollapsed_);
        enable("ButtonToggleMode", Control::TrackerFilter);
        enable("ButtonToggleHide", Control::TrackerHide);
        auto* mode = at(list.toolbar, {"ButtonToggleMode"});
        if (mode)
            mode->Placement.X.HighPos = 68.0F;
    } else {
        enable("ButtonMakeCurrent", Control::TrackerCurrent);
        enable("ButtonQuestLog", Control::TrackerJournal);
    }
    updateTracker(view);
}

void ClientHud::updateTracker(TrackerView view) {
    const bool screen = view == TrackerView::Screen;
    auto& list = screen ? screenTracker_ : mapTracker_;
    if (!live(list.content))
        return;
    const auto& world = *run_->world();
    const auto& book = world.quests();
    if (screen) {
        setTrackerVariant(at(list.toolbar, {"ButtonToggleMode"}), static_cast<int>(questFilter_));
        setTrackerVariant(at(list.toolbar, {"ButtonToggleHide"}), trackerCollapsed_ ? 1 : 0);
        if (trackerCollapsed_)
            return;
    }
    const auto zoneId = !screen && worldMapOverride_ ? worldMapOverride_ : world.maps().current();
    const auto* zone = zoneId ? world.maps().map(*zoneId) : nullptr;
    std::vector<std::size_t> quests;
    for (std::size_t i = 0; i < book.count(); ++i) {
        const auto& quest = *book.at(i);
        if (quest.offered || quest.completed || quest.state == QuestState::Completed)
            continue;
        if ((!screen || questFilter_ == QuestFilter::Zone) && !belongsToZone(quest, zone))
            continue;
        if (screen && questFilter_ == QuestFilter::Current && book.current() != i)
            continue;
        quests.push_back(i);
    }
    const auto order = [&](std::size_t i) {
        const auto& quest = *book.at(i);
        return std::tuple{book.current() != i,
                          quest.timerTimeLeftMs.value_or(std::numeric_limits<std::int64_t>::max()),
                          quest.level, QStringView{quest.name}};
    };
    std::ranges::stable_sort(quests, {}, order);
    if (!screen) {
        const bool selected = trackerQuest_ && std::ranges::contains(quests, *trackerQuest_);
        auto* current = at(list.toolbar, {"ButtonMakeCurrent"});
        const auto* quest = selected ? book.at(*trackerQuest_) : nullptr;
        show(current, quest != nullptr && quest->state != QuestState::Failed);
        setTrackerVariant(current, selected && trackerQuest_ == book.current() ? 1 : 0);
        show(at(list.toolbar, {"ButtonQuestLog"}), selected);
    }
    float top = 0.0F;
    for (const auto& [pos, id] : std::views::enumerate(quests)) {
        const auto i = static_cast<std::size_t>(pos);
        if (i == list.rows.size())
            list.rows.emplace_back();
        paintTrackerRow(list, list.rows.at(i), id, view, top);
    }
    for (const auto& row : std::span{list.rows}.subspan(quests.size()))
        show(row.root, false);
    sizeRow(*list.content, 0.0F, top, run_->binding().registry());
}

void ClientHud::paintTrackerRow(TrackerList& list, TrackerRow& row, std::size_t id,
                                TrackerView view, float& top) {
    const auto& book = run_->world()->quests();
    const auto& quest = *book.at(id);
    auto& registry = run_->binding().registry();
    if (!live(row.root)) {
        row = {};
        row.root = copy(*list.content, *list.rowTemplate, std::format("Quest{}", list.rows.size()));
        if (!row.root)
            return;
        row.root->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        auto* task = at(row.root, {"QuestTaskPanel"});
        if (task)
            task->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = kQuestHeight};
        if (auto* title = at(task, {"QuestTask"})) {
            title->TransparentInput = true;
            title->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
        }
        if (const auto* container = at(row.root, {"CounterContainer"}))
            passThroughDecorations(*container);
        show(at(row.root, {"Actions"}), false);
        show(at(row.root, {"QuestIcon"}), false);
        show(at(row.root, {"Shine"}), false);
        if (auto* current = at(row.root, {"CurrentQuest"}); current && view == TrackerView::Screen)
            current->Placement.X.HighPos = 22.0F;
    }
    show(row.root, true);
    const auto index = static_cast<int>(id);
    action(row.root, Control::TrackerSelect, index);
    auto* task = at(row.root, {"QuestTaskPanel"});
    auto title = quest.name;
    if (quest.state == QuestState::ReadyToReturn)
        title += QStringLiteral(" · ") + caption("Ready to turn in");
    else if (quest.state == QuestState::Failed)
        title += QStringLiteral(" · ") + caption("Failed");
    markup(at(task, {"QuestTask"}),
           coloured(title, trackerQuest_ == id ? kSelectedColour : "0xffffffff"));
    show(at(row.root, {"CurrentQuest"}), book.current() == id);
    const bool expanded = expandedQuests_.contains(id);
    auto* toggle = at(row.root, {"ButtonToggleSubTask"});
    action(toggle, Control::TrackerExpand, index);
    show(toggle, std::ranges::any_of(quest.objectives, [](const auto& o) { return !o.internal; }));
    setTrackerVariant(toggle, expanded ? 1 : 0);
    auto* counters = at(row.root, {"CounterContainer"});
    show(counters, expanded);
    std::size_t used = 0;
    if (expanded && counters) {
        for (const auto& [n, objective] : std::views::enumerate(quest.objectives)) {
            if (objective.internal)
                continue;
            if (used == row.counters.size())
                row.counters.push_back(nullptr);
            auto*& cell = row.counters.at(used);
            if (!live(cell)) {
                cell = copy(*counters, *list.counterTemplate, std::format("Objective{}", used + 1));
                if (!cell)
                    break;
                cell->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 10.0F};
                show(at(cell, {"CounterDesc"}), false);
                show(at(cell, {"Actions"}), false);
                if (auto* value = at(cell, {"CounterText"})) {
                    value->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
                    value->Placement.X = {
                        .Align = WIDGET_ALIGN_BOTH, .Pos = 10.0F, .HighPos = 9.0F};
                    value->TransparentInput = true;
                }
            }
            const auto number = static_cast<std::size_t>(n);
            action(cell, Control::TrackerSelect, index, number);
            sizeRow(*cell, static_cast<float>(used) * kCounterHeight, kCounterHeight, registry);
            QString line = objective.name;
            if (objective.showCounterValue)
                line += QStringLiteral("  %1/%2").arg(objective.progress).arg(objective.required);
            const bool focus = trackerQuest_ == id && trackerObjective_ == number;
            const auto* colour =
                objective.progress >= objective.required ? kCompleteColour : kObjectiveColour;
            markup(at(cell, {"CounterText"}), coloured(line, focus ? kSelectedColour : colour));
            show(cell, true);
            ++used;
        }
    }
    for (auto* cell : std::span{row.counters}.subspan(used))
        show(cell, false);
    const float height = kQuestHeight + static_cast<float>(used) * kCounterHeight;
    sizeRow(*row.root, top, height, registry);
    top += height;
}

void ClientHud::selectTrackerQuest(std::size_t quest, std::optional<std::size_t> objective) {
    trackerQuest_ = quest;
    trackerObjective_ = objective;
    if (objective)
        expandedQuests_.insert(quest);
}

void ClientHud::toggleCurrentQuest(std::size_t quest) {
    auto& world = *run_->world();
    auto& book = world.quests();
    const auto* selected = book.at(quest);
    if (selected && !selected->offered && !selected->completed &&
        (selected->state == QuestState::InProgress ||
         selected->state == QuestState::ReadyToReturn) &&
        book.track(book.current() == quest ? std::nullopt : std::optional{quest}))
        world.announceCurrentQuest();
    updateWindows();
}

void ClientHud::openQuestJournal(std::size_t quest) {
    if (!live(window(Window::QuestLog)))
        return;
    questPage_ = 0;
    selectTabs(questTabs_, questPage_);
    selectedQuest_ = quest;
    if (shown(window(Window::Map)))
        closeWindow(Window::Map);
    if (!shown(window(Window::QuestLog)))
        static_cast<void>(toggleWindow(Window::QuestLog));
    else
        updateQuestLog();
}

void ClientHud::openQuestMap(std::size_t quest) {
    const auto* entry = run_->world()->quests().at(quest);
    if (!entry || !live(window(Window::Map)))
        return;
    const auto zone = mapForQuest(*entry);
    if (!zone)
        return;
    worldMapOverride_ = zone;
    selectTrackerQuest(quest, {});
    if (shown(window(Window::QuestLog)))
        closeWindow(Window::QuestLog);
    if (!shown(window(Window::Map)))
        static_cast<void>(toggleWindow(Window::Map));
    else
        updateWindows();
}

} // namespace aoui::emu
