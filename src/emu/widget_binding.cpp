#include "emu/widget_binding.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <initializer_list>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <QString>
#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/api_stubs.h"
#include "emu/dnd.h"
#include "emu/effects.h"
#include "emu/graph_snapshot.h"
#include "emu/host_common.h"
#include "emu/indexing.h"
#include "emu/layer_colors.h"
#include "emu/layer_textures.h"
#include "emu/legacy_class.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/peer_widgets.h"
#include "emu/prepared_sandbox.h"
#include "emu/sandbox_layout.h"
#include "emu/stock_interface.h"
#include "emu/text_container.h"
#include "emu/text_formats.h"
#include "emu/text_values.h"
#include "emu/valued_text.h"
#include "emu/widget_binding_parts.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/wstring.h"
#include "io/client_interface.h"
#include "model/blend_effect.h"
#include "model/registry.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/turn.h"

namespace aoui::emu {

// The effects, text and container sections of this file live in
// widget_binding_{effects,text,container}.cpp (see widget_binding_parts.h);
// the method tables below name them unqualified through this directive.
using namespace widgetbinding_detail;

namespace {

// Registry keys. The cache holds one userdata per widget so `==` between two
// lookups of the same widget holds; its values are weak, so an object nothing
// references any more may be collected and simply rebuilt on demand.
constexpr const char* kBindingKey = "aoui.widget.binding";
constexpr const char* kCacheKey = "aoui.widget.cache";
constexpr const char* kMetaKey = "aoui.widget.meta";
constexpr const char* kDescMetaKey = "aoui.widget.desc";
constexpr const char* kMarkerField = "__aoui_widget";

} // namespace

// The shared helpers every split TU leans on, declared in
// widget_binding_parts.h beside the Handle they hand out.
namespace widgetbinding_detail {

[[nodiscard]] WidgetBinding& bindingOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kBindingKey);
    auto* const binding = static_cast<WidgetBinding*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return *binding;
}

[[nodiscard]] Handle* handleAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_getmetatable(L, index) == 0)
        return nullptr;
    lua_getfield(L, -1, kMarkerField);
    // Peer userdata are also widgets to common.IsWidget, but carry an
    // index, not a local record. Only local metatables use boolean true.
    const bool ours = lua_isboolean(L, -1) && lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return ours ? static_cast<Handle*>(lua_touserdata(L, index)) : nullptr;
}

[[nodiscard]] model::Widget& checkWidget(lua_State* L, int index) {
    const Handle* const handle = handleAt(L, index);
    if (handle == nullptr) {
        luaL_argerror(L, index, "widget expected");
        std::unreachable();
    }
    if (handle->record == nullptr || !handle->record->alive || handle->record->widget == nullptr) {
        luaL_error(L, "widget is destroyed");
        std::unreachable();
    }
    return *handle->record->widget;
}

[[nodiscard]] std::string_view visibleName(const WidgetRegistry& registry,
                                           const model::Widget& widget) {
    const std::string_view runtime = registry.runtimeNameOf(widget);
    return runtime.empty() ? std::string_view{widget.Name} : runtime;
}

} // namespace widgetbinding_detail

namespace {

[[nodiscard]] bool wantsRecursive(lua_State* L, int index) {
    return lua_isnoneornil(L, index) ? false : lua_toboolean(L, index) != 0;
}

[[nodiscard]] model::Widget* findChild(const WidgetRegistry& registry, const model::Widget& parent,
                                       std::string_view name, bool recursive) {
    for (model::Widget* child : WidgetRegistry::childrenOf(parent)) {
        if (visibleName(registry, *child) == name)
            return child;
        if (recursive)
            if (model::Widget* const deep = findChild(registry, *child, name, true);
                deep != nullptr)
                return deep;
    }
    return nullptr;
}

// Keep the first failed lookup when several sibling controls are checked
// together. For a type mismatch the last lookup identifies the control.
struct RequiredChild {
    const WidgetRegistry* registry{};
    QString* missing{};
    bool failed = false;

