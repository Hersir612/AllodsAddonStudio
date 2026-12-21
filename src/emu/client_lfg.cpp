#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/layer_textures.h"
#include "emu/resource_ids.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_queue.h"
#include "io/client_interface.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;
using enum QueueWorld::Side;

enum class LfgAction : std::uint8_t { Tab, Row, Role, Join, Leave, Depart, LeaveQueue };

// The smaller of the two lists has 495 pixels. Even five different
// categories, each with a header and one 54-pixel plate, must fit in it.
constexpr std::size_t kRows = 5;
constexpr float kHeaderHeight = 37.0F;
constexpr float kPlateHeight = 54.0F;
constexpr float kTabWidth = 128.0F;
constexpr std::size_t kRoleColumns = 3;
constexpr std::array kQueueRoleNames{"Tank", "Healer", "DamageDealer"};
constexpr std::array kQueueRoleIcons{
    "/Interface/Icons/CommonState/Aspect_Tank.(UITexture).xdb",
    "/Interface/Icons/Spells/Priest/PriestAspectHeal.(UITexture).xdb",
    "/Interface/Icons/CommonState/Aspect_Damage.(UITexture).xdb"};
constexpr float kRoleWidth = 102.0F;
constexpr float kRoleHeight = 52.0F;
constexpr int kLabelPriority = 120;
constexpr std::int64_t kMinute = 60'000;
constexpr std::int64_t kSecond = 1'000;

void enable(Widget* widget, bool value, WidgetRegistry& registry) {
    if (widget && registry.alive(*widget) && widget->Enabled.value_or(true) != value) {
        widget->Enabled = value;
        registry.touch();
    }
}

void line(Widget& widget, float top, float height, float inset = 0.0F) {
    widget.Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = inset, .HighPos = inset};
    widget.Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = top, .Size = height};
}

void listLine(Widget& widget, float top, float height) {
    line(widget, top, height, 24.0F);
    widget.Placement.X.HighPos = 54.0F; // Keep the stock scrollbar gutter clear.
}

[[nodiscard]] QString rowText(const QString& text) {
    return QStringLiteral("<body alignx='center' aligny='middle' color='0xff40230f'>%1</body>")
        .arg(text.toHtmlEscaped());
}

[[nodiscard]] QString duration(std::int64_t ms) {
    const auto value = std::max<std::int64_t>(0, ms);
    return QStringLiteral("%1:%2")
        .arg(value / kMinute)
        .arg(value % kMinute / kSecond, 2, 10, QChar(u'0'));
}

[[nodiscard]] QString visits(std::optional<int> count, int limit) {
    if (!count)
        return QStringLiteral("—");
    return limit > 0 ? QStringLiteral("%1 / %2").arg(*count).arg(limit) : QString::number(*count);
}

[[nodiscard]] QString activityTitle(const FixtureInstancedEvent& event) {
    return event.name.isEmpty() ? event.sysName : event.name;
}

[[nodiscard]] QString activityTitle(const FixtureLfgDestination& place) {
    return place.name.isEmpty() ? place.sysName : place.name;
}

[[nodiscard]] QString reason(std::span<const FixtureRequirement> requirements) {
    QStringList failed;
    for (const auto& requirement : requirements)
        if (!requirement.success)
            failed << (requirement.text.isEmpty() ? requirement.sysCause : requirement.text);
    return failed.join(QStringLiteral(", "));
}

