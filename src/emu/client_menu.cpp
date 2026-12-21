#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "emu/addon_runtime.h"
#include "emu/buff_access.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/widget_binding.h"
#include "emu/world_guild.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/world_social.h"
#include "io/client_interface.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"
#include "render/text.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr auto kMenuForms = std::to_array<std::string_view>({"UserAddonManager", "Rating"});
constexpr float kPopupWidth = 250.0F;
constexpr float kRaidPopupWidth = 340.0F; // full localized descriptions of the two raid rights
constexpr float kPopupRowHeight = 24.0F;

void place(Widget& widget, float x, float y, float width, float height) {
    widget.Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = x, .Size = width};
    widget.Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = y, .Size = height};
}

void loadIfNeeded(WidgetBinding& binding, std::string_view name) {
    if (binding.stockLoaded(QString::fromUtf8(name)) && binding.stockForm(name) == nullptr)
        static_cast<void>(binding.makeStockForm(name));
}
} // namespace

QString ClientHud::stockText(std::string_view addon, std::string_view name, const char* fallback,
                             std::string_view group) const {
    const auto value = source_->relatedText(addon, group, name);
    return value.isEmpty() ? caption(fallback) : value;
}

bool ClientHud::under(const Widget* picked, const Widget* root) const {
    if (root == nullptr)
        return false;
    const auto& registry = run_->binding().registry();
    for (const auto* widget = picked; widget != nullptr;) {
        if (widget == root)
            return true;
        const auto* record = registry.find(*widget);
        widget = record == nullptr ? nullptr : record->parent;
    }
    return false;
}

void ClientHud::setupPopup(Widget& form) {
    popup_ = at(&form, {"Popup"});
    popupContainer_ = at(popup_, {"Container"});
    popupTemplate_ = at(popup_, {"LinePanel"});
    popupRows_.clear();
    show(popupTemplate_, false);
    show(popup_, false);
}

void ClientHud::openPopup(bool avatar, float vx, float vy, std::optional<int> buffPanel,
                          std::optional<MemberFrame> member) {
    closePopup();
    loadIfNeeded(run_->binding(), "ContextPopup");
    if (!live(popup_) || !live(popupContainer_) || !live(popupTemplate_))
        return;
    auto& world = *run_->world();
    const auto target = member ? std::optional{member->id} : world.targetSlot();
    const auto* slot = target ? world.roster().find(*target) : nullptr;
    if (!buffPanel && !avatar && slot == nullptr)
        return;
    popupAvatar_ = avatar;
    popupMemberFrame_ = member ? member->root : nullptr;
    popupTarget_ = (avatar && !member) || buffPanel ? std::nullopt : target;
    popupBuffPanel_ = buffPanel;
    std::vector<std::pair<QString, PopupChoice>> choices;
    const auto add = [&](std::string_view name, const char* fallback, PopupChoice choice,
                         std::string_view group = "Common") {
        choices.emplace_back(stockText("ContextPopup", name, fallback, group), choice);
    };
    if (buffPanel) {
        const auto& panel = buffPanels_.at(static_cast<std::size_t>(*buffPanel));
        const bool split = splitBuffs_.at(panel.subject);
        add(split ? "SplitOff" : "SplitOn", split ? "Combine effects" : "Separate effects",
            PopupChoice::BuffSplit, "PlateDND");
        add(panel.placement.locked ? "BuffActivate" : "BuffDeactivate",
            panel.placement.locked ? "Unlock" : "Lock", PopupChoice::BuffLock, "PlateDND");
        add("BuffReset", "Reset", PopupChoice::BuffReset, "PlateDND");
    } else if (avatar) {
        add("Inspect", "Inspect", PopupChoice::Inspect);
        if (avatarFrameLocked_)
            add("PlateActivate", "Unlock frame", PopupChoice::Lock, "PlateDND");
        else
            add("PlateDeactivate", "Lock frame", PopupChoice::Lock, "PlateDND");
        if (world.canStartReadyCheck() && run_->binding().stockLoaded(QStringLiteral("ReadyCheck")))
            choices.emplace_back(stockText("ReadyCheck", "ReadyCheck", "Ready check"),
                                 PopupChoice::ReadyCheck);
    } else if (slot && !slot->unit.player && !slot->unit.dead && !slot->unit.aggressive &&
               live(window(Window::Npc)) && world.npc().interactorNamed(slot->unit.name)) {
        choices.emplace_back(caption("Talk"), PopupChoice::Talk);
    } else if (slot != nullptr && slot->unit.player && !slot->unit.aggressive) {
        const auto& social = world.social();
        add("Tell", "Whisper", PopupChoice::Tell);
        if (world.settings().inspectAllowed)
            add("Inspect", "Inspect", PopupChoice::Inspect);
        if (social.find(SocialList::Friends, slot->unit.name))
            add("Unfriend", "Remove friend", PopupChoice::Unfriend);
        else
            add("AddFriend", "Add friend", PopupChoice::Friend);
        if (social.find(SocialList::Ignored, slot->unit.name))
            add("Unignore", "Remove from ignore list", PopupChoice::Unignore);
        else
            add("AddIgnor", "Ignore", PopupChoice::Ignore);
        if (slot->role == Role::Group && world.canCommand(WorldHost::Party::Group))
            add("MakeLeader", "Transfer leadership", PopupChoice::GroupLeader);
        if (slot->role == Role::Raid && world.canCommand(WorldHost::Party::Raid)) {
            add("MakeRaidLeader", "Transfer leadership", PopupChoice::RaidLeader);
            if (world.hasRaidRight(slot->id, WorldHost::RaidRight::Helper))
                add("RemoveRaidLeaderHelperRight", "Remove assistant", PopupChoice::RevokeHelper);
            else
                add("AddRaidLeaderHelperRight", "Appoint assistant", PopupChoice::GrantHelper);
            if (world.hasRaidRight(slot->id, WorldHost::RaidRight::LootMaster))
                add("RemoveRaidLootMasterRight", "Remove loot master", PopupChoice::RevokeLoot);
            else
                add("AddRaidLootMasterRight", "Appoint loot master", PopupChoice::GrantLoot);
        }
        if (live(trade_.main) && world.canReceiveExchange(slot->id))
            choices.emplace_back(caption("Trade with player"), PopupChoice::Trade);
    }
    add("Cancel", "Close", PopupChoice::Close);
    showPopupRows(choices, vx, vy);
}

