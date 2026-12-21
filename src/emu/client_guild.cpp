#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <numbers>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/text_values.h"
#include "emu/transforms.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_guild.h"
#include "io/client_interface.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr float kTabWidth = 160.0F;
constexpr float kDetailWidth = 504.0F;
constexpr float kLoyaltyWidth = 96.0F;
constexpr int kDialogPriority = 1000;
constexpr std::array kArticles{GuildText::Description, GuildText::Message};
// The stock row reserves a small cell for tabards. Use it for online status,
// and the last-login column for notes (the fixture carries no login dates).
struct Column {
    const char* name;
    const char* title;
    bool (*less)(const FixtureGuildMember&, const FixtureGuildMember&);
};

using Member = FixtureGuildMember;
constexpr std::array kColumns{
    Column{.name = "Name",
           .title = "Name",
           .less = [](const Member& a, const Member& b) { return a.name < b.name; }},
    Column{.name = "Class",
           .title = "Class",
           .less = [](const Member& a, const Member& b) { return a.className < b.className; }},
    Column{.name = "Level",
           .title = "Lvl",
           .less = [](const Member& a, const Member& b) { return a.level < b.level; }},
    Column{.name = "Tabard",
           .title = "On",
           .less = [](const Member& a, const Member& b) { return a.online() > b.online(); }},
    Column{.name = "Rank",
           .title = "Rank",
           .less = [](const Member& a, const Member& b) { return a.rank < b.rank; }},
    Column{.name = "Authority",
           .title = "Authority",
           .less = [](const Member& a,
                      const Member& b) { return a.authority.total < b.authority.total; }},
    Column{.name = "Loyalty",
           .title = "Loyalty",
           .less = [](const Member& a, const Member& b) { return a.loyalty < b.loyalty; }},
    Column{.name = "Location",
           .title = "Location",
           .less =
               [](const Member& a, const Member& b) {
                   return a.online() != b.online() ? a.online()
                                                   : a.online() && a.zoneName < b.zoneName;
               }},
    Column{.name = "LastTime",
           .title = "Note",
           .less = [](const Member& a, const Member& b) { return a.description < b.description; }},
};

void span(Widget* widget, float inset = 0.0F) {
    if (widget)
        widget->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = inset, .HighPos = inset};
}

[[nodiscard]] QString rankName(const GuildWorld& guild, const FixtureGuildMember& member) {
    const auto* rank = guild.rank(member.rank);
    return rank ? rank->name : QString{};
}

[[nodiscard]] const char* articleName(GuildText field) {
    return field == GuildText::Description ? "Overview" : "MOTD";
}

[[nodiscard]] QString heading(const QString& title) {
    return QStringLiteral("<body alignx='center' aligny='middle' color='0xffffde9f'>%1</body>")
        .arg(title.toHtmlEscaped());
}
} // namespace