[[nodiscard]] QString rewardText(const FixtureQueueReward& reward, const ResourceTable& resources,
                                 std::function_ref<QString(const char*)> caption) {
    const auto title = [&](ResourceKind kind, const QString& name) {
        const auto* entry = resources.find(kind, name);
        if (entry && !entry->name.isEmpty() && entry->name != name)
            return entry->name;
        if (kind == ResourceKind::Currency && name == u"Currency_Valor")
            return caption("Valor");
        return name;
    };
    QStringList entries;
    if (reward.money != 0)
        entries << caption("%1 copper").arg(reward.money);
    if (reward.experience != 0)
        entries << caption("%1 XP").arg(reward.experience);
    if (reward.loyalty != 0)
        entries << caption("Loyalty: %1").arg(reward.loyalty);
    if (reward.authority != 0)
        entries << caption("Authority: %1").arg(reward.authority);
    for (const auto& [name, amount] : reward.currencies)
        entries << QStringLiteral("%1 × %2").arg(title(ResourceKind::Currency, name)).arg(amount);
    for (const auto& [name, amount] : reward.reputations)
        entries << QStringLiteral("%1 × %2").arg(name).arg(amount);
    for (const auto& name : reward.mandatoryItems)
        entries << title(ResourceKind::Item, name);
    for (const auto& name : reward.alternativeItems)
        entries << title(ResourceKind::Item, name);
    for (const auto& name : reward.unlocks)
        entries << title(ResourceKind::Unlock, name);
    return entries.join(QStringLiteral("   ·   "));
}
} // namespace

void ClientHud::setupLfg(Widget& form) {
    lfg_ = {};
    lfg_.votePopup = at(&form, {"VotePopup"});
    updateLfgVote();
    auto* const main = window(Window::Lfg);
    main->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 607.0F};
    for (const auto* name : {"List", "Current"})
        if (auto* part = at(main, {name}))
            part->Placement.Y.Pos = 0.0F;
    show(at(main, {"List", "Members"}), false);
    show(at(main, {"Current", "Event"}), false);
    auto* const tabs = dynamic_cast<model::WidgetScrollableContainer*>(at(main, {"List", "Tabs"}));
    const auto* const tab = source_->relatedWidget("LFG", "BottomTab");
    if (tabs && tab) {
        tabs->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 2 * kTabWidth};
        tabs->border = {};
        tabs->widgetsArrangement = model::WidgetsArrangement::WIDGETS_ARRANGEMENT_L2R;
        tabs->elementsInterval = 0;
        for (auto&& [index, button] : std::views::enumerate(lfg_.tabs)) {
            button = copy(*tabs, *tab, index == 0 ? "TabPvE" : "TabPvP", ChildPlacement::Element);
            if (!button)
                continue;
            action(button, Control::Lfg, std::to_underlying(LfgAction::Tab),
                   static_cast<std::size_t>(index));
            markup(button,
                   clientHeading(index == 0 ? QStringLiteral("PvE") : QStringLiteral("PvP")));
        }
    }

    setupLfgList(form, Pve);
    setupLfgList(form, Pvp);
    setupLfgQueueCard();
    const auto& queues = run_->world()->queues();
    lfg_.roles = queues.roles();
    if (lfg_.roles.empty()) {
        for (const auto& [index, name] : std::views::enumerate(kLfgRoleNames)) {
            const auto role = static_cast<LfgRole>(index);
            if (run_->world()->lfgRoleAvailable(role)) {
                lfg_.roles.push_back(role);
                break;
            }
        }
    }

    const auto* sample = source_->relatedWidget("LFG", "RolePlate");
    auto* destination = lfg_.pve.details;
    if (!sample || !destination)
        return;
    const std::array titles{caption("Tank"), caption("Healer"), caption("Damage"),
                            caption("Support"), caption("Any")};
    static_assert(titles.size() == kLfgRoleNames.size());
    for (auto&& [index, plate] : std::views::enumerate(lfg_.buttons)) {
        const auto slot = static_cast<std::size_t>(index);
        plate = copy(*destination, *sample, std::format("Role{:02}", index + 1));
        if (!plate)
            continue;
        // Center each row on the parchment, excluding the gutter on its right.
        const auto row = slot / kRoleColumns;
        const auto columns = std::min(kRoleColumns, titles.size() - row * kRoleColumns);
        const auto center = static_cast<float>(columns - 1) / 2.0F;
        const auto x = (static_cast<float>(slot % kRoleColumns) - center) * kRoleWidth;
        plate->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Pos = x - 10.0F, .Size = kRoleWidth};
        plate->Placement.Y = {.Align = WIDGET_ALIGN_LOW,
                              .Pos = 334.0F + static_cast<float>(row) * kRoleHeight,
                              .Size = kRoleHeight};
        plate->Priority = kLabelPriority;
        show(at(plate, {"Frame", "Back"}), false);
        action(plate, Control::Lfg, std::to_underlying(LfgAction::Role), slot);
        auto* const title = label(*plate, "Title");
        title->Priority = kLabelPriority;
        line(*title, 0.0F, kRoleHeight);
        markup(title, QStringLiteral("<body alignx='center' aligny='middle' color='0xff40230f' "
                                     "fontsize='12'>%1</body>")
                          .arg(titles.at(slot).toHtmlEscaped()));
        show(plate, true);
    }
}