    [[nodiscard]] const model::Widget* operator()(const model::Widget& parent,
                                                  std::string_view name, bool recursive) {
        const auto* found = findChild(*registry, parent, name, recursive);
        if (!failed) {
            *missing = QString::fromUtf8(name);
            failed = found == nullptr;
        }
        return found;
    }
};

[[nodiscard]] bool hasMainPanelControls(const WidgetRegistry& registry, std::string_view addon,
                                        const model::Widget& form, QString& missing) {
    RequiredChild required{.registry = &registry, .missing = &missing};
    const auto direct = [&](std::string_view name) { return required(form, name, false); };
    const auto* main = direct("MainPanel");
    if (addon == "QuestTracker")
        return main != nullptr && direct("QuestPanel") != nullptr &&
               direct("CounterPanel") != nullptr &&
               required(*main, "PanelContainer", false) != nullptr;
    if (addon == "Castbar")
        return main != nullptr && required(*main, "CastProgress", false) != nullptr &&
               required(*main, "CastName", false) != nullptr;
    if (addon == "Map")
        return main != nullptr && required(*main, "MapEnginePanel", true) != nullptr;
    if (addon == "EscMenu")
        return main != nullptr && required(*main, "ButtonResume", true) != nullptr;
    if (addon == "Options")
        return main != nullptr && direct("HotkeyPanel") != nullptr &&
               required(*main, "OptionsContainer", false) != nullptr;
    if (addon == "QuestLog")
        return main != nullptr && direct("Entry") != nullptr &&
               required(*main, "QuestListPanel", false) != nullptr;
    if (addon == "ContextStable")
        return main != nullptr && required(*main, "StableTab", false) != nullptr &&
               required(*main, "ExoTab", false) != nullptr &&
               required(*main, "TabsPanel", false) != nullptr &&
               required(*main, "MountSlot14", true) != nullptr &&
               required(*main, "SkinSlot09", true) != nullptr;
    if (addon == "ContextGuild") {
        const auto* dialog = direct("MemberDescriptionPanel");
        if (!main || !dialog || !direct("MemberPlate") ||
            !required(*main, "GuildInfoNoGuild", false) || !required(*main, "Tabs", false))
            return false;
        const auto* members = required(*main, "GuildMembers", false);
        const auto* overview = required(*main, "GuildInfo", false);
        if (!members || !overview ||
            !dynamic_cast<const model::WidgetScrollableContainer*>(
                required(*members, "Container", false)))
            return false;
        for (const auto* name : {"Overview", "MOTD"}) {
            const auto* box = required(*overview, name, true);
            if (!box || !dynamic_cast<const model::WidgetEditBox*>(required(*box, "Edit", true)))
                return false;
        }
        return dynamic_cast<const model::WidgetEditBox*>(required(*dialog, "Editbox", true)) !=
               nullptr;
    }
    if (addon == "ContextSocial") {
        const auto* dialog = direct("AddRemovePanel");
        return main != nullptr && dialog != nullptr &&
               required(*main, "FriendPlate01", true) != nullptr &&
               required(*main, "IgnorPlate01", true) != nullptr &&
               dynamic_cast<const model::WidgetEditLine*>(required(*dialog, "Editline", true)) !=
                   nullptr;
    }
    if (addon == "ContextCharacter2")
        return main != nullptr && required(*main, "FrameEquipment", false) != nullptr;
    return true;
}

[[nodiscard]] bool
hasTradeControls(std::string_view addon,
                 std::function_ref<bool(std::initializer_list<std::string_view>)> path) {
    if (addon == "ContextPlayerTrade") {
        constexpr int kCells = WorldFixture::kExchangeSlots;
        for (auto side : {"UserFrame", "CustomerFrame"}) {
            for (int i = 1; i <= kCells; ++i) {
                const auto cell = std::format("Plate{:02}", i);
                if (!path({"ParentForm", side, cell, "ItemIcon", "Frame", "Icon"}) ||
                    !path({"ParentForm", side, cell, "ItemName"}))
                    return false;
            }
            for (auto field :
                 {"GoldEditLine", "SilverEditLine", "CopperEditLine", "UserInfo", "ButtonAgree"})
                if (!path({"ParentForm", side, field}))
                    return false;
        }
        return path({"ParentForm", "GoldenCorner", "CornerCross"}) &&
               path({"ParentForm", "TradeConfirmation", "ButtonFinalAgree"});
    }
    if (addon == "ContextDragNDrop")
        return path({"Split", "Spinner", "Edit"}) && path({"Split", "Spinner", "BtnLeft"}) &&
               path({"Split", "Spinner", "BtnRight"}) && path({"Split", "BtnAssept"}) &&
               path({"Split", "BtnCancel"}) && path({"Split", "Icon", "Count"});
    if (addon == "ContextSplitstack")
        return path({"BuyItemsStack", "Edit", "EditLineBack", "EditLine"}) &&
               path({"BuyItemsStack", "Edit", "Increment"}) &&
               path({"BuyItemsStack", "Edit", "Decrement"}) && path({"BuyItemsStack", "Accept"}) &&
               path({"BuyItemsStack", "Cancel"}) &&
               path({"BuyItemsStack", "Price", "CurrencyPanel01", "Value"});
    if (addon == "ContextVendorTrade") {
        constexpr int kVendorCells = 12;
        for (int cell = 1; cell <= kVendorCells; ++cell)
            if (!path({"ParentForm", "BackFrame", std::format("Plate{:02}", cell), "ItemIcon",
                       "Frame", "Icon"}))
                return false;
        return path({"ParentForm", "TabPanel", "TabTrade"}) &&
               path({"ParentForm", "TabPanel", "TabBuyback"}) &&
               path({"ParentForm", "TabPanel", "TabPlayerTrade"});
    }
    return false;
}

[[nodiscard]] bool
hasLootControls(std::string_view addon,
                std::function_ref<bool(std::initializer_list<std::string_view>)> path) {
    if (addon == "ContextLootBag") {
        constexpr int kCells = 4;
        for (int i = 1; i <= kCells; ++i) {
            const auto cell = std::format("Plate{:02}", i);
            if (!path({"LootBag", "Page", cell, "Slot", "Frame", "Icon"}) ||
                !path({"LootBag", "Page", cell, "Slot", "Frame", "Count"}) ||
                !path({"LootBag", "Page", cell, "Slot", "Button"}) ||
                !path({"LootBag", "Page", cell, "Name"}))
                return false;
        }
        return path({"LootBag", "Close"}) && path({"LootBag", "Label"}) &&
               path({"LootBag", "Selector", "Previous"}) && path({"LootBag", "Selector", "Next"});
    }
    if (addon == "RollGreedNeed" || addon == "LootMaster") {
        constexpr int kPanels = 3;
        for (int i = 1; i <= kPanels; ++i) {
            const auto suffix = std::format("{:02}", i);
            if (addon == "RollGreedNeed") {
                const auto panel = "RGNPanel" + suffix;
                for (auto prefix :
                     {"ItemName", "Timebar", "ButtonNeed", "ButtonGreed", "ButtonPass"})
                    if (!path({"MainPanel", panel, prefix + suffix}))
                        return false;
                if (!path({"MainPanel", panel, "ItemSlot" + suffix, "Frame", "Icon"}))
                    return false;
            } else {
                const auto panel = "MLPanel" + suffix;
                if (!path({"MainPanel", panel, "ItemSlot", "Frame", "Icon"}) ||
                    !path({"MainPanel", panel, "ItemName"}) ||
                    !path({"MainPanel", panel, "DropdownWinner", "Button"}) ||
                    !path({"MainPanel", panel, "DropdownWinner", "TextLine"}) ||
                    !path({"MainPanel", panel, "ButtonAward"}) ||
                    !path({"MainPanel", panel, "ButtonNgp"}))
                    return false;
            }
        }
        return true;
    }
    return false;
}

using ClientWidgetPath =
    std::function_ref<const model::Widget*(std::initializer_list<std::string_view>)>;

[[nodiscard]] bool hasLfgControls(ClientWidgetPath path) {
    for (const auto side : {"PvE", "PvP"})
        if (!path({"LFG", "List", side, "Container"}) ||
            !path({"LFG", "List", side, "GoldenCorner", "CornerCross"}))
            return false;
    for (const auto kind : {"Destination", "Instance"})
        if (!path({"LFG", "Current", kind, "Controls", "Leave"}) ||
            !path({"LFG", "Current", kind, "Content"}))
            return false;
    return path({"BlockHeader", "Text"}) != nullptr &&
           dynamic_cast<const model::WidgetScrollableContainer*>(path({"LFG", "List", "Tabs"})) !=
               nullptr &&
           path({"LFG", "Current", "Destination", "Controls", "Join"}) != nullptr &&
           path({"LFG", "Current", "Destination", "Controls", "GoTo"}) != nullptr &&
           path({"ActivityPlate", "Button"}) != nullptr &&
           path({"InstancePlate", "Button"}) != nullptr &&
           path({"InstancePlateArena", "Button"}) != nullptr;
}

[[nodiscard]] bool hasScoreBoardControls(ClientWidgetPath path) {
    for (const auto* column : {"Name", "Kills", "Deaths", "Damage", "Heal"})
        if (!path({"Item", column, "Label"}))
            return false;
    for (const auto* column : {"name", "kills", "deaths", "totalDamageDone", "totalHealDone"})
        if (!path({"ScoreBoard", "Scores", "Container", "Columns", column, "SortButton"}))
            return false;
    return path({"ScoreBoard", "GoldenCorner", "CornerCross"}) != nullptr &&
           path({"ScoreBoard", "Leave"}) != nullptr &&
           path({"ScoreBoard", "Scores", "Time"}) != nullptr &&
           path({"ScoreBoard", "Scores", "Header", "Winner"}) != nullptr;
}

[[nodiscard]] bool hasBattleGroundsControls(ClientWidgetPath path) {
    for (const auto* side : {"Blue", "Red"})
        for (const auto* part : {"Label", "Gauge"})
            if (!path({"MainPanel", "Scores", side, "Progress", part}))
                return false;
    for (const auto* part : {"AttackBlue", "AttackRed", "Timer"})
        if (!path({"CheckpointBG", "Frame", "Field", part}))
            return false;
    for (const auto* side : {"LeftBack", "RightBack"})
        if (!path({"AltCheckpoint", "Field", side, "Progress"}))
            return false;
    return path({"MainPanel", "DND"}) != nullptr &&
           path({"MainPanel", "BattlegroundPoints"}) != nullptr;
}

[[nodiscard]] bool hasCalendarControls(ClientWidgetPath path) {
    for (const auto view : {"Day", "Month"}) {
        if (!path({"EventCalendar", "Area", "Tabs", view}) ||
            !path({"EventCalendar", "Area", view, "Omni", "Client"}))
            return false;
        for (const auto control : {"Home", "Prev", "Next"})
            if (!path({"EventCalendar", "Area", view, control}))
                return false;
    }
    return path({"EventBasic", "Interval"}) != nullptr &&
           dynamic_cast<const model::WidgetEditLine*>(
               path({"EventCalendar", "Search", "Name", "EditLine"})) != nullptr &&
           path({"EventCalendar", "Search", "Zone", "Button"}) != nullptr &&
           path({"EventCalendar", "Options", "Minimap", "Month"}) != nullptr &&
           path({"EventDetailed", "Area", "View", "Client", "Schedule"}) != nullptr &&
           path({"EventDetailed", "GoldenCorner", "CornerCross"}) != nullptr;
}

[[nodiscard]] bool hasDamageControls(ClientWidgetPath path) {
    for (const std::string_view panel : {"AvatarPanel", "AvatarPetPanel", "TargetPanel"})
        for (int i = 0; i < 5; ++i) {
            const auto row =
                std::format("{}DmgPanel{:02}", panel == "TargetPanel" ? "Enemy" : "", i);
            if (!path({panel, row, "SlidePanel", "Text"}) ||
                !path({panel, row, "SlidePanel", "Glow"}))
                return false;
        }
    return true;
}

[[nodiscard]] bool hasContextActions(ClientWidgetPath path) {
    constexpr int kActions = 8;
    for (int i = 1; i <= kActions; ++i) {
        const auto action = std::format("Action{:02}", i);
        if (!path({"Actions", action, "Frame", "Icon"}) ||
            !path({"Actions", action, "Frame", "Cooldown", "Gauge"}) ||
            !path({"Actions", action, "Frame", "Countdown"}) ||
            !path({"Actions", action, "Button"}) || !path({"Actions", action, "Shortcut"}))
            return false;
    }
    return true;
}

[[nodiscard]] bool clientFormHasControls(io::ClientInterface& source,
                                         const WidgetRegistry& registry, std::string_view addon,
                                         const model::Widget& form, QString& missing) {
    RequiredChild required{.registry = &registry, .missing = &missing};
    const auto direct = [&](std::string_view name) { return required(form, name, false); };
    const auto related = [&](std::string_view name) {
        const auto* found = source.relatedWidget(addon, name);
        if (found == nullptr)
            missing = QString::fromUtf8(name);
        return found;
    };
    if (addon == "ProcsVisualization")
        return direct("PanelWARRIOR") != nullptr && direct("PanelWARLOCK") != nullptr;
    if (std::ranges::contains(io::ClientInterface::classAddons(), addon))
        return !form.Children.empty();
    if (addon == "ContextBag")
        return direct("Bag") != nullptr;
    if (addon == "ContextDepositeBox") {
        const auto* panel = direct("MainPanel");
        return panel != nullptr &&
               dynamic_cast<const model::WidgetScrollableContainer*>(
                   required(*panel, "Container", false)) != nullptr &&
               related("DepositeBoxPlate") != nullptr && related("DepositeBoxSlot") != nullptr;
    }
    if (addon == "ContextActionbar")
        return direct("ActionBar") != nullptr;
    if (addon == "ActionbarControls")
        return direct("Locked") != nullptr;
    if (addon == "Minimap") {
        const auto* circle = direct("Circle");
        const auto* square = direct("Square");
        return circle != nullptr && square != nullptr &&
               required(*circle, "Canvas", true) != nullptr &&
               required(*square, "Canvas", true) != nullptr;
    }
    if (addon == "Buffs")
        return direct("Buff") != nullptr && direct("ImportantBuff") != nullptr &&
               direct("Avatar") != nullptr && direct("Party") != nullptr;
    if (addon == "Plates")
        return direct("Avatar") != nullptr && direct("Target") != nullptr;
    if (addon == "BossPlate") {
        const auto* panel = direct("BossPanel");
        const auto* item = direct("BossItem");
        return panel != nullptr && item != nullptr &&
               required(*panel, "BossContainer", false) != nullptr &&
               required(*panel, "DND", false) != nullptr &&
               required(*item, "Name", false) != nullptr &&
               required(*item, "Health", false) != nullptr &&
               required(*item, "Gauge", true) != nullptr;
    }
    if (addon == "Raid") {
        const auto* raid = direct("Raid");
        const auto* line = direct("Line");
        return raid != nullptr && line != nullptr && required(*raid, "Plates", false) != nullptr &&
               required(*line, "Plate01", false) != nullptr;
    }
    if (addon == "ChatInput") {
        const auto* panel = direct("ChatInput");
        return panel != nullptr && dynamic_cast<const model::WidgetEditLine*>(
                                       required(*panel, "Input", true)) != nullptr;
    }
    const auto widgetAt = [&](std::initializer_list<std::string_view> names) {
        const auto* node = &form;
        for (const auto name : names) {
            node = required(*node, name, false);
            if (!node)
                break;
        }
        return node;
    };
    if (addon == "LFG")
        return hasLfgControls(widgetAt) && related("RolePlate") != nullptr &&
               related("BottomTab") != nullptr;
    if (addon == "BattleGrounds")
        return hasBattleGroundsControls(widgetAt);
    if (addon == "MatchMakingScoreBoard")
        return hasScoreBoardControls(widgetAt);
    if (addon == "EventCalendar")
        return hasCalendarControls(widgetAt);
    const auto path = [&](std::initializer_list<std::string_view> names) {
        return widgetAt(names) != nullptr;
    };
    if (addon == "Death")
        return path({"Death", "Button"}) && path({"Death", "Header", "HeaderLabel"}) &&
               path({"Death", "Text"}) && path({"Death", "ProgressBar", "Progress"}) &&
               path({"Death", "ProgressBar", "ProgressBarLabel"});
    if (addon == "ContextDamageVisualization")
        return hasDamageControls(widgetAt);
    if (addon == "ScrollingCombatText")
        return path({"Item", "Text"});
    if (addon == "CraftV22")
        return path({"Craft", "Action", "Recipes", "RecipeList", "RecipeContainer"}) &&
               path({"Craft", "Action", "GameWindow", "GamePanel", "Toolbar", "RerollButton"}) &&
               path({"RecipePanel", "RecipeMain", "Button"}) && path({"GameDice", "Button"});
    if (addon == "AlchemyV2")
        return path({"MainFrame", "Alchemy", "RecipeList", "View", "Container"}) &&
               path({"MainFrame", "Alchemy", "Game", "View", "Rolls", "Bar01", "RollTube",
                     "ActionUp"}) &&
               path({"MainFrame", "Alchemy", "Game", "Controls", "BurnButton"}) &&
               path({"Recipe", "Button"}) && direct("TubeRow") != nullptr;
    if (addon == "ChatLog")
        return direct("Area") != nullptr && related("ChatLogPanel") != nullptr &&
               path({"Dock", "Emotes", "Emotes"}) && path({"Dock", "Emotes", "Moods"});
    if (addon == "ContextPlayerTrade" || addon == "ContextDragNDrop" ||
        addon == "ContextSplitstack" || addon == "ContextVendorTrade")
        return hasTradeControls(addon, path);
    if (addon == "ContextLootBag" || addon == "RollGreedNeed" || addon == "LootMaster")
        return hasLootControls(addon, path);
    if (addon == "ContextActions")
        return hasContextActions(widgetAt);
    if (addon == "ContextEmotions")
        return direct("PanelEmote") != nullptr && direct("PanelMood") != nullptr &&
               path({"ElementMood", "Button"}) && path({"ElementEmote", "Button"});
    if (addon == "ContextTalents")
        return path({"Parent", "BaseWindow", "BasePanel11", "CurrentTalent"}) &&
               path({"Parent", "TalentWindow", "FieldButton11"}) &&
               path({"Parent", "ChooseField01"}) && path({"Parent", "Tabs", "Tab01"}) &&
               path({"Parent", "CommitButtonHolder", "CommitButton"});
    if (addon == "NpcTalk")
        return direct("TalkEntry") != nullptr && path({"TalkPanel", "TalkListPanel"}) &&
               path({"TalkPanel", "CueText"}) && path({"TalkPanel", "ButtonsPanel", "Close"});
    if (addon == "MailBox")
        return direct("InBoxContainerItem") != nullptr && path({"MailBox", "InBox", "Container"}) &&
               path({"MailBox", "CurrentMessage", "Controls"}) &&
               direct("CurrentMessageAttachmentItem") != nullptr &&
               direct("CurrentMessageBodyText") != nullptr;
    if (addon == "ContextAuction") {
        constexpr int kAuctionRows = 8;
        for (int line = 1; line <= kAuctionRows; ++line)
            if (!path({"Main", "List", std::format("SlotFrame{:02}", line), "Line", "Button"}))
                return false;
        return path({"Main", "Search", "Name", "EditLine"}) &&
               path({"Main", "Selection", "Slot"}) && path({"Main", "TabAll"}) &&
               path({"Main", "TabBids"}) && path({"Main", "TabOwner"});
    }
    return hasMainPanelControls(registry, addon, form, missing);
}

// findChild, then THROUGH any wrapper: a slot answers for its one element, an
// area for every element of its container (widget_binding.h, wrappedElements).
// PetsSearch2 climbs from a row to a wrapper and asks IT for a child by name;
// in the client that lookup succeeds, so it must here.
[[nodiscard]] model::Widget* findChildAround(WidgetBinding& binding,
                                             const model::Widget& widget, std::string_view name,
                                             bool recursive) {
    if (binding.isStateForm(widget)) {
        const auto forms = binding.stateForms();
        for (auto* form : forms)
            if (visibleName(binding.registry(), *form) == name)
                return form;
        if (recursive) {
            for (auto* form : forms) {
                binding.materialiseStockChildren(*form, Recursion::Deep);
                if (auto* child = findChild(binding.registry(), *form, name, true))
                    return child;
            }
        }
        return nullptr;
    }
    if (model::Widget* const direct = findChild(binding.registry(), widget, name, recursive);
        direct != nullptr)
        return direct;
    for (model::Widget* const element : binding.wrappedElements(widget)) {
        if (element->Name == name)
            return element;
        if (model::Widget* const inside =
                findChild(binding.registry(), *element, name, recursive);
            inside != nullptr)
            return inside;
    }
    return nullptr;
}

// ---- placement <-> the flat table Lua uses --------------------------------
// The client's placement table is flat (posX/posY/sizeX/...), while the model
// keeps a per-axis sub-object; the enums are ours, since the corpus does not
// carry the engine's numeric values -- scripts compare against the named
// constants, which we publish from the same enums.

void pushAxis(lua_State* L, const model::WidgetPlacement& axis, char suffix) {
    const auto field = [&](const char* stem, auto&& value) {
        const std::string key = std::string(stem) + suffix;
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key.c_str());
    };
    // Every field is always present, defaults included. An unset XDB value is
    // "the default", not "absent", and scripts do arithmetic straight on what
    // they read back -- the reaction sample adds 25 to basePlacement.posX on a
    // panel whose XDB never mentions posX.
    field("align", std::to_underlying(axis.Align.value_or(model::WidgetAlign::WIDGET_ALIGN_LOW)));
    field("sizing",
          std::to_underlying(axis.Sizing.value_or(model::WidgetSizing::WIDGET_SIZING_DEFAULT)));
    field("pos", axis.Pos.value_or(0.0F));
    field("highPos", axis.HighPos.value_or(0.0F));
    field("size", axis.Size.value_or(0.0F));
    if (axis.MinSize)
        field("minSize", *axis.MinSize);
    if (axis.MaxSize)
        field("maxSize", *axis.MaxSize);
}

void readAxis(lua_State* L, int table, model::WidgetPlacement& axis, char suffix) {
    const auto number = [&](const char* stem) -> std::optional<lua_Number> {
        const std::string key = std::string(stem) + suffix;
        lua_getfield(L, table, key.c_str());
        std::optional<lua_Number> out;
        if (lua_isnumber(L, -1) != 0)
            out = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return out;
    };
    // A partial table is legal and means "leave the rest alone"
    // (SetPlacementPlain{ posY = 93 } is the documented idiom).
    // A number that names no alignment leaves the axis as it was, the same
    // way an absent field does.
    if (const auto value = number("align"))
        if (const auto align = enumAt(*value, model::WidgetAlign::WIDGET_ALIGN_LOW_ABS);
            align.has_value())
            axis.Align = align;
    if (const auto value = number("pos"))
        axis.Pos = base::saturateToFloat(*value);
    if (const auto value = number("highPos"))
        axis.HighPos = base::saturateToFloat(*value);
    if (const auto value = number("size"))
        axis.Size = base::saturateToFloat(*value);
    if (const auto value = number("minSize"); value && std::isfinite(*value))
        axis.MinSize = base::saturateToFloat(*value);
    if (const auto value = number("maxSize"); value && std::isfinite(*value))
        axis.MaxSize = base::saturateToFloat(*value);
}

// ---- methods --------------------------------------------------------------

int wGetName(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const std::string_view name = visibleName(bindingOf(L).registry(), widget);
    lua_pushlstring(L, name.data(), name.size());
    return 1;
}

int wSetName(lua_State* L) {
    auto& widget = checkWidget(L, 1);
    if (bindingOf(L).registry().isInternal(widget))
        return luaL_error(L, "SetName: cannot rename an internal widget");
    widget.Name = luaL_checkstring(L, 2);
    return 0;
}

int wGetParent(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    WidgetBinding& binding = bindingOf(L);
    // A form has no Lua parent, even when indexed below stateMainForm for lookup.
    if (dynamic_cast<const model::WidgetForm*>(&widget) != nullptr)
        return 0;
    // A pushed element climbs the CLIENT'S chain -- slot, area, container --
    // not straight to the container (widget_binding.h, elementParentChain).
    if (model::Widget* const slot = binding.elementParentChain(widget); slot != nullptr) {
        pushWidget(L, *slot);
        return 1;
    }
    const WidgetRegistry::Record* const record = binding.registry().find(widget);
    if (record == nullptr || record->parent == nullptr)
        return 0;
    pushWidget(L, *record->parent);
    return 1;
}

// Whether a child the addon asked for under a stock widget should be minted,
// and what to say about it. Split out because GetChildChecked and the recursive
// walk both need the verdict, and because the three answers are the whole point
// of the map: the client HAS this child, the client has no such child, or we
// captured no tree for this form and cannot say.
enum class StockVerdict : std::uint8_t { Mapped, Unmapped, NotInTheClient };