bool ClientHud::contextClick(Button button, float vx, float vy) {
    switch (button.control) {
    case Control::TradeSlot:
        tradeClick(button);
        break;
    case Control::GuildRow:
        guildClick(button);
        openGuildPopup(static_cast<std::size_t>(button.index), vx, vy);
        break;
    case Control::TrackerSelect:
        openQuestPopup(static_cast<std::size_t>(button.index), vx, vy);
        break;
    case Control::Portrait:
        openPopup(button.index == 0, vx, vy);
        break;
    case Control::ActionSettings:
        openOptions(SettingsPage::Hotkeys);
        flushVisibility();
        break;
    default:
        return false;
    }
    return true;
}

void ClientHud::openGuildPopup(std::size_t member, float vx, float vy) {
    closePopup();
    loadIfNeeded(run_->binding(), "ContextPopup");
    const auto& guild = run_->world()->guild();
    const auto* entry = guild.at(member);
    if (!entry || !shown(guild_.members) || !live(popup_) || !live(popupTemplate_) ||
        !live(popupContainer_))
        return;
    guild_.popup = member;
    std::vector<std::pair<QString, PopupChoice>> choices;
    if (!entry->isAvatar)
        choices.emplace_back(caption("Whisper"), PopupChoice::Tell);
    if (guild.canEdit(GuildText::Member))
        choices.emplace_back(caption("Edit note"), PopupChoice::GuildNote);
    if (guild.rank(entry->rank)) {
        if (guild.canChangeRank(member, entry->rank - 1))
            choices.emplace_back(caption("Promote"), PopupChoice::GuildPromote);
        if (guild.canChangeRank(member, entry->rank + 1))
            choices.emplace_back(caption("Demote"), PopupChoice::GuildDemote);
    }
    choices.emplace_back(stockText("ContextPopup", "Cancel", "Close"), PopupChoice::Close);
    showPopupRows(choices, vx, vy);
}

void ClientHud::openQuestPopup(std::size_t quest, float vx, float vy) {
    closePopup();
    loadIfNeeded(run_->binding(), "ContextPopup");
    const auto* entry = run_->world()->quests().at(quest);
    if (!entry || !live(popup_) || !live(popupTemplate_) || !live(popupContainer_))
        return;
    popupQuest_ = quest;
    selectTrackerQuest(quest, {});
    std::vector<std::pair<QString, PopupChoice>> choices;
    if (entry->state == QuestState::InProgress || entry->state == QuestState::ReadyToReturn) {
        const bool current = run_->world()->quests().current() == quest;
        choices.emplace_back(current ? caption("Clear current quest")
                                     : caption("Make current quest"),
                             PopupChoice::QuestCurrent);
    }
    choices.emplace_back(caption("Quest log"), PopupChoice::QuestJournal);
    if (mapForQuest(*entry))
        choices.emplace_back(caption("Show on map"), PopupChoice::QuestMap);
    choices.emplace_back(stockText("ContextPopup", "Cancel", "Close"), PopupChoice::Close);
    showPopupRows(choices, vx, vy);
}

