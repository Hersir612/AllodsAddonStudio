#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <map>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QColor>
#include <QSet>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/layer_colors.h"
#include "emu/reaction_bus.h"
#include "emu/resource_ids.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_sheet.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {

struct ClientHud::CharacterEntry {
    QString name{};
    QString value{};
    QString category{};
    const FixtureSkill* skill = nullptr;
};

namespace {

using model::Widget;
using enum model::WidgetAlign;
constexpr auto kCurrencyPage = std::size_t{1};
constexpr auto kReputationPage = std::size_t{2};
constexpr float kEmptyRowHeight = 24.0F;
constexpr auto kCharacter = "ContextCharacter2";

[[nodiscard]] QString displayName(const QString& name, const QString& sysName) {
    return name.isEmpty() ? sysName : name;
}

void passInputThroughBorder(Widget* list) {
    const auto* container = dynamic_cast<const model::WidgetContainer*>(list);
    if (container != nullptr)
        if (auto* border = dynamic_cast<Widget*>(container->border.target))
            border->TransparentInput = true;
}

} // namespace

QColor ClientHud::equipmentColor(ItemQuality quality) {
    constexpr std::array<QRgb, kItemQualityNames.size()> colors{
        0xffaaa094, 0xff8c8c8c, 0xffbebebe, 0xffe6e4dc, 0xff71c44b,
        0xff5b9ce2, 0xffae76dc, 0xffeba649, 0xff5ed6ca, 0xffd3798c};
    return QColor::fromRgb(colors.at(static_cast<std::size_t>(quality)));
}

void ClientHud::setupCharacter(Widget& form) {
    characterForm_ = &form;
    characterListsReady_.fill(false);
    characterFolders_.clear();
    characterTitlesReady_ = false;
    titleRows_.clear();
    auto* const main = window(Window::Character);
    characterInfo_ = at(main, {"Info"});
    characterFeatures_ = at(main, {"FrameFeatures"});
    constexpr std::array tabNames{"Equipment", "Currency", "Reputation", "Skills"};
    constexpr std::array pages{"FrameEquipment", "FrameCurrency", "FrameReputation", "FrameSkills"};
    for (const auto& [index, name] : std::views::enumerate(tabNames)) {
        const auto i = static_cast<std::size_t>(index);
        auto* const tab = at(main, {"TabsPanel", name});
        characterTabs_.at(i) = tab;
        characterPages_.at(i) = at(main, {pages.at(i)});
        action(tab, Control::CharacterPage, static_cast<int>(index));
    }

    auto* const gear = characterPages_.front();
    equipment_.clear();
    const auto addSlot = [this](Widget* widget, DressSlot dress) {
        if (widget == nullptr)
            return;
        for (const auto* name : {"Flare", "StatIcon", "TopLeftIcon", "Quality", "Low", "Lock"})
            show(at(widget, {name}), false);
        for (const auto* name : {"Cooldown", "Countdown", "Level", "Locked"})
            show(at(widget, {"Frame", name}), false);
        if (auto* const quality = at(widget, {"Quality"}))
            if (const auto* const frame = at(widget, {"Frame"})) {
                // The imported quality art uses opaque black under additive
                // blending. Reuse the slot's transparent bevel for the tint.
                quality->BackLayer = {};
                quality->FrontLayer = frame->FrontLayer;
                quality->TransparentInput = true;
            }
        const auto slot = slotWidget(*widget);
        show(slot.count, false);
        action(widget, Control::CharacterItem, static_cast<int>(equipment_.size()));
        equipment_.emplace_back(dress, slot);
    };
    constexpr auto kMainEquipmentSlots = static_cast<int>(DressSlot::Bag);
    for (int i = 0; i < kMainEquipmentSlots; ++i)
        addSlot(at(gear, {std::format("Slot{:02}", i + 1)}), static_cast<DressSlot>(i));
    addSlot(at(gear, {"AdditionalSlots", "SlotBag"}), DressSlot::Bag);
    addSlot(at(gear, {"Slot23"}), DressSlot::Artifact1);
    addSlot(at(gear, {"Slot24"}), DressSlot::Artifact2);
    addSlot(at(gear, {"Slot25"}), DressSlot::Artifact3);
    for (const auto* name : {"WeaponVisual", "Hearthstone", "Slot22"}) {
        auto* const frame = at(gear, {"AdditionalSlots", name, "Frame"});
        for (const auto* example : {"Icon", "Cooldown", "Count", "Countdown"})
            show(at(frame, {example}), false);
    }
    show(at(gear, {"RitualPanel"}), false);
    show(at(gear, {"HaloPanel"}), false);
    auto* const gearScore = at(gear, {"Gearscore"});
    const auto score = run_->world()->avatar().gearScore;
    show(gearScore, score > 0);
    text(at(gearScore, {"Label"}), score > 0 ? QString::number(score) : QString{});
    if (auto* const view = at(gear, {"CharacterView"})) {
        view->TransparentInput = true;
        auto* const placeholder = label(*view, "CharacterPreview");
        placeholder->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        placeholder->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = kEmptyRowHeight};
        const auto& avatar = run_->world()->avatar();
        markup(placeholder,
               QStringLiteral("<body alignx=\"center\">%1</body>")
                   .arg(displayName(avatar.raceClassLabel, avatar.classLabel).toHtmlEscaped()));
    }

    auto* const titles = at(main, {"Titles"});
    auto* const current = at(titles, {"CurrentTitle"});
    titleList_ = at(titles, {"Container"});
    passInputThroughBorder(titleList_);
    auto* const titleButton = at(current, {"Button"});
    action(titleButton, Control::CharacterTitleList);
    action(at(current, {"Name"}), Control::CharacterTitleList);
    const auto& avatar = run_->world()->avatar();
    const bool hasTitles =
        !avatar.title.isEmpty() ||
        std::ranges::any_of(avatar.titles, [](const QString& name) { return !name.isEmpty(); });
    show(titleButton, live(titleList_) && at(&form, {"TitlePlate"}) != nullptr && hasTitles);
    auto* const veteranBadge = at(main, {"WindowHeader", "VeteranReward"});
    action(veteranBadge, Control::CharacterVeteran);
    show(veteranBadge, !avatar.veteranRank.isEmpty());
    setupCharacterStats(form);
    chooseCharacterPage(0);
    updateCharacter();
}

