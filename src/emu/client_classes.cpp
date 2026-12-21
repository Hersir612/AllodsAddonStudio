#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string_view>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/reaction_bus.h"
#include "emu/widget_registry.h"
#include "io/client_interface.h"
#include "model/widget.h"

namespace aoui::emu {
namespace {
constexpr int kClassKeys = 8;

[[nodiscard]] QString actionName(int slot) {
    return QStringLiteral("class_action_0%1").arg(slot + 1);
}

[[nodiscard]] bool petClass(const WorldHost& world) {
    const auto& name = world.avatar().className;
    return name == u"DRUID" || name == u"NECROMANCER";
}

[[nodiscard]] std::optional<std::size_t> classIndex(const WorldHost& world, int slot) {
    const auto& name = world.avatar().className;
    const auto& data = world.settings();
    const auto* commands = name == u"ENGINEER"  ? &data.engineerPetCommands
                           : name == u"PSIONIC" ? &data.psionicOrders
                           : name == u"WARLOCK" ? &data.formSpells
                                                : nullptr;
    if (!commands || slot < 0 || slot >= commands->size() || commands->at(slot).isEmpty())
        return {};
    const auto found = std::ranges::find(data.spells, commands->at(slot), &FixtureSpell::sysName);
    if (found == data.spells.end())
        return {};
    return static_cast<std::size_t>(std::ranges::distance(data.spells.begin(), found));
}

} // namespace

void ClientHud::decoration(model::Widget& widget) {
    widget.PickChildrenOnly = true;
    for (auto* child : WidgetRegistry::childrenOf(widget))
        decoration(*child);
}

void ClientHud::setupClass(std::string_view addon, model::Widget& form) {
    auto& world = *run_->world();
    const bool active = addon == io::ClientInterface::classAddon(world.avatar().className);
    show(&form, active);
    if (!active)
        return;
    classForm_ = &form;
    // The managed action bar has priority 3000. Use the class tier of the
    // state prelude so its bottom frame cannot cover the controls.
    form.Priority = 4100;
    decoration(form);
    if (petClass(world))
        setupPets(addon, form);
    else
        setupCasters(addon, form);
}

QString ClientHud::classKey(int slot) const {
    const auto* bind =
        run_->world()->services().bind(QStringLiteral("mission_class_actions"), actionName(slot));
    return bind ? bind->keys.value(0) : QString{};
}

std::optional<int> ClientHud::classForKey(const QString& key) const {
    if (!live(classForm_))
        return {};
    for (int slot = 0; slot < kClassKeys; ++slot) {
        const auto* bind = run_->world()->services().bind(QStringLiteral("mission_class_actions"),
                                                          actionName(slot));
        if (bind && bind->keys.contains(key, Qt::CaseInsensitive))
            return slot;
    }
    return {};
}

const FixtureSpell* ClientHud::classSpell(int slot) const {
    const auto& world = *run_->world();
    const auto index = classIndex(world, slot);
    return index ? &world.settings().spells.at(*index) : nullptr;
}

bool ClientHud::classCommand(int slot) {
    if (!live(classForm_))
        return false;
    auto& world = *run_->world();
    bool accepted = false;
    if (petClass(world))
        accepted = world.petCommand(slot);
    else if (const auto index = classIndex(world, slot))
        accepted = world.startCasting(*index);
    if (accepted)
        updateCasts();
    return accepted;
}

void ClientHud::updateClassButton(model::Widget* widget, int slot) {
    if (!live(widget))
        return;
    const auto& world = *run_->world();
    const auto* spell = classSpell(slot);
    const bool enabled =
        spell ? world.classSpellReady(*spell) : petClass(world) && world.canPetCommand(slot);
    widget->PickChildrenOnly = false;
    widget->TransparentInput = false;
    if (widget->Enabled != enabled) {
        widget->Enabled = enabled;
        run_->binding().registry().touch();
    }
}

TooltipRequest ClientHud::classTooltip(int slot) const {
    const auto* spell = classSpell(slot);
    return {.active = true,
            .name = spell ? spell->name : petCommandLabel(slot),
            .description = spell ? spell->description : classKey(slot)};
}

} // namespace aoui::emu