void ClientHud::showPopupRows(std::span<const std::pair<QString, PopupChoice>> choices, float vx,
                              float vy) {
    for (std::size_t i = 0; i < choices.size(); ++i) {
        if (i == popupRows_.size())
            popupRows_.push_back(nullptr);
        auto*& row = popupRows_.at(i);
        if (!live(row)) {
            row = copy(*popupContainer_, *popupTemplate_, std::format("LinePanel{:02}", i + 1));
            if (row == nullptr)
                break;
            row->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
            row->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = kPopupRowHeight};
            auto* const button = at(row, {"LineButton"});
            if (auto* const line = at(row, {"Line"})) {
                line->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 6.0F, .HighPos = 6.0F};
                line->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = 2.0F};
                line->Priority = button == nullptr ? 0 : button->Priority.value_or(0) + 1;
                line->TransparentInput = true;
                show(line, true);
            }
            show(button, true);
            addElement(*popupContainer_, *row);
        }
        show(row, true);
        textValue(at(row, {"Line"}), choices.at(i).first, QStringLiteral("val"));
        action(row, Control::PopupChoice, static_cast<int>(choices.at(i).second));
    }
    for (std::size_t i = choices.size(); i < popupRows_.size(); ++i)
        show(popupRows_.at(i), false);
    const auto& layout = run_->layout();
    const bool raidCommands = std::ranges::any_of(choices, [](const auto& choice) {
        return choice.second == PopupChoice::RaidLeader;
    });
    const float width = std::min(raidCommands ? kRaidPopupWidth : kPopupWidth, layout.screenWidth());
    const float height = std::min(16.0F + kPopupRowHeight * static_cast<float>(choices.size()),
                                  layout.screenHeight());
    place(*popup_, std::clamp(vx, 0.0F, layout.screenWidth() - width),
          std::clamp(vy, 0.0F, layout.screenHeight() - height), width, height);
    show(popup_, true);
    flushVisibility();
}

bool ClientHud::popupTargetCurrent() const {
    if (guild_.popup)
        return shown(guild_.members) && run_->world()->guild().at(*guild_.popup) != nullptr;
    if (!popupTarget_)
        return true;
    if (!popupMemberFrame_)
        return shown(target_.root) && popupTarget_ == run_->world()->targetSlot();
    // Rows are reused when somebody leaves or changes subgroups. A menu
    // belongs to the player it opened on, even if the current target changes.
    const auto frame = memberFrame(popupMemberFrame_);
    return frame && frame->id == popupTarget_ && shown(popupMemberFrame_);
}

void ClientHud::closePopup() {
    show(popup_, false);
    guild_.popup.reset();
    popupTarget_.reset();
    popupMemberFrame_ = nullptr;
    popupQuest_.reset();
    popupBuffPanel_.reset();
}

void ClientHud::movePointer(float vx, float vy) {
    if (drag_ && (drag_->moved || drag_->movedTo(vx, vy))) {
        drag_->moved = true;
        if (const auto* raider = std::get_if<RaidDrag>(&drag_->source)) {
            if (sourceIsCurrent(*drag_))
                showRaidDrag(*raider, vx, vy);
            else
                cancelDrag();
        }
    }
    if (!frameDrag_ || !shown(frameDrag_->widget))
        return;
    auto& layout = run_->layout();
    const auto rect = layout.rectOf(*frameDrag_->widget);
    if (!rect)
        return;
    const auto [offsetX, offsetY] = frameDrag_->offset;
    const float x = std::clamp(vx - offsetX, 0.0F, std::max(0.0F, layout.screenWidth() - rect->w));
    const float y = std::clamp(vy - offsetY, 0.0F, std::max(0.0F, layout.screenHeight() - rect->h));
    place(*frameDrag_->widget, x, y, rect->w, rect->h);
    if (frameDrag_->buffPanel)
        buffPanels_.at(static_cast<std::size_t>(*frameDrag_->buffPanel)).placement.position =
            render::Point{.x = x, .y = y};
    run_->binding().registry().touch();
}

bool ClientHud::dismissPopupOutside(const Widget* picked) {
    if (!shown(popup_) || under(picked, popup_))
        return false;
    closePopup();
    flushVisibility();
    // Closing a popup leaves an addon's own click available to its reaction.
    return picked == nullptr || !run_->binding().clientOwner(*picked).isEmpty();
}

