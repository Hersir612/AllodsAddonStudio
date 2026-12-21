#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_chat.h"
#include "emu/host_services.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/text_values.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_map.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/world_services.h"
#include "io/client_interface.h"
#include "model/textures.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "render/layout.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr std::size_t kChatLines = 32;
constexpr float kRaidMemberWidth = 80.0F;
constexpr float kRaidMemberHeight = 50.0F;
constexpr float kRaidGap = 2.0F;
constexpr float kRaidLabelWidth = 22.0F;
constexpr bool kDefaultShowPartyFrames = true;
constexpr bool kDefaultPartyGuiToRaidGui = false;
constexpr bool kDefaultShowRaidNumbers = false;
constexpr float kMapHorizontalMargin = 24.0F;
constexpr float kMapVerticalMargin = 52.0F;
constexpr float kDefaultMapAspect = 840.0F / 645.0F;
constexpr int kQuestDetailsPriority = 110; // Above the parchment container at priority 100.

[[nodiscard]] int raidHealth(const FixtureUnit& unit) {
    if (unit.dead || unit.maxHealth <= 0)
        return 0;
    return static_cast<int>(std::clamp(100LL * unit.health / unit.maxHealth, 0LL, 100LL));
}

void sizeRaidGauge(Widget& gauge, int percent) {
    gauge.Placement.X = {.Align = WIDGET_ALIGN_LOW,
                         .Pos = 1.0F,
                         .Size = (kRaidMemberWidth - 2.0F) * static_cast<float>(percent) / 100.0F};
}

void spanWidth(Widget& widget, float left, float right = 0.0F) {
    widget.Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = left, .HighPos = right};
}

void place(Widget& widget, float x, float y, float width, float height) {
    widget.Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = x, .Size = width};
    widget.Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = y, .Size = height};
}

// Decorative markers can overlap actionable quest locations, especially at the avatar's feet.
void passThroughMarker(Widget& marker) {
    marker.TransparentInput = true;
    for (auto* child : WidgetRegistry::childrenOf(marker))
        passThroughMarker(*child);
}

bool showObjectiveMarker(const FixtureQuestObjective& objective) {
    return (!objective.internal || objective.alwaysShowMarker) && objective.progress < objective.required;
}

[[nodiscard]] std::optional<std::pair<float, float>> mapPoint(const FixtureGeoRect& geo, double x,
                                                              double y) {
    if (geo.width <= 0.0 || geo.height <= 0.0)
        return std::nullopt;
    const auto u = (x - geo.x) / geo.width;
    const auto v = 1.0 - (y - geo.y) / geo.height;
    if (!(u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0))
        return std::nullopt;
    return std::pair{static_cast<float>(u), static_cast<float>(v)};
}
} // namespace

QString ClientHud::caption(const char* label) {
    return QCoreApplication::translate("ClientHud", label);
}

Widget* ClientHud::at(Widget* widget, std::initializer_list<std::string_view> path) {
    for (const auto name : path) {
        if (widget == nullptr)
            return nullptr;
        const auto children = WidgetRegistry::childrenOf(*widget);
        const auto found = std::ranges::find(children, name, &Widget::Name);
        widget = found == children.end() ? nullptr : *found;
    }
    return widget;
}

Widget* ClientHud::find(Widget* widget, std::string_view name) {
    if (widget == nullptr)
        return nullptr;
    if (auto* child = at(widget, {name}))
        return child;
    for (auto* child : WidgetRegistry::childrenOf(*widget))
        if (auto* result = find(child, name))
            return result;
    return nullptr;
}

bool ClientHud::live(const Widget* widget) const {
    return widget != nullptr && run_->binding().registry().alive(*widget);
}

bool ClientHud::shown(const Widget* widget) const {
    return live(widget) && run_->layout().isShown(*widget);
}

model::WidgetTextView* ClientHud::label(Widget& parent, std::string name) {
    auto made = std::make_unique<model::WidgetTextView>();
    auto* const widget = made.get();
    widget->Name = std::move(name);
    widget->TransparentInput = true;
    widget->TextStyle.ellipsis = true;
    auto& binding = run_->binding();
    binding.snapshot()->adopt(std::move(made));
    // A freshly adopted label cannot be an ancestor of its parent.
    static_cast<void>(binding.registry().reparent(*widget, parent));
    binding.registerClientWidgets(*widget, binding.clientOwner(parent));
    return widget;
}

void ClientHud::addElement(Widget& container, Widget& element) {
    // The element was created for this container, so reparenting cannot form a cycle.
    static_cast<void>(run_->binding().registry().pushElement(container, element, ElementEnd::Back));
}

void ClientHud::addTextureLayer(Widget& widget) {
    if (!widget.BackLayer.empty())
        return;
    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0xffffffff";
    layer->Scaling = true;
    widget.BackLayer.target = run_->binding().snapshot()->adopt(std::move(layer));
}

void ClientHud::attachWindow(std::string_view addon, Widget& form) {
    if (addon == "BattleGrounds") {
        setupBattleGrounds(form);
        return;
    }
    if (addon == "ContextPopup") {
        setupPopup(form);
        return;
    }
    if (addon == "UserAddonManager" || addon == "Rating" || addon == "ContextUniMessageBox" ||
        addon == "InspectCharacter") {
        setupMenuWindow(addon, form);
        return;
    }
    if (addon == "ChatInput") {
        chatInput_ = at(&form, {"ChatInput"});
        chatField_ = at(chatInput_, {"Field", "Input"});
        if (chatInput_ != nullptr) {
            chatInput_->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 88.0F, .Size = 32.0F};
            textValue(at(chatInput_, {"Channel"}), caption("Say"));
        }
        for (auto* child : WidgetRegistry::childrenOf(form))
            show(child, false);
        return;
    }
    if (addon == "ContextEmotions") {
        setupEmotions(form);
        return;
    }
    if (addon == "ChatLog") {
        setupChatLog(form);
        return;
    }
    if (addon == "Raid") {
        setupRaid(form);
        return;
    }
    if (addon == "EscMenu") {
        setupEscMenu(form);
        return;
    }
    if (addon == "Options") {
        setupOptions(form);
        return;
    }
    std::string_view root = "MainPanel";
    auto kind = Window::Count;
    if (addon == "Map")
        kind = Window::Map;
    else if (addon == "QuestLog")
        kind = Window::QuestLog;
    else if (addon == "ContextCharacter2")
        kind = Window::Character;
    else if (addon == "ContextStable")
        kind = Window::Stable;
    else if (addon == "ContextGuild")
        kind = Window::Guild;
    else if (addon == "ContextSocial")
        kind = Window::Social;
    else if (addon == "Spellbook") {
        kind = Window::Spellbook;
        root = "Spellbook";
    } else if (addon == "ContextTalents") {
        kind = Window::Talents;
        root = "Parent";
    } else if (addon == "NpcTalk") {
        kind = Window::Npc;
        root = "TalkPanel";
    } else if (addon == "ContextVendorTrade") {
        kind = Window::Vendor;
        root = "ParentForm";
    } else if (addon == "MailBox") {
        kind = Window::Mail;
        root = "MailBox";
    } else if (addon == "CraftV22") {
        kind = Window::Craft;
        root = "Craft";
    } else if (addon == "AlchemyV2") {
        kind = Window::Alchemy;
        root = "MainFrame";
    } else if (addon == "MatchMakingScoreBoard") {
        kind = Window::ScoreBoard;
        root = "ScoreBoard";
    } else if (addon == "EventCalendar") {
        kind = Window::Calendar;
        root = addon;
    } else if (addon == "LFG") {
        kind = Window::Lfg;
        root = addon;
    } else if (addon == "ContextAuction") {
        kind = Window::Auction;
        root = "Main";
    }
    if (kind == Window::Count)
        return;

    auto* const main = at(&form, {root});
    windows_.at(static_cast<std::size_t>(kind)) = main;
    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, false);
    if (main == nullptr)
        return;
    action(at(main, {"GoldenCorner", "CornerCross"}), Control::WindowClose, static_cast<int>(kind));

    if (kind == Window::Map)
        setupWorldMap(form);
    else if (kind == Window::QuestLog)
        setupQuestLog(form);
    else if (kind == Window::Character)
        setupCharacter(form);
    else if (kind == Window::Stable)
        setupStable();
    else if (kind == Window::Talents)
        setupTalents();
    else if (kind == Window::Npc)
        setupNpc();
    else if (kind == Window::Vendor)
        setupVendor();
    else if (kind == Window::Mail)
        setupMail();
    else if (kind == Window::Auction)
        setupAuction();
    else if (kind == Window::Craft)
        setupCraft(form);
    else if (kind == Window::Alchemy)
        setupAlchemy(form);
    else if (kind == Window::ScoreBoard)
        setupScoreBoard(form);
    else if (kind == Window::Calendar)
        setupCalendar(form);
    else if (kind == Window::Lfg)
        setupLfg(form);
    else if (kind == Window::Guild)
        setupGuild(form);
    else if (kind == Window::Social)
        setupSocial(form);
    else
        setupSpellbook(form);

    addWindowShortcut(kind);
}