void ClientHud::setupCharacterTitles() {
    if (characterTitlesReady_ || !live(titleList_) || !live(characterForm_))
        return;
    characterTitlesReady_ = true;
    const auto* const plate = at(characterForm_, {"TitlePlate"});
    if (plate == nullptr)
        return;

    QSet<QString> seen;
    const auto addTitle = [this, plate, &seen](const QString& name) {
        if (seen.contains(name))
            return;
        seen.insert(name);
        auto* const row =
            copy(*titleList_, *plate, std::format("Title{:02}", titleRows_.size() + 1),
                 ChildPlacement::Element);
        if (row == nullptr)
            return;
        show(row, true);
        text(row, name.isEmpty() ? stockText(kCharacter, "TitleDefault", "No title") : name);
        action(row, Control::CharacterTitle, static_cast<int>(titleRows_.size()));
        titleRows_.emplace_back(row, name);
    };
    const auto& avatar = run_->world()->avatar();
    addTitle({});
    for (const auto& name : avatar.titles)
        addTitle(name);
    addTitle(avatar.title);
}

void ClientHud::setupCharacterStats(Widget& form) {
    const auto& sheet = run_->world()->sheet().sheet();
    characterStats_ = at(characterFeatures_, {"StatsPanel"});
    characterSpecial_ = at(characterFeatures_, {"SpecialStats"});
    action(at(characterFeatures_, {"ButtonToggleFeatures"}), Control::CharacterFeatures);
    show(at(characterFeatures_, {"Tabs"}), false);
    for (const auto* name : {"Disabled", "DistributePanel"})
        show(at(characterStats_, {name}), false);
    show(at(characterSpecial_, {"Disabled"}), false);

    const auto fillStat = [this](Widget* row, const QString& name, const FixtureStat& stat) {
        show(row, !name.isEmpty());
        auto* const title = at(row, {"Name"});
        auto* const value = at(row, {"Value"});
        for (auto* const label : {title, value}) {
            if (label == nullptr)
                continue;
            label->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 3.0F, .HighPos = 3.0F};
            label->Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_DEFAULT;
            label->Placement.Y.Size = kEmptyRowHeight;
        }
        textValue(title, name);
        textValue(value, QString::number(stat.effective(), 'f', 2));
        show(at(row, {"Icon"}), false);
        show(at(row, {"Value", "TooLow"}), false);
        show(at(row, {"Improved"}), false);
    };
    fillStat(at(characterStats_, {"Main", "Stat01"}),
             stockText(kCharacter, "ENUM_InnateStats_Power", "Power", "InnateStats"), sheet.power);
    fillStat(at(characterStats_, {"Main", "Stat02"}),
             stockText(kCharacter, "ENUM_InnateStats_Stamina", "Stamina", "InnateStats"),
             sheet.stamina);
    const auto* const secondary = at(characterStats_, {"Secondary"});
    if (live(secondary))
        for (const auto& [i, row] : std::views::enumerate(WidgetRegistry::childrenOf(*secondary))) {
            const auto* stat = atOrNull(sheet.innate, i);
            if (stat == nullptr || stat->sysName.isEmpty()) {
                show(row, false);
                continue;
            }
            const auto key = stat->sysName.toStdString();
            fillStat(row,
                     stat->name.isEmpty() ? stockText(kCharacter, key, key.c_str(), "InnateStats")
                                          : stat->name,
                     *stat);
        }

    auto* const list = at(characterSpecial_, {"Container"});
    const auto* const plate = at(&form, {"SpecialStatsContainerItem"});
    if (!live(list) || plate == nullptr)
        return;
    const auto addStat = [this, list, plate](std::string name, const QString& label,
                                             const QString& value) {
        auto* const row = copy(*list, *plate, std::move(name), ChildPlacement::Element);
        if (row == nullptr)
            return;
        show(row, true);
        textValue(at(row, {"Name"}), label);
        show(at(row, {"Value"}), !value.isEmpty());
        textValue(at(row, {"Value", "Label"}), value);
        show(at(row, {"Recommended"}), false);
    };
    constexpr std::array groupKeys{"Offence", "Defence"};
    for (const auto& [i, key] : std::views::enumerate(groupKeys)) {
        const auto* type = kSpecialStatTypeNames.at(static_cast<std::size_t>(i));
        auto group = sheet.special | std::views::filter([type](const FixtureStat& stat) {
                         return stat.type == QLatin1StringView(type);
                     });
        if (group.empty())
            continue;
        addStat(key, stockText(kCharacter, key, key, "SpecStatsHeader"), {});
        for (const auto& stat : group)
            addStat(stat.sysName.toStdString(), displayName(stat.name, stat.sysName),
                    QString::number(stat.effective(), 'f', 2));
    }
    for (const auto& stat : sheet.special) {
        const auto known = std::ranges::any_of(kSpecialStatTypeNames, [&stat](const auto* type) {
            return stat.type == QLatin1StringView(type);
        });
        if (!known)
            addStat(stat.sysName.toStdString(), displayName(stat.name, stat.sysName),
                    QString::number(stat.effective(), 'f', 2));
    }
    if (!sheet.resistances.empty())
        if (const auto* const source = at(&form, {"SpecialStatsResistsPanel"})) {
            auto* const row = copy(*list, *source, "Resistances", ChildPlacement::Element);
            if (row != nullptr) {
                show(row, true);
                textValue(at(row, {"ResistsLabel"}),
                          stockText(kCharacter, "ResistanceCharacter", "Resistances"));
                constexpr std::array symbols{"Element", "Divine", "Nature", "Armor"};
                for (const auto& [name, id, key] :
                     std::views::zip(symbols, kResistanceNames, kResistanceSysNames)) {
                    auto* const entry = at(row, {name});
                    const auto stat =
                        std::ranges::find_if(sheet.resistances, [id, key](const auto& value) {
                            return value.sysName == QLatin1StringView(id) ||
                                   value.sysName == QLatin1StringView(key);
                        });
                    show(entry, stat != sheet.resistances.end());
                    show(at(entry, {"Icon"}), false);
                    if (stat != sheet.resistances.end())
                        textValue(at(entry, {"Value"}), QString::number(stat->effective(), 'f', 2));
                }
            }
        }
}

