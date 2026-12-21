#include "emu/client_combat_text.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

#include <QColor>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/event_payload.h"
#include "emu/host_world.h"
#include "emu/layer_colors.h"
#include "emu/transforms.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"
#include "model/widget.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;
using Kind = CombatText::Kind;
using Channel = CombatText::Channel;
using Message = CombatText::Message;

constexpr std::int64_t kDamageMs = 2250;
constexpr std::int64_t kPointsMs = 1200;
constexpr std::size_t kDamageRows = 5;
constexpr std::size_t kPointsRows = 20;

void makeTransparent(Widget& node) {
    node.TransparentInput = true;
    node.clipContent = false;
    for (auto* child : WidgetRegistry::childrenOf(node))
        makeTransparent(*child);
}

void follow(Channel& channel, std::optional<SlotId> unit) {
    if (channel.unit != unit) {
        channel.unit = unit;
        channel.messages.clear();
    }
}

void syncUnits(CombatText& panels, const WorldHost& world) {
    const auto avatar = world.roster().avatarId();
    const auto* pet = world.roster().activePetOf(avatar);
    follow(panels.avatar, avatar);
    follow(panels.pet, pet ? std::optional{pet->id} : std::nullopt);
    const auto target = world.targetSlot();
    follow(panels.target, target == avatar || target == panels.pet.unit ? std::nullopt : target);
}

void enqueue(Channel& channel, Message message) {
    if (channel.rows.empty())
        return;
    if (channel.messages.size() == channel.rows.size())
        channel.messages.pop_back();
    channel.messages.push_front(std::move(message));
}

// The stock attachment follows the unit in 3D. Screen-space anchors stand in for
// that projection. The animation itself samples the event's age, even on a frame
// which advanced through several hits at once.
[[nodiscard]] float phase(float age, float start, float duration) {
    return std::clamp((age - start) / duration, 0.0F, 1.0F);
}

[[nodiscard]] float hitScale(float age, bool critical) {
    if (age < 300.0F)
        return std::lerp(2.0F, critical ? 1.2F : 1.0F, age / 300.0F);
    if (critical && age < 600.0F)
        return std::lerp(2.5F, 1.2F, std::abs(age - 450.0F) / 150.0F);
    if (critical && age < 1350.0F)
        return std::lerp(1.2F, 1.0F, (age - 600.0F) / 750.0F);
    return std::lerp(1.0F, 0.2F, phase(age, 1350.0F, 300.0F));
}

[[nodiscard]] QColor tint(const Message& message) {
    switch (message.kind) {
    case Kind::Damage:
        if (message.text.startsWith(u'-'))
            return {255, 133, 133};
        return message.critical ? QColor(255, 135, 0) : QColor(255, 255, 158);
    case Kind::Healing:
        return {156, 255, 161};
    case Kind::Mana:
        return {130, 189, 255};
    case Kind::Energy:
        return {255, 240, 110};
    case Kind::Points:
        return {255, 224, 120};
    }
    std::unreachable();
}

[[nodiscard]] QString formatMessage(const Message& message, const QColor& colour) {
    return QStringLiteral("<body alignx='center' aligny='middle' fontsize='22' "
                          "outline='2' color='0xff%1'>%2</body>")
        .arg(colour.name().mid(1), message.text.toHtmlEscaped());
}

[[nodiscard]] float pointsOffset(float age) {
    if (age < 200.0F)
        return -50.0F - age / 10.0F;
    if (age < 1000.0F)
        return -70.0F - (age - 200.0F) / 20.0F;
    return -110.0F - (age - 1000.0F) / 10.0F;
}
} // namespace

void ClientHud::setupCombatText(std::string_view addon, Widget& form) {
    auto& panels = combatText_;
    if (addon == "ScrollingCombatText") {
        auto& points = panels.points;
        points = {.root = &form};
        auto* item = at(&form, {"Item"});
        if (!item)
            return;
        show(item, false);
        for (std::size_t i = 0; i < kPointsRows; ++i) {
            auto* row = copy(form, *item, std::format("Item{:02}", i));
            if (!row)
                break;
            points.rows.push_back(row);
            row->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 1.0F};
            row->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 1.0F};
            if (auto* value = at(row, {"Text"})) {
                value->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 560.0F};
                value->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 40.0F};
            }
        }
    } else {
        panels.damage = &form;
        show(at(&form, {"ExpPanel"}), false);
        const auto setup = [&](Channel& channel, std::string_view panel, std::string_view prefix,
                               float x, float y) {
            channel = {.root = at(&form, {panel})};
            if (!channel.root)
                return;
            channel.root->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Pos = x, .Size = 10.0F};
            channel.root->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Pos = y, .Size = 10.0F};
            for (std::size_t i = 0; i < kDamageRows; ++i) {
                auto* row = at(channel.root, {std::format("{}{:02}", prefix, i)});
                if (!row)
                    break;
                channel.rows.push_back(row);
                row->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 300.0F};
                row->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 50.0F};
                if (auto* slide = at(row, {"SlidePanel"}))
                    slide->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 200.0F};
                show(row, false);
            }
        };
        setup(panels.avatar, "AvatarPanel", "DmgPanel", 130.0F, 80.0F);
        setup(panels.pet, "AvatarPetPanel", "DmgPanel", 290.0F, 30.0F);
        setup(panels.target, "TargetPanel", "EnemyDmgPanel", -130.0F, -25.0F);
        syncUnits(panels, *run_->world());
    }
    makeTransparent(form);
}