void ClientHud::addWindowShortcut(Window which) {
    for (const auto& shortcut : kWindowShortcuts)
        if (shortcut.window == which)
            run_->world()->services().addDefaultBind(
                QStringLiteral("Interface"), caption("Interface"),
                FixtureBind{.sysName = QString::fromLatin1(shortcut.action),
                            .name = caption(shortcut.caption),
                            .keys = {QString::fromLatin1(shortcut.key)}});
}

Widget* ClientHud::window(Window which) const {
    if (which == Window::Bag)
        return bag_;
    if (which == Window::Deposit)
        return deposit_;
    return windows_.at(static_cast<std::size_t>(which));
}

void ClientHud::noteWindow(Window which) {
    std::erase(openWindows_, which);
    openWindows_.push_back(which);
}

bool ClientHud::openWorkshop(Window which) {
    auto& world = *run_->world();
    const auto& settings = world.settings();
    if (!world.workshop())
        return false;
    if (which == Window::Craft) {
        // An existing session must remain reachable for cancellation even
        // after another addon has removed its tool.
        if (world.craft().diceActive())
            return true;
        if (!world.inventoryItem(settings.craftTool) || world.alchemyBusy() ||
            settings.craftSkill.isEmpty() || world.craft().diceRecipes().empty())
            return false;
        if (world.alchemyActive())
            world.cancelAlchemy();
        closeWindow(Window::Alchemy);
        craft_.message.clear();
        world.openCraft();
        return world.craft().diceActive();
    }
    if (world.alchemyActive())
        return true;
    if (!world.inventoryItem(settings.alchemyTool) || settings.alchemy.skill.isEmpty() ||
        settings.alchemy.recipeDetails.empty() || world.craft().diceGameStarted() ||
        !world.craft().dicePlacedItems().empty())
        return false;
    if (world.craft().diceActive())
        world.cancelDice();
    closeWindow(Window::Craft);
    alchemy_.playing = false;
    alchemy_.status.clear();
    world.openAlchemy();
    return world.alchemyActive();
}

bool ClientHud::toggleWindow(Window which) {
    if (which == Window::ScoreBoard && !run_->world()->queues().pvpBattle())
        return false;
    auto* widget = window(which);
    if (!live(widget))
        return false;
    if (which == Window::Bag)
        return bind("ToggleBag");
    if (which == Window::Deposit)
        return bind("ToggleDeposit");
    if (which == Window::Emotions && shown(window(Window::Moods)))
        closeWindow(Window::Moods);
    if (which == Window::Moods && shown(window(Window::Emotions)))
        closeWindow(Window::Emotions);
    if (widget->Visible.value_or(true)) {
        closeWindow(which);
    } else {
        if ((which == Window::Craft || which == Window::Alchemy) &&
            (!openWorkshop(which) || !live(widget) || window(which) != widget))
            return false;
        show(widget, true);
        noteWindow(which);
    }
    update();
    return true;
}

void ClientHud::closeWindow(Window which) {
    auto& world = *run_->world();
    if ((which == Window::Craft && editingCraft()) ||
        (which == Window::Alchemy && editingAlchemy()))
        run_->binding().setFocused(nullptr);
    const bool bankFromDialogue = which == Window::Deposit && live(window(Window::Npc)) &&
                                  world.npc().conversation() == npcPanel_.conversation;
    if (bankFromDialogue || which == Window::Npc || which == Window::Vendor ||
        which == Window::Mail || which == Window::Auction) {
        if (which == Window::Npc)
            world.stopTalking();
        else if (which == Window::Mail)
            closePostbox(world);
        else
            world.leaveService();
        update();
        return;
    }
    if (which == Window::Deposit && shown(deposit_))
        static_cast<void>(bind("ToggleDeposit"));
    else
        show(window(which), false);
    if (which == Window::Map) {
        worldMapOverride_.reset();
        show(zoneMenu_, false);
    }
    if (which == Window::Character)
        show(titleList_, false);
    if (which == Window::Guild) {
        closeGuildInput();
        if (guild_.popup)
            closePopup();
    }
    if (which == Window::Social)
        closeSocialInput();
    if (which == Window::Calendar)
        closeCalendar();
    std::erase(openWindows_, which);
    flushVisibility();
}

