#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <QString>

#include "base/contracts.h"
#include "emu/api_index.h"
#include "emu/combat_director.h"
#include "io/client_interface.h"
#include "emu/combat_script.h"
#include "emu/debugger.h"
#include "emu/dnd.h"
#include "emu/effects.h"
#include "emu/esc_sequence.h"
#include "emu/event_bus.h"
#include "emu/graph_snapshot.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/layer_colors.h"
#include "emu/layer_textures.h"
#include "emu/load_report.h"
#include "emu/lua_mode.h"
#include "emu/lua_vm.h"
#include "emu/profiler.h"
#include "emu/reaction_bus.h"
#include "emu/reaction_map.h"
#include "emu/run_styles.h"
#include "emu/sandbox_layout.h"
#include "emu/spell_input.h"
#include "emu/text_formats.h"
#include "emu/text_values.h"
#include "emu/texture_ids.h"
#include "emu/transforms.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "render/layout.h"

namespace aoui::model {
class UIAddon;
}

// Running one addon. The client gives every addon its own Lua state, loads the
// scripts named by ScriptFileRefs top to bottom, and from then on only calls
// back into them for events -- so top-level code IS the addon's initialization,
// and there is no main().
namespace aoui::render {
struct TextContext;
}

namespace aoui::emu {

class ClientHud;

struct ScriptFile; // emu/script_loader.h

// LoadReport lives in emu/load_report.h, included above: the editor holds one
// long after the load, in a moc'd header that must not see the model layer.

// How a run is set up. The client's common scripts are not ours to ship (they
// belong to the game), so their location is a setting; without them an addon
// still runs, but only against the native layer. Declared outside the runtime
// because a nested aggregate's defaults are not usable as a default argument
// inside the class that nests it.
struct RunOptions {
    std::filesystem::path commonScriptsDir{};
    // The window the addon believes it is running in, in virtual units, which
    // the emulator keeps at one unit per pixel.
    float screenWidth = SandboxLayout::kDefaultScreenWidth;
    float screenHeight = SandboxLayout::kDefaultScreenHeight;
    // The world the addon believes it is in. Defaults to the fixture shipped
    // with the editor.
    WorldFixture world = WorldFixture::builtin();
    // The text that world was parsed from, when it came from a file. Carried so
    // a journal can embed it verbatim: a fixture referenced by path and edited
    // afterwards would silently change what "the same run" means, and the
    // bytes are already in hand, so nothing has to be re-serialized to keep
    // them honest.
    QString fixtureJson{};
    // How strictly the run holds an ask about the CLIENT's own interface
    // against the map of it (stock_interface.h). Lenient by default: the map is
    // a walk of one client at one moment and is incomplete, so an ask it cannot
    // speak to is still answered and reported rather than raised.
    stock::Policy stockPolicy = stock::Policy::Lenient;
    io::StockUiSource stockUi = io::StockUiSource::Auto;
    std::filesystem::path gameRoot{};
    QString expectedStockUi{};
    render::LayoutOptions::ClipPolicy clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
    // A world this run should look at instead of building its own from
    // `world`. Set by an AddonSet, which holds one world for several addons so
    // that what one of them does to it, the others see. Null in every ordinary
    // run, and then `world` above is what the run gets.
    WorldHost* sharedWorld = nullptr;
    // Whether the run is measured, and how. Off costs one predicted branch per
    // seam; the two other modes answer two different questions (see
    // emu/profiler.h). The profile is a document of its own -- it is never
    // folded into the run report, which two gates require to be a function of
    // its inputs.
    ProfileMode profile = ProfileMode::Off;
    int profileTicks = Profiler::kDefaultTickInstructions;
    // Whether the profile also follows every call, which is what names the
    // dear FUNCTION rather than the dear handler. A second hook per call and
    // per return: the price is paid only when the question is asked.
    CallDetail profileDetail = CallDetail::Off;
    // Who is asked what to do when the run stops. Null means no debugger at
    // all, which is the default and leaves the VM's hook exactly as it was.
    // It is an option rather than something switched on later because a
    // breakpoint in a script's top-level code has to be armed BEFORE that
    // script runs, and loadAddon is where scripts run.
    DebugFront* debugFront = nullptr;
    // Breakpoints armed before the first script loads, for the same reason.
    std::vector<Breakpoint> breakpoints{};
    // Where the game's own pictures come from -- the icons a fixture names by
    // href for its spells, buffs and items. Empty in a run with no game
    // resources configured, and then those ids carry no picture, as before.
    // The resolver's answers must outlive the run (texture_ids.h).
    GameTextureResolver gameTexture{};
    LuaMode luaMode{};
    SpellInputPolicy spellInputPolicy = SpellInputPolicy::Compatible;
};

class AddonRuntime {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<AddonRuntime>, QString>
    create(LogSink sink, std::shared_ptr<GlobalConstants> constants = {});

    using Options = RunOptions;

