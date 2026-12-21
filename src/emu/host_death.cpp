#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

#include <QScopedValueRollback>

#include "base/narrow_number.h"
#include "emu/death_state.h"
#include "emu/event_payload.h"
#include "emu/host_world.h"
#include "emu/resource_ids.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"

namespace aoui::emu {

void WorldHost::announceDeath(const char* event, const EventPayload& payload) {
    {
        const QScopedValueRollback guard(death_.notifying, true);
        bus_.fire(event, payload);
    }
    if (death_.notifying)
        return;
    using enum DeathState::Reply;
    const auto reply = std::exchange(death_.pending, None);
    switch (reply) {
    case None:
        break;
    case Accept:
    case Decline:
        // The reply was validated when the callback made it.
        static_cast<void>(answerResurrect(reply == Accept));
        break;
    case Respawn:
        respawn();
        break;
    case CallSpark:
        callSpark();
        break;
    case FinallyRespawn:
        finallyRespawn();
        break;
    }
}

void WorldHost::offerResurrection(SlotId unit, int timeoutMs) {
    const auto* source = roster_.find(unit);
    if (!source || unit == roster_.avatarId() || timeoutMs <= 0 || !avatar().dead ||
        death_.inRealm() || death_.transitioning)
        return;

    resurrect_.reset();
    ++death_.serial;
    death_.offer = DeathState::Offer{.unit = unit, .name = source->unit.name};
    death_.deadlineMs = base::addSaturating(nowMs(), std::int64_t{timeoutMs});
    announceDeath("EVENT_RESURRECT_REQUESTED",
                  EventPayload()
                      .set("resurrecterName", Wide{.text = source->unit.name})
                      .set("unitId", ObjectRef{.unit = unit})
                      .set("timeOutMs", std::int64_t{timeoutMs}));
}

bool WorldHost::answerResurrect(bool accept) {
    // Preserve the host's record of unsolicited replies, but only a live
    // invitation can actually return the avatar to life.
    if (resurrect_ || death_.transitioning)
        return false;
    if (death_.offer &&
        death_.defer(accept ? DeathState::Reply::Accept : DeathState::Reply::Decline))
        return true;
    resurrect_ = accept;
    if (!death_.offer)
        return false;
    death_.offer.reset();
    death_.deadlineMs.reset();
    if (accept)
        setVitality(roster_.avatarId(), Vitality::Alive);
    return true;
}

void WorldHost::respawn() {
    if (!avatar().dead || death_.inRealm() || death_.transitioning ||
        death_.defer(DeathState::Reply::Respawn))
        return;

    auto& fixture = roster_.settings();
    fixture.sparkCost = std::max(0, fixture.sparkCost);
    fixture.sparkReturnDelayMs = std::max(0, fixture.sparkReturnDelayMs);
    death_.offer.reset();
    death_.phase = DeathState::Phase::Waiting;
    death_.startedMs = nowMs();
    death_.deadlineMs =
        base::addSaturating(death_.startedMs, std::int64_t{fixture.sparkReturnDelayMs});
    {
        const QScopedValueRollback guard(death_.transitioning, true);
        enterDeathRealm();
        const auto me = roster_.avatarId();
        bus_.fire("EVENT_UNIT_DEAD_CHANGED",
                  EventPayload().about(me).set("unitId", ObjectRef{.unit = me}));
    }
    announceDeath("EVENT_RESPAWN_STARTED");
    if (death_.waiting() && death_.deadlineMs == nowMs())
        expireDeathTimer();
}

int WorldHost::timeAfterRespawn() const {
    // A HUD update may follow the world advance but precede the Lua frame.
    const auto elapsed = std::max(nowMs(), buffClockMs_) - death_.startedMs;
    return death_.waiting() ? static_cast<int>(std::clamp<std::int64_t>(
                                  elapsed, 0, settings().sparkReturnDelayMs))
                            : 0;
}

void WorldHost::expireDeathTimer() {
    death_.deadlineMs.reset();
    if (death_.offer) {
        const auto offer = std::exchange(death_.offer, std::nullopt);
        EventPayload payload;
        payload.set("resurrecterName", Wide{.text = offer->name});
        if (roster_.exists(offer->unit))
            payload.set("unitId", ObjectRef{.unit = offer->unit});
        announceDeath("EVENT_RESURRECT_REJECTED", payload);
    } else if (death_.waiting()) {
        death_.phase = DeathState::Phase::Ready;
        {
            const QScopedValueRollback guard(death_.transitioning, true);
            stopTalking();
            refreshContextActions();
        }
        announceDeath("EVENT_READY_FOR_FINALLY_RESPAWN");
    }
}

void WorldHost::setSparkCost(int cost) {
    if (cost < 0 || cost == settings().sparkCost)
        return;
    roster_.settings().sparkCost = cost;
    if (death_.waiting())
        announceDeath("EVENT_CALL_SPARK_COST_CHANGED");
}

void WorldHost::callSpark() {
    if (!death_.waiting() || death_.transitioning || death_.defer(DeathState::Reply::CallSpark))
        return;
    const auto cost = settings().sparkCost;
    if (cost > 0) {
        auto& purse = roster_.settings().currencies;
        const auto myrrh = std::ranges::find_if(purse, isMyrrh);
        // Both failure and balance handlers can synchronously call us again.
        const QScopedValueRollback guard(death_.transitioning, true);
        if (myrrh == purse.end() || myrrh->value < cost) {
            bus_.fire("EVENT_CALL_SPARK_FAILED");
            return;
        }
        const auto& id = resources_.intern(ResourceKind::Currency, myrrh->sysName,
                                           ResourceInfo{.name = myrrh->name,
                                                        .sysName = myrrh->sysName,
                                                        .description = myrrh->description});
        myrrh->value -= cost;
        bus_.fire("EVENT_CURRENCY_VALUE_CHANGED",
                  EventPayload()
                      .set("id", ResourceRef{.kind = ResourceKind::Currency, .info = &id})
                      .set("delta", -std::int64_t{cost})
                      .set("sysName", Ascii{.text = myrrh->sysName}));
    }
    expireDeathTimer();
}

void WorldHost::finallyRespawn() {
    if (death_.ready() && !death_.transitioning && !death_.defer(DeathState::Reply::FinallyRespawn))
        setVitality(roster_.avatarId(), Vitality::Alive);
}

} // namespace aoui::emu
