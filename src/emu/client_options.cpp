#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/effects.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/widget_registry.h"
#include "emu/world_options.h"
#include "io/client_interface.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "render/layout.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr int kHotkeySlots = 2;
constexpr auto kOptionPageNames = std::to_array(
    {"OptionsPageVideo", "OptionsPageAdvancedVideo", "OptionsPageSound", "OptionsPageInterface"});

[[nodiscard]] bool pageMatches(const FixtureOptionCollection& fixture, std::size_t page) {
    return fixture.enabled &&
           (fixture.sysCustomType == QLatin1StringView(kOptionPageNames.at(page)) ||
            (fixture.sysCustomType == u"OptionsPageGameplay" &&
             QLatin1StringView(kOptionPageNames.at(page)) ==
                 QLatin1StringView("OptionsPageInterface")));
}

[[nodiscard]] bool reservedKey(const QString& key) {
    return key == u"Esc" || key == u"Return" || key == u"Enter" || key == u"Tab" ||
           key == u"Shift+Tab" || key == u"/";
}

void optionRow(Widget& row, float height) {
    row.Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 6.0F, .HighPos = 8.0F};
    row.Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = height};
}

struct OptionParts {
    const char* panel = nullptr;
    const char* label = nullptr;
    const char* control = nullptr;
};

[[nodiscard]] OptionParts optionParts(OptionView view) {
    if (view == OptionView::Checkbox)
        return {.panel = "CheckboxPanel", .label = "CheckboxPanelText", .control = "Checkbox"};
    if (view == OptionView::Slider)
        return {.panel = "SliderPanel", .label = "SliderPanelText", .control = "Slider"};
    if (view == OptionView::PushButton)
        return {.panel = "ButtonPanel", .label = "ButtonPanelText", .control = "ButtonPanelButton"};
    return {.panel = "ListPanel", .label = "ListPanelText", .control = "ListPanelButtonRight"};
}

[[nodiscard]] QString valueName(const FixtureOption& option, int index) {
    if (const auto* item = atOrNull(option.values, index); item != nullptr && !item->name.isEmpty())
        return item->name;
    return QString::number(index);
}
} // namespace

void ClientHud::setupEscMenu(Widget& form) {
    escMenu_ = at(&form, {"MainPanel"});
    gearsRunning_ = false;
    escGears_ = {at(escMenu_, {"GlowingBackground", "LeftBackGear"}),
                 at(escMenu_, {"GlowingBackground", "RightBackGear"}),
                 at(escMenu_, {"MainFrame", "LeftFrontGear"}),
                 at(escMenu_, {"MainFrame", "CentralFrontGear"}),
                 at(escMenu_, {"MainFrame", "RightFrontGear"})};
    auto* const buttons = at(escMenu_, {"MainFrame", "PanelButtons"});
    if (buttons == nullptr)
        return;
    // The client chooses which regional buttons to show. The compiled
    // template gives Rating/Addons and Social/News the same positions.
    constexpr std::array menuOrder{"ButtonVideo", "ButtonAudio", "ButtonInterface",
        "ButtonShortcuts", "ButtonRating", "ButtonSocial", "ButtonNews", "ButtonAddons",
        "ButtonLogout", "ButtonExit", "ButtonResume"};
    for (const auto& [i, name] : std::views::enumerate(menuOrder))
        if (auto* const button = at(buttons, {name}))
            button->Placement.Y.Pos = 30.0F * static_cast<float>(i);

    constexpr auto pages = std::to_array({
        std::pair{"ButtonVideo", SettingsPage::Video},
        std::pair{"ButtonAudio", SettingsPage::Audio},
        std::pair{"ButtonInterface", SettingsPage::Interface},
        std::pair{"ButtonShortcuts", SettingsPage::Hotkeys},
    });
    for (const auto& [name, page] : pages)
        action(at(buttons, {name}), Control::OpenOptions, static_cast<int>(page));
    action(at(buttons, {"ButtonResume"}), Control::Resume);
    action(at(buttons, {"ButtonAddons"}), Control::MenuWindow, 0);
    action(at(buttons, {"ButtonRating"}), Control::MenuWindow, 1);
    action(at(buttons, {"ButtonNews"}), Control::MenuDialog, static_cast<int>(MenuDialog::News));
    action(at(buttons, {"ButtonSocial"}), Control::MenuDialog, static_cast<int>(MenuDialog::Social));
    action(at(buttons, {"ButtonLogout"}), Control::MenuDialog, static_cast<int>(MenuDialog::Logout));
    action(at(buttons, {"ButtonExit"}), Control::MenuDialog, static_cast<int>(MenuDialog::Exit));
    auto* const shard = at(escMenu_, {"CurrentShard"});
    const auto& shardName = run_->world()->settings().shardName;
    textValue(shard, shardName, QStringLiteral("current_shard"));
    show(shard, !shardName.isEmpty());
    show(escMenu_, false);
}