[[nodiscard]] StockVerdict stockVerdictFor(const WidgetBinding& binding,
                                           const model::Widget& parent, std::string_view name) {
    if (binding.stockPolicy() == stock::Policy::Off)
        return StockVerdict::Unmapped;
    const QString path = binding.stockPathOf(parent);
    if (path.isEmpty()) // a stand-in built under a form nobody walked
        return StockVerdict::Unmapped;
    const StockInterface& map = StockInterface::builtin();
    // Knowing the path is not the same as knowing the addon: seven of the
    // client's forms are named in the prelude and were never walked (Main is
    // one, and its form certainly does hold widgets). Saying "the client has no
    // such child" about a form nobody looked inside would be our gap wearing
    // the client's name.
    if (!map.knowsPath(path))
        return StockVerdict::Unmapped;
    return map.hasChild(path,
                        QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())))
               ? StockVerdict::Mapped
               : StockVerdict::NotInTheClient;
}

// What to say about a child the run had to mint. Three sentences for three
// different facts, because "stand-in" used to cover all of them and a reader
// could not tell a gap in the emulator from a gap in our map of the client from
// a name the client does not have at all.
[[nodiscard]] QString stockChildText(stock::Policy policy, StockVerdict verdict) {
    if (policy == stock::Policy::Off)
        return QStringLiteral("the client's stock interface is not modelled: '%1' in '%2' is a "
                              "stand-in");
    if (verdict == StockVerdict::NotInTheClient)
        return QStringLiteral("the client's own interface has no '%1' in '%2': the run mints one, "
                              "the game would not");
    return QStringLiteral("no map of the client's '%2' was captured, so '%1' in it is a stand-in");
}

// A text container has two addressable panels even without a border resource.
// Create them only on a child query. The snapshot owns both, and the registry
// marks them as engine internals so a script cannot detach or destroy them.
void ensureTextPanels(const WidgetBinding& binding, model::Widget& parent) {
    const auto* const container = dynamic_cast<const model::WidgetTextContainer*>(&parent);
    auto* const snapshot = binding.snapshot();
    if (!container || !snapshot)
        return;
    auto& registry = binding.registry();
    auto* border = findChild(registry, parent, "__Border", false);
    if (!border) {
        const auto* resource = render::containerBorder(parent);
        if (resource) {
            for (auto* child : WidgetRegistry::childrenOf(parent))
                if (child == resource) {
                    border = child;
                    border->Name = "__Border";
                    break;
                }
        }
        if (!border) {
            auto panel = std::make_unique<model::WidgetPanel>();
            panel->Name = "__Border";
            panel->TransparentInput = true;
            panel->PickChildrenOnly = true;
            panel->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
            panel->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
            border = dynamic_cast<model::Widget*>(snapshot->adopt(std::move(panel)));
            if (!border || !registry.reparent(*border, parent))
                return;
        }
        registry.linkInternal(*border, parent);
    }
    if (findChild(registry, *border, "__Content", false))
        return;
    auto panel = std::make_unique<TextContainerContent>(*container);
    panel->Name = "__Content";
    panel->TransparentInput = true;
    panel->PickChildrenOnly = true;
    panel->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    panel->Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    auto* const content = dynamic_cast<model::Widget*>(snapshot->adopt(std::move(panel)));
    if (content && registry.reparent(*content, *border))
        registry.linkInternal(*content, *border);
}

void prepareTextLookup(const WidgetBinding& binding, model::Widget& parent, std::string_view name,
                       Recursion depth) {
    if (name != "__Border" && name != "__Content")
        return;
    ensureTextPanels(binding, parent);
    if (depth == Recursion::Deep)
        for (auto* child : WidgetRegistry::childrenOf(parent))
            prepareTextLookup(binding, *child, name, depth);
}

int wGetChildChecked(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const char* const name = luaL_checkstring(L, 2);
    WidgetBinding& binding = bindingOf(L);
    const Recursion deep = wantsRecursive(L, 3) ? Recursion::Deep : Recursion::One;
    prepareTextLookup(binding, widget, name, deep);
    // Inside the client's own interface the children exist before anyone asks:
    // Universe reaches for Main's MainScreenControl3D on its very first line to
    // hang world markers off it, and Healer walks Plates/Party. Building them
    // from the map here rather than on demand is what makes GetChildUnchecked
    // and GetNamedChildren answer the same way as this does.
    binding.materialiseStockChildren(widget, deep);
    model::Widget* child = findChildAround(binding, widget, name, deep == Recursion::Deep);
    // Still nothing, and we are inside the client's interface. Minting one is
    // the same bargain the API wall makes everywhere else -- a working shape
    // beats dying on the first ask -- but it is now a bargain the map can
    // decide, and under --stock strict it declines.
    //
    // Whatever is minted is a REAL child, so GetChildUnchecked finds the same
    // widget from then on: two questions about one interface must not answer
    // differently just because they were asked in a different order.
    if (child == nullptr && binding.isStockInterface(widget)) {
        const StockVerdict verdict = stockVerdictFor(binding, widget, name);
        if (!(verdict == StockVerdict::NotInTheClient
              && binding.stockPolicy() == stock::Policy::Strict)) {
            child = binding.makeStandInChild(widget, name);
            if (child != nullptr && firstSighting(L, QStringLiteral("stock-child:%1/%2")
                                                         .arg(QString::fromStdString(widget.Name),
                                                              QString::fromUtf8(name))))
                logLine(L, LogLine{.level = LogLine::Level::Warning,
                                   .kind = LogLine::Kind::StandIn,
                                   .subject = QString::fromUtf8(name),
                                   .text = stockChildText(binding.stockPolicy(), verdict)
                                               .arg(QString::fromUtf8(name),
                                                    QString::fromStdString(widget.Name))});
        }
    }
    if (child == nullptr)
        return luaL_error(L, "no child named '%s' in '%s'", name, widget.Name.c_str());
    pushWidget(L, *child);
    return 1;
}

int wGetChildUnchecked(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const Recursion deep = wantsRecursive(L, 3) ? Recursion::Deep : Recursion::One;
    const char* const name = luaL_checkstring(L, 2);
    prepareTextLookup(bindingOf(L), widget, name, deep);
    // The asymmetry this closes: GetChildChecked used to MINT a stock child and
    // GetChildUnchecked did not, so an addon feature-detecting a widget the
    // client really has got nil and took the branch for a client without it.
    bindingOf(L).materialiseStockChildren(widget, deep);
    model::Widget* const child =
        findChildAround(bindingOf(L), widget, name, deep == Recursion::Deep);
    if (child == nullptr)
        return 0;
    pushWidget(L, *child);
    return 1;
}

int wGetNamedChildren(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    ensureTextPanels(bindingOf(L), widget);
    // Same reason as above: a stock form used to answer with the children some
    // earlier GetChildChecked happened to mint, which is a list of what the
    // addon already knew rather than of what the client has.
    bindingOf(L).materialiseStockChildren(widget);
    lua_newtable(L);
    int index = 0;
    const auto children = bindingOf(L).isStateForm(widget) ? bindingOf(L).stateForms()
                                                          : WidgetRegistry::childrenOf(widget);
    for (model::Widget* child : children) {
        if (child->Name.empty())
            continue; // unnamed widgets are the engine's own, and stay hidden
        pushWidget(L, *child);
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

int wGetInstanceId(lua_State* L) {
    // Called for the check alone: a destroyed widget must raise here too, and
    // the id itself comes from the registry record rather than the widget.
    static_cast<void>(checkWidget(L, 1));
    lua_pushlightuserdata(L, handleAt(L, 1)->record);
    return 1;
}

int wIsValid(lua_State* L) {
    const Handle* const handle = handleAt(L, 1);
    lua_pushboolean(
        L, (handle != nullptr && handle->record != nullptr && handle->record->alive) ? 1 : 0);
    return 1;
}

int wIsEqual(lua_State* L) {
    const Handle* const self = handleAt(L, 1);
    const Handle* const other = handleAt(L, 2);
    lua_pushboolean(
        L, (self != nullptr && other != nullptr && self->record == other->record) ? 1 : 0);
    return 1;
}

int wShow(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const bool wanted = lua_toboolean(L, 2) != 0;
    const bool was = render::effectiveFlag(widget, &model::Widget::Visible, render::WhenUnset::On);
    // Assigning false rather than clearing the optional: nullopt means "inherit
    // from the prototype", which is not what Show(false) says.
    widget.Visible = wanted;
    const WidgetBinding& binding = bindingOf(L);
    binding.registry().recordFor(widget).hiddenByScript = !wanted;
    binding.registry().touch();
    // The runtime observes real visibility changes for input. It sends
    // EVENT_WIDGET_SHOW_CHANGED only for widgets with a positive counter.
    if (was != wanted)
        binding.noteShown(widget);
    return 0;
}

// SetOnShowNotification( self, notify ) -- "если true, то рассылать уведомления
// EVENT_WIDGET_SHOW_CHANGED об этом виджете (счётчик запросов увеличивается на
// 1); если false, то отказаться (счётчик уменьшается на 1)".
int wSetOnShowNotification(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).setShowNotification(widget, lua_toboolean(L, 2) != 0);
    return 0;
}

int wIsVisible(lua_State* L) {
    lua_pushboolean(L, bindingOf(L).layout().shownHere(checkWidget(L, 1)) ? 1 : 0);
    return 1;
}

int wGetPlacementPlain(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    // Prototype-merged: the engine hands scripts the placement the widget
    // actually has, not the half of it its own XDB happens to spell out.
    auto placement = render::inheritedPlacement(widget);
    const auto& binding = bindingOf(L);
    if (binding.registry().isInternal(widget) &&
        (widget.Name == "__Border" || widget.Name == "__Content")) {
        if (const auto rect = binding.layout().rectOf(widget)) {
            placement.X.Size = rect->w;
            placement.Y.Size = rect->h;
        }
    }
    lua_newtable(L);
    pushAxis(L, placement.X, 'X');
    pushAxis(L, placement.Y, 'Y');
    return 1;
}

[[nodiscard]] const char* changedSizingKey(lua_State* L, const model::Widget& widget) {
    const auto placement = render::inheritedPlacement(widget);
    for (const auto& [key, axis] :
         {std::pair{"sizingX", &placement.X}, {"sizingY", &placement.Y}}) {
        lua_getfield(L, 2, key);
        const bool changed =
            !lua_isnil(L, -1) &&
            (lua_isnumber(L, -1) == 0 ||
             lua_tonumber(L, -1) != std::to_underlying(axis->Sizing.value_or(
                                        model::WidgetSizing::WIDGET_SIZING_DEFAULT)));
        lua_pop(L, 1);
        if (changed)
            return key;
    }
    return nullptr;
}

[[nodiscard]] bool skipReposition(lua_State* L) {
    if (!lua_isnoneornil(L, 3))
        luaL_checktype(L, 3, LUA_TBOOLEAN);
    return lua_toboolean(L, 3) != 0;
}

int wReposition(lua_State* L) {
    const auto& widget = checkWidget(L, 1);
    if (!lua_isnoneornil(L, 2))
        luaL_checktype(L, 2, LUA_TBOOLEAN);
    const auto scope = lua_toboolean(L, 2) != 0 ? RepositionScope::WithContainers
                                               : RepositionScope::Widget;
    bindingOf(L).layout().reposition(widget, scope);
    lua_pushvalue(L, 1);
    return 1;
}

int wSetPlacementPlain(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    if (const auto* key = changedSizingKey(L, widget))
        return luaL_error(L, "changing %s is prohibited", key);
    const bool defer = skipReposition(L);
    auto placement = widget.Placement;
    readAxis(L, 2, placement.X, 'X');
    readAxis(L, 2, placement.Y, 'Y');
    const auto& binding = bindingOf(L);
    auto& layout = binding.layout();
    if (defer)
        layout.deferReposition(widget, layout.rectOf(widget));
    else
        layout.reposition(widget);
    widget.Placement = std::move(placement);
    binding.registry().touch();
    return 0;
}

// The box a placement is measured against: the parent's laid-out rect, or the
// whole screen for a widget that has no parent (a form sits in the window).
[[nodiscard]] render::Rect parentBoxOf(const WidgetBinding& binding, const model::Widget& widget) {
    const WidgetRegistry::Record* const record = binding.registry().find(widget);
    if (record != nullptr && record->parent != nullptr)
        if (const std::optional<render::Rect> box = binding.layout().rectOf(*record->parent))
            return *box;
    return render::Rect{.x = 0.0F,
                        .y = 0.0F,
                        .w = binding.layout().screenWidth(),
                        .h = binding.layout().screenHeight()};
}

int wGetSmartPlacementPlain(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    model::WidgetPlacementXY placement = render::inheritedPlacement(widget);
    // A widget that is not laid out at all has no computed box to resolve
    // against, and inventing one would be a worse answer than the one the
    // widget declares -- which is exactly what GetPlacementPlain reports.
    // A LOW_ABS axis answers in the pixels it is declared in.
    if (const std::optional<render::Rect> box = binding.layout().rectOf(widget))
        placement = render::smartPlacement(placement, *box, parentBoxOf(binding, widget),
                                           binding.layout().pixelScale());
    lua_newtable(L);
    pushAxis(L, placement.X, 'X');
    pushAxis(L, placement.Y, 'Y');
    return 1;
}

// "Задает новое расположение виджета... Возвращает полную таблицу
// WidgetPlacement" -- unlike SetPlacementPlain this one answers, with exactly
// the table the getter would give, so `local p = wt:SetSmartPlacementPlain{
// posX = 50 }` reads back the fields it did not set.
int wSetSmartPlacementPlain(lua_State* L) {
    wSetPlacementPlain(L);
    return wGetSmartPlacementPlain(L);
}

// GetRealRect( self ) -- the widget's box «в абсолютных координатах (в
// пикселях)»: the laid-out rect, which is in virtual units, scaled to the
// window's real pixels. One-to-one until the window is resized
// (screen_geometry.h); a LOW_ABS widget therefore reads back the pixels it was
// placed in, at any window. A widget that is not laid out at all -- hidden, or
// under something hidden -- has no box, and reports zeroes rather than a stale
// one.
int wGetRealRect(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    SandboxLayout& layout = bindingOf(L).layout(); // rectOf rebuilds a stale layout
    const render::Rect box = layout.realRectOf(widget);
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, float>>{
             {"x1", box.x}, {"y1", box.y}, {"x2", box.x + box.w},
             {"y2", box.y + box.h}, {"x", box.w}, {"y", box.h}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    return 1;
}

int wDestroyWidget(lua_State* L) {
    WidgetBinding& binding = bindingOf(L);
    auto& widget = checkWidget(L, 1);
    if (binding.registry().isInternal(widget) ||
        dynamic_cast<const model::WidgetForm*>(&widget) != nullptr)
        return luaL_error(L, "an internal widget, cache or form cannot be destroyed");
    const std::vector<const model::Widget*> gone = binding.registry().destroy(widget);
    binding.retireHandles(L, gone);
    // A field that is gone cannot hold the keyboard: its memory outlives the
    // run, so without this every keystroke after it would land in a widget no
    // script can reach any more.
    if (std::ranges::contains(gone, binding.focused()))
        binding.setFocused(nullptr);
    // Nor can it go on animating: an effect left running would keep writing
    // into it and, at its end, announce a widget the handler cannot use --
    // children included, since they went with it.
    for (const model::Widget* const retired : gone)
        binding.effects().cancel(*retired);
    return 0;
}

int wGetAddonName(lua_State* L) {
    // The name belongs to the run, not to the widget; the check is here so a
    // destroyed widget raises rather than answering.
    const auto& widget = checkWidget(L, 1);
    const auto& binding = bindingOf(L);
    const auto stockOwner = binding.clientOwner(widget);
    pushLuaText(L, stockOwner.isEmpty() ? binding.addonName() : stockOwner);
    return 1;
}

// ---- WidgetDesc + mutations ------------------------------------------------
// A descriptor can name either a widget-group resource or a live instance;
// GraphSnapshot remembers the immutable resource the latter was built from.
//
// It deliberately does NOT check that the template is still alive: the client's
// own WidgetFactory takes a descriptor and then destroys the widget it came
// from, which works because a destroyed widget's memory outlives the run.
struct DescHandle {
    model::Widget* templateWidget = nullptr;
};
static_assert(std::is_trivially_destructible_v<DescHandle>);

[[nodiscard]] model::Widget* descAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_getmetatable(L, index) == 0)
        return nullptr;
    lua_getfield(L, -1, "__aoui_desc");
    const bool ours = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    if (!ours)
        return nullptr;
    return static_cast<DescHandle*>(lua_touserdata(L, index))->templateWidget;
}

