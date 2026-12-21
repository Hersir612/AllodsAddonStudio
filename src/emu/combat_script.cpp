#include "emu/combat_script.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLatin1StringView>

#include "emu/host_chat.h"
#include "emu/world_battle.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "reflect/enum_count.h"

using namespace Qt::Literals::StringLiterals;

namespace aoui::emu {
namespace {

// The verb's name in a file. One table, so a reader and a writer cannot
// disagree -- the same rule the input journal's verbs follow.
constexpr std::array kVerbNames{
    "damage",        "heal",
    "buff-add",      "buff-remove",
    "cast",          "death",
    "resurrect",     "combat",
    "target",        "spawn",
    "despawn",       "mana",
    "unit-target",   "checkpoint",
    "battle-score",  "battle-finish",
    "variable",      "barrier",
    "contact",       "resurrect-offer",
    "spark-cost",    "points-announce",
    "chat-message",  "raid-leader",
    "queue-role",    "queue-visits",
    "matchmaking",   "lfg-vote",
    "lfg-terminate", "item-enabled",
};
static_assert(reflect::namesCoverEnum<CombatStep::Verb>(kVerbNames));

[[nodiscard]] std::optional<CombatStep::Verb> verbFrom(const QString& name) {
    for (std::size_t i = 0; i < kVerbNames.size(); ++i)
        if (name == QLatin1StringView(kVerbNames.at(i)))
            return static_cast<CombatStep::Verb>(i);
    return std::nullopt;
}

// "amount": 1200 or "amount": [1200, 900, 1500] -- one value or a cycle.
[[nodiscard]] std::vector<std::int64_t> amountsFrom(const QJsonValue& value) {
    std::vector<std::int64_t> out;
    if (value.isDouble()) {
        out.push_back(value.toInteger());
    } else {
        for (const QJsonValue entry : value.toArray())
            if (entry.isDouble())
                out.push_back(entry.toInteger());
    }
    return out;
}

[[nodiscard]] FixtureBuff buffFrom(const QJsonObject& step) {
    FixtureBuff buff;
    buff.description = step.value("description"_L1).toString();
    buff.sysName = step.value("sysName"_L1).toString();
    buff.name = step.value("buffName"_L1).toString(buff.sysName);
    buff.imageRef = step.value("imageRef"_L1).toString();
    for (const auto entry : step.value("groups"_L1).toArray())
        buff.groups.append(entry.toString());
    for (const auto entry : step.value("gainSpells"_L1).toArray())
        buff.gainSpells.append(entry.toString());
    buff.positive = step.value("positive"_L1).toBool(true);
    buff.interfacePriority = step.value("interfacePriority"_L1).toString();
    buff.stackCount = step.value("stackCount"_L1).toInt(1);
    buff.durationMs = step.value("durationMs"_L1).toInteger(0);
    buff.remainingMs = buff.durationMs;
    return buff;
}

[[nodiscard]] std::optional<Role> roleFrom(const QString& name) {
    if (name.isEmpty() || name == "mob"_L1)
        return Role::Mob;
    if (name == "group"_L1)
        return Role::Group;
    if (name == "raid"_L1)
        return Role::Raid;
    if (name == "follower"_L1)
        return Role::Follower;
    return std::nullopt;
}

[[nodiscard]] bool readQueueRoles(const QJsonObject& object, CombatStep& step) {
    const auto roles = object.value("roles"_L1);
    if (roles.isUndefined() && step.verb == CombatStep::Verb::LfgVote)
        return true;
    if (!roles.isArray())
        return false;
    for (const auto name : roles.toArray()) {
        const auto role = memberFromName<LfgRole>(kLfgRoleNames, name.toString());
        if (!role)
            return false;
        if (!std::ranges::contains(step.queueRoles, *role))
            step.queueRoles.push_back(*role);
    }
    return true;
}

[[nodiscard]] bool readBattleAction(const QJsonObject& object, CombatStep& step) {
    const auto resource = object.value("sysName"_L1);
    if (step.verb == CombatStep::Verb::ItemEnabled)
        return !resource.toString().isEmpty() && object.value("state"_L1).isBool();
    if (step.verb == CombatStep::Verb::MatchMaking)
        return object.value("state"_L1).isBool();
    if (step.verb == CombatStep::Verb::QueueRole)
        return !resource.toString().isEmpty() && readQueueRoles(object, step);
    if (step.verb == CombatStep::Verb::LfgVote)
        return !step.source.isEmpty() && object.value("durationMs"_L1).toInteger() > 0 &&
               (resource.isUndefined() || !resource.toString().isEmpty()) &&
               readQueueRoles(object, step);
    if (step.verb == CombatStep::Verb::QueueVisits) {
        const auto visits = object.value("weeklyVisits"_L1);
        if (resource.toString().isEmpty() || (!visits.isNull() && visits.toInt(-1) < 0))
            return false;
        if (!visits.isNull())
            step.weeklyVisits = visits.toInt();
        return true;
    }
    if (step.verb == CombatStep::Verb::RaidLeader)
        return !step.target.isEmpty();
    if (step.verb == CombatStep::Verb::ChatMessage) {
        step.text = object.value("text"_L1).toString();
        const auto channel = object.value("chatType"_L1);
        step.chatType = channel.toInt(-1);
        step.chatChannel = channel.toString();
        const bool valid = step.chatType >= 0 || step.chatChannel == "CHAT_TYPE_WHISPER"_L1 ||
                           std::ranges::contains(kScenarioChannels, step.chatChannel.toStdString());
        step.isEcho = object.value("isEcho"_L1).toBool();
        if (step.isEcho && step.chatChannel == "CHAT_TYPE_WHISPER"_L1) {
            step.chatRecipient = object.value("recipient"_L1).toString();
            if (step.chatRecipient.isEmpty())
                return false;
        }
        return !step.source.isEmpty() && !step.text.isEmpty() && valid &&
               (!object.contains("isEcho"_L1) || object.value("isEcho"_L1).isBool());
    }
    if (step.verb == CombatStep::Verb::Cast && object.contains("emitStart"_L1)) {
        step.emitStart = object.value("emitStart"_L1).toBool();
        return object.value("emitStart"_L1).isBool();
    }
    if (step.verb == CombatStep::Verb::PointsAnnounce) {
        step.text = object.value("text"_L1).toString();
        return !step.text.isEmpty();
    }
    if (step.verb == CombatStep::Verb::ResurrectOffer)
        return !step.source.isEmpty() && object.value("durationMs"_L1).toInt() > 0;
    if (step.verb == CombatStep::Verb::SparkCost) {
        const auto amount = object.value("amount"_L1);
        const auto valid = [](const QJsonValue& value) { return value.toInt(-1) >= 0; };
        return valid(amount) || (amount.isArray() && !step.amounts.empty() &&
                                 std::ranges::all_of(amount.toArray(), valid));
    }
    if (step.verb == CombatStep::Verb::BattleFinish) {
        const auto winner = object.value("winnerMark"_L1);
        step.winnerMark = winner.toString();
        return winner.isUndefined() || winner.isString();
    }
    if (step.verb == CombatStep::Verb::BattleScore) {
        const auto team = object.value("team"_L1).toString();
        const auto member = object.value("member"_L1).toString();
        if (team.isEmpty() == member.isEmpty())
            return false;
        step.recipient = team.isEmpty() ? ScoreRecipient::Member : ScoreRecipient::Team;
        step.target = team.isEmpty() ? member : team;
        step.achievement = object.value("achievement"_L1).toString();
        const auto amount = object.value("amount"_L1);
        const auto valid = [](const QJsonValue& value) { return value.toInt(-1) >= 0; };
        return !step.achievement.isEmpty() && !step.amounts.empty() &&
               (valid(amount) ||
                (amount.isArray() && std::ranges::all_of(amount.toArray(), valid)));
    }
    if (step.verb != CombatStep::Verb::Checkpoint)
        return true;
    auto& point = step.checkpoint;
    point.sysName = object.value("sysName"_L1).toString();
    point.owner = object.value("owner"_L1).toString();
    const auto state =
        memberFromName<CheckpointState>(kCheckpointStateNames, object.value("state"_L1).toString());
    if (point.sysName.isEmpty() || !state)
        return false;
    point.state = *state;
    for (const auto& [key, into] :
         std::initializer_list<std::pair<QLatin1StringView, std::optional<int>*>>{
             {"capturedTimeMs"_L1, &point.capturedTimeMs},
             {"captureDurationMs"_L1, &point.captureDurationMs},
             {"gain"_L1, &point.gain},
             {"attackersCount"_L1, &point.attackersCount},
             {"defendersCount"_L1, &point.defendersCount}}) {
        if (!object.contains(key))
            continue;
        const int value = object.value(key).toInt(-1);
        if (value < 0)
            return false;
        *into = value;
    }
    return true;
}

} // namespace

std::expected<CombatScript, QString> CombatScript::fromJson(const QByteArray& json) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (document.isNull())
        return std::unexpected(error.errorString());
    if (!document.isObject())
        return std::unexpected(QStringLiteral("a scenario must be a JSON object"));