bool ClientHud::escape() {
    if (quantityOpen() && !shown(dialog_)) {
        closeQuantity();
        flushVisibility();
        return true;
    }
    if ((editingCraft() || editingAlchemy()) && acceptsPointer(nullptr)) {
        run_->binding().setFocused(nullptr);
        return true;
    }
    if (editingCalendar() && acceptsPointer(nullptr) && calendarEscape()) {
        flushVisibility();
        return true;
    }
    if (editingAuction() && acceptsPointer(nullptr)) {
        closeAuctionInput();
        return true;
    }
    if (guild_.editing && !shown(dialog_)) {
        closeGuildInput();
        updateGuild();
        flushVisibility();
        return true;
    }
    if (socialInputOpen()) {
        closeSocialInput();
        return true;
    }
    if (shown(zoneMenu_)) {
        show(zoneMenu_, false);
        return true;
    }
    if (shown(popup_)) {
        closePopup();
    } else if (shown(dialog_)) {
        return menuClick({.control = Control::DialogCancel});
    } else if (shown(trade_.main) && acceptsPointer(nullptr)) {
        tradeClick({.control = Control::TradeClose});
    } else if (shown(menuWindow_)) {
        closeMenuWindow();
    } else if (shown(inspect_)) {
        closeInspect();
    } else if (shown(actionSettings_)) {
        show(actionSettings_, false);
    } else if (shown(optionsPanel_)) {
        finishOptions(Control::OptionsCancel);
    } else if (shown(escMenu_)) {
        showEscMenu(false);
    } else {
        const auto opened =
            std::ranges::find_if(openWindows_ | std::views::reverse,
                                 [this](Window which) { return shown(window(which)); });
        if (opened != openWindows_.rend()) {
            if (*opened == Window::Calendar && calendarEscape()) {
                flushVisibility();
                return true;
            }
            if (*opened == Window::Mail && !mail_.confirmation.empty()) {
                mail_.confirmation.clear();
                updateMail();
            } else if (*opened == Window::Character && shown(titleList_)) {
                show(titleList_, false);
            } else {
                closeWindow(*opened);
            }
        } else if (shown(bag_)) {
            closeWindow(Window::Bag);
        } else if (shown(deposit_)) {
            closeWindow(Window::Deposit);
        } else if (shown(recipients_.root)) {
            recipients_.roll.reset();
            show(recipients_.root, false);
        } else if (shown(lootBag_)) {
            run_->world()->closeLootBag();
            update();
        } else if (live(escMenu_)) {
            showEscMenu(true);
        } else {
            return false;
        }
    }
    flushVisibility();
    return true;
}

bool ClientHud::acceptsPointer(const Widget* picked) const {
    for (const auto* modal : {dialog_, quantityPanel(), menuWindow_, optionsPanel_, escMenu_,
                              socialDialog_, guild_.dialog})
        if (shown(modal))
            return under(picked, modal);
    return true;
}

bool ClientHud::wheel(const Widget* picked, int delta) {
    return scoreBoardWheel(picked, delta) || auctionWheel(picked, delta) ||
           lfgWheel(picked, delta) || calendarWheel(picked, delta) || craftWheel(picked, delta) ||
           alchemyWheel(picked, delta);
}

bool ClientHud::selectUnit(Button button) {
    auto id = displayedTargetOfTarget_;
    if (button.control == Control::BossMember) {
        const auto* boss = atOrNull(bosses_, button.index);
        if (!boss)
            return false;
        id = boss->id;
    }
    auto& world = *run_->world();
    if (!id || !world.roster().exists(*id))
        return false;
    world.setTargetSlot(id, WorldHost::TargetInput::AlreadyRecorded);
    update();
    return true;
}

bool ClientHud::windowClick(Button button, const Widget* picked, float vx) {
    const auto finish = [this](bool handled) {
        if (handled)
            flushVisibility();
        return handled;
    };
    switch (button.control) {
    case Control::BossMember:
    case Control::TargetOfTarget:
        return selectUnit(button);
    case Control::ScoreBoard:
        return finish(scoreBoardClick(button));
    case Control::Calendar:
        return finish(calendarClick(button));
    case Control::Craft:
        return finish(craftClick(button));
    case Control::Alchemy:
        return finish(alchemyClick(button));
    case Control::Lfg:
        return finish(lfgClick(button));
    case Control::QuestSelect:
        selectedQuest_.reset();
        selectedQuestRow_ = static_cast<std::size_t>(button.index);
        updateQuestLog();
        break;
    case Control::QuestPage: {
        const auto page = static_cast<std::size_t>(button.index);
        if (page == questPage_)
            return true;
        selectedQuest_.reset();
        questPage_ = page;
        selectedQuestRow_ = 0;
        selectTabs(questTabs_, questPage_);
        updateQuestLog();
        fadeIn(questList_);
        break;
    }
    case Control::QuestFind:
        if (run_->world()->askForNextQuest()) {
            run_->world()->announceQuest("EVENT_QUEST_FIND_NEXT_RESULT");
            if (questPage_ != 1)
                return windowClick({.control = Control::QuestPage, .index = 1}, picked, vx);
            selectedQuest_.reset();
            selectedQuestRow_ = 0;
            updateQuestLog();
        }
        break;
    case Control::QuestCurrent: {
        auto& world = *run_->world();
        if (selectedQuest_ && world.quests().track(button.index == 0 ? selectedQuest_ : std::nullopt))
            world.announceCurrentQuest();
        updateWindows();
        break;
    }
    case Control::QuestMap:
        if (selectedQuest_)
            openQuestMap(*selectedQuest_);
        break;
    case Control::CharacterPage:
    case Control::CharacterFeatures:
    case Control::CharacterTitleList:
    case Control::CharacterTitle:
    case Control::CharacterFolder:
        return finish(characterClick(button));
    case Control::TalentCell:
    case Control::TalentField:
    case Control::TalentBuild:
    case Control::TalentActivate:
    case Control::TalentApply:
    case Control::TalentClear:
    case Control::TalentPage:
        talentClick(button);
        break;
    case Control::ClearMood:
        run_->world()->setMood({});
        updateEmotions();
        break;
    case Control::StableTab:
    case Control::StableMountPage:
    case Control::StableSkinPage:
    case Control::StablePortion:
    case Control::StableFeed:
    case Control::StableRide:
    case Control::StableDismount:
        stableClick(button);
        break;
    case Control::Loot:
        lootClick(button);
        break;
    case Control::Roll:
        rollClick(button);
        break;
    case Control::Context:
        contextActionClick(button);
        break;
    case Control::CallSpark:
    case Control::NpcAnswer:
    case Control::NpcServiceChoice:
    case Control::NpcReturn:
    case Control::NpcPage:
        npcClick(button);
        break;
    case Control::VendorTab:
    case Control::VendorPage:
    case Control::VendorCell:
        vendorClick(button);
        break;
    case Control::Mail:
        mailClick(button);
        break;
    case Control::Auction:
    case Control::AuctionItem:
        auctionClick(button);
        break;
    case Control::GuildTab:
    case Control::GuildRow:
    case Control::GuildSort:
    case Control::GuildOffline:
    case Control::GuildEdit:
    case Control::GuildSave:
    case Control::GuildCancel:
        guildClick(button);
        break;
    case Control::SocialTab:
    case Control::SocialRow:
    case Control::SocialSort:
    case Control::SocialOffline:
    case Control::SocialPage:
    case Control::SocialAdd:
    case Control::SocialRemove:
    case Control::SocialWhisper:
    case Control::SocialAccept:
    case Control::SocialCancel:
    case Control::SocialVisit:
    case Control::SocialReturn:
        return finish(socialClick(button));
    case Control::SpellbookTab:
    case Control::SpellbookTurn:
        return finish(spellbookClick(button));
    default:
        return trackerClick(button, picked) || menuClick(button) || optionsClick(button, picked, vx);
    }
    flushVisibility();
    return true;
}