void ClientHud::executePopup(PopupChoice choice) {
    const auto member = guild_.popup;
    const auto quest = popupQuest_;
    const auto panel = popupBuffPanel_;
    const auto target = popupTarget_;
    const bool avatar = popupAvatar_;
    const bool current = popupTargetCurrent();
    closePopup();
    if (!current)
        return;
    if (member) {
        guildChoice(*member, choice);
        return;
    }
    if (quest) {
        if (choice == PopupChoice::QuestCurrent)
            toggleCurrentQuest(*quest);
        else if (choice == PopupChoice::QuestJournal)
            openQuestJournal(*quest);
        else if (choice == PopupChoice::QuestMap)
            openQuestMap(*quest);
        return;
    }
    if (panel) {
        applyBuffChoice(*panel, choice);
        return;
    }
    auto& world = *run_->world();
    if (avatar) {
        if (choice == PopupChoice::ReadyCheck) {
            world.startReadyCheck();
            updateReadyCheck();
        } else if (choice == PopupChoice::Lock)
            avatarFrameLocked_ = !avatarFrameLocked_;
        else if (choice == PopupChoice::Inspect && !shown(window(Window::Character)))
            static_cast<void>(toggleWindow(Window::Character));
        return;
    }
    const auto* unit = target ? world.roster().find(*target) : nullptr;
    if (unit == nullptr)
        return;
    const QString name = unit->unit.name;
    switch (choice) {
    case PopupChoice::Trade:
        world.inviteToExchange(*target);
        update();
        break;
    case PopupChoice::Talk:
        // A target may cease to be available while the menu is open.
        static_cast<void>(talkToNpc(target));
        break;
    case PopupChoice::GroupLeader:
    case PopupChoice::RaidLeader:
        world.changeLeader(choice == PopupChoice::GroupLeader ? WorldHost::Party::Group
                                                              : WorldHost::Party::Raid,
                           *target);
        update();
        break;
    case PopupChoice::GrantHelper:
    case PopupChoice::RevokeHelper:
    case PopupChoice::GrantLoot:
    case PopupChoice::RevokeLoot: {
        const bool helper = choice == PopupChoice::GrantHelper || choice == PopupChoice::RevokeHelper;
        const bool grant = choice == PopupChoice::GrantHelper || choice == PopupChoice::GrantLoot;
        world.changeRaidRight(*target,
                              helper ? WorldHost::RaidRight::Helper : WorldHost::RaidRight::LootMaster,
                              grant ? WorldHost::RightChange::Add : WorldHost::RightChange::Remove);
        update();
        break;
    }
    case PopupChoice::Tell:
        static_cast<void>(openChat(QStringLiteral("/w %1 ").arg(name)));
        break;
    case PopupChoice::Inspect: {
        const QString details = QStringLiteral("%1   %2\n%3  %4\n%5  %6")
                                    .arg(unit->unit.classLabel).arg(unit->unit.level)
                                    .arg(caption("Equipment score")).arg(unit->unit.gearScore)
                                    .arg(caption("Spark level")).arg(unit->unit.soulLevel);
        loadIfNeeded(run_->binding(), "InspectCharacter");
        if (live(inspect_) && world.startInspect(*target) && live(inspect_) &&
            world.inspecting() == target) {
            textValue(inspectTitle_, name, QStringLiteral("window_header"));
            text(at(inspect_, {"FixtureInspectInfo"}), details);
            show(inspect_, true);
        }
        break;
    }
    case PopupChoice::Friend:
    case PopupChoice::Ignore:
    case PopupChoice::Unfriend:
    case PopupChoice::Unignore: {
        const bool remove = choice == PopupChoice::Unfriend || choice == PopupChoice::Unignore;
        const auto list = choice == PopupChoice::Friend || choice == PopupChoice::Unfriend
                              ? SocialList::Friends : SocialList::Ignored;
        if (remove) {
            if (const auto entry = world.social().find(list, name))
                world.removeSocialEntry(list, *entry);
        } else {
            world.addSocialEntry(list, name);
        }
        updateSocial();
        break;
    }
    default:
        break;
    }
}