    // Clones `addon` into a private graph, publishes its form as `mainForm`,
    // loads the client's common scripts if configured, then loads every
    // declared script in order. Entries with nothing on disk
    // are counted and reported; the rest still run, as in the client. The
    // source graph is only read.
    //
    // Callable ONCE per runtime: the registry, the effects, the text values and
    // the Lua-side widget cache all key off addresses in the sandbox arena, so
    // a second graph would have to invalidate all of them at once. A second
    // call is refused through the report instead.
    [[nodiscard]] LoadReport loadAddon(model::UIAddon& addon, const Options& options = {});
    ~AddonRuntime();
    AddonRuntime(const AddonRuntime&) = delete("each run owns its Lua state and widget graph");
    AddonRuntime& operator=(const AddonRuntime&) = delete("each run owns its Lua state and widget graph");
    AddonRuntime(AddonRuntime&&) = delete("Lua callbacks address the runtime directly");
    AddonRuntime& operator=(AddonRuntime&&) = delete("Lua callbacks address the runtime directly");

    [[nodiscard]] LuaVm& vm() const { return *vm_; }
    [[nodiscard]] EventBus& bus() const { return *bus_; }
    // The widgets this addon sees, and what it has been told about the other
    // addons in the run (emu/addon_set.h).
    [[nodiscard]] WidgetBinding& binding() const { return *binding_; }
    // The name the client knows the loaded addon by -- "UserAddon/" + its
    // folder (emu/addon_identity.h). Empty until an addon is loaded.
    [[nodiscard]] const QString& addonSysName() const { return addonSysName_; }
    // How many Esc locks the addon holds with the client's Esc manager right
    // now -- what the next Esc will close (emu/esc_sequence.h).
    [[nodiscard]] int heldEscLocks() const { return esc_ ? esc_->heldLocks() : 0; }
    [[nodiscard]] SandboxLayout& layout() { return layout_; }
    [[nodiscard]] const SandboxLayout& layout() const { return layout_; }
    // The world the addon sees, and the knobs that change it. Null until an
    // addon is loaded: the fixture arrives with the run's options.
    // Owned when this run made its own; borrowed when several addons share one
    // (emu/addon_set.h). Either way there is exactly one world behind an addon.
    [[nodiscard]] WorldHost* world() const {
        return world_ ? world_.get() : sharedWorld_;
    }
    // What the run cost, when it was asked for. Null unless RunOptions said so;
    // read it with emu/perf_report.h, which folds it into a report.
    [[nodiscard]] Profiler* profiler() const { return profiler_.get(); }
    [[nodiscard]] const ApiIndex* apiIndex() const { return apiIndex_.get(); }
    // Who is watching the run, when anybody is. Null unless RunOptions carried
    // a front; read it with emu/debug_report.h.
    [[nodiscard]] Debugger* debugger() const { return debugger_.get(); }

    // Runs one line of Lua inside the run, the way the console does: as an
    // expression first (that is what a question looks like), then as a
    // statement (that is what an instruction looks like). Returns what it
    // raised, if anything.
    //
    // It lives here rather than in the editor's session because a REPLAY has to
    // be able to run it too -- an expression moves the graph as surely as a
    // click does -- and a second copy in the app layer would be a second chance
    // for the two to answer differently.
    [[nodiscard]] std::optional<ScriptError> evaluate(const QString& source);
    // True once anything ran Lua that the run itself did not ask for, by either
    // door: a console line here, or the debugger's own questions (a watch, a
    // condition, a logpoint). An unwatched run answers too -- a console line
    // needs no debugger. A replay runs the journalled console lines again, so
    // it comes out as touched as the run it repeats.
    [[nodiscard]] bool touchedTheRun() const noexcept;
    // Whether a console line is a whole chunk yet -- tried the way evaluate()
    // tries it, as an expression first and then as a statement -- so a console
    // can wait for the rest of a `for` instead of reporting it broken.
    [[nodiscard]] ChunkStatus consoleChunkStatus(const QString& source) const;

    // What scripts have written into text widgets, and the hook that hands it
    // to the renderer. The hook borrows this runtime, so it must not outlive
    // it -- the editor drops it when the run stops.
    [[nodiscard]] const TextValues& textValues() const { return values_; }
    // The texture ids this run handed out with nothing to draw (texture_ids.h).
    [[nodiscard]] const TextureTally& textureTally() const { return textureTally_; }
    // What scripts have painted, in the same read-only shape. The colours reach
    // the renderer through the hook below; this is for anything that wants to
    // ASK -- the clear-mask pair has no hook, because the canvas cannot draw it.
    [[nodiscard]] const LayerColors& colours() const { return colours_; }
    [[nodiscard]] std::function<std::optional<QString>(const model::Widget&, QStringView)>
    textHook() const {
        return [this](const model::Widget& widget, QStringView tag) {
            return values_.value(widget, tag);
        };
    }