    const QJsonObject root = document.object();
    CombatScript script;
    script.sourceJson = json;
    script.name = root.value("name"_L1).toString();

    for (const QJsonValue entry : root.value("steps"_L1).toArray()) {
        if (!entry.isObject())
            return std::unexpected(QStringLiteral("a step must be a JSON object"));
        const QJsonObject object = entry.toObject();
        const QString verbName = object.value("do"_L1).toString();
        const std::optional<CombatStep::Verb> verb = verbFrom(verbName);
        if (!verb.has_value())
            return std::unexpected(
                QStringLiteral("unknown step \"%1\" at %2 ms")
                    .arg(verbName.isEmpty() ? QStringLiteral("(none)") : verbName)
                    .arg(object.value("atMs"_L1).toInteger(0)));

        CombatStep step;
        step.atMs = object.value("atMs"_L1).toInteger(0);
        step.verb = *verb;
        step.source = object.value("source"_L1).toString();
        step.target = object.value("target"_L1).toString();
        if (*verb == CombatStep::Verb::UnitTarget &&
            (step.source.isEmpty() || !object.value("target"_L1).isString()))
            return std::unexpected(
                QStringLiteral("unit-target at %1 ms requires source and target names")
                    .arg(step.atMs));
        if (object.contains("healthLevel"_L1)) {
            const auto level =
                object.value("healthLevel"_L1).toInteger(std::numeric_limits<qint64>::min());
            if (*verb != CombatStep::Verb::Heal || !std::in_range<int>(level))
                return std::unexpected(
                    QStringLiteral("invalid healthLevel at %1 ms").arg(step.atMs));
            step.healthLevel = static_cast<int>(level);
        }
        if (object.contains("revealSourceAfterMs"_L1)) {
            const auto delay = object.value("revealSourceAfterMs"_L1).toInteger(-1);
            if (delay < 1 || delay > CombatStep::kMaxRevealMs || step.source.isEmpty() ||
                (*verb != CombatStep::Verb::Damage && *verb != CombatStep::Verb::Heal))
                return std::unexpected(
                    QStringLiteral("invalid revealSourceAfterMs at %1 ms").arg(step.atMs));
            step.revealSourceAfterMs = static_cast<int>(delay);
        }
        step.amounts = amountsFrom(object.value("amount"_L1));
        if (!readBattleAction(object, step))
            return std::unexpected(
                QStringLiteral("invalid %1 at %2 ms").arg(verbName).arg(step.atMs));
        if (*verb == CombatStep::Verb::Mana &&
            (step.source.isEmpty() || step.target.isEmpty() || step.amounts.empty()))
            return std::unexpected(QStringLiteral("mana at %1 ms requires source, target and amount")
                                       .arg(step.atMs));
        step.ability = object.value("ability"_L1).toString();
        step.critical = object.value("critical"_L1).toBool(false);
        step.state = object.value("state"_L1).toBool(true);
        const bool timed = *verb == CombatStep::Verb::Barrier || *verb == CombatStep::Verb::Contact;
        step.durationMs = object.value("durationMs"_L1).toInteger(timed ? -1 : 0);
        step.resource = object.value("sysName"_L1).toString();
        step.barrierId = object.value("id"_L1).toInt();
        if ((*verb == CombatStep::Verb::Variable &&
             (step.resource.isEmpty() || step.amounts.empty())) ||
            (*verb == CombatStep::Verb::Barrier &&
             (step.barrierId < 1 || step.durationMs < 0 ||
              (step.durationMs > 0 && step.amounts.empty()))) ||
            (*verb == CombatStep::Verb::Contact &&
             (step.durationMs < 0 || !std::in_range<int>(step.durationMs) ||
              (step.resource != u"PSIONIC_CONTACT_NORMAL" &&
               step.resource != u"PSIONIC_CONTACT_CRUDE") ||
              (step.durationMs > 0 && step.target.isEmpty()))))
            return std::unexpected(
                QStringLiteral("invalid %1 at %2 ms").arg(verbName).arg(step.atMs));
        if (*verb == CombatStep::Verb::BuffAdd || *verb == CombatStep::Verb::BuffRemove) {
            step.buff = buffFrom(object);
            step.hasGroups = object.contains("groups"_L1);
            step.hasGainSpells = object.contains("gainSpells"_L1);
        }
        if (*verb == CombatStep::Verb::Spawn) {
            const std::optional<Role> role = roleFrom(object.value("role"_L1).toString());
            if (!role.has_value())
                return std::unexpected(QStringLiteral("unknown role \"%1\" at %2 ms")
                                           .arg(object.value("role"_L1).toString())
                                           .arg(step.atMs));
            step.role = *role;
            step.owner = object.value("owner"_L1).toString();
            if (!step.owner.isEmpty() && step.role != Role::Follower)
                return std::unexpected(QStringLiteral("only a follower can specify an owner"));
            // A spawned creature is described exactly as a fixture describes
            // one: the same reader, so the same fields mean the same things.
            const auto parsed = WorldFixture::fromJson(
                QJsonDocument(QJsonObject{{QStringLiteral("avatar"), object}}).toJson());
            if (!parsed.has_value())
                return std::unexpected(parsed.error());
            step.unit = parsed->avatar;
            step.unit.player = object.value("player"_L1).toBool(step.role != Role::Mob &&
                                                               step.role != Role::Follower);
        }

        // The repeat clause, expanded here and nowhere else.
        const QJsonObject repeat = object.value("repeat"_L1).toObject();
        const std::int64_t everyMs = repeat.value("everyMs"_L1).toInteger(0);
        const std::int64_t times = std::max<std::int64_t>(repeat.value("times"_L1).toInteger(1), 1);
        // A scenario is a FILE somebody wrote, so every number in it is
        // untrusted: `atMs + i * everyMs` on the two extremes of int64 is
        // signed overflow, which is undefined rather than merely surprising.
        // Refusing beyond a day is not a limit anyone will meet -- the longest
        // fight in the game is minutes -- and it makes the arithmetic below
        // provably safe.
        if (step.atMs < 0 || step.atMs > kMaxTimeMs)
            return std::unexpected(QStringLiteral("a step at %1 ms, outside 0..%2")
                                       .arg(step.atMs)
                                       .arg(kMaxTimeMs));
        if (everyMs < 0 || everyMs > kMaxTimeMs)
            return std::unexpected(QStringLiteral("a repeat every %1 ms, outside 0..%2")
                                       .arg(everyMs)
                                       .arg(kMaxTimeMs));
        if (std::cmp_greater(times, kMaxSteps) ||
            script.steps.size() + static_cast<std::size_t>(times) > kMaxSteps)
            return std::unexpected(QStringLiteral("a scenario of more than %1 steps")
                                       .arg(kMaxSteps));
        for (std::int64_t i = 0; i < times; ++i) {
            CombatStep copy = step;
            copy.atMs = step.atMs + i * everyMs;
            // The cycle of amounts advances with the repetition, so a list of
            // three values spread over ten hits reads 1,2,3,1,2,3,...
            if (!step.amounts.empty())
                copy.amounts = {step.amountAt(static_cast<std::size_t>(i))};
            script.steps.push_back(std::move(copy));
        }
    }

    // Sorted by time so a director only ever looks at the front, and two files
    // that list the same fight in a different order are the same fight.
    std::ranges::stable_sort(script.steps, [](const CombatStep& left, const CombatStep& right) {
        return left.atMs < right.atMs;
    });
    return script;
}

} // namespace aoui::emu