void ClientHud::updateWindows() {
    updateEscGears();
    updateTalents();
    updateBattleGrounds();
    if (shown(window(Window::Craft)))
        updateCraft();
    if (shown(window(Window::Alchemy)))
        updateAlchemy();
    updateScoreBoard();
    updateCalendar();
    updateLfgVote();
    if (shown(window(Window::Lfg)))
        updateLfg();
    updateEmotions();
    if (shown(inspect_) && !run_->world()->inspecting())
        show(inspect_, false);
    if (live(chatInput_) && chatInput_->Visible.value_or(false) &&
        (!ownsChatField(run_->focusedWidget()) || !shown(chatInput_)))
        closeChat();
    updateRaid();
    if (!popupTargetCurrent())
        closePopup();
    updateQuestPanels();
    updateSocial();
    updateGuild();
    updateNpc();
    updateVendor();
    const auto sync = [this](Window which, bool active) {
        auto* panel = window(which);
        if (!live(panel) || panel->Visible.value_or(true) == active)
            return;
        show(panel, active);
        if (active)
            noteWindow(which);
    };
    sync(Window::Mail, run_->world()->services().mailBoxOpen());
    sync(Window::Auction, !run_->world()->npc().activeAuction().isEmpty());
    updateMail();
    updateAuction();
    if (shown(window(Window::Character)))
        updateCharacter();
    if (shown(optionsPanel_)) {
        updateOptions();
    } else if (hotkeyCapture_)
        cancelHotkeyCapture();
}

void ClientHud::updateQuestPanels() {
    updateTracker(TrackerView::Screen);
    if (shown(window(Window::Map)))
        updateWorldMap();
    if (shown(window(Window::QuestLog)))
        updateQuestLog();
}

void ClientHud::setupChatLog(Widget& form) {
    auto* area = at(&form, {"Area"});
    chatLog_ = nullptr;
    chatText_ = nullptr;
    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, child == area);
    if (area == nullptr)
        return;
    setupEmoteDock(form);
    area->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 12.0F, .Size = 512.0F};
    area->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 120.0F, .Size = 210.0F};
    const auto* panelTemplate = source_->relatedWidget("ChatLog", "ChatLogPanel");
    chatLog_ = panelTemplate != nullptr ? copy(*area, *panelTemplate, "Panel01") : nullptr;
    if (chatLog_ == nullptr)
        return;
    spanWidth(*chatLog_, 0.0F);
    chatLog_->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
    show(chatLog_, true);
    auto* container = at(chatLog_, {"Container"});
    if (container == nullptr)
        return;
    show(at(chatLog_, {"Frame", "Settings"}), false);
    show(at(chatLog_, {"Frame", "Opacity"}), false);
    show(at(chatLog_, {"Tabs", "Add"}), false);
    show(at(chatLog_, {"Options"}), false);
    show(at(container, {"ScrollStart"}), false);
    show(at(container, {"ScrollEnd"}), false);
    chatText_ = label(*container, "ChatMessages");
    spanWidth(*chatText_, 4.0F, 4.0F);
    chatText_->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
    chatText_->TextStyle.multiline = true;
    chatText_->TextStyle.wrapText = true;
    chatText_->TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_BOTTOM;
    container->clipContent = true;
    action(at(chatLog_, {"Minimize"}), Control::ChatMinimize);
    updateChatLog();
}

void ClientHud::addChatLine(const QString& line) {
    chatLines_.push_back(line.left(4096));
    if (chatLines_.size() > kChatLines)
        chatLines_.pop_front();
    updateChatLog();
}

void ClientHud::updateChatLog() {
    if (!live(chatText_))
        return;
    QStringList lines;
    for (const auto& line : chatLines_)
        lines.push_back(line);
    text(chatText_, lines.join(u'\n'));
}

bool ClientHud::canOpenChat() const {
    if (!live(chatField_) || !live(chatInput_))
        return false;
    const auto* record = run_->binding().registry().find(*chatInput_);
    return record != nullptr && shown(record->parent);
}

bool ClientHud::ownsChatField(const Widget* widget) const {
    return widget != nullptr && widget == chatField_ && live(widget);
}

bool ClientHud::openChat(const QString& initial) {
    if (!canOpenChat() || shown(escMenu_) || shown(optionsPanel_))
        return false;
    show(chatInput_, true);
    setChatDraft(initial);
    run_->binding().setFocused(chatField_);
    flushVisibility();
    return true;
}

void ClientHud::setChatDraft(const QString& draft) {
    if (!live(chatField_))
        return;
    const auto& binding = run_->binding();
    binding.textValues().set(*chatField_, QString{}, draft);
    binding.registry().setCursorPos(*chatField_, static_cast<int>(draft.size()));
    parseChatDraft(run_->vm().state(), draft);
}

QString ClientHud::takeChat() {
    if (!live(chatField_))
        return {};
    QString line = run_->binding().textValues().value(*chatField_, {}).value_or(QString{});
    closeChat();
    return line;
}

void ClientHud::closeChat() {
    if (ownsChatField(run_->focusedWidget()))
        run_->binding().setFocused(nullptr);
    setChatDraft({});
    show(chatInput_, false);
    flushVisibility();
}

void ClientHud::setupWorldMap(Widget& form) {
    auto* const main = window(Window::Map);
    // The full-window frame and caption overlay both map controls and markers.
    for (auto* decoration : WidgetRegistry::childrenOf(*main))
        if (decoration->Name.empty())
            decoration->TransparentInput = true;
    auto* const layout = at(main, {"LayoutMain"});
    auto* const left = at(layout, {"LayoutFrameLeft"});
    auto* const horizontal = at(left, {"LayoutFrameLeftHor"});
    auto* const vertical = at(horizontal, {"LayoutFrameLeftVert"});
    auto* const engine = find(left, "MapEnginePanel");
    for (auto* panel : {left, horizontal, vertical})
        if (panel != nullptr) {
            spanWidth(*panel, 0.0F);
            panel->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
        }
    auto* const right = at(layout, {"LayoutFrameRight"});
    auto* const tracker = at(right, {"QuestTrackerPanel"});
    if (right && left && tracker) {
        spanWidth(*left, 0.0F, right->Placement.X.Size.value_or(350.0F));
        tracker->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = 33.0F, .HighPos = 18.0F};
        show(at(right, {"QuestInfoSinglePanel"}), false);
        setupTracker(TrackerView::Map, form, tracker);
    }
    show(at(horizontal, {"QuestInfoDoublePanel"}), false);
    setupMapZones(form, at(horizontal, {"ToolbarPanel"}));
    worldMapCanvas_ = at(engine, {"Canvas"});
    worldMapMarkers_ = at(engine, {"Markers"});
    worldMapMarkerTemplate_ = at(&form, {"MarkObject"});
    worldMarkers_.clear();
    questMarkerTemplates_ = {at(&form, {"MarkQuestObjective"}), at(&form, {"MarkQuestReturn"}),
                             at(&form, {"MarkQuestZone"})};
    questMarkers_ = {};
    worldMapDirty_ = true;
    if (worldMapCanvas_ != nullptr)
        addTextureLayer(*worldMapCanvas_);
    show(at(worldMapMarkers_, {"MapTextPanel"}), false);
    show(at(engine, {"Texts"}), false);

    worldMapAvatar_ = nullptr;
    if (auto* source = at(&form, {"MarkAvatar"});
        source != nullptr && worldMapMarkers_ != nullptr) {
        worldMapAvatar_ = copy(*worldMapMarkers_, *source, "Avatar");
        if (worldMapAvatar_)
            passThroughMarker(*worldMapAvatar_);
        show(worldMapAvatar_, false);
    }
}