// The queue card shares the instance page and never intercepts its controls.
void ClientHud::setupLfgQueueCard() {
    auto* const event = at(window(Window::Lfg), {"Current", "Event"});
    auto* const card = at(event, {"EventInfo"});
    if (!live(card))
        return;
    lfg_.queueCard = card;
    for (auto* child : WidgetRegistry::childrenOf(*event))
        show(child, false);
    event->TransparentInput = true;
    event->BackLayer = {};
    event->Priority = kLabelPriority;
    for (const auto& [index, name] : std::views::enumerate(kQueueRoleNames)) {
        auto* const slot = at(card, {name});
        if (!live(slot))
            continue;
        addTextureLayer(*slot);
        if (resolveTexture_)
            run_->binding().textures().set(
                *slot, resolveTexture_(kQueueRoleIcons.at(static_cast<std::size_t>(index))));
        show(at(slot, {"Count"}), true);
        show(slot, true);
    }
    if (auto* const icon = at(card, {"Current", "Icon"}))
        addTextureLayer(*icon);
    show(at(card, {"Current"}), true);
}

void ClientHud::updateLfgQueueCard() {
    auto* const card = lfg_.queueCard;
    if (!live(card))
        return;
    const auto& queues = run_->world()->queues();
    const auto selected = lfg_.pvp.selected;
    const bool joined = lfg_.side == Pvp && selected && queues.joined(*selected);
    const auto* roles = joined ? &queues.rolesFor(*selected) : nullptr;
    const bool visible = roles != nullptr && !roles->empty();
    show(at(window(Window::Lfg), {"Current", "Event"}), visible);
    show(card, visible);
    if (!visible)
        return;
    auto* const icon = at(card, {"Current", "Icon"});
    const auto role = roles->front();
    if (!live(icon) || lfg_.cardRole == role)
        return;
    lfg_.cardRole = role;
    const auto* const name = atOrNull(kQueueRoleNames, std::to_underlying(role));
    const auto* const slot = name ? at(card, {*name}) : nullptr;
    const auto& binding = run_->binding();
    const auto* texture = live(slot) ? binding.textures().value(*slot).value_or(nullptr) : nullptr;
    binding.textures().set(*icon, texture);
    show(icon, texture != nullptr);
    binding.registry().touch();
}

void ClientHud::updateLfgVote() {
    const auto& vote = run_->world()->queues().vote();
    if (!vote || vote->accepted.has_value()) {
        if (lfg_.voteDeadline)
            show(lfg_.votePopup, false);
        lfg_.voteDeadline.reset();
    } else if (lfg_.voteDeadline != vote->deadlineMs) {
        // A Lua handler may hide the popup. Do not reopen it on every tick.
        lfg_.voteDeadline = vote->deadlineMs;
        show(lfg_.votePopup, true);
    }
}

