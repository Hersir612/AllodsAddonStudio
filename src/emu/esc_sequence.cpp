#include "emu/esc_sequence.h"

#include <algorithm>
#include <cstdint>
#include <string>

#include <lua.hpp>

#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/lua_vm.h"

namespace aoui::emu {
namespace {

constexpr const char* kHostKey = "aoui.escsequence";

[[nodiscard]] EscSequenceHost* hostOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kHostKey);
    auto* const host = static_cast<EscSequenceHost*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return host;
}

} // namespace

// The private half, reached only from the boundary functions below. A friend
// struct rather than public setters: nothing outside this file has any business
// moving the manager's state, and the header should not suggest otherwise.
struct EscAccess {
    static void fail(EscSequenceHost& host, EscError reason) {
        // The engine tells the addon why, and an addon that subscribes decodes
        // the reason -- which is the whole point of reproducing this here.
        host.bus_->fire("SCRIPT_ESCSEQUENCE_ERROR",
                        EventPayload{}.set("reason", static_cast<lua_Integer>(
                                                         static_cast<std::uint8_t>(reason))));
    }

    static int registerSequence(lua_State* L) {
        EscSequenceHost* const host = hostOf(L);
        if (host == nullptr)
            return 0;
        // "Argument is REQUIRED ... engine rejects with wrong params count
        // (0, should be 1) -> no register -> ZOMBIE ban". The published
        // SampleCommon draft gets this wrong, so an addon copied from it must
        // fail here exactly as it fails in the game.
        if (lua_gettop(L) < 1) {
            fail(*host, EscError::Register);
            return 0;
        }
        if (host->registered_) {
            fail(*host, EscError::DoubleRegister);
            return 0;
        }
        host->registered_ = lua_toboolean(L, 1) != 0;
        if (!host->registered_)
            fail(*host, EscError::Unregister);
        return 0;
    }

    static int notify(lua_State* L) {
        EscSequenceHost* const host = hostOf(L);
        if (host == nullptr)
            return 0;
        if (host->zombie_) {
            fail(*host, EscError::Zombie);
            return 0;
        }
        if (!host->registered_) {
            fail(*host, EscError::NotifyWithoutRegister);
            return 0;
        }
        if (lua_gettop(L) < 2) {
            fail(*host, EscError::NotifyBadRank);
            return 0;
        }
        const bool take = lua_toboolean(L, 1) != 0;
        const int rank = indexArgument(L, 2);
        if (rank < 0) {
            fail(*host, EscError::NotifyBadRank);
            return 0;
        }
        if (take) {
            if (host->heldLocks() >= EscSequenceHost::kMaxHeldLocks) {
                fail(*host, EscError::NotifyOverLimit);
                return 0;
            }
            host->held_.push_back(rank);
            return 0;
        }
        // Releasing a rank that was never taken is its own error, and the one an
        // addon hits when it acknowledges a CLOSE meant for somebody else.
        const auto at = std::ranges::find(host->held_, rank);
        if (at == host->held_.end()) {
            fail(*host, EscError::NotifyRelease);
            return 0;
        }
        host->held_.erase(at);
        return 0;
    }
};

void EscSequenceHost::install() {
    lua_State* const L = vm_->state();
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kHostKey);
    lua_getglobal(L, "userMods");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_pushcfunction(L, &EscAccess::registerSequence);
    lua_setfield(L, -2, "RegisterEscSequence");
    lua_pushcfunction(L, &EscAccess::notify);
    lua_setfield(L, -2, "NotifyEscSequence");
    lua_pop(L, 1);
}

void EscSequenceHost::announceReady() {
    bus_->fire("SCRIPT_ESCSEQUENCE_READY", EventPayload{});
}

bool EscSequenceHost::escape(const QString& addonName) {
    if (!registered_ || zombie_ || held_.empty())
        return false;
    const int rank = std::ranges::max(held_);
    // Counted rather than looked for: an addon may hold one rank twice, and
    // acknowledging the close releases one of them, not both.
    const auto heldBefore = std::ranges::count(held_, rank);
    bus_->fire("SCRIPT_ESCSEQUENCE_CLOSE",
               EventPayload{}
                   .set("addonName", Ascii{.text = addonName})
                   .set("rank", std::int64_t{rank}));
    if (std::ranges::count(held_, rank) < heldBefore)
        return true;
    zombie_ = true;
    logLine(vm_->state(),
            LogLine{.level = LogLine::Level::Warning,
                    .kind = LogLine::Kind::Remark,
                    .text = QStringLiteral(
                                "SCRIPT_ESCSEQUENCE_CLOSE (rank %1) was not answered with "
                                "userMods.NotifyEscSequence(false, %1): the client bans the addon "
                                "from the Esc manager until the game is restarted")
                                .arg(rank)});
    return true;
}

} // namespace aoui::emu