void ClientHud::updateWorldMap() {
    if (!live(worldMapCanvas_))
        return;
    auto& binding = run_->binding();
    const auto& world = *run_->world();
    if (world.death().inRealm())
        worldMapOverride_.reset();
    const auto current = worldMapOverride_ ? worldMapOverride_ : world.maps().current();
    const auto* map = current ? world.maps().map(*current) : nullptr;
    updateTracker(TrackerView::Map);
    text(zoneLabel_,
         map == nullptr || map->name.isEmpty() ? world.settings().zoneName : map->name);
    if (worldMapDirty_ || worldMapCurrent_ != current) {
        worldMapDirty_ = false;
        worldMapCurrent_ = current;
        const auto* art = map && resolveTexture_ && !map->texture.empty()
                              ? resolveTexture_(map->texture)
                              : nullptr;
        if (art == nullptr && map != nullptr)
            art = source_->mapTexture(map->sysName.toStdString());
        if (art != nullptr)
            binding.textures().set(*worldMapCanvas_, art);
        else
            binding.textures().reset(*worldMapCanvas_);
    }
    const auto* canvasRecord = binding.registry().find(*worldMapCanvas_);
    auto* engine = canvasRecord == nullptr ? nullptr : canvasRecord->parent;
    const auto* engineRecord = engine == nullptr ? nullptr : binding.registry().find(*engine);
    if (engineRecord != nullptr && engineRecord->parent != nullptr) {
        const auto room = run_->layout().rectOf(*engineRecord->parent).value_or(render::Rect{});
        const auto* art = binding.textures().value(*worldMapCanvas_).value_or(nullptr);
        const auto w = art == nullptr ? 0 : art->realWidth.value_or(0);
        const auto h = art == nullptr ? 0 : art->realHeight.value_or(0);
        const float aspect =
            w > 0 && h > 0 ? static_cast<float>(w) / static_cast<float>(h) : kDefaultMapAspect;
        const float width = std::min(std::max(0.0F, room.w - kMapHorizontalMargin),
                                     std::max(0.0F, room.h - kMapVerticalMargin) * aspect);
        const float height = width / aspect;
        if (engine->Placement.X.Align != WIDGET_ALIGN_CENTER || engine->Placement.X.Size != width ||
            engine->Placement.Y.Align != WIDGET_ALIGN_CENTER || engine->Placement.Y.Size != height) {
            engine->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = width};
            engine->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = height};
            binding.registry().touch();
        }
    }
    if (!live(worldMapMarkers_))
        return;
    const auto bounds = run_->layout().rectOf(*worldMapMarkers_).value_or(render::Rect{});
    const auto paintMarker = [&](Widget* marker, double x, double y, float size) {
        if (!live(marker))
            return;
        const auto point = map && map->showPositions && !map->unknown && map->geo
                               ? mapPoint(*map->geo, x, y)
                               : std::nullopt;
        show(marker, point.has_value());
        if (!point)
            return;
        const float left = point->first * bounds.w - size / 2.0F;
        const float top = point->second * bounds.h - size / 2.0F;
        if (marker->Placement.X.Pos != left || marker->Placement.Y.Pos != top ||
            marker->Placement.X.Size != size) {
            place(*marker, left, top, size, size);
            binding.registry().touch();
        }
    };
    if (current == world.maps().current())
        paintMarker(worldMapAvatar_, world.avatar().posX, world.avatar().posY, 20.0F);
    else
        show(worldMapAvatar_, false);
    const auto geo = current
                         ? world.maps().geodata(*current, world.avatar().posX, world.avatar().posY)
                         : std::nullopt;
    updateQuestMarkers(map, geo ? &*geo : nullptr, bounds);
    std::size_t used = 0;
    if (map != nullptr && map->geo && live(worldMapMarkerTemplate_) && resolveTexture_)
        for (const auto& entry : map->markerObjects) {
            const auto* type = world.maps().markerNamed(entry.marker);
            const auto* icon = type == nullptr ? nullptr : resolveTexture_(type->icon);
            if (icon == nullptr)
                continue;
            if (used == worldMarkers_.size())
                worldMarkers_.push_back(nullptr);
            auto*& marker = worldMarkers_.at(used++);
            if (!live(marker)) {
                marker = copy(*worldMapMarkers_, *worldMapMarkerTemplate_, "");
                if (marker)
                    passThroughMarker(*marker);
            }
            if (marker != nullptr) {
                addTextureLayer(*marker);
                if (binding.textures().value(*marker) != icon)
                    binding.textures().set(*marker, icon);
                paintMarker(marker, entry.posX, entry.posY, 14.0F);
            }
        }
    for (auto* marker : std::span{worldMarkers_}.subspan(used))
        show(marker, false);
}

std::optional<std::size_t> ClientHud::mapForQuest(const FixtureQuest& quest) const {
    const auto& maps = run_->world()->maps();
    if (quest.state == QuestState::ReadyToReturn && quest.returnLocation)
        if (const auto zone = maps.mapNamed(quest.returnLocation->zonesMap))
            return zone;
    const auto home = maps.mapNamed(quest.zonesMap);
    std::optional<std::size_t> first;
    if (quest.state == QuestState::InProgress) {
        for (const auto& goal : quest.objectives) {
            if (!showObjectiveMarker(goal))
                continue;
            for (const auto& location : goal.locations) {
                const auto zone = maps.mapNamed(location.zonesMap);
                if (zone && zone == maps.current())
                    return zone;
                if (zone && (!first || zone == home))
                    first = zone;
            }
        }
    }
    return first ? first : home;
}

