#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/transforms.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_mounts.h"
#include "emu/world_services.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr float kSkinStep = 36.0F;
constexpr float kExperienceWidth = 240.0F;
constexpr double kSecond = 1000.0;
constexpr std::int64_t kMinute = 60'000;

[[nodiscard]] QString centered(const QString& title) {
    return QStringLiteral("<body alignx='center' aligny='middle' color='0xffffde9f'>%1</body>")
        .arg(title.toHtmlEscaped());
}

void center(Widget* widget, float top, float width, float height) {
    if (!widget)
        return;
    widget->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = width};
    widget->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = top, .Size = height};
}

[[nodiscard]] int healthOf(const FixtureMount& mount) {
    const int limit = std::max(0, mount.currentLevelStats.health);
    return std::clamp(mount.health.value_or(limit), 0, limit);
}

[[nodiscard]] QString healthText(const FixtureMount& mount) {
    return QStringLiteral("%1 / %2").arg(healthOf(mount)).arg(mount.currentLevelStats.health);
}
} // namespace

void ClientHud::updateMountPlate() {
    if (!live(mountPlate_))
        return;
    const auto& mounts = run_->world()->mounts();
    const auto* mount = mounts.active() ? mounts.at(*mounts.active()) : nullptr;
    const auto* record = run_->binding().registry().find(*mountPlate_);
    show(mountPlate_, mount != nullptr && record != nullptr && !record->hiddenByScript);
    if (!mount)
        return;
    const int limit = mount->currentLevelStats.health;
    const auto percent = limit > 0 ? static_cast<int>(100LL * healthOf(*mount) / limit) : 0;
    updateBar(mountHealth_, percent, healthText(*mount));
    markup(mountHealth_.label, centered(healthText(*mount)));
    auto* hungry = at(mountPlate_, {"Hungry"});
    show(hungry, mount->canBeFeeded && mount->satiationMs <= 0);
    markup(hungry, centered(caption("Hungry")));
}

std::optional<MountRide> ClientHud::mountRide(PanelAction action) const {
    const auto& mounts = run_->world()->mounts();
    if (action.type == ActionType::Mount ||
        (action.type == ActionType::Metamorph && mounts.stable().metamorph == action.index))
        return mounts.preferred(action.index);
    if (action.type == ActionType::MountSkin) {
        const MountRide ride{.mount = action.index,
                             .look = {.mount = action.index, .skin = action.skin}};
        if (mounts.available(ride))
            return ride;
    }
    return std::nullopt;
}

TooltipRequest ClientHud::mountTooltip(PanelAction action, const Widget* widget) const {
    const auto ride = mountRide(action);
    if (!ride || !live(widget))
        return {};
    const auto& mounts = run_->world()->mounts();
    const auto& mount = *mounts.at(ride->mount);
    const auto& skin = *mounts.skin(ride->look);
    const auto title = action.type == ActionType::MountSkin
                           ? QStringLiteral("%1 — %2").arg(mount.name, skin.name)
                           : mount.name;
    QStringList details{mount.description, skin.description, skin.sourceDescription};
    details.removeAll(QString{});
    details.append(caption("Summon %1 s")
                       .arg(static_cast<double>(mount.currentLevelStats.castTimeMs) / kSecond));
    return {.active = true,
            .name = title,
            .description = details.join(u'\n'),
            .rect = run_->layout().rectOf(*widget)};
}