    [[nodiscard]] auto linesHook() const {
        return [this](const model::Widget& widget) { return values_.linesOf(widget); };
    }

    // The same for render::LayoutOptions: which variant each button is showing
    // after SetVariant. Borrows this runtime, like textHook().
    [[nodiscard]] std::function<int(const model::Widget&)> variantHook() const {
        return [this](const model::Widget& widget) { return widgets_.variantOf(widget); };
    }

    // And the colour a script painted a widget's background with.
    // What the run painted a widget's two generic layers with. Two hooks
    // because the layout reads them at two different points of the draw.
    [[nodiscard]] std::function<std::optional<QColor>(const model::Widget&)> colourHook() const {
        return [this](const model::Widget& widget) {
            return colours_.value(widget, LayerColors::Layer::Background);
        };
    }

    [[nodiscard]] std::function<std::optional<QColor>(const model::Widget&)>
    foregroundColourHook() const {
        return [this](const model::Widget& widget) {
            return colours_.value(widget, LayerColors::Layer::Foreground);
        };
    }

    // And the format it replaced with TextViewSafe:SetFormat -- markup handed
    // in directly, in place of the widget's own format file.
    [[nodiscard]] std::function<std::optional<QString>(const model::Widget&)> formatHook() const {
        return [this](const model::Widget& widget) { return formats_.value(widget); };
    }

    // And what it did to that layer's texture: absent = the layer's own,
    // null = the run cleared the icon.
    [[nodiscard]] std::function<std::optional<const model::UITexture*>(const model::Widget&)>
    textureHook() const {
        return [this](const model::Widget& widget) { return textures_.value(widget); };
    }

    // The same for the front layer, which SetForegroundTexture paints.
    [[nodiscard]] std::function<std::optional<const model::UITexture*>(const model::Widget&)>
    foregroundTextureHook() const {
        return [this](const model::Widget& widget) {
            return textures_.value(widget, LayerTextures::Layer::Foreground);
        };
    }

    // And what a container holds: the widgets a script pushed into it, in list
    // order, plus how far it scrolled. Without this the canvas would draw every
    // element of a list stacked in one place -- a container owns where its
    // elements sit, and only a run knows what they are.
    [[nodiscard]] std::function<render::RunHooks::ContainerState(const model::Widget&)>
    containerHook() const {
        return [this](const model::Widget& widget) {
            render::RunHooks::ContainerState state;
            const std::span<model::Widget* const> elements = widgets_.elementsOf(widget);
            state.elements.assign(elements.begin(), elements.end());
            state.offset = widgets_.requestedOffset(widget);
            return state;
        };
    }

    // Everything above that the canvas draws, as the one value it installs
    // when a run takes it and drops when the run gives it back. Borrows this
    // runtime, like each hook in it.
    [[nodiscard]] render::RunHooks canvasHooks() const {
        return render::RunHooks{
            .shownHere = [this](const model::Widget& widget) { return layout_.shownHere(widget); },
            .styleOverride =
                [this](const model::Widget& widget) { return widgets_.styleOverride(widget); },
            .buttonVariant = variantHook(),
            .backgroundColor = colourHook(),
            .foregroundColor = foregroundColourHook(),
            .backgroundTexture = textureHook(),
            .foregroundTexture = foregroundTextureHook(),
            .containerState = containerHook(),
            .intrinsicHeight = layout_.intrinsicHeight(),
            .position =
                [this](const model::Widget& widget, render::Rect calculated) {
                    return layout_.positionedRect(widget, calculated);
                },
            .textScale =
                [this](const model::Widget& widget) { return transforms_.textScale(widget); },
            .turn = [this](const model::Widget& widget) { return transforms_.turn(widget); },
            .dragPreview = [this] { return dragPreview(); }};
    }