void ClientHud::updateQuestMarkers(const FixtureZonesMap* map, const FixtureGeoRect* geo,
                                   const render::Rect& bounds) {
    enum class Mark : std::uint8_t { Objective, Return, Area };
    std::array<std::size_t, 3> used{};
    const auto& book = run_->world()->quests();
    auto& binding = run_->binding();
    const auto draw = [&](Mark type, const FixtureQuestLocation& location, std::size_t quest,
                          std::optional<std::size_t> objective, std::string_view icon) {
        if (!map || !geo || location.zonesMap != map->sysName)
            return;
        const auto point = mapPoint(*geo, location.posX, location.posY);
        if (!point)
            return;
        const auto index = static_cast<std::size_t>(type);
        auto* source = questMarkerTemplates_.at(index);
        if (!live(source))
            return;
        auto& markers = questMarkers_.at(index);
        const auto n = used.at(index)++;
        if (n == markers.size())
            markers.emplace_back();
        auto& marker = markers.at(n);
        if (!live(marker.root)) {
            marker = {};
            marker.root =
                copy(*worldMapMarkers_, *source, std::format("{}{}", source->Name, n + 1));
            if (!marker.root)
                return;
            for (auto* child : WidgetRegistry::childrenOf(*marker.root))
                show(child, false);
            if (type == Mark::Area) {
                marker.root->TransparentInput = true;
                constexpr auto prefix = "/Interface/Ingame/Map/MapEngine/Markers/textures/";
                const auto texture = [&](std::string_view name) {
                    return source_->iconTexture(std::format("{}{}.(UITexture).xdb", prefix, name));
                };
                addTextureLayer(*marker.root);
                binding.textures().set(
                    *marker.root, maskedMapImage(texture("QZHighlight"), texture("QZClipMask"), 1));
                marker.root->fade = 0.55F;
            } else {
                addTextureLayer(*marker.root);
                marker.root->PickChildrenOnly = false;
                marker.root->TransparentInput = false;
            }
        }
        const bool selected =
            trackerQuest_ == quest && (!trackerObjective_ || trackerObjective_ == objective);
        const float iconSize = selected ? source->Placement.X.Size.value_or(48.0F) : 32.0F;
        const bool area = type == Mark::Area;
        const float width =
            area ? static_cast<float>(2.0 * *location.radius / geo->width) * bounds.w : iconSize;
        const float height =
            area ? static_cast<float>(2.0 * *location.radius / geo->height) * bounds.h : iconSize;
        const float x = point->first * bounds.w - width / 2.0F;
        const float y = point->second * bounds.h - height / 2.0F;
        const auto& rect = marker.root->Placement;
        if (rect.X.Pos != x || rect.Y.Pos != y || rect.X.Size != width || rect.Y.Size != height) {
            place(*marker.root, x, y, width, height);
            binding.registry().touch();
        }
        if (!area) {
            action(marker.root, Control::TrackerSelect, static_cast<int>(quest), objective);
            const auto image = std::format("{}{}", icon, location.indoor ? "Indoor" : "");
            if (marker.texture != image) {
                marker.texture = image;
                const auto href = std::format("/Interface/Ingame/Map/MapEngine/Markers/"
                                              "IconsQuestObjectives/{}.(UITexture).xdb",
                                              image);
                binding.textures().set(*marker.root, source_->iconTexture(href));
                binding.registry().touch();
            }
        }
        show(marker.root, true);
    };
    for (std::size_t i = 0; i < book.count(); ++i) {
        const auto& quest = *book.at(i);
        if (quest.offered || quest.completed)
            continue;
        const bool current = book.current() == i;
        if (quest.state == QuestState::ReadyToReturn && quest.returnLocation)
            draw(Mark::Return, *quest.returnLocation, i, {},
                 current ? "MarkQuestReturnCurrent" : "MarkQuestReturn");
        if (quest.state != QuestState::InProgress)
            continue;
        for (const auto& [no, goal] : std::views::enumerate(quest.objectives)) {
            if (!showObjectiveMarker(goal))
                continue;
            const auto icon = current                         ? "MarkQuestObjectiveCurrent"
                              : goal.type == QuestCount::Kill ? "MarkQuestObjectiveKill"
                              : goal.type == QuestCount::Item ? "MarkQuestObjectiveItem"
                                                              : "MarkQuestObjectiveSpecial";
            for (const auto& location : goal.locations) {
                const auto number = static_cast<std::size_t>(no);
                draw(Mark::Objective, location, i, number, icon);
                constexpr double kMinZoneRadius = 5.0;
                if (current && !location.indoor && location.radius.value_or(0.0) >= kMinZoneRadius)
                    draw(Mark::Area, location, i, number, {});
            }
        }
    }
    for (const auto& [i, count] : std::views::enumerate(used))
        for (const auto& marker :
             std::span{questMarkers_.at(static_cast<std::size_t>(i))}.subspan(count))
            show(marker.root, false);
}

std::optional<ClientHud::MemberFrame> ClientHud::memberFrame(const Widget* picked) const {
    const auto button = buttonAt(picked);
    if (!button)
        return {};
    if (button->control == Control::PartyMember) {
        const auto* member = atOrNull(partyMembers_, button->index);
        if (member && member->id)
            return MemberFrame{.root = member->plate.root, .id = *member->id};
    } else if (button->control == Control::RaidMember) {
        const auto* group = atOrNull(raidGroups_, button->index);
        if (group && group->active)
            for (const auto& member : group->members)
                if (member.id && under(picked, member.root))
                    return MemberFrame{.root = member.root, .id = *member.id};
    }
    return {};
}

void ClientHud::showRaidDrag(const RaidDrag& source, float x, float y) {
    const auto* slot = run_->world()->roster().find(source.id);
    if (!slot)
        return;
    if (live(raidDragPlate_)) {
        // DnDPlate uses coordinates relative to the Raid form, which starts
        // below the portraits. Pointer input is in screen coordinates.
        const auto* form = run_->binding().stockForm("Raid");
        const auto bounds = form ? run_->layout().rectOf(*form) : std::nullopt;
        if (!bounds)
            return;
        place(*raidDragPlate_, x - bounds->x - kRaidMemberWidth / 2,
              y - bounds->y - kRaidMemberHeight / 2, kRaidMemberWidth, kRaidMemberHeight);
        const auto& unit = slot->unit;
        const int percent = raidHealth(unit);
        textValue(at(raidDragPlate_, {"Name"}), unit.name, QStringLiteral("name"));
        textValue(at(raidDragPlate_, {"Info"}),
                  unit.dead ? caption("Dead") : QString::number(percent) + u'%', QStringLiteral("name"));
        if (auto* gauge = at(raidDragPlate_, {"Health"}); live(gauge)) {
            sizeRaidGauge(*gauge, percent);
            show(gauge, percent > 0);
        }
        show(raidDragPlate_, true);
        run_->binding().registry().touch();
    }
    for (auto&& [i, group] : std::views::enumerate(raidGroups_))
        show(group.empty, group.active && i != source.group &&
                              group.occupied < WorldHost::kRaidGroupSize);
}

void ClientHud::hideRaidDrag() {
    show(raidDragPlate_, false);
    for (const auto& group : raidGroups_)
        show(group.empty, false);
}

void ClientHud::setupRaid(Widget& form) {
    raid_ = at(&form, {"Raid"});
    raidPlates_ = at(raid_, {"Plates"});
    raidLine_ = at(&form, {"Line"});
    raidDragPlate_ = at(&form, {"DnDPlate"});
    if (raidDragPlate_) {
        passThroughMarker(*raidDragPlate_);
        raidDragPlate_->Priority = 1000;
        show(at(raidDragPlate_, {"Icon"}), false);
    }
    raidPresent_.reset();
    raidGroups_.clear();
    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, false);
    for (const auto* name : {"Back", "Drag"})
        if (auto* decoration = at(raid_, {name}))
            decoration->TransparentInput = true;
    if (raidPlates_ != nullptr) {
        raidPlates_->clipContent = false;
        show(at(raidPlates_, {"Group"}), false);
    }
}

bool ClientHud::optionEnabled(const QString& name, bool fallback) const {
    const auto& options = run_->world()->options();
    const auto index = options.byCustomId(name);
    const auto* state = index ? options.state(*index) : nullptr;
    return state == nullptr ? fallback : state->baseIndex != 0;
}

