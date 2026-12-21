#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_social.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/text_values.h"
#include "emu/transforms.h"
#include "emu/widget_registry.h"
#include "emu/world_roster.h"
#include "emu/world_social.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum SocialList;

constexpr std::array kColumns{"Online", "Name", "Level", "Location", "Comment"};
constexpr std::array kPageButtons{"ButtonScrollLeftDouble", "ButtonScrollLeft", "ButtonScrollRight",
                                  "ButtonScrollRightDouble"};
constexpr std::array kHeadings{"Status", "Name", "Lvl", "Location", "Comment"};
static_assert(kColumns.size() == kHeadings.size());
constexpr float kHeaderWidth = 300.0F;
constexpr float kFilterWidth = 250.0F;
// Leave room for the best-friend star before the name and the class column after it.
constexpr float kFriendNameLeft = 110.0F;
constexpr float kFriendNameWidth = 150.0F;
constexpr int kDialogPriority = 1000;

enum class PageMove : std::uint8_t { First, Previous, Next, Last };

void enable(Widget* widget, bool enabled, WidgetRegistry& registry) {
    if (widget != nullptr && widget->Enabled.value_or(true) != enabled) {
        widget->Enabled = enabled;
        registry.touch();
    }
}

void variant(Widget* button, int value, WidgetRegistry& registry) {
    if (button != nullptr && registry.variantOf(*button) != value)
        registry.setVariant(*button, value);
}
} // namespace

void ClientHud::setupSocial(Widget& form) {
    auto* const main = window(Window::Social);
    socialList_ = Friends;
    socialPanels_ = {};
    socialRemoval_.reset();
    showOffline_ = true;
    socialDialog_ = at(&form, {"AddRemovePanel"});
    socialField_ = at(socialDialog_, {"EditlinePanel", "Editline"});
    if (socialDialog_)
        socialDialog_->Priority = kDialogPriority;
    if (auto* header = at(socialDialog_, {"Header"}))
        header->Placement.X = {.Align = model::WidgetAlign::WIDGET_ALIGN_CENTER,
                               .Size = kHeaderWidth};
    const auto centreButton = [](Widget* widget) {
        if (auto* button = dynamic_cast<model::WidgetButton*>(widget))
            button->TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_MIDDLE;
    };
    centreButton(at(socialDialog_, {"Confirm"}));
    centreButton(at(socialDialog_, {"Decline"}));
    action(at(socialDialog_, {"Confirm"}), Control::SocialAccept);
    for (const auto* name : {"Decline", "Cross"})
        action(at(socialDialog_, {name}), Control::SocialCancel);
    textValue(at(main, {"WindowHeader", "HeaderText"}), caption("Friends and ignore list"),
              QStringLiteral("window_header"));
    auto* const tabs = at(main, {"TabsPanel"});
    for (const auto* name : {"TabReferals", "TabMentor", "TabApprentices"})
        show(at(tabs, {name}), false);
    for (const auto list : {Friends, Ignored}) {
        const auto i = std::to_underlying(list);
        const bool friends = list == Friends;
        auto& panel = socialPanels_.at(i);
        panel.root = at(main, {friends ? "FriendsPanel" : "IgnorPanel"});
        socialTabs_.at(i) = at(tabs, {friends ? "TabFriends" : "TabIgnor"});
        action(socialTabs_.at(i), Control::SocialTab, i);
        centreButton(socialTabs_.at(i));
        if (panel.root)
            for (auto* child : WidgetRegistry::childrenOf(*panel.root))
                centreButton(child);
        // AddIrnor is the spelling in the installed form.
        action(at(panel.root, {friends ? "AddFriend" : "AddIrnor"}), Control::SocialAdd);
        action(at(panel.root, {friends ? "RemoveFriend" : "RemoveIgnor"}), Control::SocialRemove);
        const auto heading = [this, &panel](const char* column, const char* title) {
            auto* const header = at(panel.root, {"SortPanel", column});
            markup(
                at(header, {"SortButton"}),
                QStringLiteral("<body alignx='center' aligny='middle' color='0xffffde9f'>%1</body>")
                    .arg(caption(title).toHtmlEscaped()));
            return header;
        };
        for (const auto& [index, column] : std::views::enumerate(kColumns))
            action(heading(column, kHeadings.at(static_cast<std::size_t>(index))),
                   Control::SocialSort, static_cast<int>(index));
        heading("Class", "Class");
        show(at(panel.root, {"SortPanel", "Class", "SortArrow"}), false);
        for (const auto& [index, button] : std::views::enumerate(kPageButtons))
            action(at(panel.root, {"PageSelectionPanel", button}), Control::SocialPage,
                   static_cast<int>(index));
        auto* const plates = at(panel.root, {"Plates"});
        for (auto&& [index, row] : std::views::enumerate(panel.rows)) {
            row =
                at(plates, {std::format("{}Plate{:02}", friends ? "Friend" : "Ignor", index + 1)});
            action(row, Control::SocialRow, static_cast<int>(index));
            action(at(row, {"SendMessage"}), Control::SocialWhisper, static_cast<int>(index));
            for (const auto* name : {"ClassIcon", "SexIcon", "MoodIcon", "SendRevivalScroll"})
                show(at(row, {name}), false);
            if (auto* name = at(row, {"Name"}); name && friends) {
                name->Placement.X.Pos = kFriendNameLeft;
                name->Placement.X.Size = kFriendNameWidth;
            }
        }
    }
    auto* const friends = socialPanels_.front().root;
    if (auto* filter = at(friends, {"ShowOfflinePanel"})) {
        filter->Placement.X = {.Align = model::WidgetAlign::WIDGET_ALIGN_HIGH,
                               .Size = kFilterWidth};
        text(at(filter, {"Label"}), caption("Show offline friends"));
        action(filter, Control::SocialOffline);
    }
    action(at(friends, {"Teleport"}), Control::SocialVisit);
    action(at(friends, {"Return"}), Control::SocialReturn);
}

