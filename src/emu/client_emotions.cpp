#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <ranges>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_services.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr auto kCell = 48.0F;
constexpr auto kWidth = 256.0F;
constexpr int kColumns = 4;
constexpr int kRows = 10;

} // namespace

void ClientHud::setupEmoteDock(Widget& form) {
    auto* dock = at(&form, {"Dock"});
    auto* buttons = at(dock, {"Emotes"});
    if (!dock || !buttons)
        return;
    show(dock, true);
    dock->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 426.0F, .Size = 80.0F};
    dock->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 124.0F, .Size = 36.0F};
    dock->Priority = 20;
    for (auto* child : WidgetRegistry::childrenOf(*dock))
        show(child, child == buttons);
    buttons->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
    buttons->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
    for (auto* child : WidgetRegistry::childrenOf(*buttons)) {
        const bool mood = child->Name == "Moods";
        show(child, mood || child->Name == "Emotes");
        if (mood || child->Name == "Emotes") {
            child->Placement.X = {
                .Align = WIDGET_ALIGN_LOW, .Pos = mood ? 42.0F : 4.0F, .Size = 32.0F};
            child->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 32.0F};
            if (mood && resolveTexture_) {
                const auto& choices = run_->world()->services().emotes();
                const auto first = std::ranges::find(choices, true, &FixtureEmote::hasMood);
                if (first != choices.end() && !first->imageRef.isEmpty()) {
                    auto* icon = panel(*child, "MoodIcon");
                    icon->TransparentInput = true;
                    icon->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
                    icon->Placement.Y = icon->Placement.X;
                    addTextureLayer(*icon);
                    run_->binding().textures().set(*icon,
                                                   resolveTexture_(first->imageRef.toStdString()));
                }
            }
            action(child, Control::WindowToggle,
                   static_cast<int>(mood ? Window::Moods : Window::Emotions));
        }
    }
}

void ClientHud::setupEmotions(Widget& form) {
    emotes_.clear();
    show(&form, true);
    form.PickChildrenOnly = true;
    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, false);

    const auto& emotes = run_->world()->services().emotes();
    for (const auto kind : {Window::Emotions, Window::Moods}) {
        const bool mood = kind == Window::Moods;
        auto* main = at(&form, {mood ? "PanelMood" : "PanelEmote"});
        windows_.at(static_cast<std::size_t>(kind)) = main;
        const auto* sample = at(&form, {mood ? "ElementMood" : "ElementEmote"});
        if (!main || !sample)
            continue;
        main->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 258.0F, .Size = kWidth};
        markup(at(main, {"Header"}), clientHeading(mood ? caption("Moods") : caption("Emotions")));
        action(at(main, {"Cross"}), Control::WindowClose, static_cast<int>(kind));

        int count = 0;
        for (const auto& [index, emote] : std::views::enumerate(emotes)) {
            if (count == kColumns * kRows)
                break;
            if (emote.hasMood != mood)
                continue;
            auto* root = copy(*main, *sample, std::format("Emote{:02}", count + 1));
            if (!root)
                continue;
            show(root, true);
            auto* icon = panel(*root, "Icon");
            icon->TransparentInput = true;
            icon->Priority = 2;
            icon->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 4.0F, .HighPos = 4.0F};
            icon->Placement.Y = icon->Placement.X;
            addTextureLayer(*icon);
            if (resolveTexture_ && !emote.imageRef.isEmpty())
                run_->binding().textures().set(*icon,
                                               resolveTexture_(emote.imageRef.toStdString()));
            auto* title = label(*root, "Name");
            title->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
            title->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
            markup(title, clientHeading(emote.name.left(1)));
            show(title, run_->binding().textures().value(*icon).value_or(nullptr) == nullptr);
            action(root, Control::EmoteCell, static_cast<int>(emotes_.size()));
            emotes_.push_back(
                {.root = root, .icon = icon, .emote = static_cast<std::size_t>(index)});
            ++count;
        }

        const auto rows = std::max(1, (count + kColumns - 1) / kColumns);
        const auto height = kCell * static_cast<float>(rows);
        const auto width = kCell * static_cast<float>(std::min(count, kColumns));
        main->Placement.Y = {
            .Align = WIDGET_ALIGN_HIGH, .HighPos = 168.0F, .Size = height + (mood ? 92.0F : 80.0F)};
        for (int i = 0; i < count; ++i) {
            auto* root = emotes_.at(emotes_.size() - static_cast<std::size_t>(count - i)).root;
            root->Placement.X.Pos =
                (kWidth - width) / 2.0F + kCell * static_cast<float>(i % kColumns);
            const int row = i / kColumns;
            root->Placement.Y.Pos = 38.0F + kCell * static_cast<float>(row);
        }
        auto* name = label(*main, "Caption");
        name->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 12.0F, .HighPos = 12.0F};
        name->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = height + 38.0F, .Size = 24.0F};
        if (count == 1) {
            const auto& emote = emotes.at(emotes_.back().emote);
            markup(name, clientHeading(emote.name + QStringLiteral("  ") + emote.aliases.value(0)));
        } else if (count == 0)
            markup(name, clientHeading(caption("Empty")));
        if (mood) {
            name->TransparentInput = false;
            action(name, Control::ClearMood);
        }
    }
}

void ClientHud::updateEmotions() {
    auto* main = window(Window::Moods);
    if (!shown(main))
        return;
    const auto& world = *run_->world();
    const auto& mood = world.avatar().moodEmote;
    auto* reset = at(main, {"Caption"});
    markup(reset, clientHeading(mood.isEmpty() ? caption("No mood") : caption("Clear mood")));
    for (const auto& cell : emotes_) {
        const auto* emote = atOrNull(world.services().emotes(), cell.emote);
        if (!emote || !emote->hasMood || !live(cell.root))
            continue;
        auto& registry = run_->binding().registry();
        const int variant = emote->sysName == mood ? 1 : 0;
        if (const auto* button = at(cell.root, {"Button"});
            live(button) && registry.variantOf(*button) != variant)
            registry.setVariant(*button, variant);
    }
}

TooltipRequest ClientHud::emoteTooltip(std::size_t index, const Widget* widget) const {
    const auto* emote = atOrNull(run_->world()->services().emotes(), index);
    if (!emote || !live(widget))
        return {};
    return {.active = true,
            .name = emote->name,
            .description = emote->description + u'\n' + emote->aliases.join(QStringLiteral(", ")),
            .rect = run_->layout().rectOf(*widget)};
}

} // namespace aoui::emu