void ClientHud::setupGuild(Widget& form) {
    if (guild_.popup)
        closePopup();
    guild_ = {};
    auto* const main = window(Window::Guild);
    guild_.info = at(main, {"GuildInfo"});
    guild_.members = at(main, {"GuildMembers"});
    guild_.plate = at(&form, {"MemberPlate"});
    guild_.dialog = at(&form, {"MemberDescriptionPanel"});
    for (auto* child : WidgetRegistry::childrenOf(*main))
        if (!child->Name.empty() && child->Name != "GoldenCorner" && child->Name != "WindowHeader")
            show(child, false);
    textValue(at(main, {"WindowHeader", "HeaderText"}), caption("Guild"),
              QStringLiteral("window_header"));
    if (auto* description = find(at(main, {"GuildInfoNoGuild"}), "Description")) {
        description->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 60.0F};
        markup(description, heading(caption("You are not in a guild.")));
    }

    // The guild strip is empty in build 630. Use the same bottom tabs as ContextSocial.
    auto* const tabs = dynamic_cast<model::WidgetScrollableContainer*>(at(main, {"Tabs"}));
    const auto* tab = at(source_->form("ContextSocial"), {"MainPanel", "TabsPanel", "TabFriends"});
    if (!tab)
        tab = at(guild_.members, {"Recruit"});
    if (tabs && tab) {
        tabs->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 2 * kTabWidth};
        tabs->border = {};
        tabs->widgetsArrangement = model::WidgetsArrangement::WIDGETS_ARRANGEMENT_L2R;
        tabs->elementsInterval = 0;
        for (auto&& [index, button] : std::views::enumerate(guild_.tabs)) {
            button =
                copy(*tabs, *tab, index == 0 ? "TabInfo" : "TabMembers", ChildPlacement::Element);
            if (!button)
                continue;
            button->Placement.X.Size = kTabWidth;
            button->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
            action(button, Control::GuildTab, static_cast<int>(index));
            markup(button, heading(index == 0 ? caption("Overview") : caption("Members")));
        }
    }

    show(at(guild_.info, {"Buttons"}), false);
    auto* const plate = at(guild_.info, {"MainPlate"});
    auto* const details = at(plate, {"DetailedInfoPlate", "Content"});
    for (const auto* name : {"Buffs", "Resources", "GuildHeraldicPlaceholder"})
        show(at(details, {name}), false);
    for (const auto* name : {"Guild", "Personal"}) {
        auto* const part = at(details, {name});
        if (!part)
            continue;
        const bool personal = part->Name == "Personal";
        part->Placement.X = {.Align = personal ? WIDGET_ALIGN_HIGH : WIDGET_ALIGN_LOW,
                             .Size = kDetailWidth};
        auto* const title = at(part, {"Header", personal ? "PersonalInfoLabel" : "GuildInfoLabel"});
        span(title);
        markup(title,
               heading(personal ? caption("Your contribution") : caption("Guild information")));
        if (const auto* body = at(part, {"Body"}))
            for (auto* line : WidgetRegistry::childrenOf(*body))
                span(line, 12.0F);
    }
    show(find(details, "GuildInfoTabard"), false);
    show(find(details, "GuildInfoFormationDate"), false);
    if (auto* count = find(details, "GuildInfoMembers"))
        count->Placement.Y.Pos = 37.0F;
    if (auto* count = find(details, "GuildInfoOnline"))
        count->Placement.Y.Pos = 67.0F;
    for (const auto field : kArticles) {
        auto* const article = find(plate, articleName(field));
        auto* const header = at(article, {"Header", "Label"});
        span(header, 60.0F);
        markup(header, heading(field == GuildText::Message ? caption("Guild news")
                                                           : caption("Description")));
        action(at(article, {"Header", "ButtonEdit"}), Control::GuildEdit, static_cast<int>(field));
        action(at(article, {"Header", "ButtonSave"}), Control::GuildSave, static_cast<int>(field));
        // TextContainer has no imported format in this build. Keep its content frame.
        if (auto* body = at(article, {"Body", "Label", "Content"})) {
            auto* const value = label(*body, "Text");
            value->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
            value->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
            value->TextStyle.multiline = true;
            value->TextStyle.wrapText = true;
        }
    }

    auto* const list = guild_.members;
    for (const auto* name : {"Recruit", "Kick", "ReassignLeader"})
        show(at(list, {name}), false);
    if (auto* content = at(list, {"Container", "Content"}))
        content->TransparentInput = true;
    for (const auto& [index, column] : std::views::enumerate(kColumns)) {
        auto* const header = at(list, {"SortPanel", column.name});
        markup(at(header, {"SortButton"}), heading(caption(column.title)));
        action(header, Control::GuildSort, static_cast<int>(index));
    }
    if (auto* filter = at(list, {"ShowOfflineCheckbox"}))
        filter->Placement.X.HighPos = 201.0F;
    action(at(list, {"ShowOfflineCheckbox"}), Control::GuildOffline);
    action(at(list, {"ShowOfflineLabel"}), Control::GuildOffline);
    text(at(list, {"ShowOfflineLabel"}), caption("Show offline"));
    auto* const note = label(*list, "SelectedNote");
    note->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 18.0F, .HighPos = 240.0F};
    note->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 5.0F, .Size = 22.0F};

    guild_.dialog->Priority = kDialogPriority;
    if (auto* header = at(guild_.dialog, {"Header"}))
        header->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 320.0F};
    action(at(guild_.dialog, {"Confirm"}), Control::GuildSave, static_cast<int>(GuildText::Member));
    for (const auto* name : {"Decline", "Cross"})
        action(at(guild_.dialog, {name}), Control::GuildCancel);
    markup(at(guild_.dialog, {"Confirm"}), heading(caption("Save")));
    markup(at(guild_.dialog, {"Decline"}), heading(caption("Cancel")));
}