void ClientHud::showEscMenu(bool visible) {
    show(escMenu_, visible);
    updateEscGears();
}

void ClientHud::updateEscGears() {
    const bool visible = shown(escMenu_);
    if (gearsRunning_ == visible)
        return;
    gearsRunning_ = visible;
    constexpr std::array durations{13'000, 13'000, 8'000, 13'000, 8'000};
    constexpr std::array directions{-1.0F, -1.0F, 1.0F, -1.0F, 1.0F};
    auto& effects = run_->binding().effects();
    for (const auto& [i, gear] : std::views::enumerate(escGears_)) {
        if (!live(gear))
            continue;
        if (!visible) {
            effects.finish(*gear, EffectKind::Rotation, EffectRunner::FinalPosition::LeaveWhereItIs,
                           EffectRunner::SendEvent::No);
            continue;
        }
        const auto index = static_cast<std::size_t>(i);
        EffectStep step{.durationMs = durations.at(index)};
        const float angle = std::remainder(run_->binding().transforms().rotation(*gear),
                                           2.0F * std::numbers::pi_v<float>);
        step.at(EffectChannel::Rotation) = {
            .from = angle, .to = angle + directions.at(index) * 2.0F * std::numbers::pi_v<float>};
        effects.play(*gear, EffectKind::Rotation, {step}, {.cycled = EffectRunner::Cycled::Yes});
    }
}

void ClientHud::fadeIn(Widget* widget) {
    if (!shown(widget))
        return;
    auto& effects = run_->binding().effects();
    if (effects.isPlaying(*widget, EffectKind::Fade))
        effects.finish(*widget, EffectKind::Fade, EffectRunner::FinalPosition::JumpToEnd,
                       EffectRunner::SendEvent::No);
    const float fade = widget->fade.value_or(1.0F);
    EffectStep step{.durationMs = 150};
    step.at(EffectChannel::Fade) = {.from = fade * 0.62F, .to = fade};
    effects.play(*widget, EffectKind::Fade, {step}, {});
}

void ClientHud::selectTabs(std::span<Widget* const> tabs, std::size_t selected) {
    auto& registry = run_->binding().registry();
    for (const auto& [index, widget] : std::views::enumerate(tabs)) {
        if (!live(widget))
            continue;
        const bool active = std::cmp_equal(index, selected);
        const int variant = active ? 1 : 0;
        if (registry.variantOf(*widget) != variant) {
            registry.setVariant(*widget, variant);
            if (active)
                fadeIn(widget);
        }
    }
}

void ClientHud::setupOptions(Widget& form) {
    optionsForm_ = &form;
    optionsPanel_ = at(&form, {"MainPanel"});
    optionsList_ = at(optionsPanel_, {"OptionsContainer"});
    optionPages_.fill(nullptr);
    optionControls_.clear();
    hotkeyControls_.clear();
    if (optionsPanel_ == nullptr || optionsList_ == nullptr)
        return;

    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, false);
    show(optionsList_, false);
    constexpr auto tabs =
        std::to_array({"TabVideoOptions", "TabAdvancedVideoOptions", "TabAudioOptions",
                       "TabInterfaceOptions", "TabHotkeysOptions"});
    for (const auto& [i, name] : std::views::enumerate(tabs)) {
        auto* const tab = at(optionsPanel_, {name});
        optionTabs_.at(static_cast<std::size_t>(i)) = tab;
        action(tab, Control::OptionsPage, static_cast<int>(i));
    }
    action(at(optionsPanel_, {"ButtonAccept"}), Control::OptionsAccept);
    action(at(optionsPanel_, {"ButtonApply"}), Control::OptionsApply);
    action(at(optionsPanel_, {"ButtonCancel"}), Control::OptionsCancel);
    action(at(optionsPanel_, {"ButtonDefault"}), Control::OptionsDefault);
    action(at(optionsPanel_, {"ButtonReset"}), Control::OptionsReset);
    action(at(optionsPanel_, {"GoldenCorner", "CornerCross"}), Control::OptionsCancel);
    optionsStatus_ = label(*optionsPanel_, "HotkeyStatus");
    optionsStatus_->Priority = 20;
    optionsStatus_->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 32.0F, .HighPos = 32.0F};
    optionsStatus_->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 34.0F, .Size = 23.0F};
}