void ClientHud::combatEvent(std::string_view name, const EventPayload& payload, std::int64_t now) {
    if (name == "EVENT_MATCH_MAKING_MEMBERS_ROLES_CHANGED") {
        updateLfgQueueCard();
        return;
    }
    if (name == "EVENT_LFG_VOTE" || name == "EVENT_LFG_VOTE_TERMINATE") {
        updateLfgVote();
        if (const auto* who = std::get_if<Wide>(payload.field("initiator")))
            text(at(lfg_.votePopup, {"Initiator"}), who->text);
        return;
    }
    auto& panels = combatText_;
    const auto& world = *run_->world();
    if (name == "EVENT_CLIENT_MESSAGE" && live(panels.points.root)) {
        const auto* sys = std::get_if<Ascii>(payload.field("sysId"));
        const auto* value = std::get_if<Wide>(payload.field("text"));
        const auto* object = std::get_if<ObjectRef>(payload.field("objectId"));
        if (sys && sys->text == u"ENUM_POINTS_ANNOUNCE" && value && !value->text.isEmpty() &&
            object && world.roster().exists(object->unit))
            enqueue(panels.points, {.startMs = now, .text = value->text, .kind = Kind::Points});
        return;
    }
    if (!live(panels.damage))
        return;
    if (name == "EVENT_AVATAR_TARGET_CHANGED" || name == "EVENT_ACTIVE_PET_CHANGED") {
        syncUnits(panels, world);
        return;
    }
    // Only the base event carries the amount. The world retains routing ids
    // even when a later *_UPDATE will reveal the caster's identity to Lua.
    const bool hit = name == "EVENT_UNIT_DAMAGE_RECEIVED";
    const bool heal = name == "EVENT_UNIT_HEAL_RECEIVED";
    const bool mana = name == "EVENT_MANA_RECEIVED";
    if (!hit && !heal && !mana)
        return;
    const auto subject = payload.subject();
    const auto* unit = subject ? std::get_if<SlotId>(&*subject) : nullptr;
    const auto* amount = std::get_if<std::int64_t>(payload.field(hit    ? "amount"
                                                                 : heal ? "heal"
                                                                        : "addedMana"));
    if (!unit || !amount || (mana ? *amount == 0 : *amount <= 0))
        return;
    const auto* slot = world.roster().find(*unit);
    if (!slot)
        return;
    syncUnits(panels, world);
    Channel* channel = nullptr;
    if (*unit == panels.avatar.unit)
        channel = &panels.avatar;
    else if (*unit == panels.pet.unit && !mana)
        channel = &panels.pet;
    else if (*unit == panels.target.unit && (payload.source() == panels.avatar.unit ||
                                             (hit && payload.sourceOwner() == panels.avatar.unit)))
        channel = &panels.target;
    if (!channel)
        return;
    const auto* critical = std::get_if<bool>(payload.field("isCritical"));
    const auto* resisted = std::get_if<bool>(payload.field("isResisted"));
    if (heal && resisted && *resisted)
        return;
    auto kind = hit ? Kind::Damage : Kind::Healing;
    if (mana)
        kind = slot->unit.manaType == ManaType::Mana ? Kind::Mana : Kind::Energy;
    const auto signedAmount = hit && channel != &panels.target ? -*amount : *amount;
    enqueue(*channel, {.startMs = now,
                       .text = QString::number(signedAmount),
                       .kind = kind,
                       .critical = hit && critical != nullptr && *critical});
}

void ClientHud::updateCombatText() {
    auto& panels = combatText_;
    const auto& world = *run_->world();
    const auto now = world.nowMs();
    const auto& binding = run_->binding();
    const auto draw = [&](Channel& channel) {
        if (!live(channel.root))
            return;
        const bool points = &channel == &panels.points;
        const auto duration = points ? kPointsMs : kDamageMs;
        auto& queue = channel.messages;
        while (!queue.empty() && now - queue.back().startMs >= duration)
            queue.pop_back();
        if (!points)
            show(channel.root, channel.unit.has_value());
        for (std::size_t i = 0; i < channel.rows.size(); ++i) {
            auto* row = channel.rows.at(i);
            show(row, i < queue.size());
            if (!live(row) || i >= queue.size())
                continue;
            const auto& message = queue.at(i);
            const auto age = static_cast<float>(std::max<std::int64_t>(0, now - message.startMs));
            auto* slide = points ? row : at(row, {"SlidePanel"});
            auto* value = at(slide, {"Text"});
            if (!live(slide) || !live(value))
                continue;
            const auto colour = tint(message);
            markup(value, formatMessage(message, colour));
            const auto index = static_cast<float>(i);
            if (points) {
                value->fade = phase(age, 0, 200) - phase(age, 1000, 200);
                value->Placement.Y.Pos = pointsOffset(age) - index * 30.0F;
            } else {
                value->fade = phase(age, 0, 150) - phase(age, 1350, 900);
                binding.transforms().setTextScale(*value, hitScale(age, message.critical));
                row->Placement.Y.Pos = -index * 40.0F - 40.0F * phase(age, 0, 1350);
                const auto direction = &channel == &panels.target ? -1.0F : 1.0F;
                slide->Placement.X.Pos = direction * 40.0F * phase(age, 0, 350);
                if (auto* glow = at(slide, {"Glow"}); live(glow)) {
                    glow->fade = 1.0F - phase(age, 0, message.critical ? 720.0F : 240.0F);
                    glow->Placement.X.Size = 40.0F + 110.0F * phase(age, 0, 240);
                    binding.colours().set(
                        *glow, LayerColors::Layer::Background, colour,
                        {.r = colour.redF(), .g = colour.greenF(), .b = colour.blueF(), .a = 1.0F});
                }
            }
            binding.registry().touch();
        }
    };
    if (live(panels.damage)) {
        syncUnits(panels, world);
        draw(panels.avatar);
        draw(panels.pet);
        draw(panels.target);
    }
    draw(panels.points);
}
} // namespace aoui::emu
