#include "emu/combat_director.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <utility>

#include <QStringView>

#include "base/narrow_number.h"
#include "emu/combat_script.h"
#include "emu/event_payload.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/world_ids.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "emu/world_ships.h"

using namespace Qt::Literals::StringLiterals;

namespace aoui::emu {

void CombatDirector::play(CombatScript script, std::int64_t nowMs) {
    if (std::ranges::any_of(script.steps, [](const CombatStep& step) {
            using enum CombatStep::Verb;
            return step.verb == Checkpoint || step.verb == BattleScore || step.verb == BattleFinish;
        }))
        world_->queues().startBattleClock();
    script_ = std::move(script);
    startedMs_ = nowMs;
    next_ = 0;
    playing_ = true;
}

void CombatDirector::advance(std::int64_t nowMs) {
    if (!playing_)
        return;
    const std::int64_t position = nowMs - startedMs_;
    while (const CombatStep* const step = atOrNull(script_.steps, next_)) {
        if (step->atMs > position)
            break;
        // The cursor moves BEFORE the step runs: a handler that raises must not
        // leave the same step ready to run again on the next frame.
        ++next_;
        world_->runCombatStep(base::addSaturating(startedMs_, step->atMs), [&] { run(*step); });
    }
    if (next_ >= script_.steps.size())
        playing_ = false;
}

std::optional<SlotId> CombatDirector::resolve(const QString& name) const {
    const WorldRoster& roster = world_->roster();
    if (name.isEmpty())
        return std::nullopt;
    if (name == "avatar"_L1)
        return roster.avatarId();
    if (name == "target"_L1)
        return world_->targetSlot();
    for (const WorldRoster::UnitSlot* const slot : roster.live())
        if (slot->unit.name == name)
            return slot->id;
    return std::nullopt;
}

namespace {

// Ship devices have their own ObjectIds, separate from the creature roster.
[[nodiscard]] std::optional<CombatTarget> combatTarget(const WorldHost& world, QStringView name,
                                                       std::optional<SlotId> target) {
    constexpr QStringView prefix = u"device:";
    if (!name.startsWith(prefix))
        return target;
    name = name.sliced(prefix.size());
    const auto active = world.ships().active();
    const auto* ship = active ? world.ships().at(*active) : nullptr;
    if (ship && !name.isEmpty())
        for (const auto& [i, device] : std::views::enumerate(ship->devices))
            if (device.mounted && device.name == name)
                return world.ships().mountedId(*active, static_cast<std::size_t>(i));
    return std::nullopt;
}

void deliverChat(WorldHost& world, const CombatStep& step, SlotId source) {
    const auto* slot = world.roster().find(source);
    if (!slot)
        return;
    EventPayload chat;
    chat.set("sender", Wide{slot->unit.name})
        .set("senderId", ObjectRef{.unit = source})
        .set("shard", Wide{world.settings().shardName})
        .set("isAlive", !slot->unit.dead)
        .set("isEcho", step.isEcho)
        .set("spamWeight", std::int64_t{0})
        .set("msg", Wide{step.text});
    if (step.chatChannel.isEmpty())
        chat.set("chatType", std::int64_t{step.chatType});
    else
        chat.set("chatType", ConstantRef{.name = step.chatChannel});
    if (!step.chatRecipient.isEmpty())
        chat.set("recipient", Wide{step.chatRecipient});
    if (slot->unit.player)
        chat.set("senderUniqueId", UniqueRef{.unit = source});
    world.fireEvent("EVENT_CHAT_MESSAGE", chat);
}

void changeBuff(WorldHost& world, const CombatStep& step, SlotId target,
                std::optional<SlotId> source) {
    auto& roster = world.roster();
    const auto* caster = source ? roster.find(*source) : nullptr;
    auto buff = step.buff;
    if (!step.source.isEmpty())
        buff.producer = caster ? caster->unit.name : step.source;
    if (step.verb == CombatStep::Verb::BuffRemove) {
        const auto* slot = roster.find(target);
        if (!slot)
            return;
        const auto found = std::ranges::find_if(slot->buffs, [&](const auto& held) {
            return held.buff.sysName == buff.sysName &&
                   (step.source.isEmpty() || held.buff.producer == buff.producer);
        });
        if (found != slot->buffs.end())
            world.removeBuff(target, found->id);
        return;
    }
    if (const auto* held = roster.sameBuff(target, buff)) {
        if (!step.hasGroups)
            buff.groups = held->buff.groups;
        if (!step.hasGainSpells)
            buff.gainSpells = held->buff.gainSpells;
    }
    world.addBuff(target, std::move(buff));
}

} // namespace

void CombatDirector::run(const CombatStep& step) {
    const auto participant = [&](const QString& name) {
        return (step.verb == CombatStep::Verb::UnitTarget ||
                step.verb == CombatStep::Verb::RaidLeader) &&
                       name != "target"_L1
                   ? world_->roster().uniqueUnitNamed(name)
                   : resolve(name);
    };
    const std::optional<SlotId> source = participant(step.source);
    const auto target = participant(step.target);
    // In Purgatory the target alias can point at the Soul Master. He belongs
    // to the realm, so the ongoing fight cannot kill or despawn him.
    if (target && target == world_->soulMaster())
        return;
    // A named creature may have despawned since the script was read.

    // Saturate JSON amounts before narrowing them to the world's int pools.
    const auto amount = [&step] {
        return static_cast<int>(std::clamp<std::int64_t>(step.amountAt(0), 0,
                                                         std::numeric_limits<int>::max()));
    };

    switch (step.verb) {
    case CombatStep::Verb::ItemEnabled:
        world_->setInventoryItemEnabled(step.resource, step.state);
        break;
    case CombatStep::Verb::MatchMaking:
        world_->setMatchMakingAvailable(step.state);
        break;
    case CombatStep::Verb::QueueRole:
        world_->setQueueRoles(step.resource, step.queueRoles);
        break;
    case CombatStep::Verb::QueueVisits:
        world_->setQueueVisits(step.resource, step.weeklyVisits);
        break;
    case CombatStep::Verb::LfgVote:
        world_->startLfgVote(step.source, step.resource, step.durationMs, step.queueRoles);
        break;
    case CombatStep::Verb::LfgTerminate:
        world_->endLfgVote();
        break;
    case CombatStep::Verb::RaidLeader:
        if (target)
            world_->appointRaidLeader(*target);
        break;
    case CombatStep::Verb::ResurrectOffer:
        if (source && std::in_range<int>(step.durationMs))
            world_->offerResurrection(*source, static_cast<int>(step.durationMs));
        break;
    case CombatStep::Verb::SparkCost:
        world_->setSparkCost(amount());
        break;
    case CombatStep::Verb::ChatMessage:
        if (source)
            deliverChat(*world_, step, *source);
        break;
    case CombatStep::Verb::PointsAnnounce:
        if (source || step.source.isEmpty())
            world_->fireEvent("EVENT_CLIENT_MESSAGE",
                              EventPayload{}
                                  .set("objectId", ObjectRef{.unit = source.value_or(
                                                                 world_->roster().avatarId())})
                                  .set("sysId", Ascii{QStringLiteral("ENUM_POINTS_ANNOUNCE")})
                                  .set("text", Wide{step.text})
                                  .set("values", ObjectList{}));
        break;
    case CombatStep::Verb::Variable:
        world_->setClassVariable(step.resource, step.amountAt(0));
        break;
    case CombatStep::Verb::Barrier:
        world_->setBarrier(step.barrierId, step.amountAt(0), step.durationMs);
        break;
    case CombatStep::Verb::Contact:
        if (target || step.durationMs == 0)
            world_->setContact(step.resource,
                               target ? world_->roster().find(*target)->unit.name : QString{},
                               static_cast<int>(step.durationMs));
        break;
    case CombatStep::Verb::Checkpoint:
        world_->changeCheckpoint(step.checkpoint);
        break;
    case CombatStep::Verb::BattleScore:
        world_->setBattleScore(step.recipient, step.target, step.achievement, amount());
        break;
    case CombatStep::Verb::BattleFinish:
        world_->finishBattle(step.winnerMark);
        break;
    case CombatStep::Verb::Damage:
        if (const auto victim = combatTarget(*world_, step.target, target))
            world_->damage(source, *victim, amount(), step.ability,
                           step.critical ? WorldHost::Blow::Critical : WorldHost::Blow::Normal,
                           step.revealSourceAfterMs);
        break;
    case CombatStep::Verb::Heal:
        if (const auto victim = combatTarget(*world_, step.target, target))
            world_->heal(source, *victim, amount(), step.ability,
                         step.critical ? WorldHost::Blow::Critical : WorldHost::Blow::Normal,
                         step.revealSourceAfterMs, step.healthLevel);
        break;
    case CombatStep::Verb::Mana:
        if (source && target)
            world_->changeMana(*source, *target,
                               static_cast<int>(std::clamp<std::int64_t>(
                                   step.amountAt(0), std::numeric_limits<int>::min(),
                                   std::numeric_limits<int>::max())));
        break;
    case CombatStep::Verb::BuffAdd:
    case CombatStep::Verb::BuffRemove:
        if (target)
            changeBuff(*world_, step, *target, source);
        break;
    case CombatStep::Verb::Cast:
        if (source.has_value())
            world_->startCast(*source, step.ability, step.durationMs, step.emitStart);
        break;
    case CombatStep::Verb::Death:
        if (target.has_value())
            world_->setVitality(*target, WorldHost::Vitality::Dead);
        break;
    case CombatStep::Verb::Resurrect:
        if (target.has_value())
            world_->setVitality(*target, WorldHost::Vitality::Alive);
        break;
    case CombatStep::Verb::Combat: {
        const WorldHost::CombatState state =
            step.state ? WorldHost::CombatState::Fighting : WorldHost::CombatState::Idle;
        world_->applyCombat(state);
        // "target" names who the fight is with when that is not a training
        // target -- a raid boss, which is a Mob in its world.
        if (target.has_value())
            world_->setCombatOf(*target, state);
        break;
    }
    case CombatStep::Verb::Target:
        world_->setTargetSlot(target, WorldHost::TargetInput::AlreadyRecorded);
        break;
    case CombatStep::Verb::UnitTarget:
        if (source && (target || step.target.isEmpty()))
            world_->setPrimaryTargetSlot(*source, target);
        break;
    case CombatStep::Verb::Spawn: {
        const auto owner = resolve(step.owner);
        if (step.owner.isEmpty() || owner)
            world_->spawn(step.unit, step.role, owner);
        break;
    }
    case CombatStep::Verb::Despawn:
        if (target.has_value())
            world_->despawn(*target);
        break;
    }
}

} // namespace aoui::emu