void ClientHud::setupLfgList(Widget& form, QueueWorld::Side side) {
    const bool pve = side == Pve;
    auto& list = pve ? lfg_.pve : lfg_.pvp;
    auto* const main = window(Window::Lfg);
    list.root = at(main, {"List", pve ? "PvE" : "PvP"});
    list.details = at(main, {"Current", pve ? "Destination" : "Instance"});
    auto* const container = at(list.root, {"Container"});
    auto* const content = at(list.details, {"Content"});
    const auto* const sample = at(&form, {pve ? "ActivityPlate" : "InstancePlate"});
    const auto* const arena = at(&form, {"InstancePlateArena"});
    const auto* const header = at(&form, {"BlockHeader"});
    if (!container || !sample || !header || !content || (!pve && !arena))
        return;

    for (auto* decoration : WidgetRegistry::childrenOf(*container))
        decoration->TransparentInput = true;

    for (auto* part : {list.root, list.details})
        action(at(part, {"GoldenCorner", "CornerCross"}), Control::WindowClose,
               std::to_underlying(Window::Lfg));
    markup(at(list.root, {"WindowHeader", "HeaderText"}),
           clientHeading(pve ? caption("Group finder") : caption("Battles")));
    for (const auto* name : {"ButtonJoinAll", "ButtonCancelAll"})
        show(at(list.root, {name}), false);

    auto* controls = at(list.details, {"Controls"});
    auto* leave = at(controls, {"Leave"});
    markup(leave, clientHeading(caption("Leave")));
    action(leave, Control::Lfg, std::to_underlying(pve ? LfgAction::Leave : LfgAction::LeaveQueue));
    auto* join = at(controls, {"Join"});
    if (pve) {
        show(at(controls, {"Remaining"}), false);
        auto* depart = at(controls, {"GoTo"});
        markup(join, clientHeading(caption("Join")));
        markup(depart, clientHeading(caption("Depart")));
        action(join, Control::Lfg, std::to_underlying(LfgAction::Join));
        action(depart, Control::Lfg, std::to_underlying(LfgAction::Depart));
        auto* status = label(*list.details, "Status");
        line(*status, 37.0F, 32.0F, 20.0F);
    } else {
        show(join, false);
        show(at(list.details, {"InstanceInfo", "AvatarRole"}), false);
        show(at(list.details, {"InstanceInfo", "Available"}), false);
    }
    auto* details = label(*content, "Details");
    line(*details, 27.0F, pve ? 216.0F : 322.0F, 42.0F);
    details->TextStyle.wrapText = true;
    details->TextStyle.multiline = true;
    if (auto* rewards = at(list.details, {"Rewards", "Empty"})) {
        line(*rewards, 4.0F, 56.0F, 12.0F);
        if (auto* text = dynamic_cast<model::WidgetTextView*>(rewards)) {
            text->TextStyle.wrapText = true;
            text->TextStyle.multiline = true;
        }
        show(rewards, true);
    }

    // Keep the catalogue in fixture order within each category. Only the
    // handful of visible rows own widgets, even in a very large fixture.
    const auto& queues = run_->world()->queues();
    std::map<QString, std::size_t> categories;
    std::vector<std::vector<std::size_t>> groups;
    const auto add = [&](const QString& name, std::size_t index) {
        const auto [it, fresh] = categories.try_emplace(name, groups.size());
        if (fresh)
            groups.emplace_back();
        groups.at(it->second).push_back(index);
    };
    if (pve) {
        for (const auto& [index, place] : std::views::enumerate(queues.destinations()))
            add(place.category, static_cast<std::size_t>(index));
    } else if (queues.canUseMatchMaking()) {
        for (const auto& [index, event] : std::views::enumerate(queues.events())) {
            if (event.pve)
                continue;
            const auto id = static_cast<std::size_t>(index);
            add(event.category, id);
            if (!list.selected && queues.joined(id))
                list.selected = id;
        }
    }
    for (const auto& group : groups)
        list.order.append_range(group);
    if (!list.selected && !list.order.empty())
        list.selected = list.order.front();

    const auto count = std::min(kRows, list.order.size());
    for (std::size_t i = 0; i < count; ++i) {
        auto& row = list.rows.emplace_back();
        row.header = copy(*container, *header, std::format("Category{:02}", i + 1));
        row.plate =
            copy(*container, *sample, std::format("{}{:02}", pve ? "Activity" : "Instance", i + 1));
        if (!pve)
            row.arena = copy(*container, *arena, std::format("Arena{:02}", i + 1));
        for (auto* plate : {row.plate, row.arena}) {
            if (!plate)
                continue;
            for (auto* child : WidgetRegistry::childrenOf(*plate))
                if (child->Name != "Button" && child->Name != "Info")
                    show(child, false);
            auto* info = at(plate, {"Info"});
            if (!info)
                info = panel(*plate, "Info");
            info->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
            info->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
            info->Priority = kLabelPriority;
            info->TransparentInput = true;
            auto* title = at(info, {"Name"});
            if (!title)
                title = label(*info, "Name");
            title->TransparentInput = true;
            line(*title, 2.0F, 28.0F, 15.0F);
            auto* status = label(*plate, "Status");
            status->Priority = kLabelPriority;
            line(*status, 26.0F, 21.0F, 15.0F);
        }
    }
}