void ClientHud::updateParty() {
    if (!live(party_) && !live(buffs_))
        return;
    const auto& world = *run_->world();
    const auto& roster = world.roster();
    const bool partyPlates = !roster.raidGroupCount() &&
                             optionEnabled(QStringLiteral("InterfaceShowPartyFrames"),
                                           kDefaultShowPartyFrames) &&
                             !optionEnabled(QStringLiteral("InterfacePartyGUIToRaidGUI"),
                                            kDefaultPartyGuiToRaidGui);
    const auto members =
        partyPlates ? roster.withRole(Role::Group) : std::vector<const WorldRoster::UnitSlot*>{};
    const bool visible = !members.empty();
    if (std::exchange(partyPresent_, visible) != visible)
        show(party_, visible);
    const auto leader = world.leaderOf(WorldHost::Party::Group);
    for (auto&& [i, frame] : std::views::enumerate(partyMembers_)) {
        const auto* const* entry = atOrNull(members, i);
        const auto* member = entry == nullptr ? nullptr : *entry;
        frame.id = member == nullptr ? std::nullopt : std::optional{member->id};
        const bool leads = frame.id == leader;
        if (std::exchange(frame.leader, leads) != leads)
            show(frame.crown, leads);
        updateUnit(frame.plate, member == nullptr ? nullptr : &member->unit);
    }
}

void ClientHud::updateRaid() {
    if (!live(raidPlates_) || !live(raidLine_))
        return;
    const auto& binding = run_->binding();
    auto& world = *run_->world();
    const auto& roster = world.roster();
    const auto groups = roster.raidGroupCount();
    const bool partyAsRaid = !groups &&
                             optionEnabled(QStringLiteral("InterfacePartyGUIToRaidGUI"),
                                           kDefaultPartyGuiToRaidGui) &&
                             optionEnabled(QStringLiteral("InterfaceShowPartyFrames"),
                                           kDefaultShowPartyFrames);
    const auto party =
        partyAsRaid ? roster.withRole(Role::Group) : std::vector<const WorldRoster::UnitSlot*>{};
    const int count = groups.value_or(party.empty() ? 0 : 1);
    const bool visible = count != 0;
    if (std::exchange(raidPresent_, visible) != visible)
        show(raid_, visible);
    if (!visible)
        return;
    const bool numbers = optionEnabled(QStringLiteral("InterfaceShowRaidNumbers"),
                                       kDefaultShowRaidNumbers);
    const auto leader = world.leaderOf(groups ? WorldHost::Party::Raid : WorldHost::Party::Group);
    const auto* plateTemplate = at(raidLine_, {"Plate01"});
    if (plateTemplate == nullptr)
        return;
    float width = 0.0F;
    for (int n = 0; n < count; ++n) {
        const auto groupIndex = static_cast<std::size_t>(n);
        if (groupIndex == raidGroups_.size())
            raidGroups_.emplace_back();
        auto& group = raidGroups_.at(groupIndex);
        if (!live(group.line)) {
            group = {};
            group.line = copy(*raidPlates_, *raidLine_, std::format("Group{:02}", n + 1));
            if (group.line == nullptr)
                break;
            group.line->clipContent = false;
            for (auto* child : WidgetRegistry::childrenOf(*group.line))
                show(child, false);
            group.empty = at(group.line, {"Empty"});
            if (!group.empty)
                group.empty = panel(*group.line, "Empty");
            group.empty->TransparentInput = false;
            group.empty->PickChildrenOnly = false;
            auto* plus = label(*group.empty, "JoinGroup");
            place(*plus, 0.0F, 10.0F, kRaidMemberWidth, 30.0F);
            markup(plus, QStringLiteral("<body alignx='center' fontsize='22' bold='1' "
                                        "outline='2' color='0xff74ff84'>+</body>"));
            action(group.empty, Control::RaidEmpty, n);
            show(group.empty, false);
        }
        auto members = groups ? roster.raidGroup(n) : party;
        if (n == 0)
            members.insert(members.begin(), roster.find(roster.avatarId()));
        const float rowWidth =
            kRaidLabelWidth + static_cast<float>(members.size()) * (kRaidMemberWidth + kRaidGap);
        group.occupied = members.size();
        if (live(group.empty))
            place(*group.empty, rowWidth, 0.0F, kRaidMemberWidth, kRaidMemberHeight);
        width = std::max(width, rowWidth);
        place(*group.line, 0.0F, static_cast<float>(n) * (kRaidMemberHeight + kRaidGap), rowWidth,
              kRaidMemberHeight);
        auto* number = at(group.line, {"Group"});
        show(number, numbers);
        if (numbers && live(number)) {
            place(*number, 0.0F, 7.0F, kRaidLabelWidth, 34.0F);
            textValue(number, QString::number(n + 1), QStringLiteral("name"));
        }
        if (!std::exchange(group.active, true))
            show(group.line, true);
        for (const auto& [i, unit] : std::views::enumerate(members)) {
            const auto memberIndex = static_cast<std::size_t>(i);
            if (memberIndex == group.members.size())
                group.members.emplace_back();
            auto& member = group.members.at(memberIndex);
            if (!live(member.root)) {
                member = {};
                member.root = copy(*group.line, *plateTemplate, std::format("Member{:02}", i + 1));
                if (member.root == nullptr)
                    break;
                member.health = at(member.root, {"Health"});
                member.name = at(member.root, {"Name"});
                member.info = at(member.root, {"Info"});
                if (auto* icon = at(member.root, {"Icon"})) {
                    icon->BackLayer = {};
                    member.leader = at(icon, {"Leader"});
                }
                action(member.root, Control::RaidMember, n);
                place(*member.root,
                      kRaidLabelWidth + static_cast<float>(i) * (kRaidMemberWidth + kRaidGap), 0.0F,
                      kRaidMemberWidth, kRaidMemberHeight);
            }
            if (!member.id)
                show(member.root, true);
            member.id = unit->id;
            const auto& stats = unit->unit;
            const int percent = raidHealth(stats);
            textValue(member.name, stats.name, QStringLiteral("name"));
            textValue(member.info, stats.dead ? caption("Dead") : QString::number(percent) + u'%',
                      QStringLiteral("name"));
            show(member.leader, unit->id == leader);
            if (live(member.health) && std::exchange(member.percent, percent) != percent) {
                sizeRaidGauge(*member.health, percent);
                show(member.health, percent > 0);
                binding.registry().touch();
            }
        }
        for (auto& member :
             std::span{group.members}.subspan(std::min(members.size(), group.members.size()))) {
            show(member.root, false);
            member.id.reset();
        }
    }
    for (auto& group : std::span{raidGroups_}.subspan(
             std::min(static_cast<std::size_t>(count), raidGroups_.size())))
        if (std::exchange(group.active, false))
            show(group.line, false);
    const float height = static_cast<float>(count) * (kRaidMemberHeight + kRaidGap);
    if (raidPlates_->Placement.X.Size != width || raidPlates_->Placement.Y.Size != height) {
        raidPlates_->Placement.X.Size = width;
        raidPlates_->Placement.Y.Size = height;
        binding.registry().touch();
    }
}