void ClientHud::setupMenuWindow(std::string_view addon, Widget& form) {
    if (addon == "ContextUniMessageBox") {
        if (pendingDialog_ == MenuDialog::Resurrection)
            pendingDialog_.reset();
        for (auto* child : WidgetRegistry::childrenOf(form))
            show(child, false);
        dialog_ = at(&form, {"MessageBox"});
        if (!live(dialog_))
            return;
        dialog_->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 460.0F};
        dialog_->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 160.0F};
        auto* const header = at(&form, {"Header"});
        auto* const content = at(&form, {"Text"});
        auto* const yes = at(&form, {"ButtonAccept"});
        auto* const no = at(&form, {"ButtonDecline"});
        for (auto* piece : {header, content, yes, no}) {
            if (piece == nullptr)
                continue;
            static_cast<void>(run_->binding().registry().reparent(*piece, *dialog_));
            piece->Priority = 3000;
            show(piece, true);
        }
        if (header != nullptr) {
            place(*header, 12.0F, 13.0F, 436.0F, 24.0F);
            auto* const banner = at(header, {"Header"});
            dialogTitle_ = at(banner, {"Label"});
            if (dialogTitle_ != nullptr) {
                place(*banner, 0.0F, 0.0F, 436.0F, 24.0F);
            } else {
                dialogTitle_ = find(header, "HeaderText");
                if (dialogTitle_ == nullptr)
                    dialogTitle_ = label(*header, "DialogTitle");
                place(*dialogTitle_, 0.0F, 0.0F, 436.0F, 24.0F);
            }
            markup(dialogTitle_, stockText("ContextUniMessageBox", "HeaderLabel",
                                           "<header><r name=\"value\"/></header>"));
        }
        dialogText_ = content;
        if (content != nullptr)
            place(*content, 24.0F, 42.0F, 412.0F, 60.0F);
        if (auto* const message = dynamic_cast<model::WidgetTextView*>(content)) {
            message->TextStyle.multiline = true;
            message->TextStyle.wrapText = true;
        }
        for (auto* choice : {yes, no})
            if (auto* button = dynamic_cast<model::WidgetButton*>(choice))
                button->TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_MIDDLE;
        if (yes != nullptr)
            place(*yes, 82.0F, 108.0F, 140.0F, 34.0F);
        if (no != nullptr)
            place(*no, 236.0F, 108.0F, 140.0F, 34.0F);
        readyTimer_ = label(*dialog_, "ReadyCountdown");
        place(*readyTimer_, 24.0F, 76.0F, 412.0F, 28.0F);
        readyTimer_->Priority = 3001;
        markup(readyTimer_, QStringLiteral("<header alignx='center'><r name='value'/></header>"));
        show(readyTimer_, false);
        dialogCancel_ = no;
        action(yes, Control::DialogAccept);
        action(no, Control::DialogCancel);
        return;
    }
    if (addon == "InspectCharacter") {
        inspect_ = at(&form, {"MainPanel"});
        if (!live(inspect_))
            return;
        for (auto* child : WidgetRegistry::childrenOf(form))
            show(child, false);
        inspectTitle_ = at(inspect_, {"WindowHeader", "HeaderText"});
        action(at(inspect_, {"CrossClose", "CornerCross"}), Control::InspectClose);
        for (const auto* name : {"InfoPanel", "Primary", "Battle", "TabsPanel", "Medals"})
            show(at(inspect_, {name}), false);
        auto* const info = label(*inspect_, "FixtureInspectInfo");
        place(*info, 24.0F, 50.0F, 340.0F, 95.0F);
        info->TextStyle.multiline = true;
        info->Priority = 2000;
        return;
    }
    const bool manager = addon == "UserAddonManager";
    auto*& window = menuWindows_.at(manager ? 0 : 1);
    window = at(&form, {manager ? "UserAddonManager" : "MainPanel"});
    if (!live(window))
        return;
    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, false);
    action(at(window, {"GoldenCorner", "CornerCross"}), Control::MenuBack);
    textValue(at(window, {"WindowHeader", "HeaderText"}),
              stockText(addon, manager ? "UserAddonManager" : "Header",
                        manager ? "Addons" : "Rating"), QStringLiteral("window_header"));
    if (manager) {
        addonEntries_ = at(window, {"List"});
        addonEntryTemplate_ = at(&form, {"Entry"});
        addonHelp_ = at(window, {"Help"});
        addonRows_.clear();
        const auto span = [](Widget* widget, float left, float right) {
            if (widget != nullptr)
                widget->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = left, .HighPos = right};
        };
        auto* const bottom = at(window, {"Bottom"});
        auto* const status = at(window, {"Label"});
        action(at(bottom, {"Check"}), Control::AddonDetails);
        show(at(status, {"Enable"}), false);
        show(at(status, {"CheckBox"}), false);
        span(status, 20.0F, 15.0F);
        span(at(status, {"Label"}), 24.0F, 12.0F);
        span(at(addonEntries_, {"Label"}), 8.0F, 8.0F);
        span(bottom, 20.0F, 15.0F);
        span(at(bottom, {""}), 30.0F, 8.0F);
        span(addonHelp_, 24.0F, 24.0F);
        textValue(at(status, {"Label"}),
                  stockText(addon, "UserAddonManagerEnabled", "User addons are enabled"));
    } else {
        for (auto* child : WidgetRegistry::childrenOf(*window))
            if (dynamic_cast<model::WidgetButton*>(child) != nullptr)
                action(child, Control::MenuBack);
    }
}

