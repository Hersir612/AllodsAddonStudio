#include "emu/addon_set.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <QJsonValue>
#include <QScopedValueRollback>
#include <QStringList>
#include <lua.hpp>

#include "emu/addon_runtime.h"
#include "emu/combat_director.h"
#include "emu/combat_script.h"
#include "emu/event_bus.h"
#include "emu/event_marshal.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/load_report.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/peer_widgets.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/wstring.h"
#include "io/lua_text.h"
#include "model/ui_addon.h"

namespace aoui::emu {

AddonSet::~AddonSet() {
    // The members' Lua registries point at the world, so they go first. Written
    // out rather than left to declaration order, because the order is the whole
    // reason this destructor exists.
    for (auto& member : members_) {
        member.runtime->binding().setPeerWidgets(nullptr);
        bindPeerWidgets(member.runtime->vm().state(), nullptr);
    }
    bindPeerWidgets(holding_->state(), nullptr);
    members_.clear();
}

std::unique_ptr<AddonSet> AddonSet::create(WorldFixture fixture, LogSink sink) {
    auto holding = LuaVm::create();
    if (!holding)
        return nullptr;
    std::unique_ptr<AddonSet> set{new AddonSet};
    set->holding_ = std::move(*holding);
    bindPeerWidgets(set->holding_->state(), &set->peerWidgets_);
    set->fixture_ = std::move(fixture);
    set->sink_ = std::move(sink);
    return set;
}

std::expected<LoadReport, QString> AddonSet::add(model::UIAddon& addon, RunOptions options) {
    const QString from = QString::fromStdString(addon.Name);
    const auto logWithSource = [this, from](const LogLine& line) {
        const QScopedValueRollback emitting(emitter_, from);
        sink_(line);
    };
    auto runtime = AddonRuntime::create(sink_ ? LogSink{logWithSource} : LogSink{}, constants_);
    if (!runtime)
        return std::unexpected(runtime.error());
    AddonRuntime& raw = **runtime;
    raw.setPeerChat([this, sender = &raw](const QString& line) {
        for (auto& member : members_)
            if (member.runtime.get() != sender)
                member.runtime->sendChatLine(line, AddonRuntime::ChatOrigin::Peer);
    });
    if (world_ == nullptr) {
        // The first member's bus is the world's own: it is a bus that will be
        // stepped, which is what the world reads its clock from.
        world_ = std::make_unique<WorldHost>(raw.bus(), fixture_);
        combat_ = std::make_unique<CombatDirector>(*world_);
    }
    options.sharedWorld = world_.get();
    // The broadcaster goes on BEFORE the addon's scripts run, and this is the
    // whole reason the queue lives here rather than in the buses: LibGS pings
    // the other addons from its own init, which is during this load -- before
    // the addon it is pinging has been added at all. Held here, that ping is
    // delivered at the first tick, by which time everybody is in. Held in a
    // bus, it would have reached whoever happened to be loaded already, and the
    // answer would depend on the order the set was built in.
    raw.bus().setBroadcaster([this, from](const std::string& event, lua_State* source,
                                          int payloadIndex) {
        lua_State* const pen = holding_->state();
        if (const MarshalRefusal refused = copyEventPayload(source, payloadIndex, pen);
            !refused.ok()) {
            // Refused here, where the sender is still on the stack that sent it:
            // the payload is the sender's, and the complaint belongs in its
            // transcript rather than in whoever would have listened.
            logLine(source, LogLine{.level = LogLine::Level::Warning,
                                    .kind = LogLine::Kind::StandIn,
                                    .subject = QString::fromStdString(event),
                                    .text = QStringLiteral("event '%1' did not reach the other "
                                                           "addons: its payload carries %2")
                                                .arg(QString::fromStdString(event), refused.why)});
            return;
        }
        pending_.push_back(Pending{.event = event,
                                   .from = from,
                                   .encoding = scriptEncoding(source),
                                   .payload = luaL_ref(pen, LUA_REGISTRYINDEX)});
    });
    bindPeerWidgets(raw.vm().state(), &peerWidgets_);
    raw.binding().setPeerWidgets(&peerWidgets_);
    for (auto& member : members_)
        if (member.load.ok() && member.load.setupError.isEmpty())
            publishAddonInfo(member.runtime->vm(), raw.vm());
    LoadReport report = raw.loadAddon(addon, options);
    auto& form = peerWidgets_.forms[raw.addonSysName()];
    form.reset();
    if (report.ok() && report.setupError.isEmpty()) {
        // A listener can look up the new member during the LOADED event,
        // before seal() and before the first tick of either addon.
        if (auto* root = raw.sandboxForm())
            form = peerWidgets_.share(raw.binding(), *root);
        constexpr int kLoaded = 3; // ADDON_STATE_LOADED, declared by WidgetBinding.
        const auto change = EventPayload{}
                                .set("name", Ascii{.text = raw.addonSysName()})
                                .set("state", kLoaded)
                                .set("isUserAddon", true);
        for (auto& member : members_) {
            publishAddonInfo(raw.vm(), member.runtime->vm());
            member.runtime->bus().fire("EVENT_ADDON_LOAD_STATE_CHANGED", change);
        }
    }
    members_.push_back(Member{.name = from,
                              .sysName = raw.addonSysName(),
                              .runtime = std::move(*runtime),
                              .load = report});
    return report;
}

void AddonSet::seal() {
    std::vector<QString> names;
    names.reserve(members_.size());
    for (const Member& member : members_)
        names.push_back(member.sysName);
    // Who else is in the run, so that common.GetAddonMainForm( other ) is an
    // addon that exists rather than a name nobody has heard of. By the name the
    // card asks for -- «sysAddonName» -- which for a user addon is
    // "UserAddon/" + its folder, not the descriptor's name.
    for (Member& member : members_)
        member.runtime->binding().setPeerAddons(names);
}

namespace {

// The holding VM has a private copy without metatables or cycles. Read only
// raw fields and never invoke sender code. The key must survive lua_next.
[[nodiscard]] QString preview(lua_State* state, int at, io::LuaEncoding encoding, int depth,
                              int& remaining) {
    constexpr int kDepth = 4;
    constexpr int kString = 160;
    const auto quote = [](const QString& text) {
        return QString::fromUtf8(QJsonValue(text).toJson(QJsonValue::JsonFormat::Compact));
    };
    switch (lua_type(state, at)) {
    case LUA_TBOOLEAN:
        return lua_toboolean(state, at) != 0 ? "true" : "false";
    case LUA_TNUMBER:
        return QString::number(lua_tonumber(state, at));
    case LUA_TSTRING: {
        std::size_t length = 0;
        const auto* raw = lua_tolstring(state, at, &length);
        const auto size = std::min<std::size_t>(kString, length);
        return quote(io::decodeLuaBytesAs({raw, static_cast<qsizetype>(size)}, encoding)) +
               (length > size ? "…" : "");
    }
    case LUA_TUSERDATA:
        if (const auto text = asWString(state, at))
            return "WString(" + quote(text->left(kString)) + ")";
        return "userdata";
    case LUA_TTABLE: {
        if (depth >= kDepth || lua_checkstack(state, 4) == 0)
            return "…";
        QStringList fields;
        lua_pushnil(state);
        while (lua_next(state, at) != 0) {
            if (remaining <= 0) {
                fields.append("…");
                lua_pop(state, 2);
                break;
            }
            --remaining;
            const int top = lua_gettop(state);
            const auto key = preview(state, top - 1, encoding, depth + 1, remaining);
            fields.append(key + " = " + preview(state, top, encoding, depth + 1, remaining));
            lua_pop(state, 1);
        }
        fields.sort();
        return "{" + fields.join(", ") + "}";
    }
    default:
        return "nil";
    }
}

} // namespace

// Hands everything sent since the last tick to every addon in the set --
// including the sender, because "из пользовательского - только
// пользовательским" includes the one that sent it, and an addon pinging itself
// to drain a queue depends on hearing its own ping.
void AddonSet::deliverPending() {
    // No foreign Lua code runs on the stack of a Show() or destruction.
    // Each recipient sees the same handle as its earlier tree lookup.
    for (auto& member : members_) {
        auto* const state = member.runtime->vm().state();
        for (const auto& change : peerWidgets_.changes) {
            if (change.recipient == &member.runtime->binding() && pushPeerChange(state, change))
                member.runtime->bus().post(state, "EVENT_WIDGET_SHOW_CHANGED");
        }
    }
    peerWidgets_.changes.clear();
    if (pending_.empty())
        return;
    std::vector<Pending> due;
    due.swap(pending_); // a handler that sends waits for the next tick, as ever
    lua_State* const pen = holding_->state();
    for (const Pending& item : due) {
        lua_rawgeti(pen, LUA_REGISTRYINDEX, item.payload);
        const int payloadIndex = lua_gettop(pen);
        constexpr int kPreviewFields = 24;
        int remaining = kPreviewFields;
        const QString latest =
            previews_ ? preview(pen, payloadIndex, item.encoding, 0, remaining) : QString{};
        for (Member& to : members_)
            // It went through the same limits on the way in, so the way out
            // cannot refuse: a copy of a copy is the same shape.
            if (to.runtime->bus().holdFrom(item.event, pen, payloadIndex).ok())
                note(QString::fromStdString(item.event), item.from, to.name, latest);
        lua_pop(pen, 1);
        luaL_unref(pen, LUA_REGISTRYINDEX, item.payload);
    }
    for (Member& member : members_)
        member.runtime->bus().releaseHeld();
}

void AddonSet::note(const QString& event, const QString& from, const QString& to,
                    const QString& latest) {
    const auto same = std::ranges::find_if(crossings_, [&](const Crossing& seen) {
        return seen.event == event && seen.from == from && seen.to == to;
    });
    if (same == crossings_.end()) {
        crossings_.push_back(
            Crossing{.event = event, .from = from, .to = to, .times = 1, .latest = latest});
    } else {
        ++same->times;
        same->latest = latest;
    }
}

std::int64_t AddonSet::nowMs() const {
    return members_.empty() ? 0 : members_.front().runtime->bus().nowMs();
}

bool AddonSet::playScenario(CombatScript script) {
    if (!combat_)
        return false;
    combat_->play(std::move(script), nowMs());
    return true;
}

void AddonSet::step(std::int64_t elapsedMs) {
    // A set with nobody in it has no world either: the world is built with the
    // first member, against that member's bus. Stepping one is not an error --
    // a caller may well build a set and find every addon it wanted refused --
    // it is simply a tick with nothing to tick.
    if (members_.empty())
        return;
    // The tick boundary, and the reason it is a boundary: everything an addon
    // sent during the last tick becomes due for EVERY addon here, at once. Held
    // until now, so that an addon later in the set does not hear an event in the
    // tick it was sent while an addon earlier in the set hears it a tick later.
    const auto auctionRequests = world_->catalogues().auctionRequestCount();
    deliverPending();
    // Once for the set: the fight and the world's own timers are properties of
    // the world, not of whoever is watching it.
    if (combat_)
        combat_->advance(nowMs() + elapsedMs);
    world_->advance(nowMs() + elapsedMs, auctionRequests);
    for (Member& member : members_)
        member.runtime->step(elapsedMs);
}

void AddonSet::sendChatLine(const QString& line) {
    auto origin = AddonRuntime::ChatOrigin::Player;
    for (Member& member : members_) {
        member.runtime->sendChatLine(line, origin);
        origin = AddonRuntime::ChatOrigin::Peer;
    }
}

} // namespace aoui::emu