void ClientHud::updateSocial() {
    if (!shown(window(Window::Social))) {
        if (shown(socialDialog_) || editingSocialName())
            closeSocialInput();
        return;
    }
    // A Lua addon may hide the dialog directly while the edit line owns keyboard input.
    if (editingSocialName() && !shown(socialField_))
        closeSocialInput();
    const auto& world = *run_->world();
    const auto& social = world.social();
    auto& registry = run_->binding().registry();
    const auto tab = std::to_underlying(socialList_);
    auto& panel = socialPanels_.at(tab);
    const bool friends = socialList_ == Friends;
    selectTabs(socialTabs_, tab);
    show(socialPanels_.front().root, friends);
    show(socialPanels_.back().root, !friends);
    // A tick with no list or display change need not sort the same names again.
    if (panel.revision == social.revision())
        return;
    panel.revision = social.revision();
    const auto& entries = social.list(socialList_);
    // Sorting the world's own entries would change the ObjectIds held by Lua.
    std::vector<const FixtureSocialEntry*> visible;
    visible.reserve(entries.size());
    std::size_t online = 0;
    for (const auto& entry : entries) {
        if (entry.logged)
            ++online;
        if (!friends || showOffline_ || entry.logged)
            visible.push_back(&entry);
    }
    if (panel.sort) {
        using enum SocialPanel::Sort;
        const auto less = [&panel](const FixtureSocialEntry* left, const FixtureSocialEntry* right) {
            if (panel.descending)
                std::swap(left, right);
            switch (*panel.sort) {
            case Online:
                return left->logged > right->logged;
            case Name:
                return left->name < right->name;
            case Level:
                return left->level < right->level;
            case Location:
                return left->zoneName < right->zoneName;
            case Comment:
                return left->description < right->description;
            }
            return false;
        };
        std::ranges::stable_sort(visible, less);
    }
    for (const auto& [index, column] : std::views::enumerate(kColumns)) {
        auto* const arrow = at(panel.root, {"SortPanel", column, "SortArrow"});
        const bool active = panel.sort && std::cmp_equal(std::to_underlying(*panel.sort), index);
        show(arrow, active);
        if (active && live(arrow))
            run_->binding().transforms().setRotation(
                *arrow, panel.descending ? std::numbers::pi_v<float> : 0.0F);
    }
    panel.lastPage = visible.empty() ? 0 : (visible.size() - 1) / panel.kRows;
    panel.page = std::min(panel.page, panel.lastPage);
    auto* const pages = at(panel.root, {"PageSelectionPanel"});
    text(at(pages, {"Page"}),
         QStringLiteral("%1 / %2").arg(panel.page + 1).arg(panel.lastPage + 1));
    for (const auto& [index, button] : std::views::enumerate(kPageButtons))
        enable(at(pages, {button}),
               std::cmp_less(index, std::to_underlying(PageMove::Next))
                   ? panel.page > 0
                   : panel.page < panel.lastPage,
               registry);

    bool selected = false;
    for (const auto& [index, row] : std::views::enumerate(panel.rows)) {
        const auto slot = static_cast<std::size_t>(index);
        const auto* item = atOrNull(visible, panel.page * panel.kRows + slot);
        show(row, item != nullptr);
        auto& name = panel.names.at(slot);
        if (!item) {
            name.clear();
            continue;
        }
        const auto& entry = **item;
        name = entry.name;
        const bool active = !name.isEmpty() && name == panel.selected;
        selected = selected || active;
        variant(at(row, {"Button"}), active ? 1 : 0, registry);
        text(at(row, {"Name"}), name);
        text(at(row, {"Comment"}), entry.description);
        if (!friends)
            continue;
        show(at(row, {"Online"}), entry.logged);
        show(at(row, {"Star"}), entry.bestFriend);
        show(at(row, {"SendMessage"}), entry.logged);
        const auto id = world.roster().uniqueUnitNamed(name);
        const auto* unit = id ? world.roster().find(*id) : nullptr;
        text(at(row, {"Class"}), unit ? unit->unit.classLabel : QStringLiteral("—"));
        text(at(row, {"Level"}), QString::number(entry.level));
        text(at(row, {"Location"}), entry.logged ? entry.zoneName : caption("Offline"));
    }
    if (!selected)
        panel.selected.clear();
    enable(at(panel.root, {friends ? "RemoveFriend" : "RemoveIgnor"}), selected, registry);
    if (friends) {
        variant(at(panel.root, {"ShowOfflinePanel", "Checkbox"}), showOffline_ ? 1 : 0, registry);
        text(at(panel.root, {"Counters", "Label"}),
             caption("Online: %1 / %2").arg(online).arg(entries.size()));
        const auto entry = selected ? social.find(Friends, panel.selected) : std::nullopt;
        enable(at(panel.root, {"Teleport"}), entry && canVisitBestFriend(social, entry), registry);
        enable(at(panel.root, {"Return"}), social.awayAtBestFriend(), registry);
    }
    if (socialRemoval_ && !social.find(socialList_, *socialRemoval_))
        closeSocialInput();
}