    // Advances the addon's world by `elapsedMs` of virtual time: the running
    // effects first (so a handler sees the state the player would), then the
    // frame handler, the delayed calls that came due and the second timer.
    void step(std::int64_t elapsedMs) {
        const auto auctionRequests = world_ ? world_->catalogues().auctionRequestCount() : 0;
        layout_.flushRepositions();
        note(InputEntry{.atMs = bus_->nowMs(),
                        .verb = InputEntry::Verb::Step,
                        .a = static_cast<double>(elapsedMs)});
        // The Esc manager comes up a moment after the addon does -- in the
        // client it takes a second or two -- and an addon that registers before
        // SCRIPT_ESCSEQUENCE_READY is rejected. Announcing it on the first step
        // rather than at load reproduces that ordering, so an eager registration
        // fails here exactly as it would in the game.
        if (esc_ && !escReady_) {
            escReady_ = true;
            esc_->announceReady();
        }
        // The fight goes first: it is the world moving, and everything after it
        // -- the effects, the frame handler, the timers -- is somebody
        // reacting to a world that has already moved.
        // The phases below are named for a time profile, which is the only mode
        // that reads them: they answer "how much of a frame was the addon and
        // how much was the emulator", and each is inclusive of the Lua it calls.
        if (combat_) {
            const Profiler::PhaseScope measured{profiler_.get(), "combat"};
            combat_->advance(bus_->nowMs() + elapsedMs);
        }
        // Beside the fight, and for the same reason: a ready check running out
        // of time is the world moving, and everything after this is a reaction
        // to a world that has already moved.
        // Only the OWNER advances the world: when several addons share one, the
        // set advances it once and every addon then sees the same tick. Two
        // runtimes advancing one world would play the clock twice.
        if (world_) {
            const Profiler::PhaseScope measured{profiler_.get(), "world"};
            world_->advance(bus_->nowMs() + elapsedMs, auctionRequests);
        }
        updateClientHud();
        {
            const Profiler::PhaseScope measured{profiler_.get(), "effects"};
            effects_.step(elapsedMs);
        }
        // After the effects, before the handlers: an effect that faded a window
        // out has ended a drag by the time anything is asked about it.
        {
            const Profiler::PhaseScope measured{profiler_.get(), "dnd"};
            dnd_->step();
        }
        // Ditto for the cursor: the engine re-picks what is under it every
        // frame, so the frame handler must see a hover that already accounts
        // for whatever the effects and the world just did to the graph.
        {
            const Profiler::PhaseScope measured{profiler_.get(), "hover"};
            updateHover();
        }
        {
            const Profiler::PhaseScope measured{profiler_.get(), "bus"};
            bus_->step(elapsedMs);
        }
        // A Lua frame handler or delayed call can start or interrupt a cast.
        updateClientCasts();
        captureText();
    }

    // The fight this run is playing, if any. Null until an addon is loaded --
    // a scenario happens to a world, and the world arrives with the run.
    [[nodiscard]] CombatDirector* combat() const { return combat_.get(); }

    // Drag-and-drop: who registered what, and what is being dragged. Exists for
    // the whole life of the runtime -- a script may register a widget before
    // any world exists.
    [[nodiscard]] DndHost& dnd() const { return *dnd_; }

    // Starts a written fight from now. Recorded, like every other input, so a
    // replay fights the same fight at the same virtual milliseconds -- and
    // the journal embeds the first script in its header and different scripts
    // in the entries that start them. A journal that pointed at a scenario file would replay a
    // different fight the day somebody edited it, exactly as with the fixture.
    // False when this runtime owns no fight: a member of a set (the SET owns
    // it there -- one director over one world), or a runtime with no addon
    // loaded yet. A runtime that took it would play nothing.
    [[nodiscard]] bool playScenario(CombatScript script, QString sourceJson = {});
    [[nodiscard]] const std::vector<LogLine>& transcript() const { return transcript_; }

    // ---- input -----------------------------------------------------------
    // Which mouse button a click came from, and whether it was a double one --
    // the graph declares a separate reaction for each.
    enum class MouseButton : std::uint8_t { Left, Right, Middle };
    enum class ClickKind : std::uint8_t { Single, Double };

    // Moves the cursor in virtual units, sending the
    // pointing reactions the move crosses: whatever the cursor left is told
    // first (active = false), then whatever it entered (active = true).
    void moveCursor(float vx, float vy, CursorOutside outside = CursorOutside::No,
                    int modifiers = 0);

    // The cursor left the canvas entirely: everything still hovered is told so.
    enum class CursorExit : std::uint8_t { LegacyMotion, HoverOnly };
    void clearCursor(CursorExit exit = CursorExit::LegacyMotion);
    // The canvas lost the button before it could deliver a release.
    void cancelPointerGesture();

    // A click at a point. It resolves the way the engine does -- the topmost
    // widget that takes input, or the nearest ancestor of it that declares the
    // reaction -- and returns whether anything was declared there at all.
    // `modifiers` are the client's KBF_* bits, which a handler reads from
    // params.kbFlags -- an addon whose row does one thing on click and another
    // on ctrl-click cannot tell them apart without this.
    [[nodiscard]] bool click(float vx, float vy, MouseButton button = MouseButton::Left,
               ClickKind kind = ClickKind::Single, int modifiers = 0);

    // The two halves of that click. A click is press-then-release with nothing
    // in between, and that is exactly how click() is implemented -- but drag
    // and drop lives in the "in between", so the canvas sends the halves
    // separately and everything else keeps sending the whole thing.
    //
    // ReactionOnUp requires a matching release over the original button.
    // A confirmed drag cancels that pending click.
    [[nodiscard]] bool press(float vx, float vy, MouseButton button = MouseButton::Left,
               ClickKind kind = ClickKind::Single, int modifiers = 0);
    void release(float vx, float vy, MouseButton button = MouseButton::Left,
                 int modifiers = 0, CursorOutside outside = CursorOutside::No);

    // A wheel notch over a point. Widgets declare the two directions
    // separately (reactionWheelUp / reactionWheelDown).
    enum class WheelDirection : std::uint8_t { Up, Down };
    [[nodiscard]] bool wheel(float vx, float vy, WheelDirection direction);