void ClientHud::openOptions(SettingsPage page) {
    if (!live(optionsPanel_))
        return;
    rebindStatus_.clear();
    showEscMenu(false);
    show(optionsPanel_, true);
    chooseOptionsPage(page);
}

void ClientHud::chooseOptionsPage(SettingsPage page) {
    const auto index = static_cast<std::size_t>(page);
    const bool changed = !shown(optionPages_.at(index)) || settingsPage_ != page;
    if (!changed)
        return;
    const auto* const form = optionsPanel_;
    cancelHotkeyCapture();
    if (optionsPanel_ != form || !live(optionsList_))
        return;
    rebindStatus_.clear();
    settingsPage_ = page;
    auto*& list = optionPages_.at(index);
    if (!live(list)) {
        list = copy(*optionsPanel_, *optionsList_, "PageOptions");
        if (list == nullptr)
            return;
        // Leave space for the capture prompt above the bottom buttons.
        list->Placement.Y.HighPos = 72.0F;
        if (page == SettingsPage::Hotkeys) {
            const auto* source = at(optionsForm_, {"HotkeyPanel"});
            const auto& services = run_->world()->services();
            if (source != nullptr) {
                const auto addHotkey = [&](const QString& section, const QString& key) {
                    const auto* bind = services.bind(section, key);
                    if (bind == nullptr)
                        return;
                    auto* row = copy(*list, *source, key.toStdString());
                    if (row == nullptr)
                        return;
                    optionRow(*row, 32.0F);
                    addElement(*list, *row);
                    show(row, true);
                    text(at(row, {"HotkeyPanelText"}), bind->name);
                    constexpr auto buttons =
                        std::to_array({"HotkeyPanelButtonLeft", "HotkeyPanelButtonRight"});
                    for (int i = 0; i < kHotkeySlots; ++i) {
                        auto* button = at(row, {buttons.at(static_cast<std::size_t>(i))});
                        if (button == nullptr)
                            continue;
                        const int position = static_cast<int>(hotkeyControls_.size());
                        hotkeyControls_.push_back(
                            {.button = button, .section = section, .bind = key, .slot = i});
                        action(button, Control::Rebind, position);
                    }
                };
                for (const auto& shortcut : kWindowShortcuts)
                    if (live(window(shortcut.window)) &&
                        (shortcut.window != Window::Npc || !live(contextPanel_)))
                        addHotkey(QStringLiteral("Interface"),
                                  QString::fromLatin1(shortcut.action));
                for (int slot = 0; slot < kHudActionSlots; ++slot)
                    addHotkey(QStringLiteral("Interface"), actionBindName(slot));
                for (int i = 1; i <= 8; ++i)
                    addHotkey(QStringLiteral("mission_class_actions"),
                              QStringLiteral("class_action_0%1").arg(i));
                if (live(contextPanel_))
                    for (const auto& cell : contextCells_)
                        addHotkey(QStringLiteral("mission_actions"), cell.bind);
            }
        } else {
            const auto& options = run_->world()->options();
            for (const auto& fixture : options.pages()) {
                if (!pageMatches(fixture, index))
                    continue;
                for (const auto groupId : fixture.children) {
                    const auto* group = options.collection(OptionLevel::Group, groupId);
                    if (group == nullptr || !group->enabled)
                        continue;
                    auto* heading = label(*list, "GroupTitle");
                    optionRow(*heading, 28.0F);
                    text(heading, group->name);
                    addElement(*list, *heading);
                    for (const auto blockId : group->children) {
                        const auto* block = options.collection(OptionLevel::Block, blockId);
                        if (block == nullptr || !block->enabled)
                            continue;
                        for (const auto optionId : block->children) {
                            const auto* option = options.option(optionId);
                            if (option == nullptr)
                                continue;
                            if (option->view == OptionView::Label) {
                                auto* row = label(*list, "OptionLabel");
                                optionRow(*row, 26.0F);
                                text(row, option->name);
                                addElement(*list, *row);
                                continue;
                            }
                            const auto parts = optionParts(option->view);
                            const auto* source = at(optionsForm_, {parts.panel});
                            auto* row = source == nullptr ? nullptr
                                                          : copy(*list, *source,
                                                                 option->sysCustomId.toStdString());
                            if (row == nullptr)
                                continue;
                            optionRow(*row, std::max(32.0F, row->Placement.Y.Size.value_or(0.0F)));
                            addElement(*list, *row);
                            show(row, true);
                            const bool slider = option->view == OptionView::Slider;
                            text(at(row, {parts.label}), option->name);
                            auto* control = at(row, {parts.control});
                            auto* previous = at(row, {"ListPanelButtonLeft"});
                            auto* current =
                                at(row, {slider ? "SliderPanelDescText" : "ListPanelDescText"});
                            show(at(row, {"ListTooltipPanel"}), false);
                            Widget* knob = nullptr;
                            if (const auto* track =
                                    dynamic_cast<const model::WidgetDiscreteSlider*>(control)) {
                                show(at(control, {"SliderTooltipPanel"}), false);
                                if (const auto* thumb = dynamic_cast<const model::WidgetButton*>(
                                        track->sliderButton.target))
                                    knob = copy(*control, *thumb, "SliderButton");
                            }
                            optionControls_.push_back({.button = control,
                                                       .value = current,
                                                       .knob = knob,
                                                       .option = optionId});
                            const auto controlIndex = static_cast<int>(optionControls_.size() - 1);
                            if (control != nullptr) {
                                control->Enabled = option->enabled;
                                action(control, slider ? Control::OptionSet : Control::OptionStep,
                                       controlIndex);
                            }
                            if (previous != nullptr) {
                                previous->Enabled = option->enabled;
                                action(previous, Control::OptionPrevious, controlIndex);
                            }
                        }
                    }
                }
            }
        }
        if (run_->binding().registry().elementCount(*list) == 0) {
            auto* status = label(*list, "NoSettings");
            optionRow(*status, 32.0F);
            text(status, caption("No settings in this world"));
            addElement(*list, *status);
        }
    }
    for (auto* item : optionPages_)
        show(item, item == list);
    selectTabs(optionTabs_, index);
    constexpr std::array headers{"VideoHeader", "AdvancedVideoHeader", "AudioHeader",
                                 "InterfaceHeader", "ShortcutsHeader"};
    textValue(at(optionsPanel_, {"WindowHeader", "HeaderText"}),
              stockText("Options", headers.at(index), "Settings"), QStringLiteral("window_header"));
    fadeIn(list);
    updateOptions();
}