void ClientHud::setupStable() {
    stable_ = {};
    auto* main = window(Window::Stable);
    auto* stable = at(main, {"StableTab"});
    auto* exo = at(main, {"ExoTab"});
    auto* tabs = at(main, {"TabsPanel"});
    show(at(main, {"Control3D"}), false);
    show(at(exo, {"Talents"}), false);
    show(at(stable, {"MetamorphLocked"}), false);
    show(at(stable, {"MetamorphPanel", "SpeedUp"}), false);
    show(at(stable, {"MountRank"}), false);
    if (auto* rank = at(stable, {"RankLabel"}))
        rank->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 30.0F, .Size = 110.0F};
    const auto arrows = [&](Widget* strip, Control kind) {
        action(at(strip, {"Previous"}), kind, -1);
        action(at(strip, {"Next"}), kind, 1);
    };
    arrows(at(stable, {"MountSelect"}), Control::StableMountPage);
    for (auto* tab : {stable, exo}) {
        const auto title = tab == stable ? caption("Stable") : caption("Exoskeleton");
        auto* button = at(tabs, {tab == stable ? "Stable" : "Exo"});
        action(button, Control::StableTab, tab == stable ? 0 : 1);
        markup(button, centered(title));
        markup(at(tab, {"WindowHeader", "HeaderText"}), centered(title));
        action(at(tab, {"GoldenCorner", "CornerCross"}), Control::WindowClose,
               static_cast<int>(Window::Stable));
        arrows(at(tab, {"SkinSelect"}), Control::StableSkinPage);
        auto* bottom = at(tab, {"MountStats", "Bottom"});
        auto* spinner = at(bottom, {"FeedSpinner"});
        action(at(spinner, {"BtnLeft"}), Control::StablePortion, -1);
        action(at(spinner, {"BtnRight"}), Control::StablePortion, 1);
        if (auto* edit = at(spinner, {"Edit"}))
            edit->TransparentInput = true;
        show(at(bottom, {"Food", "ContextBuy"}), false);
        show(at(bottom, {"Limit"}), false);
        if (auto* food = at(bottom, {"Food"}))
            food->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 22.0F, .Size = 330.0F};
        if (auto* portions = at(bottom, {"FeedingLabel"}))
            portions->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 22.0F, .Size = 90.0F};
        if (auto* exp = at(bottom, {"Exp"}))
            exp->Placement.X = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 20.0F, .Size = 115.0F};
        if (auto* bar = at(bottom, {"ExpBarBack"}))
            bar->Placement.X.Size = kExperienceWidth - 60.0F;
        action(at(tab, {"ButtonFeed"}), Control::StableFeed);
        markup(at(tab, {"ButtonFeed"}), centered(caption("Feed")));
        action(at(tab, {"ButtonMount"}), Control::StableRide);
        action(at(tab, {"ButtonDismiss"}), Control::StableDismount);
        markup(at(tab, {"ButtonDismiss"}), centered(caption("Dismount")));
    }

    // One drag source per physical cell. Rebind the identities on each page turn.
    const auto cell = [&](Widget* root, Widget* picture = nullptr) {
        auto* icon = picture ? picture : at(root, {"Frame", "Icon"});
        if (icon)
            addTextureLayer(*icon);
        for (const auto* name : {"Shield", "ContextBuy", "StatIcon", "TopLeftIcon", "Skins"})
            show(at(root, {name}), false);
        action(root, Control::StableCell, static_cast<int>(stable_.cells.size()));
        stable_.cells.push_back({.root = root, .icon = icon});
    };
    for (std::size_t i = 1; i <= kMountPage; ++i)
        cell(at(stable, {"MountSelect", "Slots", std::format("MountSlot{:02}", i)}));
    cell(at(stable, {"MetamorphPanel", "Slot"}));
    auto* preview = panel(*main, "Preview");
    preview->PickChildrenOnly = false;
    center(preview, 125.0F, 146.0F, 146.0F);
    cell(preview, preview);
    center(label(*main, "Description"), 279.0F, 384.0F, 28.0F);
    center(label(*main, "SkinName"), 309.0F, 380.0F, 25.0F);
    for (std::size_t i = 1; i <= kSkinPage; ++i)
        cell(at(stable, {"SkinSelect", "Slots", std::format("SkinSlot{:02}", i)}));
    // The exoskeleton strip ships as a single template.
    auto* strip = at(exo, {"SkinSelect", "Slots"});
    const auto* sample = at(strip, {"Slot"});
    if (strip)
        strip->Placement.X.Size = kSkinStep * kSkinPage;
    for (std::size_t i = 0; i < kSkinPage; ++i) {
        auto* root = i != 0 && sample ? copy(*strip, *sample, std::format("Slot{:02}", i + 1))
                                      : at(strip, {"Slot"});
        if (root) {
            root->Placement.X.Pos = static_cast<float>(i) * kSkinStep;
            root->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 33.0F};
        }
        cell(root);
    }
}

