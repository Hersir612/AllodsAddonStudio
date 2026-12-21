#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string_view>
#include <utility>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/widget_registry.h"
#include "io/client_interface.h"
#include "model/textures.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr std::array kCommands{"Attack",           "MoveModeFollow",     "MoveModeStay",
                               "AggroModePassive", "AggroModeDefensive", "AggroModeAggressive"};
constexpr std::array kMiniCommands{"AttackMini", "FollowMini"};
constexpr std::array kLabels{"Attack", "Follow", "Stay", "Passive", "Defensive", "Aggressive"};

[[nodiscard]] std::string_view petAddon(const WorldHost& world) {
    return world.avatar().className == QStringLiteral("DRUID") ? "ClassAddonDruid"
                                                               : "ClassAddonNecromancer";
}

[[nodiscard]] QString currentAndMax(int current, int maximum) {
    return QStringLiteral("<body alignx='center' aligny='middle' fontsize='13' outline='1'"
                          " color='0xffffffff'>%1 / %2</body>")
        .arg(current)
        .arg(maximum);
}
} // namespace

QString ClientHud::petCommandLabel(int slot) const {
    if (slot < 0 || std::cmp_greater_equal(slot, kCommands.size()))
        return {};
    const auto i = static_cast<std::size_t>(slot);
    const bool mini = i < kMiniCommands.size() &&
                      !optionEnabled(QStringLiteral("option_swow_detailed_pet_commands"), false);
    const auto* key = mini ? kMiniCommands.at(i) : kCommands.at(i);
    return stockText(petAddon(*run_->world()), std::format("{}Name", key), kLabels.at(i),
                     "PetActions");
}

void ClientHud::setupPets(std::string_view addon, Widget& form) {
    const auto& world = *run_->world();
    const auto& binding = run_->binding();
    const auto counter = [this](Widget& root, const char* name) {
        auto* value = label(root, name);
        value->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        value->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 18.0F};
        value->Priority = 80;
        return value;
    };
    if (addon == "Plates") {
        auto* pool = at(&form, {"Avatar", "NecromancerPool"});
        show(pool, false);
        if (!pool || world.avatar().className != QStringLiteral("NECROMANCER"))
            return;
        bloodPool_ = setupBar(pool);
        counter(*pool, "BloodCount");
        if (auto* gauge = bloodPool_.gauge) {
            addTextureLayer(*gauge);
            if (const auto* blood =
                    source_->iconTexture("/Interface/Ingame/ContextPlates/Common/"
                                         "NecromancerBloodPool/BloodBack.(UITexture).xdb"))
                binding.textures().set(*gauge, blood);
        }
        return;
    }
    auto* pet = at(&form, {"PetPanel"});
    if (!pet)
        return;
    form.PickChildrenOnly = true;
    pet->PickChildrenOnly = true;
    auto* portrait = at(pet, {"PortraitFrame", "Portrait"});
    if (portrait) {
        portrait->PickChildrenOnly = false;
        portrait->TransparentInput = false;
    }
    action(portrait, Control::PetPortrait);
    if (const auto* image = at(portrait, {"Image"})) {
        const auto* href = addon == "ClassAddonDruid"
                               ? "/Interface/Icons/Spells/Druid/DruidPetGetIt.(UITexture).xdb"
                               : "/Interface/Icons/Spells/Necromancer/SummonGuard.(UITexture).xdb";
        if (const auto* texture = source_->iconTexture(href))
            binding.textures().set(*image, texture);
    }
    if (addon == "ClassAddonDruid" && portrait)
        counter(*portrait, "CommandPoints")->Placement.Y = {
            .Align = WIDGET_ALIGN_HIGH, .HighPos = 3.0F, .Size = 18.0F};
    petHealth_ = setupBar(at(pet, {"HealthPanel", "HealthBar"}));
    if (petHealth_.root)
        counter(*petHealth_.root, "HealthCount");
    if (petHealth_.gauge)
        binding.colours().set(*petHealth_.gauge, LayerColors::Layer::Background,
                              QColor(128, 255, 32), {});

    const auto actions = [&](Widget* row, const auto& commands) {
        for (std::size_t i = 0; i < commands.size(); ++i) {
            auto* cell = at(row, {std::format("Action{:02}", i + 1)});
            action(at(cell, {"Button"}), Control::ClassAction, static_cast<int>(i));
            if (const auto* icon = at(cell, {"Frame", "Icon"}))
                if (const auto* texture =
                        source_->relatedTexture(addon, commands.at(i), "PetActions"))
                    binding.textures().set(*icon, texture);
        }
    };
    actions(at(pet, {"ActionsMini"}), kMiniCommands);
    actions(at(pet, {"ActionsFull"}), kCommands);
}

void ClientHud::updatePets() {
    const auto& world = *run_->world();
    if (live(bloodPool_.root)) {
        const auto* pool = world.sheet().variableNamed(QStringLiteral("BloodPool"));
        const int value = pool ? pool->value : world.settings().necromancerBloodPool;
        const int high = pool ? pool->maxValue : world.settings().necromancerBloodPoolMax;
        const int low = pool ? pool->minValue : 0;
        const auto span = std::int64_t{high} - low;
        const auto filled = (std::int64_t{value} - low) * 100;
        const auto percent = span > 0 ? std::clamp<std::int64_t>(filled / span, 0, 100) : 0;
        updateBar(bloodPool_, static_cast<int>(percent), {});
        markup(at(bloodPool_.root, {"BloodCount"}), currentAndMax(value, high));
    }
    auto* panel = at(classForm_, {"PetPanel"});
    if (!live(panel))
        return;
    const auto* pet = world.roster().activePetOf(world.roster().avatarId());
    show(panel, pet != nullptr);
    if (!pet)
        return;
    const bool full = optionEnabled(QStringLiteral("option_swow_detailed_pet_commands"), false);
    auto* mini = at(panel, {"ActionsMini"});
    auto* detailed = at(panel, {"ActionsFull"});
    show(mini, !full);
    show(detailed, full);
    const auto& binding = run_->binding();
    const auto* art =
        source_->relatedTexture(petAddon(world), full ? "PanelFull" : "PanelMini", "Common");
    if (art && binding.textures().value(*panel) != art) {
        binding.textures().set(*panel, art);
        panel->Placement.Y.Size = static_cast<float>(art->realHeight.value_or(full ? 112 : 85));
        binding.registry().touch();
    }
    const auto& unit = pet->unit;
    auto* portrait = at(panel, {"PortraitFrame", "Portrait"});
    show(at(portrait, {"Combat"}), unit.inCombat && !unit.dead);
    const int maximum = world.settings().druidCommandPointsMax;
    if (auto* points = at(portrait, {"CommandPoints"})) {
        show(points, maximum > 0);
        markup(points, currentAndMax(world.petPoints(), maximum));
    }
    updateBar(petHealth_, unit.dead ? 0 : unit.healthPercent(), {});
    markup(at(petHealth_.root, {"HealthCount"}),
           currentAndMax(unit.dead ? 0 : unit.health, unit.maxHealth));
    const auto count = full ? kCommands.size() : kMiniCommands.size();
    for (int i = 0; std::cmp_less(i, count); ++i) {
        auto* cell = at(full ? detailed : mini, {std::format("Action{:02}", i + 1)});
        updateClassButton(at(cell, {"Button"}), i);
        const bool active = i == 0   ? unit.inCombat
                            : i <= 2 ? !unit.inCombat && i == 1 + world.currentPetMove()
                                     : i == 5 - world.currentPetAggro();
        show(at(cell, {"Autocast"}), !unit.dead && active);
    }
}

} // namespace aoui::emu