void ClientHud::updateLfgList(LfgList& list) {
    const auto& queues = run_->world()->queues();
    const bool pve = lfg_.side == Pve;
    QString previous;
    float top = 14.0F;
    for (auto&& [i, row] : std::views::enumerate(list.rows)) {
        const auto index = list.order.at(list.offset + static_cast<std::size_t>(i));
        const auto* place = pve ? queues.destination(index) : nullptr;
        const auto* event = pve ? nullptr : queues.event(index);
        if (!place && !event)
            continue;
        const auto& category = place ? place->category : event->category;
        const bool start = i == 0 || previous != category;
        show(row.header, start);
        if (start && live(row.header)) {
            previous = category;
            QString title = category;
            if (category == u"LfgCategory_Dungeon")
                title = caption("Dungeons");
            else if (category == u"LfgCategory_Astral")
                title = caption("Astral");
            else if (category == u"EventCategory_Battleground")
                title = caption("Battlegrounds");
            else if (category == u"EventCategory_Arena")
                title = caption("Arenas");
            else if (title.isEmpty())
                title = caption("Other");
            listLine(*row.header, top, kHeaderHeight);
            markup(at(row.header, {"Text"}), clientHeading(title));
            top += kHeaderHeight;
        }
        const bool arena = event != nullptr && event->typeKind == EventTypeKind::RatingPvP;
        show(row.plate, !arena);
        show(row.arena, arena);
        auto* const plate = arena ? row.arena : row.plate;
        if (!live(plate))
            continue;
        listLine(*plate, top, kPlateHeight);
        top += kPlateHeight;
        action(plate, Control::Lfg, std::to_underlying(LfgAction::Row), index);
        const auto name = place ? activityTitle(*place) : activityTitle(*event);
        const bool active = place ? queues.currentDestination() == index : queues.joined(index);
        const bool available = place ? queues.canSearch(index) : event->available;
        const auto* const button = at(plate, {"Button"});
        auto& registry = run_->binding().registry();
        const int variant = list.selected == index ? 1 : 0;
        if (live(button) && registry.variantOf(*button) != variant)
            registry.setVariant(*button, variant);
        markup(at(plate, {"Info", "Name"}), rowText(name));
        const auto status = active      ? caption("In queue")
                            : available ? caption("Available")
                                        : caption("Unavailable");
        markup(at(plate, {"Status"}), rowText(status));
    }
}