void ClientHud::fillCharacterList(Widget* list, const char* plateName, const char* folderName,
                                  std::span<const CharacterEntry> entries) {
    const auto* const plate = at(characterForm_, {plateName});
    auto* const folder = folderName != nullptr ? at(characterForm_, {folderName}) : nullptr;
    const bool groupEntries =
        at(folder, {"Container"}) != nullptr && at(folder, {"Frame"}) != nullptr;
    if (!live(list) || plate == nullptr)
        return;
    passInputThroughBorder(list);
    if (entries.empty()) {
        auto* const empty = label(*list, "Empty");
        empty->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 12.0F};
        empty->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = kEmptyRowHeight};
        addElement(*list, *empty);
        text(empty, caption("No entries"));
        return;
    }
    std::map<QString, std::size_t> folders;
    for (const auto& [index, entry] : std::views::enumerate(entries)) {
        auto* parent = list;
        CharacterFolder* opened = nullptr;
        if (groupEntries && !entry.category.isEmpty()) {
            const auto [group, inserted] =
                folders.try_emplace(entry.category, characterFolders_.size());
            if (inserted) {
                auto* const root =
                    copy(*list, *folder, std::format("{}{:02}", folderName, folders.size()),
                         ChildPlacement::Element);
                auto* const body = at(root, {"Container"});
                auto* const frame = at(root, {"Frame"});
                if (root != nullptr && body != nullptr && frame != nullptr) {
                    passInputThroughBorder(body);
                    auto* const button = at(frame, {"Button"});
                    action(frame, Control::CharacterFolder, static_cast<int>(group->second));
                    text(at(frame, {"Label"}), entry.category);
                    show(at(root, {"Shield"}), false);
                    show(root, true);
                    characterFolders_.push_back(
                        {.root = root,
                         .body = body,
                         .button = button,
                         .headerHeight = frame->Placement.Y.Size.value_or(kEmptyRowHeight)});
                    showCharacterFolder(characterFolders_.back(), FolderState::Collapsed);
                } else {
                    show(root, false);
                    folders.erase(group);
                }
            }
            if (const auto found = folders.find(entry.category); found != folders.end()) {
                opened = &characterFolders_.at(found->second);
                parent = opened->body;
            }
        }
        auto* const row = copy(*parent, *plate, std::format("{}{:02}", plateName, index + 1),
                               ChildPlacement::Element);
        if (row == nullptr)
            continue;
        show(row, true);
        text(at(row, {"Name"}), entry.name);
        text(at(row, {"Value"}), entry.value);
        show(at(row, {"Icon"}), false);
        if (entry.skill != nullptr) {
            const auto& skill = *entry.skill;
            const int cap = skill.currentMaxScore > 0 ? skill.currentMaxScore : skill.maxScore;
            const auto progress = [this](Widget* frame, std::string_view gaugeName,
                                         float fraction) {
                show(frame, fraction >= 0.0F);
                if (auto* const gauge = at(frame, {gaugeName});
                    gauge != nullptr && fraction >= 0.0F)
                    gauge->Placement.X.Size =
                        gauge->Placement.X.Size.value_or(0.0F) * std::min(fraction, 1.0F);
            };
            const auto fraction =
                cap > 0 ? static_cast<float>(std::max(0, *skill.score)) / static_cast<float>(cap)
                        : -1.0F;
            progress(at(row, {"GaugeFrame"}), "Gauge", fraction);
            progress(at(row, {"GaugeExpFrame"}), "GaugeExp",
                     skill.exp ? static_cast<float>(std::max(0, *skill.exp)) / 100.0F : -1.0F);
            if (cap > 0)
                text(at(row, {"Value"}), QStringLiteral("%1 / %2").arg(*skill.score).arg(cap));
        }
        if (opened != nullptr) {
            const auto* body = dynamic_cast<const model::WidgetScrollableContainer*>(parent);
            const int interval = body != nullptr ? body->elementsInterval.value_or(0) : 0;
            opened->bodyHeight +=
                row->Placement.Y.Size.value_or(kEmptyRowHeight) + static_cast<float>(interval);
        }
    }
}