    // Sends a reaction directly, bypassing hit-testing: the emulator dock
    // invokes declared reactions this way, and keyboard binds have no cursor
    // position to hit-test in the first place.
    void sendReaction(const DeclaredReaction& reaction, const ReactionParams& params);

    // Hovers a widget from the dock's reaction list instead of with the mouse.
    //
    // A hover is the one trigger that is a PAIR: sending only the entering half
    // leaves the addon holding a tooltip nothing will ever take down. So the
    // list holds it instead -- entering on the first ask, leaving on the next
    // -- and a real cursor moving over the canvas takes it away, because that
    // is the person saying they are done looking.
    enum class PointingHold : std::uint8_t { Left, Entered };
    // Returns which half was just sent, so a caller that shows the state does
    // not have to ask again; the dock discards it explicitly and re-reads from
    // isPointingHeld, because the cursor can take a held hover away meanwhile.
    [[nodiscard]] PointingHold togglePointing(const DeclaredReaction& reaction);
    [[nodiscard]] bool isPointingHeld(const model::Widget& widget) const;

    // Presses a keyboard bind by reaction name, as the client does when the
    // player hits the key bound to it. False when the graph declares no such
    // bind.
    [[nodiscard]] bool pressBind(const std::string& reaction);

    // Types into whatever holds the focus, as a keyboard would.
    //
    // The run models everything typing needs and always has -- the focus
    // (SetFocus / IsFocused), the caret, and the three edits a field makes
    // (insert, backspace, delete) -- but nothing could deliver a KEY to it: the
    // canvas threw every key away in Play mode, so an EditLine could be filled
    // by a script and never by a person. These are the missing half, and they
    // are inputs like a click: journalled, and replayed.
    //
    // Both are no-ops when nothing holds the focus, which is what the client
    // does with a keystroke nobody is listening for.
    void typeText(const QString& text);
    void pressEditKey(InputEntry::EditingKey key);
    // The keys that are not text: Enter (the single line's ReactionEnter, a new
    // line in the box), Esc (the field's ReactionEsc if it declares one, the Esc
    // manager's top lock otherwise), Tab and Shift+Tab (round the TabOrder
    // ring). Journalled like the rest.
    void pressControlKey(InputEntry::ControlKey key);
    void pressKeyStroke(const QString& key, const QString& text, InputEntry::KeyRepeat repeat);
    [[nodiscard]] bool claimsKeyStroke(const QString& key) const;
    [[nodiscard]] bool hasStockChat() const;

    // The player resized the game window to `realWidth` x `realHeight` pixels.
    // The virtual screen follows the card's rule (screen_geometry.h), the graph
    // is laid out again, and then -- so a handler reads the new numbers --
    // EVENT_POS_CONVERTER_CHANGED. Journalled; a size no window can have is
    // refused before it is written down.
    void resizeScreen(float realWidth, float realHeight);
    // Which widget would receive them. Null when nothing has the focus.
    [[nodiscard]] const model::Widget* focusedWidget() const;

    // A line the player sent from the client's chat box. The chat box keeps
    // it (mission.GetChatInput answers its parse, the history remembers it);
    // a slash command the client does not know goes out to the addon as
    // EVENT_UNKNOWN_SLASH_COMMAND, which is how an addon is handed a command of
    // its own (host_chat.h). Journalled, like every other input.
    enum class ChatOrigin : std::uint8_t { Player, Peer };
    void sendChatLine(const QString& line, ChatOrigin origin = ChatOrigin::Player);
    void setPeerChat(std::function<void(const QString&)> send) { peerChat_ = std::move(send); }

    // Sends an event by name with no fields, as the dock's Event row does.
    // Journalled -- the journal always knew how to REPLAY an event, but nothing
    // ever recorded one, so a run poked from the dock replayed as a run in
    // which nobody did.
    void fireEvent(const std::string& name);

    // The dock's hand buttons, on the creature `unit`: a hit or a heal of a
    // tenth of its maximum, the test effect on or off, one more stack of it.
    // Here rather than in the dock, and journalled: they move the world as
    // surely as a click moves the graph, and a replay that skipped them would
    // be repeating a different run. `label` is what the blow or the effect is
    // called -- the dock's own translated words, carried into the journal so a
    // replay names them the same.
    void poke(InputEntry::PokeKind kind, SlotId unit, const QString& label);

    // What has been done to this run, in order. Always recorded -- an entry is
    // a few numbers, and a journal nobody asked for is the one you wish you had
    // when something goes wrong once.
    [[nodiscard]] const InputJournal& journal() const { return journal_; }

    // Writes one entry, unless a replay is in progress: the journal being
    // replayed is the truth, and replay() copies each of its entries across
    // itself -- the calls it makes noting their own as well would write every
    // entry twice.
    void note(const InputEntry& entry) {
        if (recording_)
            journal_.record(entry);
    }