void ClientHud::updateGuild() {
    auto* const main = window(Window::Guild);
    if (!shown(main)) {
        if (guild_.editing)
            closeGuildInput();
        if (guild_.popup)
            closePopup();
        return;
    }
    const auto& guild = run_->world()->guild();
    if (guild_.editing && (!shown(guild_.field) || !guild.canEdit(*guild_.editing)))
        closeGuildInput();
    if (guild_.revision == guild.revision())
        return;
    guild_.revision = guild.revision();
    const bool exists = guild.guild().exists;
    show(at(main, {"GuildInfoNoGuild"}), !exists);
    show(at(main, {"Tabs"}), exists);
    show(guild_.info, exists && !guild_.roster);
    show(guild_.members, exists && guild_.roster);
    if (!exists)
        return;
    selectTabs(guild_.tabs, guild_.roster ? 1 : 0);
    if (guild_.roster)
        updateGuildMembers();
    else
        updateGuildInfo();
}

void ClientHud::updateGuildInfo() {
    const auto& guild = run_->world()->guild();
    const auto& data = guild.guild();
    auto* const plate = at(guild_.info, {"MainPlate"});
    auto* const common = at(plate, {"CommonInfoPlate"});
    auto* const name = at(common, {"Name"});
    span(name);
    markup(name, heading(data.name));
    for (const auto field : kArticles) {
        auto* const article = find(plate, articleName(field));
        const bool editing = guild_.editing == field;
        show(at(article, {"Header", "ButtonEdit"}), !guild_.editing && guild.canEdit(field));
        show(at(article, {"Header", "ButtonSave"}), editing);
        show(at(article, {"Body", "Edit"}), editing);
        show(at(article, {"Body", "Label"}), !editing);
        text(at(article, {"Body", "Label", "Content", "Text"}),
             field == GuildText::Message ? data.message : data.description);
    }
    auto* const content = at(common, {"Content"});
    const auto progress = [this, content](const char* key, const QString& title, int level,
                                          int points, int low, int high) {
        auto* const line = at(content, {key});
        for (const auto* hidden : {"Season", "Secure", "ContextBuy", "NextRewardPlate", "Percent"})
            show(at(line, {hidden}), false);
        auto* const bar = at(line, {"GaugePanel"});
        show(at(bar, {"Bonus"}), false);
        // Both client gauges have 37 units of padding at either end.
        constexpr float barWidth = 780.0F;
        constexpr float padding = 37.0F;
        if (bar)
            bar->Placement.X = {.Align = WIDGET_ALIGN_HIGH, .Size = barWidth + 2 * padding};
        const double ratio =
            high > low ? (static_cast<double>(points) - low) / (static_cast<double>(high) - low)
                       : 0;
        if (auto* fill = at(bar, {"Gauge"}))
            fill->Placement.X.Size = barWidth * static_cast<float>(std::clamp(ratio, 0.0, 1.0));
        auto* const label = at(line, {"Level"});
        if (label)
            label->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Size = 160.0F};
        markup(label, heading(title.arg(level)));
        auto* const value = at(line, {"Authority"});
        if (value && bar)
            value->Placement.X = bar->Placement.X;
        show(value, true);
        markup(value, heading(QStringLiteral("%1 / %2").arg(points).arg(high)));
    };
    const auto& season = data.season;
    progress("SeasonAuthority", caption("Season level %1"), season.level, season.authority,
             season.minAuthority, season.maxAuthority);
    progress("Authority", caption("Guild level %1"), data.level, data.progress.authority,
             data.progress.minAuthority, data.progress.maxAuthority);

    auto* const details = at(plate, {"DetailedInfoPlate", "Content"});
    const auto leader = guild.leader();
    text(find(details, "GuildInfoLeader"),
         caption("Leader: %1").arg(leader ? guild.at(*leader)->name : QString{}));
    text(find(details, "GuildInfoMembers"),
         caption("Members: %1 / %2").arg(guild.memberCount()).arg(data.membersLimit));
    text(find(details, "GuildInfoOnline"),
         caption("Online: %1")
             .arg(std::ranges::count_if(data.members, &FixtureGuildMember::online)));
    const auto avatar = guild.avatarMember();
    show(at(details, {"Personal"}), avatar.has_value());
    if (avatar) {
        const auto& me = *guild.at(*avatar);
        text(find(details, "PersonalInfoRank"), caption("Rank: %1").arg(rankName(guild, me)));
        text(find(details, "PersonalInfoJoinDate"), caption("Loyalty: %1%").arg(me.loyalty));
        text(find(details, "PersonalInfoInfluence"),
             caption("Authority: %1").arg(me.authority.total));
        text(find(details, "PersonalInfoPvp"), caption("Fame: %1").arg(me.fame.total));
    }
}