int descToString(lua_State* L) {
    const model::Widget* const widget = descAt(L, 1);
    lua_pushfstring(L, "WidgetDesc('%s')",
                    widget == nullptr || widget->Name.empty() ? "" : widget->Name.c_str());
    return 1;
}

void pushDescMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kDescMetaKey) == 0)
        return;
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "__aoui_desc");
    lua_pushstring(L, "WidgetDesc");
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, descToString);
    lua_setfield(L, -2, "__tostring");
}

int wGetWidgetDesc(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    if (bindingOf(L).registry().isInternal(widget) ||
        dynamic_cast<const model::WidgetForm*>(&widget) != nullptr)
        return luaL_error(L, "an internal widget or form has no widget descriptor");
    WidgetBinding::pushDescriptor(L, widget);
    return 1;
}

// CreateChildByDesc( self, widgetDesc ) -- a fresh copy of the descriptor's
// subtree, including inherited children. Layer and texture resources are shared.
int wCreateChildByDesc(lua_State* L) {
    model::Widget& parent = checkWidget(L, 1);
    const bool defer = skipReposition(L);
    WidgetBinding& binding = bindingOf(L);
    const bool cacheCall = binding.isFactoryCache(parent);
    if (binding.registry().isInternal(parent) && !cacheCall)
        return luaL_error(L, "an internal widget cannot own a child");
    const model::Widget* const desc = descAt(L, 2);
    if (desc == nullptr)
        return luaL_argerror(L, 2, "widget descriptor expected");
    if (cacheCall && !lua_isnoneornil(L, 4))
        luaL_checktype(L, 4, LUA_TBOOLEAN);
    GraphSnapshot* const snapshot = binding.snapshot();
    if (snapshot == nullptr)
        return luaL_error(L, "no addon graph is loaded");
    model::Widget* const fresh = snapshot->instantiate(*desc).root;
    if (fresh == nullptr)
        return luaL_error(L, "cannot instantiate '%s'",
                          std::string(desc->xdbType()).c_str());
    if (cacheCall && lua_toboolean(L, 4) != 0)
        binding.registry().indexUnparented(*fresh, parent);
    else if (!binding.registry().reparent(*fresh, parent))
        return luaL_error(L, "cannot parent the widget instance");
    if (defer && !cacheCall)
        binding.layout().deferReposition(*fresh, std::nullopt);
    binding.push(L, *fresh);
    return 1;
}

// GetFactoryCache( self ) -- the addon's one parking place for widgets it is
// not using. The client's own WidgetFactory builds its pools out of it, and so
// do the addons that vendored it, so a run without one dies before it starts.
//
// The cache owns widgets like a panel, but exposes FactoryCacheSafe to Lua.
int wGetFactoryCache(lua_State* L) {
    static_cast<void>(checkWidget(L, 1));
    WidgetBinding& binding = bindingOf(L);
    model::Widget* const cache = binding.factoryCache();
    if (cache == nullptr)
        return luaL_error(L, "no addon graph is loaded");
    binding.push(L, *cache);
    return 1;
}

// AddChild( self, widget ) -- re-parent an existing widget under self.
int wAddChild(lua_State* L) {
    model::Widget& parent = checkWidget(L, 1);
    model::Widget& child = checkWidget(L, 2);
    const bool defer = skipReposition(L);
    const auto& binding = bindingOf(L);
    auto& registry = binding.registry();
    const bool cacheCall = binding.isFactoryCache(parent);
    if (registry.isInternal(child) || (registry.isInternal(parent) && !cacheCall))
        return luaL_error(L, "an internal widget cannot be reparented");
    if (registry.inWorldScene(child) || registry.containerOf(child) != nullptr)
        return luaL_error(L, "remove the widget from its container or 3D scene first");
    // The client refuses a form as a child; so do we, rather than building a
    // tree the game would reject.
    if (dynamic_cast<const model::WidgetForm*>(&child) != nullptr)
        return luaL_error(L, "a form cannot be added as a child");
    auto& layout = binding.layout();
    const auto previous = defer && !cacheCall ? layout.rectOf(child) : std::nullopt;
    if (!registry.reparent(child, parent))
        return luaL_error(L, "a widget cannot be its own ancestor");
    if (defer && !cacheCall)
        layout.deferReposition(child, previous);
    else
        layout.reposition(child);
    return 0;
}

int wEnable(lua_State* L) {
    checkWidget(L, 1).Enabled = lua_toboolean(L, 2) != 0;
    bindingOf(L).registry().touch(); // a disabled button draws its other state
    return 0;
}

int wIsEnabled(lua_State* L) {
    lua_pushboolean(L, checkWidget(L, 1).Enabled.value_or(true) ? 1 : 0);
    return 1;
}

int wGetPriority(lua_State* L) {
    lua_pushinteger(L, checkWidget(L, 1).Priority.value_or(0));
    return 1;
}

int wSetPriority(lua_State* L) {
    checkWidget(L, 1).Priority = intArgument(L, 2);
    bindingOf(L).registry().touch(); // priority is draw and pick order
    return 0;
}

// ---- sliders and edit boxes ----------------------------------------------
// Two of these write straight back into the model, because the field is a real
// XDB one that the renderer already reads (stepsCount, maxSymbolsCount); the
// other two are runtime state and live in the registry, beside the button
// variants, for the same reason those do.

int wSetStepsCount(lua_State* L) {
    auto& slider = dynamic_cast<model::WidgetDiscreteSlider&>(checkWidget(L, 1));
    slider.stepsCount = std::max(0, intArgument(L, 2));
    bindingOf(L).registry().touch();
    return 0;
}

int wGetStepsCount(lua_State* L) {
    const auto& slider = dynamic_cast<const model::WidgetDiscreteSlider&>(checkWidget(L, 1));
    lua_pushinteger(L, slider.stepsCount.value_or(0));
    return 1;
}

int wSetSliderPos(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).registry().setSliderPos(widget, base::saturateToFloat(luaL_checknumber(L, 2)));
    return 0;
}

int wGetSliderPos(lua_State* L) {
    lua_pushnumber(L,
                   static_cast<lua_Number>(bindingOf(L).registry().sliderPos(checkWidget(L, 1))));
    return 1;
}

// SetText / GetText on an edit box. Stored under the empty tag, which no real
// tag can be: an edit box has no tag of its own, its content IS its text.
int wSetEditText(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    bindingOf(L).textValues().set(widget, QString(), textArgument(L, 2));
    bindingOf(L).registry().touch();
    return 0;
}

int wGetEditText(lua_State* L) {
    const std::optional<QString> text =
        bindingOf(L).textValues().value(checkWidget(L, 1), QStringView{});
    pushWString(L, text.value_or(QString()));
    return 1;
}

// ---- button ----------------------------------------------------------------

[[nodiscard]] model::WidgetButton& checkButton(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    auto* const button = dynamic_cast<model::WidgetButton*>(&widget);
    if (button == nullptr) {
        luaL_error(L, "button expected");
        std::unreachable();
    }
    return *button;
}

// SetVariant( self, variant ) -- zero-based, as documented.
//
// The range comes from the prototype chain, not from the widget: a checkbox in
// a real addon declares no variants of its own and inherits both of them, and
// asking the widget alone made every such button refuse to be ticked.
int wSetVariant(lua_State* L) {
    const model::WidgetButton& button = checkButton(L);
    // Narrowed through the shared helper: a plain cast would fold 2^32 onto 0,
    // and 0 is a valid variant (see indexArgument).
    const int variant = indexArgument(L, 2);
    if (variant < 0 || std::cmp_greater_equal(variant, render::effectiveVariantCount(button)))
        return luaL_error(L, "variant %d out of range", variant);
    bindingOf(L).registry().setVariant(button, variant);
    return 0;
}

int wGetVariant(lua_State* L) {
    lua_pushinteger(L, bindingOf(L).registry().variantOf(checkButton(L)));
    return 1;
}

int wGetVariantCount(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(render::effectiveVariantCount(checkButton(L))));
    return 1;
}

// FactoryCache.md specifies false even when both arguments name this
// addon's single cache. Its stable identity is available through GetId.
int factoryCacheIsEqual(lua_State* L) {
    lua_pushboolean(L, 0);
    return 1;
}

void pushFactoryCacheMetatable(lua_State* L) {
    if (luaL_newmetatable(L, "aoui.factorycache.meta") == 0)
        return;
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, kMarkerField);
    lua_pushliteral(L, "FactoryCacheSafe");
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, factoryCacheIsEqual);
    lua_setfield(L, -2, "__eq");
    lua_pushcfunction(L, wToString);
    lua_setfield(L, -2, "__tostring");
    lua_newtable(L);
    constexpr std::array<luaL_Reg, 9> methods{{
        {.name = "IsValid", .func = wIsValid},
        {.name = "IsEqual", .func = factoryCacheIsEqual},
        {.name = "GetId", .func = wGetId},
        {.name = "GetInstanceId", .func = wGetInstanceId},
        {.name = "GetName", .func = wGetName},
        {.name = "GetParent", .func = wGetParent},
        {.name = "GetDebugInfo", .func = wGetDebugInfo},
        {.name = "AddChild", .func = wAddChild},
        {.name = "CreateChildByDesc", .func = wCreateChildByDesc},
    }};
    for (const auto& method : methods) {
        lua_pushcfunction(L, method.func);
        lua_setfield(L, -2, method.name);
    }
    lua_setfield(L, -2, "__index");
}