void ClientHud::openMenuWindow(int index) {
    const auto at = static_cast<std::size_t>(index);
    loadIfNeeded(run_->binding(), kMenuForms.at(at));
    auto* const window = menuWindows_.at(at);
    if (!live(window))
        return;
    if (index == 0 && live(addonEntries_) && live(addonEntryTemplate_)) {
        show(addonHelp_, false);
        auto names = run_->binding().peerAddons();
        if (!std::ranges::contains(names, run_->addonSysName()))
            names.insert(names.begin(), run_->addonSysName());
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (i == addonRows_.size())
                addonRows_.push_back(nullptr);
            auto*& row = addonRows_.at(i);
            if (!live(row)) {
                row = copy(*addonEntries_, *addonEntryTemplate_, std::format("Addon{:02}", i + 1));
                if (row == nullptr)
                    break;
                addElement(*addonEntries_, *row);
            }
            show(row, true);
            auto* const rowLabel = ClientHud::at(row, {"Label"});
            markup(rowLabel, QStringLiteral(
                "<body class=\"ListItemNormal\" fontsize=\"14\" aligny=\"middle\"><r name=\"name\"/></body>"));
            textValue(rowLabel, names.at(i), QStringLiteral("name"));
            if (auto* checkbox = ClientHud::at(row, {"CheckBox"})) {
                run_->binding().registry().setVariant(*checkbox, 1);
                checkbox->Enabled = false;
            }
            auto* reload = ClientHud::at(row, {"Reload"});
            show(reload, names.at(i) == run_->addonSysName());
            action(reload, Control::AddonReload);
        }
    }
    menuWindow_ = window;
    showEscMenu(false);
    show(menuWindow_, true);
}

void ClientHud::closeMenuWindow() {
    show(menuWindow_, false);
    menuWindow_ = nullptr;
    showEscMenu(true);
}

void ClientHud::updateReadyMark(ReadyMark& mark, Widget* root, std::optional<SlotId> id) {
    if (!live(root))
        return;
    const auto& check = run_->world()->readyCheck();
    const auto& members = check->members;
    const auto found =
        readyActive_ && id
            ? std::ranges::find(members, *id, &std::pair<SlotId, WorldHost::Ready>::first)
            : members.end();
    if (found == members.end()) {
        if (std::exchange(mark.active, false))
            show(mark.label, false);
        return;
    }
    if (!live(mark.label)) {
        auto* badge = label(*root, "ReadyCheck");
        badge->Priority = 700;
        badge->Placement.X = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 3.0F, .Size = 21.0F};
        badge->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 2.0F, .Size = 23.0F};
        mark.label = badge;
    }
    if (!std::exchange(mark.active, true))
        show(mark.label, true);
    using enum WorldHost::Ready;
    const auto state = found->second;
    const auto color = state == Yes  ? QStringLiteral("74ff84")
                       : state == No ? QStringLiteral("ff6860")
                                     : QStringLiteral("ffe176");
    const auto symbol = state == Yes ? u'✓' : state == No ? u'×' : u'?';
    markup(mark.label, QStringLiteral("<body alignx='center' fontsize='18' bold='1' outline='2' "
                                      "outlinecolor='0xff17110a' color='0xff%1'>%2</body>")
                           .arg(color)
                           .arg(symbol));
}

void ClientHud::reportReadyResults() {
    const auto& world = *run_->world();
    const auto line = [this](std::string_view key, const char* fallback, const QString& name = {}) {
        const auto format = stockText("ReadyCheck", key, fallback);
        const auto value = [&name](QStringView tag) { return tag == u"name" ? name : QString{}; };
        addChatLine(render::resolveFormatMarkup(format, value, {}, {}).text);
    };
    line("ReadyCheckEnded", "<html>Ready check ended.</html>");
    bool allReady = true;
    for (const auto& [id, state] : world.readyCheck()->members) {
        const auto* member = world.roster().find(id);
        if (!member || state == WorldHost::Ready::Yes)
            continue;
        allReady = false;
        if (state == WorldHost::Ready::No)
            line("NotReady", "<html>[<r name='name'/>] is not ready.</html>", member->unit.name);
        else
            line("AFK", "<html>[<r name='name'/>] did not respond.</html>", member->unit.name);
    }
    if (allReady)
        line("EverybodyReady", "<html>Everyone is ready.</html>");
}