void ClientHud::updateOptions() {
    auto& world = *run_->world();
    auto& registry = run_->binding().registry();
    for (const auto& row : optionControls_) {
        const auto* state = world.options().state(row.option);
        const auto* option = world.options().option(row.option);
        if (state == nullptr || option == nullptr || !live(row.button))
            continue;
        if (option->view == OptionView::Checkbox) {
            const int variant = state->currentIndex != 0 ? 1 : 0;
            if (registry.variantOf(*row.button) != variant)
                registry.setVariant(*row.button, variant);
        } else if (option->view == OptionView::Slider) {
            const int steps = std::max(0, OptionWorld::rangeOf(*option) - 1);
            const int current = std::clamp(state->currentIndex, 0, steps);
            const float position = steps > 0 ? static_cast<float>(current) / static_cast<float>(steps)
                                             : 0.0F;
            if (registry.sliderPos(*row.button) != position)
                registry.setSliderPos(*row.button, position);
            if (live(row.knob)) {
                const float track = row.button->Placement.X.Size.value_or(0.0F);
                const float width = row.knob->Placement.X.Size.value_or(0.0F);
                const float left = std::max(0.0F, track - width) * position;
                if (row.knob->Placement.X.Align != WIDGET_ALIGN_LOW ||
                    row.knob->Placement.X.Pos != left) {
                    row.knob->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = left, .Size = width};
                    registry.touch();
                }
            }
        }
        text(row.value, valueName(*option, state->currentIndex));
    }
    const auto& services = world.services();
    for (const auto& row : hotkeyControls_) {
        const auto* bind = services.bind(row.section, row.bind);
        const QString key = bind == nullptr ? QString{} : bind->keys.value(row.slot);
        textValue(row.button, key.isEmpty() ? QStringLiteral("—") : key, QStringLiteral("label"));
    }
    if (hotkeyCapture_ && !ownsHotkeyCapture()) {
        hotkeyCapture_.reset();
        rebindStatus_.clear();
    }
    text(optionsStatus_, rebindStatus_);
}