constexpr std::array<luaL_Reg, 87> kMethods{{
    // The opacity a run animates. Until it landed here the canvas could not
    // show a fade at all: model::Widget::fade was written by the effect runner
    // and read by nobody, which is why MSBT's whole animation layer was
    // invisible even though its effects were running.
    {.name = "SetFade", .func = wSetFade},
    {.name = "GetFade", .func = wGetFade},
    {.name = "GetId", .func = wGetId},
    // "Является алиасом на CreateChildByDesc. DEPRECATED" -- and the addons
    // that build pooled rows still call it, on panels rather than on forms,
    // which is why it lives here and not in the form's own table.
    {.name = "CreateWidgetByDesc", .func = wCreateChildByDesc},
    {.name = "GetName", .func = wGetName},
    {.name = "SetName", .func = wSetName},
    {.name = "GetParent", .func = wGetParent},
    {.name = "GetChildChecked", .func = wGetChildChecked},
    {.name = "GetChildUnchecked", .func = wGetChildUnchecked},
    {.name = "GetNamedChildren", .func = wGetNamedChildren},
    {.name = "GetInstanceId", .func = wGetInstanceId},
    {.name = "IsValid", .func = wIsValid},
    {.name = "IsEqual", .func = wIsEqual},
    {.name = "Show", .func = wShow},
    {.name = "IsVisible", .func = wIsVisible},
    {.name = "SetOnShowNotification", .func = wSetOnShowNotification},
    {.name = "IsVisibleEx", .func = wIsVisibleEx},
    {.name = "IsEnabledEx", .func = wIsEnabledEx},
    {.name = "HasActiveEffects", .func = wHasActiveEffects},
    {.name = "HasBackground", .func = wHasLayer<LayerSide::Background>},
    {.name = "HasForeground", .func = wHasLayer<LayerSide::Foreground>},
    {.name = "GetForegroundTexture", .func = wGetLayerTexture<LayerTextures::Layer::Foreground>},
    {.name = "GetPickChildrenOnly",
     .func = wWidgetFlag<&model::Widget::PickChildrenOnly, WhenUnset::Off>},
    {.name = "SetPickChildrenOnly", .func = wSetWidgetFlag<&model::Widget::PickChildrenOnly>},
    {.name = "GetTransparentInput",
     .func = wWidgetFlag<&model::Widget::TransparentInput, WhenUnset::Off>},
    // The eleven WidgetSafe methods that used to stand on the wall. Four write
    // into the layer the canvas already reads, one turns the widget by the same
    // number GetRotation answers, and the rest are questions about the graph
    // this run holds.
    {.name = "GetAddonType", .func = wGetAddonType},
    {.name = "GetDebugInfo", .func = wGetDebugInfo},
    {.name = "IsContentLoaded", .func = wIsContentLoaded},
    {.name = "GetActiveChildrenRects", .func = wGetActiveChildrenRects},
    {.name = "Rotate", .func = wRotate},
    {.name = "RotateWithChildren", .func = wRotateWithChildren},
    {.name = "PlayBackground", .func = wPlayBackground},
    {.name = "PlayEffectSequencePack", .func = wPlayEffectSequencePack},
    {.name = "SetBackgroundBlendEffect",
     .func = wSetLayerBlendEffect<LayerColors::Layer::Background>},
    {.name = "SetForegroundBlendEffect",
     .func = wSetLayerBlendEffect<LayerColors::Layer::Foreground>},
    {.name = "SetBackgroundClearMaskEffect",
     .func = wSetLayerClearMask<LayerColors::Layer::Background>},
    {.name = "SetForegroundClearMaskEffect",
     .func = wSetLayerClearMask<LayerColors::Layer::Foreground>},
    {.name = "IsClipContent", .func = wWidgetFlag<&model::Widget::clipContent, WhenUnset::On>},
    {.name = "SetClipContent", .func = wSetWidgetFlag<&model::Widget::clipContent>},
    {.name = "GetTabOrder", .func = wGetTabOrder},
    {.name = "SetTabOrder", .func = wSetTabOrder},
    {.name = "GetContainerOffset", .func = wGetContainerOffset},
    {.name = "SetContainerOffset", .func = wSetContainerOffset},
    {.name = "GetDefaultTag", .func = wGetDefaultTag},
    {.name = "GetPlacementPlain", .func = wGetPlacementPlain},
    {.name = "GetRealRect", .func = wGetRealRect},
    {.name = "Reposition", .func = wReposition},
    {.name = "SetPlacementPlain", .func = wSetPlacementPlain},
    // The "smart" pair is documented for WidgetSafe, so every class gets it.
    // Four of the seven addons in the new corpus place their window with it,
    // and a nil answer stopped three of them on their first frame.
    {.name = "GetSmartPlacementPlain", .func = wGetSmartPlacementPlain},
    {.name = "SetSmartPlacementPlain", .func = wSetSmartPlacementPlain},
    {.name = "DestroyWidget", .func = wDestroyWidget},
    {.name = "GetWidgetDesc", .func = wGetWidgetDesc},
    {.name = "CreateChildByDesc", .func = wCreateChildByDesc},
    {.name = "AddChild", .func = wAddChild},
    {.name = "Enable", .func = wEnable},
    {.name = "IsEnabled", .func = wIsEnabled},
    {.name = "GetPriority", .func = wGetPriority},
    {.name = "SetPriority", .func = wSetPriority},
    {.name = "GetAddonName", .func = wGetAddonName},
    {.name = "GetWidgetCoreTree", .func = wGetWidgetCoreTree},
    {.name = "PlayFadeEffect", .func = wPlayFadeEffect},
    {.name = "PlayFadeEffectSequence", .func = wPlayFadeEffectSequence},
    {.name = "FinishFadeEffect", .func = wFinishEffect<EffectKind::Fade>},
    // Move and resize: 55 calls across the corpus, and until now every one of
    // them announced itself and did nothing. ModernUI's bars -- health, mana,
    // cast, aura -- have no other way of filling.
    {.name = "PlayMoveEffect", .func = wPlayGeometryEffect<EffectKind::Move>},
    {.name = "PlayMoveEffectSequence", .func = wPlayGeometryEffectSequence<EffectKind::Move>},
    {.name = "FinishMoveEffect", .func = wFinishEffect<EffectKind::Move>},
    {.name = "PlayResizeEffect", .func = wPlayGeometryEffect<EffectKind::Resize>},
    {.name = "PlayResizeEffectSequence", .func = wPlayGeometryEffectSequence<EffectKind::Resize>},
    {.name = "FinishResizeEffect", .func = wFinishEffect<EffectKind::Resize>},
    {.name = "FinishAllEffects", .func = wFinishAllEffects},
    {.name = "GetActiveEffectRemainingMs", .func = wGetActiveEffectRemainingMs},
    {.name = "SetBackgroundTexture", .func = wSetBackgroundTexture},
    {.name = "SetForegroundTexture", .func = wSetForegroundTexture},
    {.name = "GetBackgroundTexture", .func = wGetLayerTexture<LayerTextures::Layer::Background>},
    {.name = "SetBackgroundColor", .func = wSetLayerColor<LayerColors::Layer::Background>},
    {.name = "SetForegroundColor", .func = wSetLayerColor<LayerColors::Layer::Foreground>},
    {.name = "GetForegroundColor", .func = wGetLayerColor<LayerColors::Layer::Foreground>},
    {.name = "GetBackgroundColor", .func = wGetLayerColor<LayerColors::Layer::Background>},
    {.name = "SetTransparentInput", .func = wSetTransparentInput},
    {.name = "GetRotation", .func = wGetRotation},
    // Rotation: state, timing and pixels (transforms.h). ModernUI spins a cast
    // icon and does the next thing when the spin reports finished, so the half
    // an addon depends on is that the effect ENDS and says so.
    {.name = "PlayRotationEffect", .func = wPlayRotation<render::TurnReach::Widget>},
    {.name = "PlayRotationEffectSequence",
     .func = wPlayRotationSequence<render::TurnReach::Widget>},
    // "WithChildren" is the same effect "применяется ... рекурсивно к его
    // детям": the same channel and the same angle, reaching the whole subtree
    // (render/turn.h), which the canvas turns about the widget's centre.
    {.name = "PlayRotationWithChildrenEffect", .func = wPlayRotation<render::TurnReach::Subtree>},
    {.name = "PlayRotationWithChildrenEffectSequence",
     .func = wPlayRotationSequence<render::TurnReach::Subtree>},
    {.name = "FinishRotationEffect", .func = wFinishEffect<EffectKind::Rotation>},
    {.name = "SetFocus", .func = wSetFocus},
    {.name = "IsFocused", .func = wIsFocused},
}};

// Methods only some widget types carry. The client puts them on the type's own
// safe class (TextViewSafe / ButtonSafe / TextContainerSafe), and scripts probe
// for them, so a panel must not answer SetVal.
// The client's 3D view, which only ever turns up as a stand-in for its own
// interface (nothing in an addon's XDB is a Control3D).
constexpr std::array<luaL_Reg, 7> kControl3DMethods{{
    {.name = "SetWidget3DVisibleUnattached", .func = wSetWidget3DVisibleUnattached},
    {.name = "AddWidget3D", .func = wAddWidget3D},
    {.name = "RemoveWidget3D", .func = wRemoveWidget3D},
    {.name = "RemoveAllWidget3D", .func = wRemoveAllWidget3D},
    {.name = "IsAddedAsWidget3D", .func = wIsAddedAsWidget3D},
    {.name = "SetWidget3DPos", .func = wSetWidget3DPos},
    {.name = "SetWidget3DSize", .func = wSetWidget3DSize},
}};

constexpr std::array<luaL_Reg, 17> kTextViewMethods{{
    {.name = "SetVal", .func = wSetVal},
    {.name = "SetClassVal", .func = wSetClassVal},
    {.name = "ClearValues", .func = wClearValues},
    {.name = "SetTextValues", .func = wSetTextValues},
    {.name = "GetWString", .func = wGetWString},
    {.name = "SetFormat", .func = wSetFormat},
    {.name = "SetTextStyle", .func = wSetTextStyle},
    {.name = "GetTextStyle", .func = wGetTextStyle},
    {.name = "SetTextScale", .func = wSetTextScale},
    {.name = "GetTextScale", .func = wGetTextScale},
    {.name = "PlayTextScaleEffect",
     .func = wPlayScalarEffect<EffectKind::TextScale, EffectChannel::TextScale>},
    {.name = "PlayTextScaleEffectSequence",
     .func = wPlayScalarEffectSequence<EffectKind::TextScale, EffectChannel::TextScale>},
    {.name = "FinishTextScaleEffect", .func = wFinishEffect<EffectKind::TextScale>},
    {.name = "SetTextAttributes", .func = wSetTextAttributes<MarkupOf::Format>},
    {.name = "GetTextRect", .func = wGetTextRect},
    {.name = "SetValuedText", .func = wSetValuedText},
    {.name = "GetValuedText", .func = wGetValuedText},
}};

constexpr std::array<luaL_Reg, 12> kButtonMethods{{
    {.name = "GetValuedText", .func = wGetValuedText},
    {.name = "SetTextStyle", .func = wSetTextStyle},
    {.name = "GetTextStyle", .func = wGetTextStyle},
    {.name = "SetVal", .func = wSetVal},
    {.name = "SetClassVal", .func = wSetClassVal},
    {.name = "ClearValues", .func = wClearValues},
    {.name = "SetTextValues", .func = wSetTextValues},
    {.name = "SetVariant", .func = wSetVariant},
    {.name = "GetVariant", .func = wGetVariant},
    {.name = "GetVariantCount", .func = wGetVariantCount},
    // Undocumented for buttons and real all the same -- see wGetWString. NB the
    // array size above is hand-written: getting it wrong leaves a {nullptr,
    // nullptr} entry that walks straight into lua_setfield(L, -2, nullptr).
    {.name = "GetWString", .func = wGetWString},
    {.name = "SetTextAttributes", .func = wSetTextAttributes<MarkupOf::Format>},
}};

constexpr std::array<luaL_Reg, 17> kContainerMethods{{
    {.name = "PushBackText", .func = wPushBackText},
    {.name = "PushFrontText", .func = wPushFrontText},
    {.name = "PushFrontRawText", .func = wPushFrontText},
    {.name = "PushBackValuedText", .func = wPushValuedText<ListEnd::Back>},
    {.name = "PushFrontValuedText", .func = wPushValuedText<ListEnd::Front>},
    {.name = "RemoveAt", .func = wRemoveAt},
    {.name = "PushBackRawText", .func = wPushBackText},
    {.name = "PopFront", .func = wPopFront},
    {.name = "PopBack", .func = wPopBack},
    {.name = "RemoveItems", .func = wRemoveTextItems},
    {.name = "GetElementCount", .func = wGetElementCount},
    {.name = "GetElementLimit", .func = wGetElementLimit},
    {.name = "InsertText", .func = wInsertText},
    {.name = "GetMaxContainerOffset", .func = wGetMaxContainerOffset},
    {.name = "IsSliderMin", .func = wIsSliderAt<SliderEnd::Min>},
    {.name = "IsSliderMax", .func = wIsSliderAt<SliderEnd::Max>},
    {.name = "ForceReposition", .func = wForceReposition},
}};

// The form is where the client hangs the addon's widget cache.
constexpr std::array<luaL_Reg, 1> kFormMethods{{
    {.name = "GetFactoryCache", .func = wGetFactoryCache},
}};

// A discrete slider's steps and where its knob sits. The step count is a real
// XDB field, so it goes back into the model where the renderer already reads
// it; the position is runtime state and lives in the registry beside the button
// variants.
constexpr std::array<luaL_Reg, 4> kSliderMethods{{
    {.name = "SetStepsCount", .func = wSetStepsCount},
    {.name = "GetStepsCount", .func = wGetStepsCount},
    {.name = "SetPos", .func = wSetSliderPos},
    {.name = "GetPos", .func = wGetSliderPos},
}};

// An edit line's text and its length cap. SetText is what makes a filled-in
// field visible at all: until now an edit box drew whatever its XDB said,
// whatever the run had typed into it.
constexpr std::array<luaL_Reg, 4> kEditMethods{{
    {.name = "SetText", .func = wSetEditText},
    {.name = "GetText", .func = wGetEditText},
    {.name = "SetMaxSize", .func = wSetMaxSize},
    {.name = "GetMaxSize", .func = wGetMaxSize},
}};

// GetString is documented for EditLineSafe and not for EditBoxSafe, so it
// cannot ride along in the shared edit table -- an edit box has to keep
// answering "the emulator does not implement this" for a method the client
// does not give it either.
// An edit BOX only: a line has no scrollbar and cannot overflow downwards.
constexpr std::array<luaL_Reg, 2> kEditBoxMethods{{
    {.name = "IsOverflow", .func = wIsOverflow},
    {.name = "ShowScrollbar", .func = wShowScrollbar},
}};

constexpr std::array<luaL_Reg, 12> kEditLineMethods{{
    {.name = "GetString", .func = wGetEditString},
    {.name = "SetGlobalClasses", .func = wSetGlobalClasses},
    // The caret and what it edits. All of it over the SAME text store SetText
    // writes, so typing and assigning are one text.
    {.name = "GetPosObjectCount", .func = wGetPosObjectCount},
    {.name = "GetCursorPos", .func = wGetCursorPos},
    {.name = "SetCursorPos", .func = wSetCursorPos},
    {.name = "InsertTextAtCursorPos", .func = wInsertTextAtCursorPos},
    {.name = "BackspaceCharAtCursorPos", .func = wEraseAtCursorPos<Erase::Before>},
    {.name = "DeleteCharAtCursorPos", .func = wEraseAtCursorPos<Erase::After>},
    {.name = "GetInitialGlobalClass",
     .func = wGetInitialClass<&model::WidgetEditBase::globalClassName>},
    {.name = "GetInitialSelectionClass",
     .func = wGetInitialClass<&model::WidgetEditBase::selectionClassName>},
    {.name = "SetSelectionClass", .func = wSetSelectionClass},
    {.name = "SetTextAttributes", .func = wSetTextAttributes<MarkupOf::EditText>},
}};

// A scrollable container's list. Its GetElementCount counts widgets, not lines
// of text, which is why it cannot share the text container's table.
constexpr std::array<luaL_Reg, 21> kScrollContainerMethods{{
    {.name = "SwapElements", .func = wScSwap},
    {.name = "MoveElement", .func = wScMove},
    {.name = "PushBack", .func = wScPushBack},
    {.name = "PushFront", .func = wScPushFront},
    {.name = "Insert", .func = wScInsert},
    {.name = "At", .func = wScAt},
    {.name = "GetElementCount", .func = wScElementCount},
    {.name = "GetElementLimit", .func = wScElementLimit},
    {.name = "IsContain", .func = wScIsContain},
    {.name = "Remove", .func = wScRemove},
    {.name = "RemoveAt", .func = wScRemoveAt},
    {.name = "PopBack", .func = wScPopBack},
    {.name = "PopFront", .func = wScPopFront},
    {.name = "RemoveItems", .func = wScRemoveItems},
    {.name = "ForceReposition", .func = wScForceReposition},
    {.name = "GetContainerOffset", .func = wScGetContainerOffset},
    {.name = "SetContainerOffset", .func = wScSetContainerOffset},
    {.name = "GetMaxContainerOffset", .func = wScGetMaxContainerOffset},
    {.name = "EnsureVisible", .func = wScEnsureVisible},
    {.name = "IsSliderMin", .func = wScIsSliderMin},
    {.name = "IsSliderMax", .func = wScIsSliderMax},
}};