bool ClientHud::socialInputOpen() const {
    return shown(socialDialog_) && !shown(dialog_);
}

bool ClientHud::editingSocialName() const {
    return live(socialField_) && run_->focusedWidget() == socialField_;
}

void ClientHud::openSocialInput(Control operation) {
    if (!live(socialDialog_) || !live(socialField_))
        return;
    const auto& selected = socialPanels_.at(std::to_underlying(socialList_)).selected;
    const bool remove = operation == Control::SocialRemove;
    if (remove && (selected.isEmpty() || !run_->world()->social().find(socialList_, selected)))
        return;
    socialRemoval_ = remove ? std::optional{selected} : std::nullopt;
    const bool friends = socialList_ == Friends;
    const auto title =
        remove ? (friends ? caption("Remove friend") : caption("Remove from ignore list"))
               : (friends ? caption("Add friend") : caption("Ignore"));
    markup(at(socialDialog_, {"Header", "Label"}),
           QStringLiteral("<body alignx='center' aligny='middle' color='0xffffde9f'>%1</body>")
               .arg(title.toHtmlEscaped()));
    text(at(socialDialog_, {"Body"}), remove ? caption("Remove %1 from the list?").arg(selected)
                                             : caption("Enter the character's name."));
    show(at(socialDialog_, {"EditlinePanel"}), !remove);
    show(socialDialog_, true);
    auto& binding = run_->binding();
    binding.textValues().set(*socialField_, {}, {});
    binding.registry().setCursorPos(*socialField_, 0);
    binding.setFocused(remove ? nullptr : socialField_);
}