    // Does it all again, to this runtime, in the order and at the virtual times
    // it was recorded. Time is replayed as the steps that were taken, not as a
    // duration: the same frames in the same places is what makes the second run
    // the same run. The entries are copied into this run's own journal as they
    // are played, so the journal played is never that one -- it would grow
    // under the loop reading it.
    void replay(const InputJournal& journal) AOUI_PRE(&journal != &journal_);

    // Every reaction the running graph declares, for the dock's list.
    [[nodiscard]] std::vector<DeclaredReaction> declaredReactions() const;

    // Whether an exercise pass also presses the keyboard binds, or stays with
    // the reactions the widgets carry.
    enum class ExerciseScope : std::uint8_t { ReactionsOnly, ReactionsAndBinds };

    // What one pass did. `inert` is not a failure: a declared reaction nobody
    // subscribed to is a normal state for a template that has not been bound
    // yet -- it is reported so a count of zero deliveries is not read as a
    // healthy run.
    struct ExerciseReport {
        int declared = 0;
        int delivered = 0;
        int inert = 0;
        int skipped = 0; // the widget was destroyed before its turn came
        int errors = 0;  // handler errors raised during the pass
        // Of those, the ones poked on a widget the player could not have
        // reached: its window was not on screen. The pass does it on purpose --
        // most of an addon's handlers hang off windows that open later -- but a
        // handler that raises when called with its own window closed says
        // something about the pass, not about the addon, and a reader who
        // cannot tell them apart goes hunting for a bug that is not there.
        int offScreen = 0;
        int offScreenErrors = 0;
        // Distinct names nobody subscribed to. The counts above are dominated
        // by clones -- one template can account for hundreds of declarations --
        // so the names are what an author can act on.
        std::vector<std::string> inertNames;
    };

    // Pokes every reaction the graph declares, one frame apart.
    //
    // A run that only loads and ticks proves an addon starts, and nothing more:
    // the corpus declares 131 reactions and a plain run touches none of them,
    // so every handler -- which is most of an addon -- goes unmeasured, and the
    // list of unimplemented calls it prints is a lower bound on the real one.
    //
    // Delivery goes through sendReaction rather than through click(), on
    // purpose: hit-testing would resolve to an ancestor or miss a hidden widget
    // and quietly cover less, and coverage is the whole point here. The pick
    // path has its own cases in the reaction suite.
    ExerciseReport exerciseAll(ExerciseScope scope = ExerciseScope::ReactionsAndBinds);

    // Whether any script subscribed to `reaction`. A declared reaction nobody
    // listens to is inert, and the dock says so rather than letting an invoke
    // look broken.
    [[nodiscard]] bool hasReactionHandlers(const std::string& reaction) {
        return reactions_->hasHandlers(reaction);
    }

    // The addon's tooltip takes precedence over the installed action bar.
    [[nodiscard]] TooltipRequest tooltip();

    // Errors raised inside handlers, event and reaction alike.
    [[nodiscard]] std::vector<ScriptError> handlerErrors() const;
    // The same, consumed: what has accumulated since the last call. The editor
    // reports each error once, into the Problems dock.
    [[nodiscard]] std::vector<ScriptError> takeHandlerErrors();

    // The running copy: what the canvas should draw while the addon is live.
    [[nodiscard]] model::UIAddon* sandboxAddon() const { return sandboxAddon_; }
    [[nodiscard]] const RunStyles& styles() const { return styles_; }
    void setStyleObserver(std::function<void()> observer) {
        styles_.setChangeObserver(std::move(observer));
    }
    [[nodiscard]] model::Widget* sandboxForm() const { return sandboxForm_; }
    [[nodiscard]] model::Widget* screenRoot() const {
        return clientHud_ ? binding_->stateForm() : sandboxForm_;
    }
    [[nodiscard]] bool hasClientHud() const { return clientHud_ != nullptr; }
    enum class ClientCommand : std::uint8_t { None, Stop, Restart };
    void requestClientCommand(ClientCommand command) { clientCommand_ = command; }
    [[nodiscard]] ClientCommand takeClientCommand() {
        return std::exchange(clientCommand_, ClientCommand::None);
    }

private:
    AddonRuntime();
    void updateClientHud();
    void updateClientCasts();
    [[nodiscard]] render::TextContext& runtimeTextContext();
    [[nodiscard]] std::optional<float> intrinsicHeight(const model::Widget& widget, float width);
    void captureText();
    std::unique_ptr<render::TextContext> textContext_;
    [[nodiscard]] std::optional<render::RunHooks::DragPreview> dragPreview() const;

    void runCommonScripts(const std::filesystem::path& dir, LoadReport& report);