// One metatable per runtime type, cached. __index is a TABLE, not a function:
// The metatable a retired handle gets: recognizably a widget still -- the
// marker (so it can be passed as an argument, where checkWidget raises the
// honest "widget is destroyed"), tostring ("widget(destroyed)"), equality --
// with an EMPTY __index. Reading any method off it answers nil, which is the
// behaviour the published guards are written against: Healer's
// `if not widget.IsVisible or not widget:IsVisible() then return end` can only
// take its no-branch if the method reads as nothing, and the addon works in
// the game. The shared-table __index keeps the live path free of a lookup
// function; retiring swaps the whole metatable instead. Built once per state.
void pushDeadMetatable(lua_State* L) {
    constexpr const char* kDeadKey = "#destroyed";
    lua_getfield(L, LUA_REGISTRYINDEX, kMetaKey);
    lua_getfield(L, -1, kDeadKey);
    if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return;
    }
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, kMarkerField);
    // Honestly still a widget; the class it HAD is gone with it.
    lua_pushstring(L, "WidgetSafe");
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, wToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, wEquals);
    lua_setfield(L, -2, "__eq");
    // The two survivors, and only these: the header's contract has always been
    // "a destroyed widget must raise on every method except IsValid", and both
    // of these read the handle without touching the widget behind it.
    lua_newtable(L);
    lua_pushcfunction(L, wIsValid);
    lua_setfield(L, -2, "IsValid");
    lua_pushcfunction(L, wIsEqual);
    lua_setfield(L, -2, "IsEqual");
    lua_setfield(L, -2, "__index");
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, kDeadKey);
    lua_remove(L, -2);
}

// WidgetCore decides whether a name is a method with `type(widget[key]) ==
// "function"`, which a lookup function could not answer without inventing one.
void pushMetatable(lua_State* L, const model::Widget& widget) {
    // A stand-in for the client's own interface gets its own metatable, keyed
    // by a name no real widget class has: what it stands for could be any
    // class, and answering only a panel's methods would tell an addon that the
    // 3D view it just asked for cannot take widgets. Keyed PER MODEL TYPE,
    // because stand-ins are no longer all panels -- a stock FORM is one too,
    // and it must not share a method table with a stand-in child.
    const bool standIn = bindingOf(L).isStandIn(widget);
    const std::string nativeName = safeTypeName(widget.xdbType());
    const std::string typeName = standIn ? "#standin:" + nativeName : nativeName;
    lua_getfield(L, LUA_REGISTRYINDEX, kMetaKey);
    lua_getfield(L, -1, typeName.c_str());
    if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return;
    }
    lua_pop(L, 1);

    lua_newtable(L); // metatable
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, kMarkerField);
    // apitype reports the BASE class for a stand-in whose real class is a
    // GUESS -- a minted child is always one, and naming a subclass we picked
    // ourselves would be the invention. The stock FORM is no guess: the
    // client's main form is a form, so it answers as one.
    const bool guessedClass = standIn &&
                              dynamic_cast<const model::WidgetForm*>(&widget) == nullptr &&
                              dynamic_cast<const model::WidgetControl3D*>(&widget) == nullptr;
    lua_pushstring(L, guessedClass ? "WidgetSafe" : nativeName.c_str());
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, wToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, wEquals);
    lua_setfield(L, -2, "__eq");

    lua_newtable(L); // method table
    const auto install = [L](std::span<const luaL_Reg> methods) {
        for (const luaL_Reg& method : methods) {
            lua_pushcfunction(L, method.func);
            lua_setfield(L, -2, method.name);
        }
    };
    install(kMethods);
    if (standIn) {
        // It may be standing for a text field -- the chat input, a name box.
        // These two make no assumption about the widget's class (they read and
        // write the run's text values, nothing else), so a stand-in can answer
        // them properly instead of losing the write to a stub.
        install(kEditMethods);
    }
    // Drag-and-drop, which the docs give to every widget class alike
    // ("Реализовано для всех типов WidgetSafe"), so it goes in beside the
    // shared methods rather than in any of the per-type tables below.
    install(DndHost::widgetMethods());
    if (dynamic_cast<const model::WidgetTextView*>(&widget) != nullptr)
        install(kTextViewMethods);
    else if (dynamic_cast<const model::WidgetButton*>(&widget) != nullptr)
        install(kButtonMethods);
    else if (dynamic_cast<const model::WidgetTextContainer*>(&widget) != nullptr)
        install(kContainerMethods);
    else if (dynamic_cast<const model::WidgetScrollableContainer*>(&widget) != nullptr)
        install(kScrollContainerMethods);
    else if (dynamic_cast<const model::WidgetForm*>(&widget) != nullptr)
        install(kFormMethods);
    else if (dynamic_cast<const model::WidgetDiscreteSlider*>(&widget) != nullptr)
        install(kSliderMethods);
    else if (dynamic_cast<const model::WidgetControl3D*>(&widget) != nullptr)
        // NB this branch was MISSING: the 3D methods were installed for
        // stand-ins only, so an addon whose own XDB declares a Control3D got
        // none of them and every call went to the wall.
        install(kControl3DMethods);
    else if (dynamic_cast<const model::WidgetEditBase*>(&widget) != nullptr) {
        install(kEditMethods);
        if (dynamic_cast<const model::WidgetEditBox*>(&widget) != nullptr)
            install(kEditBoxMethods);
        // After the shared edit methods, and only for the line: EditLine IS an
        // EditBase, so this cannot be a branch of its own above.
        if (dynamic_cast<const model::WidgetEditLine*>(&widget) != nullptr)
            install(kEditLineMethods);
    }

    // Everything else the docs give this widget class exists too, as a stub
    // that names itself once. A widget method the emulator has no model for
    // should say so, not stop the addon with "attempt to call a nil value" --
    // the same bargain the library wall makes (see api_stubs.h).
    for (const std::string& method : standIn ? ApiNames::builtin().everyWidgetMethod()
                                             : ApiNames::builtin().methodsOf(typeName)) {
        lua_getfield(L, -1, method.c_str());
        const bool taken = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (taken)
            continue;
        // Named for what it is: a method of a widget belonging to the client's
        // interface, which this emulator does not model. Reporting it under a
        // widget class would name a class nobody chose.
        pushUnimplementedStub(L, standIn
                                     ? QStringLiteral("stock interface:%1")
                                           .arg(QString::fromStdString(method))
                                     : QStringLiteral("%1:%2").arg(
                                           QString::fromStdString(typeName),
                                           QString::fromStdString(method)));
        lua_setfield(L, -2, method.c_str());
    }
    lua_setfield(L, -2, "__index");

    lua_pushvalue(L, -1);
    lua_setfield(L, -3, typeName.c_str());
    lua_remove(L, -2);
}

} // namespace

void WidgetBinding::setShowNotification(const model::Widget& widget, bool wanted) {
    int& count = showNotifications_[&widget];
    count += wanted ? 1 : -1;
    // The client's counter never goes below zero, and an addon that unregisters
    // more often than it registered is not thereby owed notifications.
    if (count <= 0)
        showNotifications_.erase(&widget);
}

bool WidgetBinding::notifiesShow(const model::Widget& widget) const {
    const auto at = showNotifications_.find(&widget);
    return at != showNotifications_.end() && at->second > 0;
}

bool WidgetBinding::hasShowObservers(const model::Widget& widget) const {
    if (notifiesShow(widget))
        return true;
    if (!peerWidgets_)
        return false;
    const auto at = peerWidgets_->ids.find(&widget);
    return at != peerWidgets_->ids.end() && !peerWidgets_->entries.at(at->second).watchers.empty();
}

void WidgetBinding::notifyPeers(const model::Widget& widget, bool shown) const {
    if (!peerWidgets_)
        return;
    const auto at = peerWidgets_->ids.find(&widget);
    if (at == peerWidgets_->ids.end())
        return;
    for (const auto& [recipient, count] : peerWidgets_->entries.at(at->second).watchers) {
        if (count != 0)
            peerWidgets_->changes.push_back(
                {.id = at->second, .recipient = recipient, .shown = shown});
    }
}

std::size_t PeerWidgets::share(WidgetBinding& owner, model::Widget& widget) {
    const auto [it, added] = ids.try_emplace(&widget, entries.size());
    if (added)
        entries.push_back({.owner = &owner, .widget = &widget, .templates = {}, .watchers = {}});
    return it->second;
}

namespace {

constexpr const char* kPeersKey = "aoui.widget.peers";

struct PeerHandle {
    std::size_t id;
};

int peerValid(lua_State* L);

[[nodiscard]] PeerWidgets* peersOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kPeersKey);
    auto* peers = static_cast<PeerWidgets*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return peers;
}

[[nodiscard]] PeerHandle* peerHandle(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_getmetatable(L, index) == 0)
        return nullptr;
    lua_getfield(L, -1, kMarkerField);
    const bool match = lua_tocfunction(L, -1) == peerValid;
    lua_pop(L, 2);
    return match ? static_cast<PeerHandle*>(lua_touserdata(L, index)) : nullptr;
}

[[nodiscard]] PeerWidgets::Entry* livePeer(lua_State* L) {
    auto* peers = peersOf(L);
    const auto* handle = peerHandle(L, 1);
    if (!peers || !handle || handle->id >= peers->entries.size())
        return nullptr;
    auto& entry = peers->entries.at(handle->id);
    return entry.owner->registry().alive(*entry.widget) ? &entry : nullptr;
}

int peerValid(lua_State* L) {
    lua_pushboolean(L, livePeer(L) != nullptr ? 1 : 0);
    return 1;
}

int peerName(lua_State* L) {
    const auto* entry = livePeer(L);
    if (!entry)
        return luaL_error(L, "widget is destroyed");
    const auto name = visibleName(entry->owner->registry(), *entry->widget);
    lua_pushlstring(L, name.data(), name.size());
    return 1;
}

int peerAddon(lua_State* L) {
    const auto* entry = livePeer(L);
    if (!entry)
        return luaL_error(L, "widget is destroyed");
    pushLuaText(L, entry->owner->addonName());
    return 1;
}

int peerDescriptor(lua_State* L) {
    auto* entry = livePeer(L);
    if (!entry)
        return luaL_error(L, "widget is destroyed");
    auto& receiver = bindingOf(L);
    const auto* source = entry->owner->snapshot();
    if (!receiver.snapshot() || !source || entry->owner->registry().isInternal(*entry->widget) ||
        dynamic_cast<const model::WidgetForm*>(entry->widget))
        return luaL_error(L, "no widget descriptor available");
    auto& local = entry->templates[&receiver];
    if (!local)
        local = dynamic_cast<model::Widget*>(
            receiver.snapshot()->ownClone(source->descriptorOf(*entry->widget)));
    if (!local)
        return luaL_error(L, "cannot import widget descriptor");
    WidgetBinding::pushDescriptor(L, *local);
    return 1;
}

void pushPeer(lua_State* L, std::size_t id);

[[nodiscard]] PeerWidgets::Entry& checkedPeer(lua_State* L) {
    if (auto* entry = livePeer(L))
        return *entry;
    luaL_error(L, "widget is destroyed");
    std::unreachable();
}

enum class MissingChild : std::uint8_t { Raise, Nil };

template <MissingChild Missing>
int peerChild(lua_State* L) {
    const auto* name = luaL_checkstring(L, 2);
    const auto& entry = checkedPeer(L);
    auto& owner = *entry.owner;
    auto* child = findChildAround(owner, *entry.widget, name, wantsRecursive(L, 3));
    if (!child || !owner.registry().alive(*child) || owner.registry().isInternal(*child)) {
        if constexpr (Missing == MissingChild::Raise)
            return luaL_error(L, "no child named '%s' in '%s'", name, entry.widget->Name.c_str());
        lua_pushnil(L);
        return 1;
    }
    pushPeer(L, peersOf(L)->share(owner, *child));
    return 1;
}

int peerInstance(lua_State* L) {
    const auto& entry = checkedPeer(L);
    lua_pushlightuserdata(L, &entry.owner->registry().recordFor(*entry.widget));
    return 1;
}

int peerId(lua_State* L) {
    const auto& entry = checkedPeer(L);
    // The observer compares event.widget:GetId() with its own local ids.
    // Reserve a number in that same sequence without attaching the peer to
    // the local graph. Only the owner's record decides if it is still live.
    const auto id = bindingOf(L).registry().recordFor(*entry.widget).id;
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

int peerVisible(lua_State* L) {
    const auto& entry = checkedPeer(L);
    lua_pushboolean(L, entry.owner->layout().shownHere(*entry.widget) ? 1 : 0);
    return 1;
}

int peerVisibleEx(lua_State* L) {
    const auto& entry = checkedPeer(L);
    lua_pushboolean(L, entry.owner->layout().isShown(*entry.widget) ? 1 : 0);
    return 1;
}

int peerWatch(lua_State* L) {
    auto& watchers = checkedPeer(L).watchers;
    const auto* subscriber = &bindingOf(L);
    if (lua_toboolean(L, 2) != 0)
        ++watchers[subscriber];
    else if (const auto it = watchers.find(subscriber); it != watchers.end() && --it->second == 0)
        watchers.erase(it);
    return 0;
}

int peerBackground(lua_State* L) {
    const auto& entry = checkedPeer(L);
    return setBackgroundTexture(L, *entry.owner, *entry.widget);
}

void pushPeerMetatable(lua_State* L, const model::Widget& widget) {
    const auto type = safeTypeName(widget.xdbType());
    if (luaL_newmetatable(L, ("aoui.widget.peer." + type).c_str()) == 0)
        return;
    lua_pushcfunction(L, peerValid);
    lua_setfield(L, -2, kMarkerField);
    lua_pushstring(L, type.c_str());
    lua_setfield(L, -2, "apitype");
    static constexpr auto methods = std::to_array<luaL_Reg>({
        {.name = "IsValid", .func = peerValid},
        {.name = "GetName", .func = peerName},
        {.name = "GetAddonName", .func = peerAddon},
        {.name = "GetWidgetDesc", .func = peerDescriptor},
        {.name = "GetChildChecked", .func = peerChild<MissingChild::Raise>},
        {.name = "GetChildUnchecked", .func = peerChild<MissingChild::Nil>},
        {.name = "GetId", .func = peerId},
        {.name = "GetInstanceId", .func = peerInstance},
        {.name = "IsVisible", .func = peerVisible},
        {.name = "IsVisibleEx", .func = peerVisibleEx},
        {.name = "SetOnShowNotification", .func = peerWatch},
        {.name = "SetBackgroundTexture", .func = peerBackground},
    });
    lua_newtable(L);
    for (const auto& method : methods) {
        lua_pushcfunction(L, method.func);
        lua_setfield(L, -2, method.name);
    }
    lua_setfield(L, -2, "__index");
}

void pushPeer(lua_State* L, std::size_t id) {
    // The same live handle can occur twice in one payload and across restarts.
    constexpr const char* kPeerCache = "aoui.widget.peerCache";
    lua_getfield(L, LUA_REGISTRYINDEX, kPeerCache);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kPeerCache);
    }
    lua_pushnumber(L, static_cast<lua_Number>(id));
    lua_rawget(L, -2);
    if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return;
    }
    lua_pop(L, 1);
    new (lua_newuserdata(L, sizeof(PeerHandle))) PeerHandle{.id = id};
    pushPeerMetatable(L, *peersOf(L)->entries.at(id).widget);
    lua_setmetatable(L, -2);
    lua_pushnumber(L, static_cast<lua_Number>(id));
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    lua_remove(L, -2);
}

} // namespace

