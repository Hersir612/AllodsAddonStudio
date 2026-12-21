#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <unordered_set>
#include <vector>

#include <QString>
#include <QStringList>

#include "base/fs_util.h"
#include "model/ref.h"
#include "model/sounds.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"

// The addon's sounds, as the Sounds panel and the "assign a sound" commands
// see them -- read straight off the graph, no UI.
//
// Three XDB shapes make one sound usable, and the editor used to leave the
// user to connect them by hand:
//   * the bank (`.bsb` + `.bev`) behind an FMODProject holds the audio;
//   * UIAddon.soundsGroups -> UIRelatedSounds.Items names each event for Lua
//     (`common.GetAddonRelatedSoundGroup(group):GetSound(name)`);
//   * a UIWidgetSound file wraps one event so a widget can point at it from
//     soundShow / soundHide, or a button from its variants' soundPress /
//     soundOver.
// Everything here is about the second and third: which sounds the addon
// declares, and which of them a given widget plays when.
namespace aoui::app::sounds {

// When a widget plays a sound of its own accord.
enum class Slot : std::uint8_t { Press, Over, Show, Hide };

inline constexpr std::array kSlots{Slot::Press, Slot::Over, Slot::Show, Slot::Hide};

// Press and Over belong to a button's variants; Show and Hide to any widget.
[[nodiscard]] constexpr bool isButtonSlot(Slot slot) noexcept {
    return slot == Slot::Press || slot == Slot::Over;
}

[[nodiscard]] inline bool slotApplies(const model::Widget& widget, Slot slot) {
    return !isButtonSlot(slot) || dynamic_cast<const model::WidgetButton*>(&widget) != nullptr;
}

// One sound the addon declares.
struct Entry {
    QString group;                            // UIAddon.soundsGroups[i].groupName
    QString name;                             // UISoundResource.name -- what Lua asks for
    QString event;                            // Sound2D.name, "project/event"
    model::UIRelatedSounds* related = nullptr; // the group's item list
    model::FMODProject* project = nullptr;     // null when the href did not resolve
    int uses = 0;                              // widget slots that play it
};

// The first addon-local .bsb a project lists; empty when it has none (ingame
// banks live in the client's paks and cannot be read from the addon tree).
[[nodiscard]] inline QString bankFile(const model::FMODProject& project) {
    for (const model::TextRef& bank : project.fmodBanks)
        if (!bank.isIngame && !bank.empty())
            return io::toQString(io::resolveCaseInsensitive(bank.fullPath()));
    return {};
}

// The tail of "project/event": the name the bank stores the sample under.
[[nodiscard]] inline QString sampleOf(const QString& event) { return event.section(u'/', -1); }

// The event a widget-sound reference plays ("" for none, or for a reference to
// something that is not a UIWidgetSound).
[[nodiscard]] inline QString eventOf(const model::Ref<model::WidgetSoundBase>& ref) {
    const auto* const sound = dynamic_cast<const model::UIWidgetSound*>(ref.target);
    return sound != nullptr ? QString::fromStdString(sound->sound.name) : QString();
}

// Every event a widget's slot plays. Show and Hide give at most one; a button's
// Press and Over give one per variant that has it set, without repeats -- the
// usual button has one variant, and the usual many-variant button plays the
// same click in all of them.
[[nodiscard]] inline QStringList eventsOf(const model::Widget& widget, Slot slot) {
    QStringList out;
    const auto note = [&out](const model::Ref<model::WidgetSoundBase>& ref) {
        const QString event = eventOf(ref);
        if (!event.isEmpty() && !out.contains(event))
            out << event;
    };
    switch (slot) {
    case Slot::Show:
        note(widget.soundShow);
        break;
    case Slot::Hide:
        note(widget.soundHide);
        break;
    case Slot::Press:
    case Slot::Over:
        if (const auto* const button = dynamic_cast<const model::WidgetButton*>(&widget))
            for (const model::WidgetButtonVariant& variant : button->Variants)
                note(slot == Slot::Press ? variant.soundPress : variant.soundOver);
        break;
    }
    return out;
}

// Visit every widget reachable from `root`, once each (a prototype is reached
// through every instance of it).
inline void forEachWidget(model::XdbObject* root,
                          std::function_ref<void(model::Widget&)> visit) {
    std::unordered_set<const model::XdbObject*> seen;
    const auto walk = [&](this auto&& self, model::XdbObject* obj) -> void {
        if (obj == nullptr || !seen.insert(obj).second)
            return;
        if (auto* const widget = dynamic_cast<model::Widget*>(obj))
            visit(*widget);
        obj->collectChildren([&self](const QString&, model::XdbObject* child) { self(child); });
    };
    walk(root);
}

// The sounds the addon declares, group by group in AddonDesc order, each with
// the number of widget slots that play it.
[[nodiscard]] inline std::vector<Entry> list(model::UIAddon& addon) {
    std::vector<Entry> out;
    for (const model::UIRelatedSoundsGroup& group : addon.soundsGroups) {
        auto* const related = dynamic_cast<model::UIRelatedSounds*>(group.sounds.target);
        if (related == nullptr)
            continue; // an href that did not load: the validator's business
        for (const model::UISoundResource& item : related->Items)
            out.push_back({.group = QString::fromStdString(group.groupName),
                           .name = QString::fromStdString(item.name),
                           .event = QString::fromStdString(item.resource.name),
                           .related = related,
                           .project =
                               dynamic_cast<model::FMODProject*>(item.resource.project.target),
                           .uses = 0});
    }
    if (out.empty())
        return out;
    forEachWidget(&addon, [&out](const model::Widget& widget) {
        for (const Slot slot : kSlots)
            for (const QString& event : eventsOf(widget, slot))
                for (Entry& entry : out)
                    if (entry.event == event)
                        ++entry.uses;
    });
    return out;
}

// What a widget plays, slot by slot -- the before/after of an assignment, held
// as values: a pointer into `Variants` would not survive the undo of a command
// that replaced the vector.
struct WidgetSounds {
    model::Ref<model::WidgetSoundBase> show;
    model::Ref<model::WidgetSoundBase> hide;
    std::vector<model::WidgetButtonVariant> variants; // a button's; empty otherwise
};

[[nodiscard]] inline WidgetSounds capture(const model::Widget& widget) {
    WidgetSounds out{.show = widget.soundShow, .hide = widget.soundHide, .variants = {}};
    if (const auto* const button = dynamic_cast<const model::WidgetButton*>(&widget))
        out.variants = button->Variants;
    return out;
}

inline void apply(model::Widget& widget, const WidgetSounds& state) {
    widget.soundShow = state.show;
    widget.soundHide = state.hide;
    if (auto* const button = dynamic_cast<model::WidgetButton*>(&widget))
        button->Variants = state.variants;
}

// `state` with `slot` pointed at `sound` (an empty Ref clears it). A button
// slot goes into EVERY variant: a variant is a look of the button, not a
// separate button, and a click that is silent in one of them is a bug nobody
// asked for. A button with no variants at all gets one to carry the sound.
[[nodiscard]] inline WidgetSounds withSlot(WidgetSounds state, Slot slot,
                                           const model::Ref<model::WidgetSoundBase>& sound) {
    switch (slot) {
    case Slot::Show:
        state.show = sound;
        break;
    case Slot::Hide:
        state.hide = sound;
        break;
    case Slot::Press:
    case Slot::Over:
        if (state.variants.empty() && !sound.empty())
            state.variants.emplace_back();
        for (model::WidgetButtonVariant& variant : state.variants)
            (slot == Slot::Press ? variant.soundPress : variant.soundOver) = sound;
        break;
    }
    return state;
}

// The Lua that plays a declared sound, ready to paste into a script.
[[nodiscard]] inline QString luaSnippet(const Entry& entry) {
    return QStringLiteral("local group = common.GetAddonRelatedSoundGroup(\"%1\")\n"
                          "local sound = common.CreateSound(group:GetSound(\"%2\"))\n"
                          "sound:Play()\n")
        .arg(entry.group, entry.name);
}

} // namespace aoui::app::sounds