void ClientHud::closeSocialInput() {
    socialRemoval_.reset();
    show(socialDialog_, false);
    if (editingSocialName())
        run_->binding().setFocused(nullptr);
    flushVisibility();
}

void ClientHud::acceptSocialInput() {
    if (!socialInputOpen() || !live(socialField_))
        return;
    auto& world = *run_->world();
    const auto list = socialList_;
    const auto name =
        socialRemoval_
            ? *socialRemoval_
            : run_->binding().textValues().value(*socialField_, {}).value_or(QString{}).trimmed();
    const auto entry = world.social().find(list, name);
    if (!socialRemoval_ && (name.isEmpty() || name == world.avatar().name || entry)) {
        text(at(socialDialog_, {"Body"}),
             entry ? caption("Already on this list.") : caption("Enter another character's name."));
        return;
    }
    const bool remove = socialRemoval_.has_value();
    closeSocialInput();
    if (remove) {
        if (const auto current = world.social().find(list, name))
            world.removeSocialEntry(list, *current);
    } else {
        world.addSocialEntry(list, name);
    }
    updateSocial();
    flushVisibility();
}

bool ClientHud::socialClick(Button button) {
    auto& panel = socialPanels_.at(std::to_underlying(socialList_));
    auto& world = *run_->world();
    switch (button.control) {
    case Control::SocialTab:
        socialList_ = static_cast<SocialList>(button.index);
        break;
    case Control::SocialRow:
    case Control::SocialWhisper: {
        const auto* name = atOrNull(panel.names, button.index);
        if (!name || name->isEmpty() || !world.social().find(socialList_, *name))
            return false;
        panel.selected = *name;
        if (button.control == Control::SocialWhisper) {
            // The row stays selected even when the chat addon is unloaded.
            static_cast<void>(openChat(QStringLiteral("/w %1 ").arg(*name)));
        }
        break;
    }
    case Control::SocialSort: {
        const auto column = static_cast<SocialPanel::Sort>(button.index);
        panel.descending = panel.sort == column && !panel.descending;
        panel.sort = column;
        panel.page = 0;
        break;
    }
    case Control::SocialOffline:
        showOffline_ = !showOffline_;
        panel.page = 0;
        break;
    case Control::SocialPage:
        switch (static_cast<PageMove>(button.index)) {
        case PageMove::First:
            panel.page = 0;
            break;
        case PageMove::Previous:
            if (panel.page > 0)
                --panel.page;
            break;
        case PageMove::Next:
            panel.page = std::min(panel.page + 1, panel.lastPage);
            break;
        case PageMove::Last:
            panel.page = panel.lastPage;
            break;
        }
        break;
    case Control::SocialAdd:
    case Control::SocialRemove:
        openSocialInput(button.control);
        return true;
    case Control::SocialAccept:
        acceptSocialInput();
        return true;
    case Control::SocialCancel:
        closeSocialInput();
        return true;
    case Control::SocialVisit:
        if (const auto entry = world.social().find(Friends, panel.selected))
            visitBestFriend(world, entry);
        break;
    case Control::SocialReturn:
        returnFromBestFriend(world);
        break;
    default:
        return false;
    }
    socialPanels_.at(std::to_underlying(socialList_)).revision.reset();
    updateSocial();
    return true;
}

} // namespace aoui::emu