void bindPeerWidgets(lua_State* state, PeerWidgets* peers) {
    if (peers)
        lua_pushlightuserdata(state, peers);
    else
        lua_pushnil(state);
    lua_setfield(state, LUA_REGISTRYINDEX, kPeersKey);
}

bool pushPeerForm(lua_State* state, const QString& name) {
    const auto* peers = peersOf(state);
    if (!peers)
        return false;
    const auto it = peers->forms.find(name);
    if (it == peers->forms.end())
        return false;
    if (it->second) {
        const auto& entry = peers->entries.at(*it->second);
        if (entry.owner->registry().alive(*entry.widget)) {
            pushPeer(state, *it->second);
            return true;
        }
    }
    lua_pushboolean(state, 0);
    return true;
}

bool pushPeerChange(lua_State* state, const PeerWidgets::VisibilityChange& change) {
    const auto& entry = peersOf(state)->entries.at(change.id);
    if (!entry.watchers.contains(change.recipient) || !entry.owner->registry().alive(*entry.widget))
        return false;
    lua_newtable(state);
    pushPeer(state, change.id);
    lua_pushvalue(state, -1);
    lua_setfield(state, -3, "widget");
    lua_setfield(state, -2, "wtOwner");
    pushLuaText(state, entry.owner->addonName());
    lua_setfield(state, -2, "addonName");
    lua_pushboolean(state, change.shown ? 1 : 0);
    lua_setfield(state, -2, "isShown");
    return true;
}

bool copyPeerWidget(lua_State* from, int index, lua_State* to) {
    auto* peers = peersOf(from);
    if (!peers || peers != peersOf(to))
        return false;
    std::size_t id = 0;
    if (const auto* foreign = peerHandle(from, index)) {
        id = foreign->id;
    } else {
        const auto* local = handleAt(from, index);
        if (!local || !local->record || !local->record->widget)
            return false;
        auto& owner = bindingOf(from);
        auto* widget = local->record->widget;
        if (owner.registry().isInternal(*widget) || !owner.clientOwner(*widget).isEmpty())
            return false;
        id = peers->share(owner, *widget);
    }
    if (id >= peers->entries.size())
        return false;
    const auto& entry = peers->entries.at(id);
    // The holding state has no binding. Echoes go back to the original
    // handle, including its identity and its normal retirement behaviour.
    lua_getfield(to, LUA_REGISTRYINDEX, kBindingKey);
    const bool own = lua_touserdata(to, -1) == entry.owner;
    lua_pop(to, 1);
    if (own)
        entry.owner->push(to, *entry.widget);
    else
        pushPeer(to, id);
    return true;
}

void pushWidget(lua_State* L, model::Widget& widget) { bindingOf(L).push(L, widget); }

WidgetBinding& bindingFor(lua_State* L) { return bindingOf(L); }

model::Widget* WidgetBinding::focusedField() const {
    // dynamic_cast rather than a type tag: WidgetEditBase is what both the line
    // and the box derive from, and "can this be typed into" is exactly the
    // question that inheritance answers.
    return dynamic_cast<model::WidgetEditBase*>(focused_) != nullptr ? focused_ : nullptr;
}

model::Widget* WidgetBinding::stockForm(std::string_view addonName) const {
    const auto it = stockForms_.find(std::string{addonName});
    return it == stockForms_.end() ? nullptr : it->second;
}

model::Widget* WidgetBinding::makeStateForm(model::Widget* main) {
    if (snapshot_ == nullptr)
        return nullptr;
    auto form = std::make_unique<model::WidgetForm>();
    form->Name = "stateMainForm";
    form->PickChildrenOnly = true;
    form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    stateForm_ = dynamic_cast<model::Widget*>(snapshot_->adopt(std::move(form)));
    if (stateForm_ != nullptr) {
        registry_->index(*stateForm_);
        if (main != nullptr) {
            // This form is freshly allocated and cannot already descend from main.
            static_cast<void>(registry_->reparent(*main, *stateForm_));
        }
    }
    return stateForm_;
}

std::vector<model::Widget*> WidgetBinding::stateForms() {
    auto forms = stateForm_ != nullptr ? WidgetRegistry::childrenOf(*stateForm_)
                                       : std::vector<model::Widget*>{};
    const auto append = [this, &forms](const QString& name) {
        if (!stockLoaded(name) || (clientInterfaceActive() && legacyClass(name)))
            return;
        const auto key = name.toStdString();
        auto* form = stockForm(key);
        if (form == nullptr)
            form = makeStockForm(key);
        if (form != nullptr && !std::ranges::contains(forms, form))
            forms.push_back(form);
    };
    for (const auto& peer : peers_)
        append(peer);
    for (const auto& addon : StockInterface::builtin().addons())
        append(addon.name);
    return forms;
}

model::Widget* WidgetBinding::makeStockForm(std::string_view addonName, QString* missing) {
    if (snapshot_ == nullptr)
        return nullptr;
    const QString name =
        QString::fromUtf8(addonName.data(), static_cast<qsizetype>(addonName.size()));
    const StockInterface& map = StockInterface::builtin();
    if (clientInterfaceActive() && legacyClass(name) && !isPeerAddon(name))
        return nullptr;
    const stock::Addon* const known = map.addon(name);
    // A name the client has no addon for -- and that no OTHER addon in this run
    // answers to either: the card says nil, and minting a window for it is how
    // a typo used to become a working window.
    if (known == nullptr && clientInterface_ == nullptr && !isPeerAddon(name)
        && stockPolicy_ != stock::Policy::Off && !map.empty())
        return nullptr;
    if (clientInterface_ != nullptr && !isPeerAddon(name)) {
        QString control;
        if (const auto* descriptor = clientInterface_->form(addonName, missing);
            descriptor != nullptr &&
            clientFormHasControls(*clientInterface_, *registry_, addonName, *descriptor, control)) {
            control.clear();
            auto* live = PreparedSandbox::takeForm(*snapshot_, *descriptor);
            if (live != nullptr) {
                live->Name = known == nullptr ? std::string(addonName) : known->formName.toStdString();
                if (known != nullptr && known->kind == stock::Kind::State)
                    live->Priority = known->priority;
                live->PickChildrenOnly = true;
                registry_->index(*live);
                if (stateForm_ != nullptr)
                    static_cast<void>(registry_->reparent(*live, *stateForm_));
                stockForms_.emplace(std::string(addonName), live);
                registerClientWidgets(*live, name);
                if (onClientForm_)
                    onClientForm_(addonName, *live);
                return live;
            }
        }
        if (missing != nullptr && !control.isEmpty())
            *missing = QStringLiteral(" (missing or incompatible control '%1')").arg(control);
    }
    if (known == nullptr && !isPeerAddon(name) && stockPolicy_ != stock::Policy::Off && !map.empty())
        return nullptr;
    auto form = std::make_unique<model::WidgetForm>();
    // The form's own name, which the prelude sets to the addon's name for all
    // but `Main` -- AddonBase.lua leaves MainAddonMainForm alone. An addon that
    // asks the form its name has to get the client's answer.
    form->Name = known == nullptr ? std::string{addonName} : known->formName.toStdString();
    // And the z-order the prelude stamps on it: AddonBase.lua computes
    // (N - i + 1) * 100 from its own list and calls SetPriority. An addon that
    // asks a stock form its priority -- to sit above or below it -- gets the
    // client's number rather than nothing.
    if (known != nullptr && known->kind == stock::Kind::State)
        form->Priority = known->priority;
    // It is somebody else's window: it exists, it is not on this addon's canvas
    // -- the run adopts it only so its lifetime is the run's, like every other
    // widget a script gets hold of. What it holds comes from the map, on the
    // first question about children.
    auto* const raw = dynamic_cast<model::Widget*>(snapshot_->adopt(std::move(form)));
    if (raw == nullptr)
        return nullptr;
    registry_->index(*raw, stateForm_);
    stockForms_.emplace(std::string{addonName}, raw);
    // A stand-in like its children: what the CLIENT'S form can answer is more
    // than a FormSafe's documented surface (its class system builds on it),
    // so it gets the stub wall too. This used to be the one stock widget that
    // was NOT in standIns_, and a method past FormSafe's set was an honest nil
    // -- which Healer turned into arithmetic on nil.
    standIns_.insert(raw);
    if (known != nullptr)
        stockPaths_.emplace(raw, known->formName);
    return raw;
}

void WidgetBinding::setClientInterface(io::ClientInterface* source,
                                       std::function<void(std::string_view, model::Widget&)> onForm) {
    clientInterface_ = source;
    onClientForm_ = std::move(onForm);
}

void WidgetBinding::registerClientWidgets(model::Widget& widget, const QString& addon) {
    if (!clientOwners_.emplace(&widget, addon).second)
        return;
    for (auto* child : WidgetRegistry::childrenOf(widget))
        registerClientWidgets(*child, addon);
}

QString WidgetBinding::clientOwner(const model::Widget& widget) const {
    const auto found = clientOwners_.find(&widget);
    return found == clientOwners_.end() ? QString{} : found->second;
}

void WidgetBinding::retireClientForm(const QString& addonName) {
    const auto found = stockForms_.find(addonName.toStdString());
    if (found == stockForms_.end() || clientOwner(*found->second).isEmpty())
        return;
    auto* const form = found->second;
    stockForms_.erase(found);
    // Put add-on attachments back under their creator before retiring the
    // stock tree. Their Lua identities and any descendants travel with them.
    std::vector<model::Widget*> stack{form};
    while (!stack.empty()) {
        const auto* current = stack.back();
        stack.pop_back();
        for (auto* child : WidgetRegistry::childrenOf(*current)) {
            if (clientOwner(*child) == addonName) {
                stack.push_back(child);
            } else if (auto* owner = registry_->ownerOf(*child); owner &&
                       clientOwner(*owner) != addonName && registry_->alive(*owner)) {
                static_cast<void>(registry_->reparent(*child, *owner));
            }
        }
    }
    const auto gone = registry_->destroy(*form);
    retireHandles(vmState_, gone);
    if (std::ranges::contains(gone, focused_))
        setFocused(nullptr);
    for (const auto* widget : gone)
        effects_->cancel(*widget);
}

void WidgetBinding::setStockAddonState(const QString& addonName, AddonState state) {
    if (state == AddonState::Loaded) {
        unloadedStock_.erase(addonName);
        if (clientInterface_ != nullptr && stockForm(addonName.toStdString()) == nullptr)
            static_cast<void>(makeStockForm(addonName.toStdString()));
    } else {
        unloadedStock_.insert(addonName);
        retireClientForm(addonName);
    }
    if (stockStateNotifier_)
        stockStateNotifier_(addonName, state);
}

void WidgetBinding::reloadStockAddon(const QString& addonName) {
    retireClientForm(addonName);
    setStockAddonState(addonName, AddonState::Loaded);
}

QString WidgetBinding::stockPathOf(const model::Widget& widget) const {
    const auto at = stockPaths_.find(&widget);
    return at == stockPaths_.end() ? QString() : at->second;
}

void WidgetBinding::materialiseStockChildren(model::Widget& widget, Recursion deep) {
    if (stockPolicy_ == stock::Policy::Off || snapshot_ == nullptr || !clientOwner(widget).isEmpty())
        return;
    const QString path = stockPathOf(widget);
    if (path.isEmpty())
        return;
    if (materialised_.insert(&widget).second) {
        const StockInterface& map = StockInterface::builtin();
        for (const QString& child : map.childrenOf(path)) {
            const QString name = child.mid(child.lastIndexOf(QLatin1Char('/')) + 1);
            // A name the addon already reached for through GetChildChecked is
            // there: minting a second widget with one name would make two
            // lookups of one child answer differently.
            if (findChild(*registry_, widget, name.toStdString(), false) != nullptr)
                continue;
            // makeStandInChild records the path itself now -- one writer.
            static_cast<void>(makeStandInChild(widget, name.toStdString()));
        }
    }
    if (deep == Recursion::One)
        return;
    // A recursive lookup asks about the whole subtree, so the whole subtree has
    // to be there. Bounded by the map: the largest captured form is a few
    // hundred names, and each is built once.
    for (model::Widget* child : WidgetRegistry::childrenOf(widget))
        if (child != nullptr)
            materialiseStockChildren(*child, Recursion::Deep);
}

bool WidgetBinding::isStockInterface(const model::Widget& widget) const {
    if (stockForms_.empty() || !clientOwner(widget).isEmpty())
        return false;
    // Up to the root: a stand-in child of a stand-in form is one too, and so is
    // everything a script then builds under it.
    for (const model::Widget* step = &widget; step != nullptr;) {
        if (std::ranges::any_of(stockForms_,
                                [step](const auto& entry) { return entry.second == step; }))
            return clientOwner(*step).isEmpty();
        const WidgetRegistry::Record* const record = registry_->find(*step);
        step = record == nullptr ? nullptr : record->parent;
    }
    return false;
}

std::unique_ptr<model::XdbObject> WidgetBinding::standInModelFor(const QString& apitype) {
    // apitype -> model tag: "PanelSafe" -> "WidgetPanel". WidgetSafe names no
    // concrete class; an unknown or unspellable class returns null and the
    // caller keeps its guess. createByTag itself refuses tags the model does
    // not know, so a walker typo cannot construct anything.
    constexpr qsizetype kSuffix = 4; // "Safe"
    if (apitype.size() <= kSuffix || !apitype.endsWith(QLatin1String("Safe")) ||
        apitype == QLatin1String("WidgetSafe"))
        return nullptr;
    return model::createByTag("Widget" + apitype.chopped(kSuffix).toStdString());
}