void ClientHud::setupCharacterLists(std::size_t page) {
    if (page == 0 || !live(characterForm_) || characterListsReady_.at(page))
        return;
    characterListsReady_.at(page) = true;
    auto& world = *run_->world();
    auto* const panel = characterPages_.at(page);
    const auto resourceName = [&world](ResourceKind kind, const QString& id) {
        const auto* resource = world.resources().find(kind, id);
        return resource == nullptr ? id : displayName(resource->name, id);
    };
    std::vector<CharacterEntry> entries;
    if (page == kCurrencyPage) {
        for (const auto& value : world.settings().currencies)
            entries.push_back(
                {.name = displayName(value.name, value.sysName),
                 .value = value.maxValue > 0
                              ? QStringLiteral("%1 / %2").arg(value.value).arg(value.maxValue)
                              : QString::number(value.value),
                 .category = resourceName(ResourceKind::CurrencyCategory, value.category)});
        show(at(panel, {"Empty"}), false);
        fillCharacterList(at(panel, {"Container"}), "CurrencyPlate", "CurrencyFolder", entries);
        return;
    }
    if (page == kReputationPage) {
        constexpr std::array reputations{
            "REPUTATION_LEVEL_HOSTILITY",   "REPUTATION_LEVEL_ENEMY",
            "REPUTATION_LEVEL_UNFRIENDLY",  "REPUTATION_LEVEL_NEUTRAL",
            "REPUTATION_LEVEL_KINDLY",      "REPUTATION_LEVEL_FRIENDLY",
            "REPUTATION_LEVEL_CONFIDENTIAL"};
        for (const auto& standing : world.settings().reputations) {
            const auto* level = atOrNull(reputations, standing.level);
            const auto* faction = world.resources().find(ResourceKind::Faction, standing.factionId);
            if (faction != nullptr && faction->hide)
                continue;
            entries.push_back({.name = resourceName(ResourceKind::Faction, standing.factionId),
                               .value = QString::number(standing.rep),
                               .category = level == nullptr ? QString{}
                                                            : stockText(kCharacter, *level, *level,
                                                                        "ReputationLevel")});
        }
        for (auto& entry : entries)
            if (entry.name.isEmpty())
                entry.name = caption("Unknown faction");
        fillCharacterList(at(panel, {"ReputationContainer"}), "ReputationPlate", "ReputationFolder",
                          entries);
        return;
    }
    const auto& sheet = world.sheet().sheet();
    for (const auto& skill : sheet.skills)
        if (skill.score)
            entries.push_back({.name = resourceName(ResourceKind::Skill, skill.sysName),
                               .value = QString::number(*skill.score),
                               .skill = &skill});
    fillCharacterList(at(panel, {"Skills"}), "SkillPlate", nullptr, entries);

    entries.clear();
    for (const auto& unlock : sheet.unlocks)
        entries.push_back({.name = displayName(unlock.name, unlock.sysName),
                           .category = displayName(unlock.categoryName, unlock.category)});
    fillCharacterList(at(panel, {"Unlocks"}), "UnlockPlate", "UnlockFolder", entries);
}