void ClientHud::updateStable() {
    auto* main = window(Window::Stable);
    if (!shown(main))
        return;
    auto& view = stable_;
    const auto& mounts = run_->world()->mounts();
    const auto& data = mounts.stable();
    const bool exo = view.tab == StableTab::Exo;
    auto* stable = at(main, {"StableTab"});
    auto* tab = at(main, {exo ? "ExoTab" : "StableTab"});
    show(stable, !exo);
    show(at(main, {"ExoTab"}), exo);
    selectTabs(std::array{at(main, {"TabsPanel", "Stable"}), at(main, {"TabsPanel", "Exo"})},
               exo ? 1 : 0);
    if (!view.selected && mounts.count() != 0) {
        view.selected = mounts.active().value_or(0);
        view.firstMount = *view.selected / kMountPage * kMountPage;
    }
    const auto selected = exo ? data.exoMount : view.selected;
    const auto* mount = selected ? mounts.at(*selected) : nullptr;
    const auto worn = mount ? mounts.worn(*selected) : std::nullopt;
    if (mount && (!view.look || view.lastWorn != worn)) {
        const auto ride = mounts.preferred(*selected);
        view.look = ride ? std::optional{ride->look} : std::nullopt;
        view.lastWorn = worn;
        view.firstSkin = view.look ? view.look->skin / kSkinPage * kSkinPage : 0;
    }

    constexpr auto kPreview = kMountPage + 1;
    const auto bind = [&](std::size_t index, std::optional<PanelAction> action, bool chosen,
                          bool active) {
        auto& cell = view.cells.at(index);
        auto ride = action ? mountRide(*action) : std::nullopt;
        // The preview shows the selected skin but drags the animal itself.
        if (index == kPreview && ride && view.look)
            ride->look = *view.look;
        const bool locked = action && !ride;
        cell.action = locked && action->type == ActionType::MountSkin ? std::nullopt : action;
        show(at(cell.root, {"Selected"}), chosen);
        show(at(cell.root, {"Star"}), active);
        // Blink is a transient highlight whose opaque centre covers the icon.
        show(at(cell.root, {"Blink"}), false);
        show(at(cell.root, {"Locked"}), locked);
        if (!live(cell.icon))
            return;
        QString ref;
        if (ride)
            ref = mounts.image(*ride);
        else if (action && action->type == ActionType::MountSkin)
            ref = mounts.image(
                {.mount = action->index, .look = {.mount = action->index, .skin = action->skin}});
        else if (action)
            ref = mounts.at(action->index)->imageRef;
        cell.icon->fade = locked ? 0.4F : 1.0F;
        const auto* image =
            resolveTexture_ && !ref.isEmpty() ? resolveTexture_(ref.toStdString()) : nullptr;
        const auto& binding = run_->binding();
        if (binding.textures().value(*cell.icon).value_or(nullptr) != image) {
            binding.textures().set(*cell.icon, image);
            binding.registry().touch();
        }
        show(cell.icon, image != nullptr);
    };
    const auto animal = [&](std::size_t cell, std::optional<std::size_t> id) {
        const auto type = id == data.metamorph ? ActionType::Metamorph : ActionType::Mount;
        bind(cell, id ? std::optional{PanelAction{.type = type, .index = *id}} : std::nullopt,
             id && selected == id, id && mounts.active() == id);
    };
    if (!exo) {
        for (std::size_t i = 0; i < kMountPage; ++i) {
            const auto id = view.firstMount + i;
            animal(i, mounts.at(id) ? std::optional{id} : std::nullopt);
        }
        show(at(stable, {"MountSelect", "Previous"}), view.firstMount > 0);
        show(at(stable, {"MountSelect", "Next"}), view.firstMount + kMountPage < mounts.count());
        auto* meta = at(stable, {"MetamorphPanel"});
        show(meta, data.metamorph.has_value());
        if (data.metamorph) {
            animal(kMountPage, data.metamorph);
            markup(at(meta, {"MetamorphName"}), centered(mounts.at(*data.metamorph)->name));
        }
    }
    animal(kPreview, selected);
    const auto count = mount ? mount->skins.size() : 0;
    show(at(tab, {"SkinSelect", "Previous"}), view.firstSkin > 0);
    show(at(tab, {"SkinSelect", "Next"}), view.firstSkin + kSkinPage < count);
    for (std::size_t i = 0; i < kSkinPage; ++i) {
        const auto id = view.firstSkin + i;
        const auto index = kPreview + 1 + (exo ? kSkinPage : 0) + i;
        const MountSkinRef ref{.mount = selected.value_or(0), .skin = id};
        const PanelAction skin{.type = ActionType::MountSkin, .index = ref.mount, .skin = id};
        bind(index, id < count ? std::optional{skin} : std::nullopt, id < count && view.look == ref,
             id < count && mounts.activeSkin() == ref);
    }

    markup(at(tab, {"Name"}), centered(mount ? mount->name
                                       : exo ? caption("No exoskeleton")
                                             : caption("Empty stable")));
    markup(at(main, {"Description"}), centered(mount ? mount->description : QString{}));
    const auto* skin = mount && view.look ? mounts.skin(*view.look) : nullptr;
    markup(at(main, {"SkinName"}), centered(skin ? skin->name : QString{}));
    show(at(tab, {"RankLabel"}), mount != nullptr);
    show(at(tab, {"MountStats"}), mount != nullptr);
    const bool active = mount != nullptr && selected == mounts.active();
    show(at(tab, {"ButtonDismiss"}), mounts.active().has_value());
    show(at(tab, {"ButtonMount"}), skin != nullptr && (exo || !active || view.look != worn));
    show(at(tab, {"ButtonFeed"}), mount != nullptr && mounts.feedLimit(*selected) > 0);
    if (!mount)
        return;
    markup(at(tab, {"ButtonMount"}),
           centered(active && view.look == worn ? caption("Dismount") : caption("Summon")));
    text(at(tab, {"RankLabel"}), caption("Rank %1").arg(mount->grade));
    auto* top = at(tab, {"MountStats", "Top"});
    const auto& stats = mount->currentLevelStats;
    text(at(top, {"Health"}), caption("Health %1").arg(healthText(*mount)));
    text(at(top, {"Speed"}), caption("Speed %1 m/s").arg(stats.speed));
    text(at(top, {"Regen"}), caption("Regen %1/s").arg(stats.regen));
    text(at(top, {"Summon"}),
         caption("Summon %1 s").arg(static_cast<double>(stats.castTimeMs) / kSecond));
    auto* bottom = at(tab, {"MountStats", "Bottom"});
    text(at(bottom, {"Level"}), caption("Level %1 · Rank %2").arg(mount->level).arg(mount->grade));
    text(at(bottom, {"ExpLabel"}), caption("XP"));
    text(at(bottom, {"Exp"}),
         QStringLiteral("%1 / %2").arg(mount->experience).arg(mount->nextLevelExperience));
    const auto base = static_cast<double>(mount->levelExperience);
    const auto range = static_cast<double>(mount->nextLevelExperience) - base;
    const auto fraction =
        range <= 0 ? 1.0 : (static_cast<double>(mount->experience) - base) / range;
    if (auto* bar = at(bottom, {"ExpBar"}))
        bar->Placement.X.Size =
            (kExperienceWidth - 62.0F) * static_cast<float>(std::clamp(fraction, 0.0, 1.0));
    const auto limit = mounts.feedLimit(*selected);
    view.portions = std::clamp(view.portions, 1, std::max(1, limit));
    auto* spinner = at(bottom, {"FeedSpinner"});
    show(spinner, limit > 0);
    show(at(bottom, {"FeedingLabel"}), limit > 0);
    show(at(bottom, {"Feeding"}), false);
    text(at(bottom, {"FeedingLabel"}), caption("Portions"));
    textValue(at(spinner, {"Edit"}), QString::number(view.portions), {});
    text(at(bottom, {"Food", "Food"}), caption("Food %1").arg(data.foodCount));
    text(at(bottom, {"Hunger"}), mount->canBeFeeded ? caption("Satiation %1 / %2 min")
                                                          .arg(mount->satiationMs / kMinute)
                                                          .arg(data.maxSatiationTime / kMinute)
                                                    : caption("No feeding required"));
}

