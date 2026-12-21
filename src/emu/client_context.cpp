#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <ranges>

#include <QString>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/reaction_bus.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_services.h"
#include "io/client_interface.h"
#include "model/widget.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr float kSlotStride = 47.0F;
constexpr float kIconSize = 40.0F;
constexpr int kMsPerSecond = 1000;

} // namespace

void ClientHud::setupContext(Widget& form) {
    contextPanel_ = at(&form, {"Actions"});
    contextCells_ = {};
    if (!contextPanel_)
        return;
    form.PickChildrenOnly = true;
    contextPanel_->PickChildrenOnly = true;
    show(&form, true);
    auto& services = run_->world()->services();
    for (auto&& [slot, cell] : std::views::enumerate(contextCells_)) {
        cell.root = at(contextPanel_, {std::format("Action{:02}", slot + 1)});
        if (!cell.root)
            continue;
        cell.bind = QStringLiteral("context_%1").arg(slot + 1, 2, 10, QLatin1Char('0'));
        const auto imported = source_->contextBinding(static_cast<int>(slot));
        const FixtureBind binding{.sysName = slot == 0 ? QStringLiteral("Interact") : cell.bind,
                                  .name = imported && !imported->name.isEmpty()
                                              ? imported->name
                                              : caption("Context action %1").arg(slot + 1),
                                  .keys = imported ? imported->keys : QStringList{}};
        if (slot == 0)
            services.addMissionBind(cell.bind, caption("Interface"), binding);
        else
            services.addDefaultBind(QStringLiteral("mission_actions"), caption("Interface"),
                                    binding);

        // Only the first four positions are set in build 630.
        cell.root->Placement.X = {.Align = WIDGET_ALIGN_LOW,
                                  .Pos = kSlotStride * static_cast<float>(slot),
                                  .Size = kSlotStride - 1.0F};
        show(at(cell.root, {"Active"}), false);
        // The template paints a question mark above the runtime texture.
        show(at(cell.root, {"Frame", "IconInner"}), false);
        if (auto* icon = at(cell.root, {"Frame", "Icon"})) {
            icon->FrontLayer = {};
            icon->BackLayer = {};
            addTextureLayer(*icon);
        }
        if (auto* countdown = at(cell.root, {"Frame", "Countdown"}))
            countdown->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
        if (auto* shortcut = at(cell.root, {"Shortcut"})) {
            shortcut->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .Size = 16.0F};
            shortcut->Priority = 80;
            shortcut->TransparentInput = true;
        }
        action(cell.root, Control::Context, static_cast<int>(slot));
    }
    updateContext();
}

void ClientHud::updateContext() {
    if (!live(contextPanel_))
        return;
    const auto& world = *run_->world();
    using Action = WorldHost::ContextAction;
    std::array<const Action*, kContextSlots> visible{};
    const auto actions =
        world.contextActions() | std::views::transform([](const Action& entry) { return &entry; });
    std::ranges::partial_sort_copy(actions, visible, [](const Action* a, const Action* b) {
        return a->info.priority == b->info.priority ? a->index < b->index
                                                    : a->info.priority > b->info.priority;
    });
    show(contextPanel_, !actions.empty());
    const auto& binding = run_->binding();
    for (auto&& [cell, action] : std::views::zip(contextCells_, visible)) {
        if (!live(cell.root))
            continue;
        show(cell.root, action != nullptr);
        if (!action) {
            cell.index.reset();
            continue;
        }
        cell.index = action->index;
        const auto& info = action->info;
        if (auto* button = at(cell.root, {"Button"});
            live(button) && button->Enabled != info.enabled) {
            button->Enabled = info.enabled;
            cell.root->fade = info.enabled ? 1.0F : 0.6F;
            binding.registry().touch();
        }
        const auto* key = world.services().bind(QStringLiteral("mission_actions"), cell.bind);
        const auto shortcut = key ? key->keys.value(0) : QString{};
        markup(at(cell.root, {"Shortcut"}),
               QStringLiteral(
                   "<body alignx='right' fontsize='11' outline='1' color='0xffffffff'>%1</body>")
                   .arg(shortcut.toHtmlEscaped()));
        auto* frame = at(cell.root, {"Frame"});
        if (auto* icon = at(frame, {"Icon"}); live(icon) && cell.image != info.imageRef) {
            cell.image = info.imageRef;
            const auto* texture =
                resolveTexture_ ? resolveTexture_(cell.image.toStdString()) : nullptr;
            binding.textures().set(*icon, texture);
            show(icon, texture != nullptr);
            binding.registry().touch();
        }
        auto* cooldown = at(frame, {"Cooldown"});
        auto* countdown = at(frame, {"Countdown"});
        const int remaining = info.cooldownRemainingMs;
        show(cooldown, remaining > 0);
        show(countdown, remaining > 0);
        if (remaining > 0 && info.cooldownMs > 0) {
            if (auto* gauge = at(cooldown, {"Gauge"}); live(gauge)) {
                const float fill =
                    static_cast<float>(remaining) / static_cast<float>(info.cooldownMs);
                gauge->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .Size = kIconSize * fill};
                binding.registry().touch();
            }
            const auto seconds = 1 + (remaining - 1) / kMsPerSecond;
            const auto time = seconds < 60 ? QString::number(seconds)
                                           : caption("%1 min").arg(1 + (seconds - 1) / 60);
            markup(countdown, QStringLiteral("<body alignx='center' aligny='middle' fontsize='%1'"
                                             " color='0xffffffff' outline='1' bold='1'>%2</body>")
                                  .arg(seconds < 60 ? 20 : 10)
                                  .arg(time.toHtmlEscaped()));
        }
    }
}

std::optional<int> ClientHud::contextForKey(const QString& key) const {
    if (shown(contextPanel_)) {
        for (const auto& [slot, cell] : std::views::enumerate(contextCells_)) {
            if (!cell.index || !shown(cell.root))
                continue;
            const auto* binding =
                run_->world()->services().bind(QStringLiteral("mission_actions"), cell.bind);
            if (binding && binding->keys.contains(key, Qt::CaseInsensitive))
                return static_cast<int>(slot);
        }
    }
    return std::nullopt;
}

bool ClientHud::useContext(int slot) {
    const auto* cell = atOrNull(contextCells_, slot);
    if (!cell || !cell->index || !shown(cell->root))
        return false;
    // A disabled context slot consumes its own key too. In particular a
    // rejected Z must never trigger the legacy Interact fallback.
    static_cast<void>(run_->world()->useContextAction(*cell->index));
    update();
    return true;
}

void ClientHud::contextActionClick(const Button& button) {
    static_cast<void>(useContext(button.index)); // a stale click is ignored
}

TooltipRequest ClientHud::contextTooltip(const Button& button) const {
    const auto* cell = atOrNull(contextCells_, button.index);
    if (!cell || !cell->index || !shown(cell->root))
        return {};
    const auto* action = run_->world()->contextAction(*cell->index);
    if (!action)
        return {};
    const auto& info = action->info;
    QStringList details{info.description};
    if (info.cooldownRemainingMs > 0)
        details.append(caption("Cooldown %1 s")
                           .arg(static_cast<double>(info.cooldownRemainingMs) / kMsPerSecond));
    else if (!info.enabled)
        details.append(caption("Unavailable"));
    details.removeAll(QString{});
    return {.active = true,
            .name = info.name,
            .description = details.join(u'\n'),
            .rect = run_->layout().rectOf(*cell->root)};
}

} // namespace aoui::emu