model::Widget* WidgetBinding::makeStandInChild(model::Widget& parent, std::string_view name) {
    if (snapshot_ == nullptr)
        return nullptr;
    // Where this child sits in the client's tree -- and, when a walk recorded
    // it, what CLASS the client's widget is. A mapped class gets the real
    // model type, and with it the real per-type methods through pushMetatable's
    // dispatch: a ScrollableContainerSafe stand-in answers GetElementCount for
    // real instead of through the wall. The shipped map is names-only until
    // the user walks the live client with scripts/walker-addon.
    const QString parentPath = stockPathOf(parent);
    const QString childPath =
        parentPath.isEmpty()
            ? QString()
            : parentPath + QLatin1Char('/') +
                  QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
    std::unique_ptr<model::XdbObject> made;
    if (!childPath.isEmpty())
        made = standInModelFor(StockInterface::builtin().classOf(childPath));
    // Control3DAddWidget3D.md names this exact child even in a names-only map.
    if (!made && name == "MainScreenControl3D" && &parent == stockForm("Main"))
        made = std::make_unique<model::WidgetControl3D>();
    auto* view = dynamic_cast<model::Widget*>(made.get());
    if (view == nullptr) {
        // A panel, because PanelSafe is the least surprising thing to hand
        // back: its methods are the WidgetSafe ones plus the panel's own, and
        // the API wall answers for anything past that.
        auto panel = std::make_unique<model::WidgetPanel>();
        view = panel.get();
        made = std::move(panel);
    }
    model::Widget& child = *view;
    child.Name = std::string{name};
    // Not visible, and this is a modelling decision rather than an oversight.
    //
    // The map records NAMES, not state: it knows the client has
    // ContextPlayerTrade/ParentForm and not whether a trade is open. A run is
    // one avatar standing still with nothing opened, so the honest answer to
    // "is the client's trade window on screen" is no -- and it is the answer
    // that lets an addon reach its "not trading" branch, which is the same
    // reasoning the empty queue libraries are answered by.
    //
    // Measured, not assumed: CrystaltoGold docks its panel to the trade window
    // when ParentForm:IsVisible() says the trade is open, and a visible-by-
    // default stand-in had it docking to a window nobody opened.
    child.Visible = false;
    auto* const raw = dynamic_cast<model::Widget*>(snapshot_->adopt(std::move(made)));
    if (raw == nullptr)
        return nullptr;
    registry_->index(*raw);
    if (!registry_->reparent(*raw, parent))
        return nullptr;
    standIns_.insert(raw);
    // The path travels with the widget, and it is recorded HERE rather than at
    // each minting site: a child minted straight from GetChildChecked used to
    // get no path, so ITS children could never materialise from the map.
    if (!childPath.isEmpty())
        stockPaths_.emplace(raw, childPath);
    return raw;
}

model::Widget* WidgetBinding::factoryCache() {
    if (factoryCache_ != nullptr)
        return factoryCache_;
    if (snapshot_ == nullptr)
        return nullptr;
    auto cache = std::make_unique<model::Widget>();
    // "Невидим, не имеет имени, недоступен для реакций, не участвует в обходе
    // дерева виджетов": it hangs off nothing, so no layout pass ever reaches
    // it and neither does GetWidgetCoreTree -- which is the whole point, since
    // what a script parks here must stop being drawn without being destroyed.
    cache->Name = "__WidgetCache";
    cache->Visible = false;
    model::Widget* const raw = dynamic_cast<model::Widget*>(snapshot_->adopt(std::move(cache)));
    if (raw == nullptr)
        return nullptr;
    registry_->index(*raw);
    factoryCache_ = raw;
    registry_->recordFor(*raw).internal = true;
    return raw;
}

WidgetBinding::WidgetBinding(LuaVm& vm, Stores stores)
    : vmState_(vm.state()), registry_(&stores.registry.get()), layout_(&stores.layout.get()),
      values_(&stores.textValues.get()), effects_(&stores.effects.get()),
      transforms_(&stores.transforms.get()), colours_(&stores.colours.get()),
      textures_(&stores.textures.get()), formats_(&stores.formats.get()) {
    lua_State* const L = vm.state();

    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kBindingKey);

    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, kMetaKey);

    // Weak values: a widget object nothing holds any more may be collected and
    // is simply rebuilt on the next lookup.
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "v");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    lua_setfield(L, LUA_REGISTRYINDEX, kCacheKey);

    // Screen geometry belongs with the layout the binding already owns, so it
    // is published here rather than from the host layer, which knows no window.
    lua_getglobal(L, "common");
    if (lua_istable(L, -1)) {
        lua_pushcfunction(L, hostPosConverterParams);
        lua_setfield(L, -2, "GetPosConverterParams");
        lua_pushcfunction(L, hostGetAddonMainForm);
        lua_setfield(L, -2, "GetAddonMainForm");
        // The stock addons themselves, over the same registry the forms come
        // from. Here rather than in the common host because they are questions
        // about the client's interface, and because this is the layer that can
        // be sure a binding exists to answer them.
        lua_pushcfunction(L, hostStateManagedAddons);
        lua_setfield(L, -2, "GetStateManagedAddons");
        lua_pushcfunction(L, hostStateManagedAddon<ManagedVerb::Load>);
        lua_setfield(L, -2, "StateLoadManagedAddon");
        lua_pushcfunction(L, hostStateManagedAddon<ManagedVerb::Unload>);
        lua_setfield(L, -2, "StateUnloadManagedAddon");
        lua_pushcfunction(L, hostStateManagedAddon<ManagedVerb::Reload>);
        lua_setfield(L, -2, "StateReloadManagedAddon");
    }
    lua_pop(L, 1);

    // ADDON_STATE_*. The docs name six states and no numbers, so the values are
    // ours -- distinct and stable, as with every other constant family the
    // emulator declares. Scripts compare against the names
    // (`addon.state == ADDON_STATE_NOT_LOADED`), which is all the card's own
    // example does.
    {
        int value = 0;
        for (const char* name : {"ADDON_STATE_NOT_INITED", "ADDON_STATE_NOT_LOADED",
                                 "ADDON_STATE_LOADING", "ADDON_STATE_LOADED",
                                 "ADDON_STATE_UNLOADING", "ADDON_STATE_RELOADING"})
            vm.declareGlobal(name, [current = value++](lua_State* state) {
                lua_pushinteger(state, current);
            });
    }

    // The placement enums scripts compare against. The numbers are ours (the
    // documentation corpus carries no engine values), but scripts use the
    // names, and every value the emulator reads or writes uses this same table.
    const auto declareConstant = [&vm](const char* name, int value) {
        vm.declareGlobal(name, [value](lua_State* state) { lua_pushinteger(state, value); });
    };
    using model::WidgetAlign;
    using model::WidgetSizing;
    declareConstant("WIDGET_ALIGN_LOW", std::to_underlying(WidgetAlign::WIDGET_ALIGN_LOW));
    declareConstant("WIDGET_ALIGN_HIGH", std::to_underlying(WidgetAlign::WIDGET_ALIGN_HIGH));
    declareConstant("WIDGET_ALIGN_CENTER", std::to_underlying(WidgetAlign::WIDGET_ALIGN_CENTER));
    declareConstant("WIDGET_ALIGN_BOTH", std::to_underlying(WidgetAlign::WIDGET_ALIGN_BOTH));
    declareConstant("WIDGET_ALIGN_LOW_ABS", std::to_underlying(WidgetAlign::WIDGET_ALIGN_LOW_ABS));
    declareConstant("WIDGET_SIZING_DEFAULT", std::to_underlying(WidgetSizing::WIDGET_SIZING_DEFAULT));
    declareConstant("WIDGET_SIZING_CHILDREN",
                    std::to_underlying(WidgetSizing::WIDGET_SIZING_CHILDREN));
    declareConstant("WIDGET_SIZING_INTERNAL",
                    std::to_underlying(WidgetSizing::WIDGET_SIZING_INTERNAL));

    // The blend modes SetBackgroundBlendEffect is handed. These numbers are NOT
    // ours: the call writes straight into WidgetLayer::BlendEffect, which is the
    // resource system's own enum (BlendEffectType.cs, value for value), so the
    // Lua family has to agree with it or a script would set a mode the canvas
    // would then draw as another. NB the docs' spelling of the third one is
    // BLEND_EFFECT_MUL where the resource enum reads MULTIPLY -- both are real,
    // in different places, and the Lua name is the one an addon writes.
    using model::BlendEffectType;
    using model::WidgetTextStyleAlign;
    for (const auto& [name, value] :
         std::initializer_list<std::pair<const char*, WidgetTextStyleAlign>>{
             {"ALIGNY_DEFAULT", WidgetTextStyleAlign::ALIGNY_DEFAULT},
             {"ALIGNY_TOP", WidgetTextStyleAlign::ALIGNY_TOP},
             {"ALIGNY_MIDDLE", WidgetTextStyleAlign::ALIGNY_MIDDLE},
             {"ALIGNY_BOTTOM", WidgetTextStyleAlign::ALIGNY_BOTTOM}})
        declareConstant(name, std::to_underlying(value));
    for (const auto& [name, value] :
         std::initializer_list<std::pair<const char*, BlendEffectType>>{
             {"BLEND_EFFECT_ALPHABLND", BlendEffectType::BLEND_EFFECT_ALPHABLND},
             {"BLEND_EFFECT_HIGHLIGHT", BlendEffectType::BLEND_EFFECT_HIGHLIGHT},
             {"BLEND_EFFECT_ADD", BlendEffectType::BLEND_EFFECT_ADD},
             {"BLEND_EFFECT_MUL", BlendEffectType::BLEND_EFFECT_MULTIPLY},
             {"BLEND_EFFECT_REPLACE", BlendEffectType::BLEND_EFFECT_REPLACE}})
        declareConstant(name, std::to_underlying(value));

    // Which addon made a widget. TWO families for one set of three things: the
    // docs write ENUM_ADDON_TYPE_* where GetAddonType reports one and plain
    // ADDON_TYPE_* where GetActiveChildrenRects takes one. Both are real names
    // an addon may write, and they MUST carry the same numbers -- a script that
    // excluded ADDON_TYPE_USER from a walk over widgets that report
    // ENUM_ADDON_TYPE_USER would otherwise exclude nothing.
    int addonType = 0;
    for (const char* const suffix : {"NONE", "USER", "PROTECTED"}) {
        declareConstant((std::string("ADDON_TYPE_") + suffix).c_str(), addonType);
        declareConstant((std::string("ENUM_ADDON_TYPE_") + suffix).c_str(), addonType);
        ++addonType;
    }
}

model::Widget* WidgetBinding::elementParentChain(model::Widget& element) {
    model::Widget* const container = registry_->containerOf(element);
    if (container == nullptr || snapshot_ == nullptr)
        return nullptr;
    const auto mintPanel = [this]() -> model::Widget* {
        // Nameless on purpose: the client's internals have no name an addon
        // ever finds, and inventing one would make it findable.
        return dynamic_cast<model::Widget*>(snapshot_->adopt(std::make_unique<model::WidgetPanel>()));
    };
    model::Widget*& area = elementAreas_[container];
    if (area == nullptr) {
        area = mintPanel();
        if (area == nullptr)
            return nullptr;
        registry_->index(*area);
        registry_->linkInternal(*area, *container);
        areaContainer_[area] = container;
    }
    model::Widget*& slot = slotsByArea_[area][&element];
    if (slot == nullptr) {
        slot = mintPanel();
        if (slot == nullptr)
            return nullptr;
        registry_->index(*slot);
        registry_->linkInternal(*slot, *area);
        slotElement_[slot] = &element;
    }
    return slot;
}

std::vector<model::Widget*> WidgetBinding::wrappedElements(const model::Widget& widget) const {
    if (const auto slot = slotElement_.find(&widget); slot != slotElement_.end()) {
        // Only while the wrapped widget still IS an element: a released row
        // left its slot behind, and the slot must not keep answering for it.
        const auto area = areaContainer_.find(registry_->ownerOf(widget));
        if (area != areaContainer_.end() && area->second == registry_->containerOf(*slot->second))
            return {slot->second};
        return {};
    }
    if (const auto area = areaContainer_.find(&widget); area != areaContainer_.end()) {
        const std::span<model::Widget* const> held = registry_->elementsOf(*area->second);
        return {held.begin(), held.end()};
    }
    return {};
}

void WidgetBinding::retireHandles(lua_State* L, std::span<const model::Widget* const> gone) {
    lua_getfield(L, LUA_REGISTRYINDEX, kCacheKey);
    if (std::ranges::contains(gone, projectionControl_))
        projectionControl_ = nullptr;
    for (const model::Widget* const widget : gone) {
        const WidgetRegistry::Record* const record = registry_->find(*widget);
        if (record == nullptr)
            continue;
        // The record's ADDRESS is the cache key (push() below); const_cast
        // only reconstitutes the pointer value lua_pushlightuserdata wants
        // (см. docs/guideline-exceptions.md#15).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto* const key = const_cast<WidgetRegistry::Record*>(record);
        lua_pushlightuserdata(L, key);
        lua_rawget(L, -2);
        if (!lua_isnil(L, -1)) {
            pushDeadMetatable(L);
            lua_setmetatable(L, -2);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

void WidgetBinding::push(lua_State* L, model::Widget& widget) {
    WidgetRegistry::Record& record = registry_->recordFor(widget);
    if (isFactoryCache(widget)) {
        // Reusing a Lua handle would bypass __eq on successive lookups.
        // Each handle refers to the same permanent, internal cache record.
        new (lua_newuserdata(L, sizeof(Handle))) Handle{.record = &record};
        pushFactoryCacheMetatable(L);
        lua_setmetatable(L, -2);
        return;
    }

    lua_getfield(L, LUA_REGISTRYINDEX, kCacheKey);
    lua_pushlightuserdata(L, &record);
    lua_rawget(L, -2);
    if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return;
    }
    lua_pop(L, 1);

    new (lua_newuserdata(L, sizeof(Handle))) Handle{.record = &record};
    // A widget can reach here already dead -- a queued event's payload named
    // it, and it was destroyed before the delivery. Its FIRST handle must be
    // born retired, or it would carry a live method table no retirement ever
    // visits (this was most of Healer's residue).
    if (record.alive)
        pushMetatable(L, widget);
    else
        pushDeadMetatable(L);
    lua_setmetatable(L, -2);

    lua_pushlightuserdata(L, &record);
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    lua_remove(L, -2);
}

model::Widget& WidgetBinding::check(lua_State* L, int index) { return checkWidget(L, index); }

model::WidgetControl3D& WidgetBinding::checkControl3D(lua_State* L, int index) {
    if (auto* control = dynamic_cast<model::WidgetControl3D*>(&checkWidget(L, index)))
        return *control;
    luaL_argerror(L, index, "Control3DSafe expected");
    std::unreachable();
}

void WidgetBinding::pushDescriptor(lua_State* L, model::Widget& templateWidget) {
    new (lua_newuserdata(L, sizeof(DescHandle))) DescHandle{.templateWidget = &templateWidget};
    pushDescMetatable(L);
    lua_setmetatable(L, -2);
}

} // namespace aoui::emu