void ClientHud::updateReadyCheck() {
    const auto& world = *run_->world();
    const auto& check = world.readyCheck();
    if (!check)
        return;
    const bool fresh = readySerial_ != check->serial;
    if (!fresh && !readyActive_ && !check->inProgress)
        return;
    const bool enabled = run_->binding().stockLoaded(QStringLiteral("ReadyCheck"));
    if (fresh && enabled) {
        const auto format =
            stockText("ReadyCheck", "ReadyCheckStarted", "<html>Ready check started.</html>");
        addChatLine(
            render::resolveFormatMarkup(format, [](QStringView) { return QString{}; }, {}, {})
                .text);
    }
    if (enabled && !check->inProgress && (fresh || readyActive_))
        reportReadyResults();
    readySerial_ = check->serial;
    readyActive_ = enabled && check->inProgress;

    updateReadyMark(avatarReady_, avatar_.root, world.roster().avatarId());
    for (auto& member : partyMembers_)
        updateReadyMark(member.ready, member.plate.root, member.id);
    for (auto& group : raidGroups_)
        for (auto& member : group.members)
            updateReadyMark(member.ready, member.root, member.id);

    const bool awaiting =
        readyActive_ && check->members.front().second == WorldHost::Ready::Unknown;
    if (pendingDialog_ == MenuDialog::ReadyCheck && (fresh || !awaiting || !live(dialog_))) {
        pendingDialog_.reset();
        show(dialog_, false);
    }
    if (!awaiting)
        return;
    if (!pendingDialog_) {
        closePopup();
        openMenuDialog(MenuDialog::ReadyCheck);
    }
    if (pendingDialog_ == MenuDialog::ReadyCheck) {
        constexpr std::int64_t kSecondMs = 1000;
        const auto ms = world.readyCheckRemainingMs();
        const auto seconds = ms / kSecondMs + (ms % kSecondMs != 0 ? 1 : 0);
        textValue(readyTimer_, QString::number(seconds));
    }
}

void ClientHud::openMenuDialog(MenuDialog which) {
    loadIfNeeded(run_->binding(), "ContextUniMessageBox");
    if (!live(dialog_))
        return;
    pendingDialog_ = which;
    const bool network = which == MenuDialog::News || which == MenuDialog::Social;
    auto* const accept = dynamic_cast<model::WidgetButton*>(at(dialog_, {"ButtonAccept"}));
    if (accept != nullptr) {
        accept->Placement.X.Pos = network ? 160.0F : 82.0F;
        textValue(accept, network ? stockText("ContextPopup", "Cancel", "Close")
                                  : stockText("ContextUniMessageBox", "ButtonLabelAccept", "Accept"),
                  QString::fromStdString(accept->TextTag));
    }
    show(readyTimer_, which == MenuDialog::ReadyCheck || which == MenuDialog::Resurrection);
    if (which == MenuDialog::Resurrection) {
        const auto& death = run_->world()->death();
        if (!death.offer) {
            pendingDialog_.reset();
            return;
        }
        resurrectionSerial_ = death.serial;
        const auto header = stockText("Death", "ResurrectRequestHeader", "Resurrection");
        textValue(dialogTitle_,
                  render::resolveFormatMarkup(header, [](QStringView) { return QString{}; }, {}, {})
                      .text);
        markup(dialogText_, stockText("Death", "ResurrectRequest",
                                      "<body><r name='unit'/> offers to resurrect you.</body>"));
        textValue(dialogText_, death.offer->name, QStringLiteral("unit"));
    } else if (which == MenuDialog::ReadyCheck) {
        textValue(dialogTitle_, stockText("ReadyCheck", "ReadyCheck", "Ready check"));
        markup(dialogText_,
               stockText("ReadyCheck", "ReadyCheckText",
                         "<body alignx='center'>[<r name='name'/>] wants to continue.</body>"));
        textValue(dialogText_, run_->world()->avatar().name, QStringLiteral("name"));
        textValue(dialogText_, {}, QStringLiteral("shard_name"));
    } else if (which == MenuDialog::TradeInvite) {
        const auto& trade = run_->world()->exchange();
        const auto* player = trade ? run_->world()->roster().find(trade->partner) : nullptr;
        if (!player) {
            pendingDialog_.reset();
            return;
        }
        textValue(dialogTitle_, caption("Trade invitation"));
        text(dialogText_, caption("%1 wants to trade with you.").arg(player->unit.name));
    } else if (which == MenuDialog::RemoveBuff) {
        const auto* buff = pendingRemoval_ ? findBuff(run_->world()->roster(), *pendingRemoval_) : nullptr;
        if (!buff) {
            pendingDialog_.reset();
            pendingRemoval_.reset();
            return;
        }
        textValue(dialogTitle_, stockText("Buffs", "MsgBuffRemoveHeader", "Remove effect"));
        markup(dialogText_, stockText("Buffs", "MsgBuffRemove", "Remove <r name=\"value\"/>?"));
        textValue(dialogText_, buff->name.isEmpty() ? buff->sysName : buff->name);
    } else if (network) {
        textValue(dialogTitle_, which == MenuDialog::News ? caption("News") : caption("Social networks"));
        text(dialogText_, caption("This service is unavailable in the offline emulator."));
    } else {
        textValue(dialogTitle_, stockText("EscMenu", which == MenuDialog::Logout ? "LogoutHeader"
                                                                               : "ExitGameHeader",
                                         "Exit the game?"));
        markup(dialogText_, stockText("EscMenu", "ExitGameBody", "End this emulation run?"));
    }
    show(dialogCancel_, !network);
    showEscMenu(false);
    show(dialog_, true);
}