void ClientHud::showCharacterFolder(CharacterFolder& folder, FolderState state) {
    if (!live(folder.root) || !live(folder.body))
        return;
    folder.state = state;
    const bool expanded = state == FolderState::Expanded;
    folder.root->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
    folder.root->Placement.Y = {.Align = WIDGET_ALIGN_LOW,
                                .Size =
                                    folder.headerHeight + (expanded ? folder.bodyHeight : 0.0F)};
    folder.body->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = folder.headerHeight};
    show(folder.body, expanded);
    auto& registry = run_->binding().registry();
    if (live(folder.button))
        registry.setVariant(*folder.button, expanded ? 1 : 0);
    registry.touch();
}

void ClientHud::chooseCharacterPage(std::size_t page) {
    setupCharacterLists(page);
    characterPage_ = page;
    for (const auto& [index, panel] : std::views::enumerate(characterPages_))
        show(panel, std::cmp_equal(index, page));
    if (auto* const titles = at(window(Window::Character), {"Titles"}))
        show(titles, page == 0);
    show(titleList_, false);
    selectTabs(characterTabs_, page);
}

bool ClientHud::toggleCurrency() {
    auto* const character = window(Window::Character);
    if (!live(character))
        return false;
    if (shown(character) && characterPage_ == kCurrencyPage) {
        closeWindow(Window::Character);
    } else {
        chooseCharacterPage(kCurrencyPage);
        show(character, true);
        noteWindow(Window::Character);
        updateCharacter();
        flushVisibility();
    }
    return true;
}

