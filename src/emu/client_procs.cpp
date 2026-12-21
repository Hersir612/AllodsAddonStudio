#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

struct ProcPanel {
    std::string_view widget;
    QStringView single;
    QStringView stacked{};
};

constexpr std::array kPanels{
    ProcPanel{.widget = "ProcsPanel01",
              .single = u"Proc_Panel01_NoStack",
              .stacked = u"Proc_Panel01_Stack"},
    ProcPanel{.widget = "ProcsPanel02",
              .single = u"Proc_Panel02_NoStack",
              .stacked = u"Proc_Panel02_Stack"},
    ProcPanel{.widget = "ProcsPanel03",
              .single = u"Proc_Panel03_NoStack",
              .stacked = u"Proc_Panel03_Stack"},
    ProcPanel{.widget = "ProcsPanel04", .single = u"Proc_Panel04_NoStack"},
    ProcPanel{.widget = "ProcsPanel05",
              .single = u"Proc_Panel05_NoStack",
              .stacked = u"Proc_Panel05_Stack"},
    ProcPanel{.widget = "ProcsPanelA01", .single = u"Proc_PanelA01_NoStack"},
};
constexpr std::int64_t kFadeMs = 500;

[[nodiscard]] bool matches(const FixtureBuff& effect, QStringView tag) {
    return !tag.isEmpty() && (effect.sysName == tag || effect.groups.contains(tag));
}

[[nodiscard]] std::string classPanel(const WorldHost& world) {
    return "Panel" + world.avatar().className.toStdString();
}

[[nodiscard]] const FixtureBuff* currentProc(const WorldHost& world, std::size_t panel) {
    const auto owner = world.procs().at(panel);
    if (!owner)
        return nullptr;
    const auto& roster = world.roster();
    return roster.find(roster.avatarId())->buff(*owner);
}

} // namespace

// Remember the accepted instance even when the form is unloaded or several buff
// changes arrive between frames. Buff ids are never reused. If the owner expires,
// a superseded instance must not light the panel again without a fresh change.
void WorldHost::acceptProc(SlotId unit, SlotId id, const FixtureBuff& effect) {
    if (unit != roster_.avatarId())
        return;
    for (std::size_t i = 0; i < kPanels.size(); ++i) {
        const auto& panel = kPanels.at(i);
        if (effect.remainingMs > 0 &&
            (matches(effect, panel.single) || matches(effect, panel.stacked))) {
            if (effect.remainingMs > kFadeMs)
                procs_.at(i) = id;
        } else if (procs_.at(i) == id) {
            procs_.at(i).reset();
        }
    }
}

bool ClientHud::gainedSpell(const FixtureSpell& spell) const {
    if (!live(procsForm_) || !optionEnabled(QStringLiteral("procs_visualization_show"), true))
        return false;
    const auto& world = *run_->world();
    for (std::size_t i = 0; i < kPanels.size(); ++i)
        if (const auto* buff = currentProc(world, i);
            buff && buff->gainSpells.contains(spell.sysName))
            return true;
    return false;
}

void ClientHud::setupProcs(Widget& form) {
    procsForm_ = &form;
    form.TransparentInput = true;
    for (auto* section : WidgetRegistry::childrenOf(form)) {
        section->TransparentInput = true;
        show(section, false);
        for (auto* panel : WidgetRegistry::childrenOf(*section)) {
            panel->TransparentInput = true;
            show(panel, false);
            for (auto* part : WidgetRegistry::childrenOf(*panel)) {
                part->TransparentInput = true;
                show(part, false);
                auto* timer = at(part, {"Timer"});
                if (timer)
                    timer->TransparentInput = true;
                if (auto* value = at(timer, {"Label"})) {
                    value->TransparentInput = true;
                    value->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
                    value->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
                }
            }
        }
    }
}

void ClientHud::updateProcs() {
    if (!live(procsForm_))
        return;
    const auto& world = *run_->world();
    auto* section = at(procsForm_, {classPanel(world)});
    const bool enabled = optionEnabled(QStringLiteral("procs_visualization_show"), true);
    show(section, enabled);
    if (!section || !enabled)
        return;
    for (std::size_t i = 0; i < kPanels.size(); ++i) {
        const auto& descriptor = kPanels.at(i);
        auto* panel = at(section, {descriptor.widget});
        if (!panel)
            continue;
        const auto* effect = currentProc(world, i);
        if (!effect) {
            show(panel, false);
            continue;
        }
        // The sections carry different numbers of parts, even for the same
        // group. Use the highest available variant up to the requested stack.
        int variant =
            matches(*effect, descriptor.stacked) ? std::clamp(effect->stackCount, 1, 10) : 1;
        Widget* selected = nullptr;
        while (variant > 0 && !selected)
            selected = at(panel, {std::format("Part{:02}", variant--)});
        show(panel, selected != nullptr);
        if (!selected)
            continue;
        for (auto* part : WidgetRegistry::childrenOf(*panel))
            show(part, part == selected);
        auto* timer = at(selected, {"Timer"});
        auto* value = at(timer, {"Label"});
        show(timer, effect->showsDuration());
        const auto left = std::max<std::int64_t>(0, effect->remainingMs);
        const auto seconds = left / 1000 + (left % 1000 != 0 ? 1 : 0);
        markup(value, QStringLiteral("<body alignx='center' aligny='middle' fontsize='13'"
                                     " outline='1' color='0xffffffff'>%1</body>")
                          .arg(seconds));
        // Widget fade is local, so the timer and its text must fade separately.
        const auto fade = static_cast<float>(std::min(left, kFadeMs)) / static_cast<float>(kFadeMs);
        for (auto* layer : {selected, timer, value})
            if (layer && layer->fade != fade) {
                layer->fade = fade;
                run_->binding().registry().touch();
            }
    }
}

} // namespace aoui::emu
