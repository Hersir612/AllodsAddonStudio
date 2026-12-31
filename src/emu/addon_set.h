#pragma once

#include <expected>
#include <memory>
#include <string>
#include <vector>

#include <QString>

#include "base/contracts.h"
#include "emu/addon_runtime.h"
#include "emu/combat_director.h"
#include "emu/global_constants.h"
#include "emu/host_world.h"
#include "emu/peer_widgets.h"
#include "io/lua_text.h"
#include "model/ui_addon.h"

namespace aoui::emu {

// Several addons in one run, the way a player has several installed.
//
// Until this existed the emulator held exactly ONE addon, and said so in its own
// code: "a run holds one user addon, so all three audiences are the same
// audience here". That made a whole class of real behaviour unreachable --
// addons talk to each other. ModernUI's gear-score library answers questions
// asked by a different addon entirely; a boss mod and a damage meter watch the
// same fight; two addons can want the same stock frame. None of it could be
// run, let alone tested.
//
// What is genuinely SHARED here, and why each one has to be:
//
//   * the world -- what one addon does to it, the others must see, and the
//     fight has to be ONE fight rather than N identical ones;
//   * the clock -- the set steps, and every addon sees the same tick;
//   * GlobalConst declarations -- a later member sees constants registered
//     during an earlier member's init, and vice versa once both are running;
//   * the event audience -- common.SendUserModsEvent reaches user addons, and
//     with a set there finally are some to reach.
//
// What is NOT shared, said out loud:
//
//   * the screen -- each addon still lays out and picks over its own graph, so
//     one addon's window does not occlude another's. That needs one layout over
//     N registries and is its own piece of work;
//   * graph ownership -- GetAddonMainForm(peer) and event payloads expose
//     handles into the owner's graph. Tree traversal, visibility observers
//     and icon updates run there. Descriptor clones belong to the recipient;
//   * the personal-event filter -- the world holds ONE, so a claim made by one
//     addon widens what the others hear. The client keeps one per addon. This
//     makes a set more permissive than the game, never less, so an addon that
//     works here may still miss events there; the report's personalClaims is
//     per addon and shows who actually asked.
class AddonSet {
public:
    // The world every member will look at, built from `fixture` when the first
    // one arrives -- a world needs a bus to fire into, and the first member's
    // bus is the one that will actually be stepped.
    [[nodiscard]] static std::unique_ptr<AddonSet> create(WorldFixture fixture, LogSink sink = {});

    AddonSet(const AddonSet&) = delete("the members' Lua states point into this set");
    AddonSet& operator=(const AddonSet&) = delete("the members' Lua states point into this set");
    AddonSet(AddonSet&&) = delete("the members' Lua states point into this set");
    AddonSet& operator=(AddonSet&&) = delete("the members' Lua states point into this set");
    ~AddonSet();

    // One member: a runtime of its own over the set's world. Loads the addon
    // straight away, because everything a member needs to be told about the
    // others is told after they are all in.
    struct Member {
        QString name; // the descriptor's -- what a person reads in the crossings
        // What the client knows it by ("UserAddon/" + folder): what the others'
        // GetAddonMainForm is asked with (emu/addon_identity.h).
        QString sysName;
        std::unique_ptr<AddonRuntime> runtime;
        LoadReport load;
    };

    // Answers what loading it amounted to, or why there is no member at all --
    // a Lua state that could not be created is not "an addon that loaded
    // cleanly", and the two used to be the same empty LoadReport. The caller
    // reads members() positionally beside its own list of load reports, so a
    // member that silently did not arrive would pair every report after it with
    // the wrong addon.
    [[nodiscard]] std::expected<LoadReport, QString> add(model::UIAddon& addon,
                                                         RunOptions options);

    // Told once, after the last add(): who else is in the run, for the
    // legacy stateMainForm enumeration. Events do not need it --
    // they are held by the set until the first tick, so an addon that sent one
    // from its own init still reaches members added after it.
    void seal();

    void step(std::int64_t elapsedMs);

    // A line the player sent from the chat box. Every member hears it: the
    // client has one chat box, and EVENT_UNKNOWN_SLASH_COMMAND goes to every
    // addon, each of which decides whether the command is its own.
    void sendChatLine(const QString& line);

    [[nodiscard]] const std::vector<Member>& members() const { return members_; }
    // Only after a member has arrived: the world is built with the first one,
    // against its bus. A set with nobody in it has no world to answer with.
    [[nodiscard]] WorldHost& world() const {
        AOUI_EXPECTS(world_ != nullptr);
        return *world_;
    }
    [[nodiscard]] std::int64_t nowMs() const;

    // Plays a written fight against the shared world. One director for the set:
    // N directors over one world would deal every blow N times. False for a
    // set with nobody in it: no member, no world, nothing to fight.
    [[nodiscard]] bool playScenario(CombatScript script);
    [[nodiscard]] const CombatDirector& combat() const { return *combat_; }

    // Only the GUI asks for a preview. The CLI keeps its original cost and output.
    void enablePreviews() { previews_ = true; }
    [[nodiscard]] const QString& emitter() const { return emitter_; }
    // One event that crossed from one addon to another, and how often.
    struct Crossing {
        QString event;
        QString from;
        QString to;
        int times = 0;
        QString latest{};
    };
    [[nodiscard]] const std::vector<Crossing>& crossings() const { return crossings_; }

private:
    AddonSet() = default;

    void note(const QString& event, const QString& from, const QString& to, const QString& latest);
    QString emitter_;
    void deliverPending();

    // One event on its way from the addon that sent it to everybody.
    //
    // The payload is COPIED OUT of the sender at send time, into a state of the
    // set's own, and copied again into each listener at the tick boundary. Two
    // copies rather than one, and both are needed: the client's copy happens
    // when the event is sent (an addon that goes on editing its own table
    // afterwards has not edited the event), and the listeners cannot be known
    // before the boundary -- an addon that sends from its init is sending
    // before the addon it is talking to has been loaded at all.
    struct Pending {
        std::string event;
        QString from;
        // The holding state mixes payloads from VMs with different encodings.
        // Only the preview decodes strings. Listeners get the original bytes.
        io::LuaEncoding encoding = io::LuaEncoding::Utf8;
        int payload = 0; // a registry ref in the holding state
    };
    PeerWidgets peerWidgets_;
    std::vector<Pending> pending_;
    // Holds those copies and nothing else: no libraries, no addon, no world.
    std::unique_ptr<LuaVm> holding_;

    WorldFixture fixture_;
    // Built with the first member and outliving none of them: every member's
    // Lua registry points at it, so it is destroyed after they are.
    std::unique_ptr<WorldHost> world_;
    std::unique_ptr<CombatDirector> combat_;
    std::shared_ptr<GlobalConstants> constants_ = std::make_shared<GlobalConstants>();
    std::vector<Member> members_;
    std::vector<Crossing> crossings_;
    LogSink sink_;
    bool previews_ = false;
};

} // namespace aoui::emu