void ClientHud::updateGuildMembers() {
    const auto& guild = run_->world()->guild();
    const auto& binding = run_->binding();
    auto& registry = binding.registry();
    auto* const list = guild_.members;
    auto* const container = at(list, {"Container"});
    if (!live(container) || !live(guild_.plate))
        return;

    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < guild.memberCount(); ++i)
        if (guild_.showOffline || guild.at(i)->online())
            order.push_back(i);
    if (guild_.sort)
        std::ranges::stable_sort(order, [this, &guild](std::size_t a, std::size_t b) {
            if (guild_.descending)
                std::swap(a, b);
            return kColumns.at(static_cast<std::size_t>(*guild_.sort))
                .less(*guild.at(a), *guild.at(b));
        });
    for (const auto& [index, column] : std::views::enumerate(kColumns)) {
        auto* const arrow = at(list, {"SortPanel", column.name, "SortArrow"});
        const bool active = guild_.sort == index;
        show(arrow, active);
        if (active && live(arrow))
            binding.transforms().setRotation(*arrow,
                                             guild_.descending ? std::numbers::pi_v<float> : 0.0F);
    }
    if (const auto* check = at(list, {"ShowOfflineCheckbox"}))
        registry.setVariant(*check, guild_.showOffline ? 1 : 0);

    // Reuse the plates, but bind each action to the member id, never its position.
    // Hidden children must also leave the flow or they retain empty scroll space.
    for (const auto& [index, member] : std::views::enumerate(order)) {
        const auto i = static_cast<std::size_t>(index);
        if (guild_.rows.size() == i) {
            auto* const row =
                copy(*container, *guild_.plate, std::format("MemberPlate{:02}", i + 1));
            if (!row)
                break;
            guild_.rows.push_back(row);
            for (const auto* name : {"BoostUp", "SendRevival", "ClassIcon", "TabardIcon"})
                show(at(row, {name}), false);
            row->TransparentInput = false;
            row->PickChildrenOnly = false;
            if (auto* online = at(row, {"Online"}))
                online->Placement.X.Pos = 399.0F;
            if (auto* name = at(row, {"Name"})) {
                name->Placement.X.Pos = 10.0F;
                name->Placement.X.Size = 150.0F;
            }
        }
        auto* const row = guild_.rows.at(i);
        if (i >= registry.elementCount(*container))
            addElement(*container, *row);
        show(row, true);
        action(row, Control::GuildRow, static_cast<int>(member));
        const auto& entry = *guild.at(member);
        if (const auto* button = at(row, {"Button"}))
            registry.setVariant(*button, guild_.selected == member ? 1 : 0);
        show(at(row, {"Online"}), entry.online());
        text(at(row, {"Name"}), entry.name);
        text(at(row, {"Class"}), entry.className);
        markup(at(row, {"Level"}), heading(QString::number(entry.level)));
        text(at(row, {"Rank"}), rankName(guild, entry));
        text(at(row, {"Authority"}), QString::number(entry.authority.total));
        text(at(row, {"Loyalty"}), QStringLiteral("%1%").arg(entry.loyalty));
        if (auto* gauge = at(row, {"LoyaltyGauge"}))
            gauge->Placement.X.Size =
                kLoyaltyWidth * static_cast<float>(std::clamp(entry.loyalty, 0, 100)) / 100.0F;
        text(at(row, {"Location"}), entry.online() ? entry.zoneName : caption("Offline"));
        text(at(row, {"LastTime"}), entry.description.simplified());
    }
    for (std::size_t i = order.size(); i < guild_.rows.size(); ++i) {
        auto* const row = guild_.rows.at(i);
        if (shown(row)) {
            show(row, false);
            // Reattach to the same parent as an ordinary child.
            static_cast<void>(registry.reparent(*row, *container));
        }
    }
    const auto* selected = guild_.selected ? guild.at(*guild_.selected) : nullptr;
    text(at(list, {"SelectedNote"}),
         selected && (guild_.showOffline || selected->online())
             ? QStringLiteral("%1   %2").arg(selected->name, selected->description.simplified())
             : QString{});
}