bool ClientHud::ownsHotkeyCapture() const {
    const auto* session = run_->world()->services().rebind();
    return session != nullptr && hotkeyCapture_ == session->id;
}

void ClientHud::cancelHotkeyCapture() {
    const bool owned = ownsHotkeyCapture();
    hotkeyCapture_.reset();
    rebindStatus_.clear();
    if (owned) {
        auto& world = *run_->world();
        world.services().cancelRebind();
        world.fireEvent("EVENT_BINDING_CHANGED");
    }
}

void ClientHud::finishOptions(Control operation) {
    auto& world = *run_->world();
    auto& options = world.options();
    auto& keys = world.services();
    const bool ownCapture = ownsHotkeyCapture();
    const auto oldBindings = keys.bindings();
    const bool reset = operation == Control::OptionsDefault;
    const bool cancel = operation == Control::OptionsCancel || operation == Control::OptionsReset;
    const bool hotkeys = settingsPage_ == SettingsPage::Hotkeys;
    std::vector<std::size_t> changed;
    if (!reset || !hotkeys)
        for (std::size_t page = 0; page < options.pages().size(); ++page) {
            if (reset) {
                const auto* fixture = options.collection(OptionLevel::Page, page);
                if (fixture == nullptr ||
                    !pageMatches(*fixture, static_cast<std::size_t>(settingsPage_)))
                    continue;
            }
            auto results = cancel  ? options.cancel(OptionLevel::Page, page)
                           : reset ? options.resetToDefault(OptionLevel::Page, page)
                                   : options.apply(OptionLevel::Page, page);
            changed.append_range(results);
        }
    if (!reset || hotkeys) {
        if (cancel)
            keys.cancelBindings(ServiceWorld::Capture::Preserve);
        else if (reset)
            keys.resetBindingsToDefault(ServiceWorld::Capture::Preserve);
        else
            keys.applyBindings(ServiceWorld::Capture::Preserve);
    }
    if (ownCapture)
        keys.cancelRebind();
    const bool bindingsChanged = oldBindings != keys.bindings();
    hotkeyCapture_.reset();
    rebindStatus_.clear();
    if (operation == Control::OptionsAccept || operation == Control::OptionsCancel) {
        show(optionsPanel_, false);
        showEscMenu(true);
    }
    // Complete the transaction before listeners can call options.Update().
    for (const auto i : changed)
        if (const auto* option = options.option(i))
            world.announceOptionChanged(option->sysCustomId);
    if (ownCapture || bindingsChanged)
        world.fireEvent("EVENT_BINDING_CHANGED");
    update();
}