void ClientHud::setupQuestLog(Widget& form) {
    questForm_ = &form;
    auto* const window = this->window(Window::QuestLog);
    questList_ = at(window, {"QuestListPanel", "Container"});
    questEmpty_ = at(window, {"QuestListPanel", "NoQuests"});
    textValue(at(window, {"WindowHeader", "HeaderText"}), stockText("QuestLog", "Header", "Quest log"),
              QStringLiteral("window_header"));
    questDetails_ = at(window, {"QuestInfoPanel"});
    show(at(questDetails_, {"Goal"}), false);
    questGoal_ = questDetails_ != nullptr ? label(*questDetails_, "SelectedQuestGoal") : nullptr;
    questName_ = questDetails_ != nullptr ? label(*questDetails_, "SelectedQuestName") : nullptr;
    questRows_.clear();
    questPage_ = 0;
    selectedQuestRow_ = 0;
    constexpr std::array tabs{"All", "InProgress", "Completed", "Secrets", "Goal"};
    for (const auto& [i, name] : std::views::enumerate(tabs)) {
        auto* const tab = at(window, {"BookmarksPanel", name});
        questTabs_.at(static_cast<std::size_t>(i)) = tab;
        action(tab, Control::QuestPage, static_cast<int>(i));
    }
    selectTabs(questTabs_, questPage_);
    action(at(window, {"FindQuest"}), Control::QuestFind);
    auto* const bottom = at(window, {"BottomPanel"});
    questSetCurrent_ = at(bottom, {"CurrentQuestSet"});
    questUnsetCurrent_ = at(bottom, {"CurrentQuestUnset"});
    questShowMap_ = at(bottom, {"ShowOnMap"});
    action(questSetCurrent_, Control::QuestCurrent, 0);
    action(questUnsetCurrent_, Control::QuestCurrent, 1);
    action(questShowMap_, Control::QuestMap);
    for (const auto* name : {"SkipQuest", "Automove", "Share", "Abandon"})
        show(at(bottom, {name}), false);
    if (questName_ != nullptr) {
        questName_->Priority = kQuestDetailsPriority;
        spanWidth(*questName_, 16.0F, 12.0F);
        questName_->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 12.0F, .Size = 24.0F};
    }
    if (auto* goal = questGoal_) {
        goal->Priority = kQuestDetailsPriority;
        spanWidth(*goal, 16.0F, 12.0F);
        goal->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = 44.0F, .HighPos = 12.0F};
        goal->TextStyle.multiline = true;
        goal->TextStyle.wrapText = true;
        goal->TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_TOP;
    }
}

void ClientHud::updateQuestLog() {
    auto* source = at(questForm_, {"Entry"});
    if (!live(questList_) || !live(source))
        return;
    const auto& world = *run_->world();
    const auto& book = world.quests();
    struct Entry {
        QString name;
        QString detail;
        QString level;
        std::optional<std::size_t> quest;
    };
    std::vector<Entry> entries;
    if (questPage_ == 3) {
        for (const auto& secret : book.secrets()) {
            const auto key = book.named(secret.quest);
            const auto* quest = key ? book.at(*key) : nullptr;
            QStringList description;
            for (const auto& component : secret.components)
                if (component.opened)
                    description.append(component.text);
            entries.push_back({.name = quest ? quest->name : secret.quest,
                               .detail = description.join(u'\n'), .level = QString::number(secret.level),
                               .quest = std::nullopt});
        }
    } else if (questPage_ == 4) {
        for (const auto& goal : world.settings().allodsGoals)
            entries.push_back({.name = goal.title, .detail = goal.description, .level = {},
                               .quest = std::nullopt});
    } else {
        for (std::size_t i = 0; i < book.count(); ++i) {
            const auto* quest = book.at(i);
            if (quest == nullptr || quest->offered)
                continue;
            const bool completed = quest->completed || quest->state == QuestState::Completed;
            if ((questPage_ == 1 && (completed || quest->state == QuestState::Failed)) ||
                (questPage_ == 2 && !completed))
                continue;
            entries.push_back({.name = quest->name, .detail = quest->goal,
                               .level = QString::number(quest->level), .quest = i});
        }
    }
    for (const auto& [index, entry] : std::views::enumerate(entries)) {
        const auto rowIndex = static_cast<std::size_t>(index);
        if (rowIndex == questRows_.size())
            questRows_.push_back(nullptr);
        auto*& row = questRows_.at(rowIndex);
        if (!live(row)) {
            row = copy(*questList_, *source, std::format("Quest{:02}", rowIndex + 1));
            if (row == nullptr)
                break;
            addElement(*questList_, *row);
        }
        show(row, true);
        action(row, Control::QuestSelect, static_cast<int>(index));
        text(at(row, {"Name"}), entry.name);
        text(at(row, {"Level"}), entry.level);
        show(at(row, {"Shield"}), false);
        show(at(row, {"Current"}), entry.quest && book.current() == entry.quest);
    }
    for (std::size_t i = entries.size(); i < questRows_.size(); ++i)
        show(questRows_.at(i), false);
    show(questEmpty_, entries.empty());
    if (selectedQuest_) {
        const auto selected = std::ranges::find(entries, selectedQuest_, &Entry::quest);
        if (selected != entries.end())
            selectedQuestRow_ = static_cast<std::size_t>(selected - entries.begin());
    }
    if (selectedQuestRow_ >= entries.size())
        selectedQuestRow_ = 0;
    const auto* entry = entries.empty() ? nullptr : &entries.at(selectedQuestRow_);
    selectedQuest_ = entry ? entry->quest : std::nullopt;
    const auto* selected = selectedQuest_ ? book.at(*selectedQuest_) : nullptr;
    const bool active = selected != nullptr && !selected->completed && selected->state != QuestState::Completed &&
                        selected->state != QuestState::Failed;
    show(questSetCurrent_, active && book.current() != selectedQuest_);
    show(questUnsetCurrent_, active && book.current() == selectedQuest_);
    show(questShowMap_, active && mapForQuest(*selected).has_value());
    show(questDetails_, entry != nullptr);
    if (entry == nullptr)
        return;
    const auto parchment = [this](Widget* widget, const QString& value, int size) {
        QString content = value.toHtmlEscaped();
        content.replace(u'\n', QStringLiteral("<br/>"));
        markup(widget, QStringLiteral("<body color=\"0xff241204\" fontsize=\"%1\">%2</body>")
                           .arg(size).arg(content));
    };
    parchment(questName_, entry->name, 20);
    QStringList details{entry->detail};
    const auto objectives = selected == nullptr ? std::span<const FixtureQuestObjective>{}
                                                : std::span{selected->objectives};
    for (const auto& objective : objectives) {
        if (objective.internal)
            continue;
        QString line = objective.name;
        if (objective.showCounterValue)
            line += QStringLiteral("  %1/%2").arg(objective.progress).arg(objective.required);
        details.push_back(std::move(line));
    }
    parchment(questGoal_, details.join(u'\n'), 16);
    show(questGoal_, true);
}

} // namespace aoui::emu