bool ClientHud::editingGuild() const {
    return guild_.editing && live(guild_.field) && run_->focusedWidget() == guild_.field;
}

void ClientHud::editGuild(GuildText field, std::optional<std::size_t> member) {
    const auto& guild = run_->world()->guild();
    if (guild_.editing || !guild.canEdit(field))
        return;
    const auto* target = member ? guild.at(*member) : nullptr;
    const bool note = field == GuildText::Member;
    if (note && !target)
        return;
    auto* const root = note ? guild_.dialog : find(guild_.info, articleName(field));
    auto* const box = dynamic_cast<model::WidgetEditBox*>(
        note ? at(root, {"EditboxPanel", "Editbox"}) : at(root, {"Body", "Edit"}));
    if (!live(box))
        return;
    guild_.editing = field;
    guild_.editingMember = member;
    guild_.field = box;
    box->maxSymbolsCount = guild.textLimit(field);
    box->TextStyle.multiline = true;
    box->TextStyle.wrapText = true;
    if (note) {
        markup(at(root, {"Header", "Label"}), heading(caption("Note for %1").arg(target->name)));
        show(root, true);
    }
    show(box, true);
    const auto& data = guild.guild();
    const auto& initial = note                          ? target->description
                          : field == GuildText::Message ? data.message
                                                        : data.description;
    auto& binding = run_->binding();
    binding.textValues().set(*box, {}, initial);
    binding.registry().setCursorPos(*box, static_cast<int>(initial.size()));
    binding.setFocused(box);
}

void ClientHud::closeGuildInput() {
    const bool focused = editingGuild();
    show(guild_.field, false);
    show(guild_.dialog, false);
    guild_.field = nullptr;
    guild_.editing.reset();
    guild_.editingMember.reset();
    guild_.revision.reset();
    if (focused)
        run_->binding().setFocused(nullptr);
}

void ClientHud::guildChoice(std::size_t member, PopupChoice choice) {
    auto& world = *run_->world();
    const auto* entry = world.guild().at(member);
    if (!entry)
        return;
    if (choice == PopupChoice::Tell)
        static_cast<void>(openChat(QStringLiteral("/w %1 ").arg(entry->name)));
    else if (choice == PopupChoice::GuildNote)
        editGuild(GuildText::Member, member);
    else if ((choice == PopupChoice::GuildPromote || choice == PopupChoice::GuildDemote) &&
             world.guild().rank(entry->rank))
        world.changeGuildRank(member, entry->rank + (choice == PopupChoice::GuildPromote ? -1 : 1));
    updateGuild();
}

void ClientHud::guildClick(Button button) {
    switch (button.control) {
    case Control::GuildTab:
        closeGuildInput();
        guild_.roster = button.index == 1;
        break;
    case Control::GuildRow:
        guild_.selected = static_cast<std::size_t>(button.index);
        break;
    case Control::GuildSort:
        guild_.descending = guild_.sort == button.index && !guild_.descending;
        guild_.sort = button.index;
        break;
    case Control::GuildOffline:
        guild_.showOffline = !guild_.showOffline;
        if (const auto* list = at(guild_.members, {"Container"}))
            run_->binding().registry().setRequestedOffset(*list, 0.0F);
        break;
    case Control::GuildEdit:
        editGuild(static_cast<GuildText>(button.index));
        break;
    case Control::GuildSave: {
        const auto field = static_cast<GuildText>(button.index);
        if (guild_.editing != field || !live(guild_.field))
            return;
        const auto member = guild_.editingMember;
        const auto value =
            run_->binding().textValues().value(*guild_.field, {}).value_or(QString{});
        closeGuildInput();
        run_->world()->setGuildText(field, value, member);
        break;
    }
    case Control::GuildCancel:
        closeGuildInput();
        break;
    default:
        return;
    }
    guild_.revision.reset();
    updateGuild();
}

} // namespace aoui::emu