bool ClientHud::characterClick(Button button) {
    switch (button.control) {
    case Control::CharacterPage: {
        const auto page = static_cast<std::size_t>(button.index);
        if (characterPage_ != page) {
            chooseCharacterPage(page);
            fadeIn(characterPages_.at(page));
        }
        break;
    }
    case Control::CharacterFeatures: {
        const bool visible = !shown(characterStats_);
        show(characterStats_, visible);
        show(characterSpecial_, visible);
        break;
    }
    case Control::CharacterTitleList:
        setupCharacterTitles();
        if (titleRows_.size() <= 1)
            return false;
        show(titleList_, !shown(titleList_));
        break;
    case Control::CharacterTitle: {
        const auto* row = atOrNull(titleRows_, button.index);
        if (row == nullptr || !shown(row->first))
            return false;
        run_->world()->avatar().title = row->second;
        show(titleList_, false);
        updateCharacter();
        break;
    }
    case Control::CharacterFolder: {
        auto* const folder = atOrNull(characterFolders_, button.index);
        if (folder == nullptr)
            return false;
        showCharacterFolder(*folder, folder->state == FolderState::Expanded
                                         ? FolderState::Collapsed
                                         : FolderState::Expanded);
        break;
    }
    default:
        return false;
    }
    return true;
}

void ClientHud::updateCharacter() {
    for (const auto& [index, ready] : std::views::enumerate(characterListsReady_)) {
        const auto page = static_cast<std::size_t>(index);
        if (page != 0 && !ready && shown(characterPages_.at(page)))
            setupCharacterLists(page);
    }
    if (!characterTitlesReady_ && shown(titleList_))
        setupCharacterTitles();
    const auto& world = *run_->world();
    const auto& avatar = world.avatar();
    auto* const main = window(Window::Character);
    textValue(at(main, {"WindowHeader", "HeaderText"}), avatar.name,
              QStringLiteral("window_header"));
    textValue(characterInfo_, avatar.raceClassLabel, QStringLiteral("race_and_gender"));
    textValue(characterInfo_, avatar.classLabel, QStringLiteral("class"));
    textValue(characterInfo_, QString::number(avatar.level), QStringLiteral("level"));
    text(at(main, {"Titles", "CurrentTitle", "Name"}),
         avatar.title.isEmpty() ? stockText(kCharacter, "TitleDefault", "No title") : avatar.title);

    for (auto& [dress, slot] : equipment_) {
        const auto id = world.items().worn(ItemContainer::Equipment, dress);
        if (!live(slot.widget) || slot.item == id)
            continue;
        updateSlot(slot, id);
        const auto* item = id ? world.items().find(*id) : nullptr;
        auto* const level = at(slot.widget, {"Frame", "Level"});
        const bool hasLevel = item != nullptr && item->level > 0;
        show(level, hasLevel);
        textValue(level, hasLevel ? QString::number(item->level) : QString{});
        auto* const quality = at(slot.widget, {"Quality"});
        const bool hasQuality = item != nullptr && item->needVisualizeQuality;
        show(quality, hasQuality);
        if (live(quality) && hasQuality) {
            const auto color = equipmentColor(item->quality);
            const LayerColors::Components tint{
                .r = color.redF(), .g = color.greenF(), .b = color.blueF(), .a = color.alphaF()};
            run_->binding().colours().set(*quality, LayerColors::Layer::Foreground, color, tint);
        }
    }
}

TooltipRequest ClientHud::characterTooltip(Button button) const {
    const auto& world = *run_->world();
    if (button.control == Control::CharacterVeteran) {
        const auto* badge = at(window(Window::Character), {"WindowHeader", "VeteranReward"});
        if (!shown(badge) || world.avatar().veteranRank.isEmpty())
            return {};
        return {.active = true,
                .name = world.avatar().veteranRank,
                .description = world.avatar().veteranRankDescription,
                .rect = run_->layout().rectOf(*badge)};
    }
    const auto* slot = atOrNull(equipment_, button.index);
    if (slot == nullptr || !shown(slot->second.widget))
        return {};
    const auto id = world.items().worn(ItemContainer::Equipment, slot->first);
    const auto* item = id ? world.items().find(*id) : nullptr;
    if (item == nullptr)
        return {};
    QStringList details;
    if (!item->itemClassName.isEmpty())
        details.append(item->itemClassName);
    if (item->level > 0)
        details.append(caption("Item level %1").arg(item->level));
    const auto& description =
        item->description.isEmpty() ? item->shortDescription : item->description;
    if (!description.isEmpty())
        details.append(description);
    return {.active = true,
            .name = displayName(item->name, item->sysName),
            .description = details.join(u'\n'),
            .rect = run_->layout().rectOf(*slot->second.widget)};
}

} // namespace aoui::emu