    // loadAddon's phases, each called from there once and in its order (the
    // reasons for the order are told at the calls).
    void armInstruments(const Options& options);
    void cloneIntoSandbox(model::UIAddon& addon, LoadReport& report);
    void declareIdentity(const model::UIAddon& addon);
    void joinBinding();
    void setUpStage(model::UIAddon& addon, const Options& options);
    [[nodiscard]] bool setUpClientHud(const Options& options, LoadReport& report);
    void installWorld(const Options& options);
    void indexApiForInstruments();
    void declareMainForm();
    void detectEncoding(const std::vector<ScriptFile>& scripts, LoadReport& report);
    void runAddonScripts(const std::vector<ScriptFile>& scripts, LoadReport& report);

    // The halves of a click, without the journal entry: click(), press() and
    // release() each record their own verb, and a replay must not turn one
    // recorded click into a recorded press plus a recorded release.
    [[nodiscard]] bool doPress(float vx, float vy, MouseButton button, ClickKind kind, int modifiers);
    void doRelease(float vx, float vy, MouseButton button, int modifiers, CursorOutside outside);
    // Resolving the click and delivering its reaction -- the part of a press
    // that has nothing to do with dragging.
    [[nodiscard]] bool deliverClick(float vx, float vy, MouseButton button, ClickKind kind, int modifiers);

    // The widget a click at this point should be attributed to: the topmost one
    // that takes input, or the nearest ancestor of it that declares `trigger`.
    [[nodiscard]] model::Widget* resolveTarget(float vx, float vy, ReactionTrigger trigger);

    // The keyboard's half of the run. insertTyped is typeText without the
    // journal entry (Enter in a box types a new line, and must not be recorded
    // twice); focusFieldUnder gives the focus to the edit field a press lands
    // on; focusMoved is what the binding calls on every change of focus.
    void insertTyped(const QString& text);
    void editField(InputEntry::EditingKey key);
    void controlKey(InputEntry::ControlKey key);
    void deliverChatLine(const QString& line, ChatOrigin origin = ChatOrigin::Player);
    void fieldEdited(const model::Widget& field, const QString& text);
    void focusFieldUnder(float vx, float vy);
    void focusMoved(model::Widget* lost, model::Widget* got);
    enum class Direction : std::uint8_t { Forward, Backward };
    void cycleFocus(Direction direction);
    // A reaction a widget declares for itself -- no cursor, no journal: these
    // are consequences of an input already recorded. `activity` is the
    // reaction's `active` field ("true - появился, false - исчез").
    enum class Activity : std::uint8_t { Off, On };
    void deliverReaction(const DeclaredReaction& reaction, ReactionParams params);
    // Both logical and physical input use this lookup. Only their public
    // entry points write to the journal.
    enum class BindLookup : std::uint8_t { Name, Key };
    [[nodiscard]] std::optional<DeclaredReaction> resolveBind(BindLookup by,
                                                               const QString& value) const;
    [[nodiscard]] bool deliverBind(BindLookup by, const QString& value);
    void deliverOwn(model::Widget& widget, ReactionTrigger trigger, Activity activity);
    // The engine scrolls a list under the cursor even when nothing declared a
    // wheel reaction; false when there is no scrollable container there.
    [[nodiscard]] bool scrollUnderCursor(float vx, float vy, WheelDirection direction);
    // Which half of a hover a pointing notification reports.
    enum class PointingPhase : std::uint8_t { Leaving, Entering };
    void deliverPointing(model::Widget& widget, PointingPhase phase, float vx, float vy);
    // Re-picks what the cursor is over and reports the difference: leaving
    // first, then entering, so an addon that shares one tooltip between two
    // widgets tears the old one down before building the new one.
    //
    // The engine does this every frame, and so does the run: a list that
    // re-populated its rows, a window an effect faded out, a widget a script
    // hid or destroyed all change what is under a cursor that never moved --
    // and an addon that is never told it lost the hover leaves its tooltip up
    // forever. Cheap because it stops at the graph revision.
    void updateHover();

    // Tells the debugger whether this chunk can ever carry a line breakpoint.
    // Asked of the BYTES, because that is where the answer is: a dump stamped
    // BCDUMP_F_STRIP has no line table, and every published addon is.
    void noteLoadedChunk(const std::string& chunk, std::span<const char> bytes);

    // Puts the console's pretty-printer into the VM's registry, once, on the
    // first console line -- see the definition for why not at creation.
    void ensureInspect();

    // What LuaJIT printed, spelled as the run loaded it.
    //
    // A handler raises somewhere the caller cannot name -- the bus calls "on
    // EVENT_X", the error comes from a script three files away -- so the only
    // name available is the one in the message, and that one is a DISPLAY form:
    // LuaJIT cuts it to LUA_IDSIZE and keeps the TAIL. Keeping it would make a
    // report depend on how long this machine's absolute path happens to be,
    // which is exactly the property run_report.h promises it does not have (the
    // corpus baseline had six such fragments recorded in it). Resolved only
    // when ONE loaded chunk ends with what was shown: two candidates mean
    // naming a file the error may not have come from.
    // Both the chunk field and a "%s:%d:" head inside the message text get the
    // treatment; the second is how a truncated SampleCommon path once reached
    // the corpus baseline through a load error's message.
    void unabbreviate(ScriptError& error) const;
    [[nodiscard]] const std::string* onlyChunkEndingWith(const std::string& shown) const;