void ClientHud::updateLfgDestination() {
    const auto& world = *run_->world();
    const auto& queues = world.queues();
    auto& list = lfg_.pve;
    const auto* place = list.selected ? queues.destination(*list.selected) : nullptr;
    auto* main = list.details;
    auto& registry = run_->binding().registry();
    markup(at(main, {"WindowHeader", "HeaderText"}),
           clientHeading(place ? activityTitle(*place) : caption("No activities")));
    auto* controls = at(main, {"Controls"});
    const bool searching = queues.currentDestination().has_value();
    enable(at(controls, {"Leave"}), searching, registry);
    enable(at(controls, {"GoTo"}), place != nullptr && queues.canDepart(*list.selected), registry);
    enable(at(controls, {"Join"}),
           !searching && place != nullptr && queues.canSearch(*list.selected) &&
               !lfg_.roles.empty(),
           registry);
    for (const auto& [index, plate] : std::views::enumerate(lfg_.buttons)) {
        if (!live(plate))
            continue;
        const auto role = static_cast<LfgRole>(index);
        const bool selected = std::ranges::contains(lfg_.roles, role);
        show(at(plate, {"Selected"}), selected);
        enable(at(plate, {"Button"}),
               place != nullptr && !searching && queues.lfgAvailable() &&
                   world.lfgRoleAvailable(role),
               registry);
    }
    if (!place)
        return;
    const auto* active = searching ? queues.destination(*queues.currentDestination()) : nullptr;
    const auto status = active ? caption("Searching for %1").arg(activityTitle(*active))
                        : queues.departedTo() == list.selected ? caption("Departed")
                        : queues.canSearch(*list.selected)     ? caption("Select your roles")
                                                               : caption("Unavailable");
    markup(at(main, {"Status"}), clientHeading(status));
    QStringList details;
    details
        << caption("Group assembly time  %1").arg(duration(place->groupQueueTimeMs))
        << caption("Departure offer in  %1").arg(duration(place->timeForDepartMs))
        << caption("Group stabilization time  %1").arg(duration(place->groupStabilizationTimeMs))
        << QString{}
        << caption("Visits today  %1").arg(visits(place->todayVisits, place->maxVisitsPerDay))
        << caption("Visits this week  %1").arg(visits(place->weeklyVisits, place->maxVisitsPerWeek))
        << QString{};
    const auto entry = reason(place->entryRequirements);
    const auto departure = reason(place->departRequirements);
    if (!entry.isEmpty())
        details << caption("Entry  %1").arg(entry);
    if (!departure.isEmpty())
        details << caption("Departure  %1").arg(departure);
    markup(at(main, {"Content", "Details"}), clientParchmentText(details.join(u'\n')));
    const auto reward = rewardText(place->reward, run_->world()->resources(), caption);
    markup(at(main, {"Rewards", "Empty"}),
           clientHeading(reward.isEmpty() ? caption("No rewards") : reward));
}

void ClientHud::updateLfgInstance() {
    const auto& world = *run_->world();
    const auto& queues = world.queues();
    auto& list = lfg_.pvp;
    auto* const main = list.details;
    const auto* event = list.selected ? queues.event(*list.selected) : nullptr;
    markup(at(main, {"WindowHeader", "HeaderText"}),
           clientHeading(event ? activityTitle(*event) : caption("No activities")));
    auto* info = at(main, {"InstanceInfo"});
    show(info, event != nullptr);
    enable(at(main, {"Controls", "Leave"}),
           event != nullptr && world.canLeaveInstancedEventQueue(*list.selected),
           run_->binding().registry());
    const auto unavailable = [](const QString& cause) {
        if (cause == u"ENUM_ActionFailCause_NotInGroup")
            return caption("A group is required.");
        return cause.isEmpty() || cause == u"ENUM_ActionFailCause_NoFail" ? caption("Unavailable")
                                                                          : cause;
    };
    if (!event) {
        const auto message = queues.canUseMatchMaking()
                                 ? caption("No activities")
                                 : unavailable(queues.matchMakingFailCause());
        markup(at(main, {"Content", "Details"}), clientParchmentText(message));
        return;
    }
    show(at(info, {"LeaderOnly"}), event->leaderOnly);
    markup(at(info, {"MinLevel", "Value"}), clientHeading(QString::number(event->minAvatarLevel)));
    markup(at(info, {"Capacity", "Value"}), clientHeading(QString::number(event->capacity)));
    markup(at(info, {"Duration", "Value"}), clientHeading(duration(event->durationMs)));
    QStringList details;
    details << event->description << QString{};
    if (queues.joined(*list.selected))
        details << caption("In queue");
    if (!event->available)
        details << unavailable(event->failCause);
    if (event->leaderOnly)
        details << caption("Only the leader may manage the queue.");
    const auto failed = reason(event->requirements);
    if (!failed.isEmpty())
        details << failed;
    if (event->joinEstimateMinutes > 0)
        details << caption("Estimated wait  %1 min").arg(event->joinEstimateMinutes);
    details << caption("Visits today  %1").arg(visits(event->todayVisits, event->maxVisitsPerDay))
            << caption("Visits this week  %1")
                   .arg(visits(event->weeklyVisits, event->maxVisitsPerWeek));
    markup(at(main, {"Content", "Details"}), clientParchmentText(details.join(u'\n')));
    const auto reward = rewardText(event->reward, run_->world()->resources(), caption);
    markup(at(main, {"Rewards", "Empty"}),
           clientHeading(reward.isEmpty() ? caption("No rewards") : reward));
}