bool ClientHud::captureKey(const QString& key) {
    auto& world = *run_->world();
    auto& services = world.services();
    if (!services.waitingRebind()) {
        hotkeyCapture_.reset();
        return false;
    }
    const bool ownCapture = ownsHotkeyCapture();
    if (key == u"Esc") {
        services.cancelRebind();
        hotkeyCapture_.reset();
        rebindStatus_.clear();
    } else if (reservedKey(key)) {
        if (ownCapture)
            rebindStatus_ = caption("Choose a different key");
        updateOptions();
        return true;
    } else {
        if (!services.deliverRebindKey(key))
            return true;
        if (ownCapture) {
            QString section;
            if (const auto* conflict = services.rebindConflict(section)) {
                rebindStatus_ = caption("Key is already assigned to %1").arg(conflict->name);
            } else if (services.applyRebind()) {
                hotkeyCapture_.reset();
                rebindStatus_.clear();
            }
        }
    }
    updateOptions();
    world.fireEvent("EVENT_BINDING_CHANGED");
    return true;
}

bool ClientHud::optionsClick(Button button, const Widget*, float vx) {
    switch (button.control) {
    case Control::OpenOptions:
        openOptions(static_cast<SettingsPage>(button.index));
        break;
    case Control::OptionsPage:
        chooseOptionsPage(static_cast<SettingsPage>(button.index));
        break;
    case Control::OptionsAccept:
    case Control::OptionsApply:
    case Control::OptionsCancel:
    case Control::OptionsDefault:
    case Control::OptionsReset:
        finishOptions(button.control);
        break;
    case Control::Rebind: {
        auto& world = *run_->world();
        const auto& row = hotkeyControls_.at(static_cast<std::size_t>(button.index));
        if (const auto session = world.services().startRebind(row.section, row.bind, row.slot)) {
            hotkeyCapture_ = session;
            rebindStatus_ = stockText("Options", "WaitForBind", "Press a key or Esc to cancel");
            world.fireEvent("EVENT_BINDING_CHANGED");
        }
        updateOptions();
        break;
    }
    case Control::OptionStep:
    case Control::OptionPrevious:
    case Control::OptionSet: {
        auto& options = run_->world()->options();
        const auto& row = optionControls_.at(static_cast<std::size_t>(button.index));
        const auto* option = options.option(row.option);
        const auto* state = options.state(row.option);
        if (option == nullptr || state == nullptr)
            return false;
        const int range = OptionWorld::rangeOf(*option);
        int next = 0;
        if (option->data == OptionData::Boolean) {
            next = state->currentIndex == 0 ? 1 : 0;
        } else if (button.control == Control::OptionSet && live(row.button) && range > 1) {
            const auto rect = run_->layout().rectOf(*row.button).value_or(render::Rect{});
            const float position =
                rect.w > 0.0F ? std::clamp((vx - rect.x) / rect.w, 0.0F, 1.0F) : 0.0F;
            next = base::saturateToInteger<int>(
                std::round(static_cast<double>(position) * static_cast<double>(range - 1)));
        } else if (range > 0) {
            const int direction = button.control == Control::OptionPrevious ? -1 : 1;
            next = std::clamp(base::addSaturating(state->currentIndex, direction), 0, range - 1);
        }
        if (options.setCurrent(row.option, next))
            updateOptions();
        break;
    }
    default:
        return false;
    }
    flushVisibility();
    return true;
}

} // namespace aoui::emu