    // The run's copy of RunOptions::gameTexture. The VM's registry points at
    // it, so it is declared before vm_ and outlives the state that points here.
    GameTextureResolver gameTexture_;
    // What the run handed out without a picture. The VM's registry points at
    // it too, so it is declared before vm_ for the same reason.
    TextureTally textureTally_;
    // The VM borrows the style catalogue, which borrows sheets in the snapshot.
    GraphSnapshot sandbox_;
    RunStyles styles_;
    std::unique_ptr<LuaVm> vm_;
    // Every chunk name this run handed to the VM, in load order. The list of
    // what exists, which is what unabbreviate() resolves a cut name against.
    std::vector<std::string> chunksLoaded_;
    bool inspectInstalled_ = false; // attempted, whether or not it loaded
    std::unique_ptr<EscSequenceHost> esc_;
    bool escReady_ = false;
    QString addonSysName_;
    std::unique_ptr<EventBus> bus_;
    std::vector<LogLine> transcript_;
    InputJournal journal_;
    bool recording_ = true;
    WidgetRegistry widgets_{[this](const CombatTarget& subject) {
        const WorldHost* const host = world();
        if (host == nullptr)
            return false;
        if (const auto* unit = std::get_if<SlotId>(&subject))
            return host->roster().exists(*unit);
        return host->ships().mountedDevice(std::get<ShipDeviceRef>(subject)) != nullptr;
    }};
    SandboxLayout layout_{widgets_};
    TextValues values_;
    LayerColors colours_;
    LayerTextures textures_;
    TextFormats formats_;
    // Rotation and text scale a run has applied: no field in the document, no
    // pixels on the canvas, but real state and real timing (see transforms.h).
    Transforms transforms_;
    EffectRunner effects_{widgets_, transforms_};
    std::unique_ptr<WidgetBinding> binding_;
    std::shared_ptr<io::ClientInterface> clientInterface_;
    std::unique_ptr<ClientHud> clientHud_;
    ClientCommand clientCommand_ = ClientCommand::None;
    std::function<void(const QString&)> peerChat_;
    std::unique_ptr<ReactionBus> reactions_;
    std::unique_ptr<WorldHost> world_;
    // The world this run was GIVEN instead of making one. Null in an ordinary
    // run; set when an AddonSet holds the world and several addons look at it.
    WorldHost* sharedWorld_ = nullptr;
    std::unique_ptr<CombatDirector> combat_;
    std::unique_ptr<DndHost> dnd_;
    // Widgets the cursor is currently inside, in draw order -- the set the next
    // move is diffed against.
    std::vector<model::Widget*> hovered_;
    // Hovers taken from the dock's reaction list, which no cursor is standing
    // on: they join the set above until they are let go.
    std::vector<model::Widget*> held_;
    // Set when something other than the graph made the hover set out of date --
    // the cursor moved, or the dock took one.
    bool hoverStale_ = false;
    // Set while focus reactions are being sent; see focusMoved.
    bool inFocusMove_ = false;
    // Where the cursor was last seen. Kept because leaving the canvas has to be
    // reported to a drag as a position plus "outside", the leaving itself
    // carries no coordinates, and every re-pick between moves happens here.
    float cursorX_ = 0.0F;
    float cursorY_ = 0.0F;
    bool cursorOnCanvas_ = false;
    struct PendingClick {
        model::Widget* widget;
        ReactionTrigger trigger;
        ClickKind kind;
        int variant;
    };
    std::optional<PendingClick> pendingClick_;
    // The graph revision the hover set was computed against. The engine re-picks
    // every frame; this makes doing the same cheap, because nothing under a
    // still cursor can change without the graph changing.
    std::uint64_t hoverRevision_ = 0;
    // Outlived by nothing it measures: the VM borrows it through setProfiler,
    // and the destructor order here (declared after the VM, destroyed before
    // it) is what keeps that borrow valid for the runtime's whole life.
    std::unique_ptr<Profiler> profiler_;
    // Which C function each documented API name stands for. Shared by every
    // instrument that needs it and built by none of them (emu/api_index.h);
    // absent when the run asked for no instrument at all.
    std::unique_ptr<ApiIndex> apiIndex_;
    // Declared after the VM for the same reason the profiler is: the VM borrows
    // it through setDebugger, and destroying it first is what keeps that borrow
    // valid for the runtime's whole life.
    std::unique_ptr<Debugger> debugger_;
    bool loaded_ = false; // loadAddon is once per runtime; see its comment
    bool consoleTouched_ = false; // evaluate() ran a line; see touchedTheRun()
    model::UIAddon* sandboxAddon_ = nullptr;
    model::Widget* sandboxForm_ = nullptr;
};

} // namespace aoui::emu