void ClientHud::closeInspect() {
    show(inspect_, false);
    run_->world()->endInspect();
}

bool ClientHud::menuClick(Button button) {
    switch (button.control) {
    case Control::Respawn:
        run_->world()->respawn();
        update();
        break;
    case Control::FinallyRespawn:
        run_->world()->finallyRespawn();
        update();
        break;
    case Control::BagClose:
        show(bag_, false);
        break;
    case Control::DepositClose:
        closeWindow(Window::Deposit);
        break;
    case Control::QuantityAccept:
        submitQuantity();
        return true;
    case Control::QuantityCancel:
        closeQuantity();
        break;
    case Control::QuantityEdit:
    case Control::TradeMoney:
        break; // The runtime has already focused the edit line.
    case Control::TradeSlot:
    case Control::TradePrimary:
    case Control::TradeFinal:
    case Control::TradeClose:
        tradeClick(button);
        return true;
    case Control::WindowToggle:
        return toggleWindow(static_cast<Window>(button.index));
    case Control::WindowClose:
        closeWindow(static_cast<Window>(button.index));
        return true;
    case Control::ChatMinimize:
        if (live(chatText_))
            show(chatText_, !chatText_->Visible.value_or(true));
        break;
    case Control::Resume:
        showEscMenu(false);
        break;
    case Control::MenuWindow:
        openMenuWindow(button.index);
        break;
    case Control::MenuDialog:
        openMenuDialog(static_cast<MenuDialog>(button.index));
        break;
    case Control::MenuBack:
        closeMenuWindow();
        break;
    case Control::DialogAccept:
    case Control::DialogCancel: {
        const auto pending = std::exchange(pendingDialog_, std::nullopt);
        show(dialog_, false);
        if (pending == MenuDialog::Resurrection) {
            auto& world = *run_->world();
            if (world.death().offer && world.death().serial == resurrectionSerial_)
                static_cast<void>(world.answerResurrect(button.control == Control::DialogAccept));
            update();
            break;
        }
        if (pending == MenuDialog::TradeInvite) {
            auto& world = *run_->world();
            const auto& deal = world.exchange();
            if (deal && deal->serial == trade_.serial && deal->invited && deal->incoming)
                world.answerExchange(button.control == Control::DialogAccept
                                         ? WorldHost::ExchangeReply::Accept
                                         : WorldHost::ExchangeReply::Decline);
            update();
            break;
        }
        if (pending == MenuDialog::ReadyCheck) {
            auto& world = *run_->world();
            const auto& check = world.readyCheck();
            if (check && check->serial == readySerial_ &&
                check->members.front().second == WorldHost::Ready::Unknown)
                world.reportReadyCheck(button.control == Control::DialogAccept
                                           ? WorldHost::Ready::Yes
                                           : WorldHost::Ready::No);
            updateReadyCheck();
            break;
        }
        if (pending == MenuDialog::RemoveBuff) {
            const auto ref = std::exchange(pendingRemoval_, std::nullopt);
            if (ref && button.control == Control::DialogAccept && live(buffs_))
                detachPlayerBuff(*run_->world(), *ref);
            updateBuffs();
            break;
        }
        if (button.control == Control::DialogAccept &&
            (pending == MenuDialog::Logout || pending == MenuDialog::Exit))
            run_->requestClientCommand(AddonRuntime::ClientCommand::Stop);
        else
            showEscMenu(true);
        break;
    }
    case Control::AddonDetails: {
        const bool expanded = !shown(addonHelp_);
        show(addonHelp_, expanded);
        if (const auto* check = at(menuWindow_, {"Bottom", "Check"}))
            run_->binding().registry().setVariant(*check, expanded ? 1 : 0);
        break;
    }
    case Control::AddonReload:
        run_->requestClientCommand(AddonRuntime::ClientCommand::Restart);
        break;
    case Control::Portrait:
        if (button.index == 0)
            run_->world()->setTargetSlot(run_->world()->roster().avatarId(),
                                         WorldHost::TargetInput::AlreadyRecorded);
        break;
    case Control::PopupChoice:
        executePopup(static_cast<PopupChoice>(button.index));
        break;
    case Control::InspectClose:
        closeInspect();
        break;
    default:
        return false;
    }
    flushVisibility();
    return true;
}
} // namespace aoui::emu