void ClientHud::stableClick(Button button) {
    auto& world = *run_->world();
    auto& view = stable_;
    const auto& mounts = world.mounts();
    const auto selected = view.tab == StableTab::Exo ? mounts.stable().exoMount : view.selected;
    const auto turn = [&](std::size_t& first, std::size_t page, std::size_t count) {
        if (button.index < 0 && first >= page)
            first -= page;
        else if (button.index > 0 && first + page < count)
            first += page;
    };
    switch (button.control) {
    case Control::StableTab:
        view.tab = button.index == 0 ? StableTab::Animals : StableTab::Exo;
        view.look.reset();
        view.portions = 1;
        break;
    case Control::StableMountPage:
        turn(view.firstMount, kMountPage, mounts.count());
        break;
    case Control::StableSkinPage:
        if (selected)
            turn(view.firstSkin, kSkinPage, mounts.at(*selected)->skins.size());
        break;
    case Control::StableCell: {
        const auto& cell = view.cells.at(static_cast<std::size_t>(button.index));
        if (!cell.action)
            return;
        const auto action = *cell.action;
        if (action.type == ActionType::MountSkin) {
            const MountSkinRef skin{.mount = action.index, .skin = action.skin};
            view.look = skin;
            if (action.index == mounts.stable().metamorph)
                world.setMetamorphSkin(skin);
            else if (mounts.active() == action.index && mounts.activeSkin() != skin)
                static_cast<void>(world.setMountSkin(skin));
        } else if (view.tab == StableTab::Animals) {
            view.selected = action.index;
            view.look.reset();
            view.portions = 1;
        }
        break;
    }
    case Control::StablePortion:
        if (button.index < 0 && view.portions > 1)
            --view.portions;
        else if (button.index > 0 && selected && view.portions < mounts.feedLimit(*selected))
            ++view.portions;
        break;
    case Control::StableFeed:
        if (selected)
            world.feedMount(*selected, view.portions);
        break;
    case Control::StableRide:
        if (selected && view.look) {
            if (selected == mounts.active() && view.look == mounts.activeSkin())
                world.dismount();
            else
                world.summon({.mount = *selected, .look = *view.look});
        }
        break;
    case Control::StableDismount:
        world.dismount();
        break;
    default:
        return;
    }
    updateCasts();
}

} // namespace aoui::emu