void ClientHud::updateLfg() {
    if (!shown(window(Window::Lfg)))
        return;
    auto& pve = lfg_.pve;
    auto& pvp = lfg_.pvp;
    const auto& world = *run_->world();
    const auto& queues = world.queues();
    if (lfg_.search != queues.currentDestination()) {
        lfg_.search = queues.currentDestination();
        if (lfg_.search) {
            pve.selected = lfg_.search;
            const auto found = std::ranges::find(pve.order, *lfg_.search);
            if (found != pve.order.end()) {
                const auto row = static_cast<std::size_t>(found - pve.order.begin());
                if (row < pve.offset || row >= pve.offset + pve.rows.size())
                    pve.offset = std::min(row, pve.order.size() - pve.rows.size());
            }
        }
    }
    if (lfg_.search)
        lfg_.roles = queues.roles();
    else
        std::erase_if(lfg_.roles, [&](LfgRole role) { return !world.lfgRoleAvailable(role); });

    const bool destinations = lfg_.side == Pve;
    selectTabs(lfg_.tabs, std::to_underlying(lfg_.side));
    show(pve.root, destinations);
    show(pve.details, destinations);
    show(pvp.root, !destinations);
    show(pvp.details, !destinations);
    updateLfgQueueCard();
    updateLfgList(destinations ? pve : pvp);
    if (destinations)
        updateLfgDestination();
    else
        updateLfgInstance();
}

bool ClientHud::lfgWheel(const Widget* picked, int direction) {
    if (!shown(window(Window::Lfg)) || !under(picked, at(window(Window::Lfg), {"List"})))
        return false;
    auto& list = lfg_.side == Pve ? lfg_.pve : lfg_.pvp;
    if (direction > 0 && list.offset + list.rows.size() < list.order.size())
        ++list.offset;
    else if (direction < 0 && list.offset > 0)
        --list.offset;
    updateLfg();
    flushVisibility();
    return true;
}

bool ClientHud::lfgClick(const Button& button) {
    if (!shown(window(Window::Lfg)))
        return false;
    auto& world = *run_->world();
    const auto& queues = world.queues();
    auto& list = lfg_.side == Pve ? lfg_.pve : lfg_.pvp;
    const auto choice = button.objective;
    switch (static_cast<LfgAction>(button.index)) {
    case LfgAction::Tab:
        if (choice && *choice < lfg_.tabs.size())
            lfg_.side = static_cast<QueueWorld::Side>(*choice);
        break;
    case LfgAction::Row:
        if (choice && std::ranges::contains(list.order, *choice))
            list.selected = choice;
        break;
    case LfgAction::Role:
        if (choice && *choice < lfg_.buttons.size() && !queues.currentDestination() &&
            queues.lfgAvailable()) {
            const auto role = static_cast<LfgRole>(*choice);
            if (std::ranges::contains(lfg_.roles, role))
                std::erase(lfg_.roles, role);
            else if (world.lfgRoleAvailable(role))
                lfg_.roles.push_back(role);
        }
        break;
    case LfgAction::Join:
        if (list.selected && !queues.currentDestination() && !lfg_.roles.empty())
            world.joinLfg(list.selected, lfg_.roles);
        break;
    case LfgAction::Leave:
        world.leaveLfg();
        break;
    case LfgAction::Depart:
        if (list.selected && queues.canDepart(*list.selected))
            world.departLfg(list.selected);
        break;
    case LfgAction::LeaveQueue:
        if (list.selected)
            static_cast<void>(
                world.leaveInstancedEventQueue(*list.selected)); // Redraw the actual queue.
        break;
    }
    updateLfg();
    return true;
}
} // namespace aoui::emu
