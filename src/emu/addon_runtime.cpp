#include "emu/addon_runtime.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QStringList>
#include <lua.hpp>

#include "base/fs_util.h"
#include "base/narrow_number.h"
#include "emu/addon_identity.h"
#include "emu/api_stubs.h"
#include "emu/bind_key.h"
#include "emu/client_hud.h"
#include "emu/combat_director.h"
#include "emu/combat_script.h"
#include "emu/debugger.h"
#include "emu/dnd.h"
#include "emu/effects.h"
#include "emu/esc_sequence.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/global_constants.h"
#include "emu/host_chat.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/input_journal.h"
#include "emu/load_report.h"
#include "emu/lua_mode.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/prepared_sandbox.h"
#include "emu/profiler.h"
#include "emu/reaction_bus.h"
#include "emu/reaction_map.h"
#include "emu/screen_geometry.h"
#include "emu/script_loader.h"
#include "emu/seam.h"
#include "emu/spell_input.h"
#include "emu/text_container.h"
#include "emu/text_groups.h"
#include "emu/texture_ids.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"
#include "emu/world_services.h"
#include "io/client_interface.h"
#include "io/lua_analysis.h"
#include "io/lua_text.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"
#include "render/addon_context.h"
#include "render/container_arrange.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/scene_build.h"
#include "render/text.h"

namespace aoui::emu {

namespace {

// The console's pretty-printer (third_party/inspect, MIT), kept in the registry
// under this key so an addon never sees it, and how deep it unfolds a table
// before writing "{...}": deep enough to read a record, shallow enough that
// `= mainForm`'s graph does not flood the log.
constexpr const char* kInspectKey = "aoui.inspect";
constexpr int kInspectDepth = 3;

// The ET_* constant an effect kind reports itself as, as the docs name them.
// A function with no default: adding a kind without teaching this stops the
// build, where a chain of ternaries would quietly tell an addon the wrong type
// and leave it waiting for an event that never comes.
[[nodiscard]] constexpr const char* effectTypeName(EffectKind kind) {
    switch (kind) {
        case EffectKind::Fade: return "ET_FADE";
        case EffectKind::Move: return "ET_MOVE";
        case EffectKind::Resize: return "ET_RESIZE";
        case EffectKind::Rotation: return "ET_TEXTURE_ROTATION";
        case EffectKind::TextScale: return "ET_TEXT_SCALE";
    }
    return "ET_FADE"; // unreachable for a valid enumerator; -Wswitch guards the set
}

// Which event an effect's notice is -- the same no-default switch, for the
// same reason.
[[nodiscard]] constexpr const char* effectEventName(EffectRunner::Announcement what) {
    switch (what) {
        case EffectRunner::Announcement::Finished: return "EVENT_EFFECT_FINISHED";
        case EffectRunner::Announcement::SequenceFinished: return "EVENT_EFFECT_SEQUENCE_FINISHED";
        case EffectRunner::Announcement::SequenceStep: return "EVENT_EFFECT_SEQUENCE_STEP";
    }
    return "EVENT_EFFECT_FINISHED";
}

// What a descriptor's text reference says -- the addon's own .txt, UTF-16 as
// the game writes them -- or nothing when it names no file.
[[nodiscard]] QString textBehind(const model::TextRef& ref) {
    return ref.empty() ? QString() : render::readTextFile(ref.fullPath()).trimmed();
}

// The descriptor's userAddonInfo block, as common.GetAddonInfo reports it. The
// localized name and description fall back to the top-level references, which
// is where the older descriptors put them.
[[nodiscard]] UserAddonFacts userAddonFactsOf(const model::UIAddon& addon) {
    const model::UserAddonInfo& info = addon.userAddonInfo;
    return UserAddonFacts{
        .name = textBehind(info.name.empty() ? addon.localizedNameFileRef : info.name),
        .description = textBehind(info.description.empty() ? addon.localizedDescFileRef
                                                           : info.description),
        .license = textBehind(info.license),
        .sourceUrl = textBehind(info.sourceLink),
        .supportUrl = textBehind(info.supportLink),
        .author = QString::fromStdString(info.author),
        .version = QString::fromStdString(info.version),
        .apiVersion = info.apiVersion.value_or(0),
        .buildTime = info.buildTime.value_or(0),
    };
}

} // namespace


void AddonRuntime::runCommonScripts(const std::filesystem::path& dir, LoadReport& report) {
    for (const char* const relative : kCommonScriptManifest) {
        const auto path = commonScriptPath(dir, relative);
        if (path.empty())
            continue; // an optional part of the set; the addon may not need it
        const auto bytes = readScriptBytes(path);
        if (!bytes)
            continue;
        // Top-level code IS the addon's initialization, so a script's load is a
        // cost like any handler's -- and one of the few an author can move.
        const std::string chunk = io::pathToUtf8(path);
        noteLoadedChunk(chunk, *bytes);
        const SeamScope seam{*vm_, SiteKind::ScriptLoad, chunk};
        if (auto ran = vm_->run(*bytes, chunk, ChunkKind::Source); !ran)
            report.errors.push_back(std::move(ran.error()));
        else
            ++report.commonScriptsRun;
    }
}

void AddonRuntime::ensureInspect() {
    // LAZILY, on the first console line, and not when the VM is made: the
    // module is a few kilobytes on the Lua heap, and a heap that differs from
    // the last release's moves the collector's steps -- measured as a seam's
    // heapDelta wandering between two runs of one input. A run that never
    // opens the console keeps the heap it always had; one that does installs
    // the printer at the same journaled moment on replay.
    if (inspectInstalled_)
        return;
    inspectInstalled_ = true;
    QFile inspect(QStringLiteral(":/emu/inspect.lua"));
    if (!inspect.open(QIODevice::ReadOnly))
        return;
    const QByteArray source = inspect.readAll();
    // The refusal is dropped on purpose: the console has its tostring fallback,
    // and a missing pretty-printer is nothing to report against the addon.
    static_cast<void>(
        vm_->installRegistryModule(kInspectKey, std::span<const char>(source), "inspect.lua"));
}

std::optional<ScriptError> AddonRuntime::evaluate(const QString& source) {
    const QString line = source.trimmed();
    if (line.isEmpty())
        return std::nullopt;
    const auto statement = encodeLuaSource(vm_->state(), line);
    if (!statement)
        return ScriptError{
            .chunk = "<console>", .line = 0, .message = statement.error(), .traceback = {}};
    note(InputEntry{.atMs = bus_->nowMs(), .verb = InputEntry::Verb::Eval, .text = line});
    consoleTouched_ = true;
    const auto refreshHud = qScopeGuard([this] { updateClientHud(); });
    ensureInspect();

    // Measured and watched like every other entry into the addon's Lua: a
    // console line runs inside the run and can cost as much as a handler, so a
    // profile that left it out would have a hole exactly where somebody was
    // poking.
    const SeamScope seam{*vm_, SiteKind::Console, "<console>"};
    // A table is unfolded by the pretty-printer when there is one, sorted keys
    // and all, so two runs print it the same; anything else is tostring'd as
    // the client would. The printer reaches the chunk through its own
    // environment, never through _G -- its name is nothing an addon can see.
    const QByteArray expression = "local __v = (" + *statement +
                                  ")\nif type(__v) == 'table' and __AOUI_INSPECT then "
                                  "LogInfo(__AOUI_INSPECT(__v, {depth = " +
                                  QByteArray::number(kInspectDepth) +
                                  "})) else LogInfo(tostring(__v)) end";
    auto ran = vm_->runWithExtras(std::span<const char>(expression), "<console>",
                                  [](lua_State* L, int env) {
                                      lua_getfield(L, LUA_REGISTRYINDEX, kInspectKey);
                                      // `false` rather than nothing: a nil here
                                      // would send the lookup on to _G and its
                                      // read guards, as the addon reaching for a
                                      // name it never named.
                                      if (lua_isnil(L, -1)) {
                                          lua_pop(L, 1);
                                          lua_pushboolean(L, 0);
                                      }
                                      lua_setfield(L, env, "__AOUI_INSPECT");
                                  });
    if (ran)
        return std::nullopt;
    ran = vm_->run(std::span<const char>(*statement), "<console>", ChunkKind::Source);
    if (ran)
        return std::nullopt;
    return std::move(ran.error());
}

bool AddonRuntime::touchedTheRun() const noexcept {
    return consoleTouched_ || (debugger_ != nullptr && debugger_->touchedTheRun());
}

ChunkStatus AddonRuntime::consoleChunkStatus(const QString& source) const {
    const auto statement = encodeLuaSource(vm_->state(), source);
    if (!statement)
        return ChunkStatus::Error;
    const QByteArray asExpression = "return (" + *statement + ')';
    if (vm_->chunkStatus(std::span<const char>(asExpression)) == ChunkStatus::Complete)
        return ChunkStatus::Complete;
    return vm_->chunkStatus(std::span<const char>(*statement));
}

void AddonRuntime::noteLoadedChunk(const std::string& chunk, std::span<const char> bytes) {
    chunksLoaded_.push_back(chunk);
    if (debugger_ == nullptr)
        return;
    debugger_->noteChunk(chunk,
                         bytecodeIsStripped(bytes) ? LineInfo::Absent : LineInfo::Present);
}

const std::string* AddonRuntime::onlyChunkEndingWith(const std::string& shown) const {
    if (shown.empty() || std::ranges::contains(chunksLoaded_, shown))
        return nullptr; // nothing shown, or already the full name
    const std::string* only = nullptr;
    for (const std::string& loaded : chunksLoaded_) {
        if (!loaded.ends_with(shown))
            continue;
        if (only != nullptr)
            return nullptr; // two chunks end this way: naming one would be a guess
        only = &loaded;
    }
    return only;
}

void AddonRuntime::unabbreviate(ScriptError& error) const {
    if (const std::string* const full = onlyChunkEndingWith(error.chunk); full != nullptr)
        error.chunk = *full;
    // The same cut name can sit INSIDE the message: an error raised in a chunk
    // that is not the one being loaded keeps its whole "%s:%d: text" head
    // (ErrorLocation::OwnChunk), and the %s there is LuaJIT's LUA_IDSIZE
    // fragment of this machine's absolute path. Same rule as the chunk field:
    // spelled in full only when exactly one loaded chunk ends with it.
    const qsizetype firstBreak = error.message.indexOf(u'\n');
    const QString head = firstBreak < 0 ? error.message : error.message.left(firstBreak);
    const std::optional<RaisedAt> at = parseLocation(head);
    if (!at || at->messageFrom + 1 > head.size())
        return;
    if (const std::string* const full = onlyChunkEndingWith(at->file.toStdString());
        full != nullptr)
        error.message = QString::fromStdString(*full) + QLatin1Char(':') +
                        QString::number(at->line) + error.message.mid(at->messageFrom);
}

std::expected<std::unique_ptr<AddonRuntime>, QString>
AddonRuntime::create(LogSink sink, std::shared_ptr<GlobalConstants> constants) {
    auto vm = LuaVm::create();
    if (!vm)
        return std::unexpected(vm.error());

    std::unique_ptr<AddonRuntime> runtime{new AddonRuntime};
    runtime->vm_ = std::move(*vm);
    runtime->vm_->installGlobalConstants(constants ? std::move(constants)
                                                   : std::make_shared<GlobalConstants>());
    // Every line is kept here, and forwarded to the caller's sink if it wants
    // them live (the editor's Output dock does).
    AddonRuntime* const self = runtime.get();
    installCommonHost(
        *self->vm_,
        [self, sink = std::move(sink)](const LogLine& line) {
            self->transcript_.push_back(line);
            if (sink)
                sink(line);
        });
    // Installed after the host, so the real event/timer functions replace the
    // stubs that stood in for them.
    self->bus_ = std::make_unique<EventBus>(*self->vm_, [self](const LogLine& line) {
        self->transcript_.push_back(line);
    });
    self->bus_->install();
    // The widget binding and the reaction dispatcher are installed before any
    // script runs, because the client's own common scripts alias
    // common.RegisterReactionHandler into a local at load time -- a stub caught
    // there would outlive its replacement.
    self->binding_ = std::make_unique<WidgetBinding>(
        *self->vm_, WidgetBinding::Stores{.registry = self->widgets_,
                                          .layout = self->layout_,
                                          .textValues = self->values_,
                                          .effects = self->effects_,
                                          .transforms = self->transforms_,
                                          .colours = self->colours_,
                                          .textures = self->textures_,
                                          .formats = self->formats_});
    self->layout_.setIntrinsicHeight([self](const model::Widget& widget, float width) {
        return self->intrinsicHeight(widget, width);
    });
    self->binding_->setStockStateNotifier(
        [self](const QString& name, WidgetBinding::AddonState state) {
            self->bus_->fire("EVENT_ADDON_LOAD_STATE_CHANGED",
                             EventPayload{}
                                 .set("name", Ascii{.text = name})
                                 .set("state", state == WidgetBinding::AddonState::Loaded ? 3 : 1)
                                 .set("isUserAddon", false));
        });
    self->reactions_ = std::make_unique<ReactionBus>(*self->vm_, *self->binding_,
                                                     [self](const LogLine& line) {
                                                         self->transcript_.push_back(line);
                                                     });
    self->reactions_->install();
    // Drag-and-drop goes up with the binding, and before the API wall: it
    // declares the DND_STATE_* constants, and the wall would otherwise stand in
    // for them with numbers the state machine could not agree with.
    self->dnd_ = std::make_unique<DndHost>(*self->vm_, *self->bus_, self->widgets_,
                                           self->layout_);
    self->dnd_->install();
    self->dnd_->setPickConfirmedNotifier([self] {
        self->pendingClick_.reset();
        if (self->clientHud_)
            self->clientHud_->cancelDrag();
    });

    // The effect events, when the script asked for them. The runner has no VM
    // of its own on purpose -- it is pure scheduling -- so the runtime is what
    // turns "this effect ended" into the event the client sends, with the
    // widget and the ET_* type the docs name: EVENT_EFFECT_FINISHED for a
    // single effect (ModernUI hides its buff tooltip from it and from nothing
    // else), EVENT_EFFECT_SEQUENCE_FINISHED / _STEP for a sequence, with its
    // label and the step's number.
    self->effects_.setNotifier([self](const EffectRunner::Notice& notice) {
        lua_State* const L = self->vm_->state();
        lua_newtable(L);
        self->binding_->push(L, *notice.widget);
        lua_setfield(L, -2, "wtOwner");
        lua_getglobal(L, effectTypeName(notice.kind)); // the wall minted these numbers
        lua_setfield(L, -2, "effectType");
        if (notice.what == EffectRunner::Announcement::SequenceStep) {
            lua_pushinteger(L, notice.step);
            lua_setfield(L, -2, "step");
        }
        // "label: string or nil -- метка переданная в PlayEffectSequence (при
        // наличии)": the sequence events carry it, the single one has none.
        if (notice.label.has_value() && notice.what != EffectRunner::Announcement::Finished) {
            pushLuaText(L, *notice.label);
            lua_setfield(L, -2, "label");
        }
        self->bus_->deliver(effectEventName(notice.what));
    });
    return runtime;
}

// ---- loadAddon, step by step -------------------------------------------------
//
// Each is one phase of loadAddon and is called from there once; the ORDER is
// loadAddon's, and the reasons for it are told above each call.

void AddonRuntime::armInstruments(const Options& options) {
    if (options.profile != ProfileMode::Off) {
        profiler_ = std::make_unique<Profiler>(options.profile, options.profileTicks, vm_->state(),
                                               options.profileDetail);
        vm_->setProfiler(profiler_.get());
    }
    // The debugger goes up before a single script runs, for the same reason a
    // breakpoint list arrives with the options: an addon's top-level code is
    // the first thing anybody wants to stop in.
    if (options.debugFront != nullptr) {
        debugger_ = std::make_unique<Debugger>(vm_->state(), *options.debugFront);
        debugger_->setClock([this] { return bus_->nowMs(); });
        // An expression the debugger runs is an input the run did not ask for,
        // so the journal says it happened. Under its own verb: it read a
        // stopped frame, which is nothing the console's line can repeat.
        debugger_->setEvaluationRecorder([this](const std::string& expression) {
            note(InputEntry{.atMs = bus_->nowMs(),
                            .verb = InputEntry::Verb::Probe,
                            .text = QString::fromStdString(expression)});
        });
        for (const Breakpoint& breakpoint : options.breakpoints)
            // The index it answers with is a handle for whoever wants to talk
            // about one breakpoint later; arming a list wants none of them.
            static_cast<void>(debugger_->add(breakpoint));
        vm_->setDebugger(debugger_.get());
    }
}

void AddonRuntime::cloneIntoSandbox(model::UIAddon& addon, LoadReport& report) {
    GraphSnapshot::InstanceTree instances;
    if (auto* prepared = PreparedSandbox::current();
        prepared && prepared->source == &addon && !prepared->installed) {
        sandbox_ = std::move(prepared->graph);
        prepared->installed = &sandbox_;
        instances = prepared->primary;
    } else {
        instances = PreparedSandbox::buildAddon(sandbox_, addon);
    }
    sandboxAddon_ = dynamic_cast<model::UIAddon*>(sandbox_.root());
    sandboxForm_ = instances.root;
    report.widgetsUnshared = instances.unshared;
}

void AddonRuntime::declareIdentity(const model::UIAddon& addon) {
    setAddonName(*vm_, QString::fromStdString(addon.Name));
    addonSysName_ = userAddonSysName(addon);
    setAddonSysName(*vm_, addonSysName_);
    setUserAddonFacts(*vm_, userAddonFactsOf(addon));
}

namespace {

// Only descend through locally visible children. Hidden branches stay hidden
// when their ancestor toggles. Collect before calling Lua, which can reparent
// or destroy widgets in the middle of a notification.
[[nodiscard]] std::vector<model::Widget*> visibilityObservers(const WidgetBinding& binding,
                                                              model::Widget& root) {
    std::vector<model::Widget*> observers;
    const auto& registry = binding.registry();
    const auto* record = registry.find(root);
    if (record == nullptr || !record->alive || !registry.worldWidgetVisible(root) ||
        (record->parent != nullptr && !binding.layout().isShown(*record->parent)))
        return observers;
    std::vector<model::Widget*> pending{&root};
    while (!pending.empty()) {
        auto* current = pending.back();
        pending.pop_back();
        if (binding.hasShowObservers(*current))
            observers.push_back(current);
        for (auto* child : WidgetRegistry::childrenOf(*current)) {
            const auto* entry = registry.find(*child);
            if (entry != nullptr && entry->alive && entry->parent == current &&
                binding.layout().shownHere(*child))
                pending.push_back(child);
        }
    }
    return observers;
}

} // namespace

void AddonRuntime::joinBinding() {
    // What widget:GetAddonName answers: the system name, which is what the
    // client's own WidgetCore holds it equal to (emu/addon_identity.h).
    binding_->setAddonName(addonSysName_);
    binding_->setSnapshot(&sandbox_); // where CreateChildByDesc adopts what it builds
    // The binding knows which widgets an addon asked to hear about; the bus
    // knows how to tell it. Neither should know the other, so the runtime --
    // which owns both -- joins them here.
    binding_->setShowNotifier([this](model::Widget& widget) {
        const bool shown = widget.Visible.value_or(true);
        if (!shown) {
            if (clientHud_)
                clientHud_->cancelDragFrom(widget);
            dnd_->widgetHidden(widget);
        }
        for (auto* changed : visibilityObservers(*binding_, widget)) {
            if (!widgets_.alive(*changed) || layout_.isShown(*changed) != shown)
                continue;
            binding_->notifyPeers(*changed, shown);
            if (!binding_->notifiesShow(*changed))
                continue;
            EventPayload payload;
            payload.set("wtOwner", WidgetRef{.widget = changed});
            const auto stockOwner = binding_->clientOwner(*changed);
            payload.set("widget", WidgetRef{.widget = changed});
            payload.set("addonName", Ascii{.text = stockOwner.isEmpty() ? addonSysName_ : stockOwner});
            payload.set("isShown", shown);
            bus_->fire("EVENT_WIDGET_SHOW_CHANGED", payload);
        }
    });
    // The same join for the keyboard: the binding knows who holds it, the
    // runtime owns the reactions an edit field declares for gaining and losing it.
    binding_->setFocusNotifier(
        [this](model::Widget* lost, model::Widget* got) { focusMoved(lost, got); });
}

void AddonRuntime::setUpStage(model::UIAddon& addon, const Options& options) {
    vm_->setSpellInputPolicy(options.spellInputPolicy);
    // The text groups belong to the addon, not to the VM, so they are pointed
    // at the sandbox copy on every load.
    installTextGroups(*vm_, sandboxAddon_ != nullptr ? sandboxAddon_ : &addon);
    hovered_.clear();
    // Set before the addon's first script runs: a script's top-level code
    // reaches into the client's interface (Universe does it on its first line),
    // and the policy has to be the same for that ask as for every later one.
    binding_->setStockPolicy(options.stockPolicy);
    // The game's own icons, for the same reason: a top-level script may ask
    // for a spell's icon before any event arrives.
    gameTexture_ = options.gameTexture;
    setGameTextureResolver(vm_->state(), &gameTexture_);
    setTextureTally(vm_->state(), &textureTally_);
    layout_.setClipPolicy(options.clipPolicy);
    layout_.setScreen(options.screenWidth, options.screenHeight);
    layout_.setRoot(sandboxForm_);
    // What a replay has to be given to be the same run.
    journal_.setHeader(
        InputJournal::Header{.screenWidth = options.screenWidth,
                             .screenHeight = options.screenHeight,
                             .commonScriptsDir = io::toQString(options.commonScriptsDir),
                             .fixtureJson = options.fixtureJson,
                             .luaMode = options.luaMode,
                             .spellInputPolicy = options.spellInputPolicy});
}

AddonRuntime::AddonRuntime() = default;
AddonRuntime::~AddonRuntime() = default;

render::TextContext& AddonRuntime::runtimeTextContext() {
    if (!textContext_) {
        textContext_ =
            std::make_unique<render::TextContext>(render::contextFromAddon(sandboxAddon_));
        textContext_->runtimeValue = textHook();
        textContext_->runtimeLines = linesHook();
        // The sandbox owns immutable descriptor files for the run. Fetch a
        // template once, but resolve its live tags, style and scale each frame.
        using Templates = std::unordered_map<const model::Widget*, QString>;
        textContext_->runtimeFormat =
            [this,
             files = Templates{}](const model::Widget& widget) mutable -> std::optional<QString> {
            if (const auto live = formats_.value(widget))
                return live;
            const auto* view = dynamic_cast<const model::WidgetTextView*>(&widget);
            if (!view)
                return std::nullopt;
            const auto [it, fresh] = files.try_emplace(view);
            if (fresh) {
                const auto& file = render::textViewFormat(*view);
                if (!file.empty())
                    it->second = render::readTextFile(file.fullPath());
            }
            return it->second;
        };
    }
    textContext_->styles = styles_.effective();
    return *textContext_;
}

std::optional<float> AddonRuntime::intrinsicHeight(const model::Widget& widget, float width) {
    const auto* container = dynamic_cast<const model::WidgetTextContainer*>(&widget);
    if (const auto* content = dynamic_cast<const TextContainerContent*>(&widget))
        container = &content->container.get();
    if (!container || render::growthOf(render::effectiveArrangement(*container)).axis !=
                          render::GrowthAxis::Vertical)
        return std::nullopt;
    const auto count = values_.lineCount(*container);
    if (count == 0)
        return 0.0F;
    const auto withGaps = [count, container](double rows) -> std::optional<float> {
        const double total = rows + static_cast<double>(count - 1) *
                                        double{render::effectiveElementsInterval(*container)};
        if (!std::isfinite(total))
            return std::nullopt;
        return base::saturateToFloat(std::max(0.0, total));
    };
    if (const auto fixed = render::fixedExtent(*container))
        return withGaps(static_cast<double>(count) * std::max(0.0, double{*fixed}));
    if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance()) || !(width > 0.0F))
        return std::nullopt;
    const auto text = render::resolveContainerText(*container, runtimeTextContext());
    const auto scale = layout_.geometry().pixelsPerUnit();
    // GlyphBlock computes every row before applying its vertical clip.
    const auto metrics = render::measureText(text, {double{width}, 1.0}, scale);
    return base::saturateToFloat(metrics.fullHeight / double{scale});
}

void AddonRuntime::captureText() {
    if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        binding_->publishTextBounds({});
        return;
    }
    WidgetBinding::TextBounds bounds;
    const auto& context = runtimeTextContext();
    const auto scale = layout_.geometry().pixelsPerUnit();
    render::LayoutOptions options;
    options.run = canvasHooks();
    for (auto item : layout_.layout().draws.texts()) {
        const auto& widget = *item.widget;
        if (!dynamic_cast<const model::WidgetTextView*>(&widget) || !layout_.isShown(widget))
            continue;
        item.scale = transforms_.textScale(widget);
        const auto quad = render::textQuad(item);
        if (!quad)
            continue;
        const auto text = render::resolveTextFor(widget, context, item.rect, options);
        const auto rect =
            render::measureText(text, {double{item.rect.w}, double{item.rect.h}}, scale).visible;
        if (rect.isEmpty())
            continue;
        QRectF visible(double{quad->x * scale} + rect.x() * double{item.scale},
                       double{quad->y * scale} + rect.y() * double{item.scale},
                       rect.width() * double{item.scale}, rect.height() * double{item.scale});
        if (item.clip)
            visible &= QRectF(double{item.clip->x * scale}, double{item.clip->y * scale},
                              double{item.clip->w * scale}, double{item.clip->h * scale});
        visible &= QRectF(0, 0, double{layout_.geometry().realWidth},
                          double{layout_.geometry().realHeight});
        if (!visible.isEmpty())
            bounds.insert_or_assign(&widget, visible);
    }
    binding_->publishTextBounds(std::move(bounds));
}

void AddonRuntime::updateClientCasts() {
    if (clientHud_)
        clientHud_->updateCasts();
}

void AddonRuntime::updateClientHud() {
    if (clientHud_)
        clientHud_->update();
}

std::optional<render::RunHooks::DragPreview> AddonRuntime::dragPreview() const {
    if (!clientHud_ || !cursorOnCanvas_)
        return std::nullopt;
    return clientHud_->dragPreview(cursorX_, cursorY_);
}

TooltipRequest AddonRuntime::tooltip() {
    const auto& requested = reactions_->tooltip();
    if (requested.active || !clientHud_ || !cursorOnCanvas_)
        return requested;
    return clientHud_->tooltipAt(layout_.pickAt(cursorX_, cursorY_));
}

bool AddonRuntime::setUpClientHud(const Options& options, LoadReport& report) {
    using enum io::StockUiSource;
    if (options.stockUi == Map || (options.stockUi == Auto && options.gameRoot.empty() &&
                                   options.expectedStockUi.isEmpty()))
        return true;
    const auto refuse = [this, &report, &options](QString why) {
        if (options.stockUi == Client || !options.expectedStockUi.isEmpty()) {
            report.setupError = why;
            report.errors.push_back(ScriptError{.chunk = "stock UI", .line = 0,
                                                 .message = std::move(why), .traceback = {}});
            return false;
        }
        logLine(vm_->state(), LogLine{.level = LogLine::Level::Warning,
                                      .text = QStringLiteral("Using the stock map: %1").arg(why)});
        return true;
    };
    auto imported = io::ClientInterface::open(options.gameRoot);
    if (!imported)
        return refuse(imported.error());
    if (!options.expectedStockUi.isEmpty() &&
        (*imported)->journalFingerprint() != options.expectedStockUi &&
        (*imported)->fingerprint() != options.expectedStockUi)
        return refuse(QStringLiteral("The journal was recorded with different client UI resources"));
    clientInterface_ = std::move(*imported);
    gameTexture_ = [this, fallback = options.gameTexture](std::string_view href) {
        if (const auto* icon = clientInterface_->iconTexture(href))
            return icon;
        return fallback ? fallback(href) : nullptr;
    };
    for (int slot = 0; slot < 8; ++slot) {
        if (const auto bind = clientInterface_->classBinding(slot))
            world()->services().addDefaultBind(
                QStringLiteral("mission_class_actions"),
                QCoreApplication::translate("ClientHud", "Class actions"),
                {.sysName = QStringLiteral("class_action_0%1").arg(slot + 1),
                 .name = bind->name,
                 .keys = bind->keys});
    }
    clientHud_ = std::make_unique<ClientHud>(*this, *clientInterface_, gameTexture_);
    bus_->setClientObserver(
        [this](const std::string& name, const EventPayload& payload, std::int64_t now) {
            clientHud_->combatEvent(name, payload, now);
        });
    binding_->setClientInterface(clientInterface_.get(), [this](std::string_view addon, model::Widget& form) {
        clientHud_->attach(addon, form);
        const QString name = QString::fromUtf8(addon);
        logLine(vm_->state(), LogLine{.level = LogLine::Level::Info,
            .kind = LogLine::Kind::StockInterface, .subject = name,
            .text = QStringLiteral("'%1' loaded from the installed client").arg(name)});
    });
    layout_.setRoot(screenRoot());
    const auto gameplay = io::ClientInterface::gameplayForms();
    std::vector<std::string_view> forms(gameplay.begin(), gameplay.end());
    const auto active = io::ClientInterface::classAddon(world()->avatar().className);
    for (const auto name : io::ClientInterface::classAddons()) {
        if (name == active)
            forms.push_back(name);
        else
            binding_->setStockAddonState(QString::fromUtf8(name),
                                         WidgetBinding::AddonState::Unloaded);
    }
    for (const auto name : forms) {
        QString missing;
        const auto* form = binding_->makeStockForm(name, &missing);
        if (form != nullptr && !binding_->clientOwner(*form).isEmpty())
            continue;
        const auto displayName = QString::fromUtf8(name);
        if (options.stockUi == Client)
            return refuse(QStringLiteral("Client UI form is missing or incomplete: %1%2")
                              .arg(displayName, missing));
        logLine(
            vm_->state(),
            LogLine{.level = LogLine::Level::Warning,
                    .text =
                        QStringLiteral("Using the stock map for %1%2").arg(displayName, missing)});
    }
    clientHud_->update();
    auto header = journal_.header();
    header.stockUiFingerprint = clientInterface_->journalFingerprint();
    journal_.setHeader(std::move(header));
    return true;
}

void AddonRuntime::installWorld(const Options& options) {
    // One world, owned here or lent by the set that holds several addons over
    // it. A borrowed world is NOT advanced, recorded or fought over from here:
    // the owner does all three once, and every addon sees the same tick, the
    // same journal and the same fight. Doing any of them per addon would play
    // the clock N times.
    if (options.sharedWorld != nullptr) {
        sharedWorld_ = options.sharedWorld;
        sharedWorld_->alsoTellsEventsTo(*bus_);
        sharedWorld_->install(*vm_);
    } else {
        world_ = std::make_unique<WorldHost>(*bus_, options.world);
        combat_ = std::make_unique<CombatDirector>(*world_);
        // The dock's knobs are inputs too, and they go through the same gate.
        world_->setRecorder([this](const InputEntry& entry) { note(entry); });
        world_->install(*vm_);
    }
}

void AddonRuntime::indexApiForInstruments() {
    const bool profileNeedsNames = profiler_ != nullptr &&
                                   profiler_->detail() == CallDetail::Functions;
    if (profileNeedsNames || debugger_ != nullptr) {
        apiIndex_ = std::make_unique<ApiIndex>();
        apiIndex_->build(vm_->state());
        if (profileNeedsNames)
            profiler_->indexApi(*apiIndex_);
        if (debugger_ != nullptr)
            debugger_->useApiIndex(*apiIndex_);
    }
}

void AddonRuntime::declareMainForm() {
    WidgetBinding& binding = *binding_;
    if (sandboxForm_ != nullptr) {
        widgets_.index(*sandboxForm_);
        // The addon's form arrives as the global `mainForm`; the client's own
        // WidgetCore then replaces it with the TWidget tree it builds from it.
        model::Widget& form = *sandboxForm_;
        vm_->declareGlobal(kMainFormGlobal,
                           [&binding, &form](lua_State* L) { binding.push(L, form); });
    }
    if (auto* stateForm = binding.makeStateForm(sandboxForm_))
        vm_->declareGlobal("stateMainForm",
                           [&binding, stateForm](lua_State* L) { binding.push(L, *stateForm); });
}

void AddonRuntime::detectEncoding(const std::vector<ScriptFile>& scripts, LoadReport& report) {
    QStringList utf8;
    QStringList cp1251;
    for (const ScriptFile& script : scripts) {
        if (script.common || script.path.empty() || script.kind != ChunkKind::Source)
            continue;
        const auto bytes = readScriptBytes(script.path);
        if (!bytes)
            continue;
        const QByteArrayView raw(bytes->data(), static_cast<qsizetype>(bytes->size()));
        // ASCII alone is compatible with both encodings and cannot prove a mix.
        if (std::ranges::all_of(raw, [](unsigned char ch) { return ch <= 0x7f; }))
            continue;
        const auto encoding = io::decodeLuaBytes(raw).encoding;
        auto& names = encoding == io::LuaEncoding::Utf8 ? utf8 : cp1251;
        names.push_back(encodingName(encoding) + QStringLiteral(": ") +
                        QString::fromStdString(script.href));
    }
    if (!utf8.isEmpty() && !cp1251.isEmpty())
        report.mixedEncodingFiles = utf8 + cp1251;

    auto header = journal_.header();
    LuaMode& mode = header.luaMode;
    if (!mode.effective)
        mode.effective = mode.requested.value_or(cp1251.isEmpty() ? io::LuaEncoding::Utf8
                                                                  : io::LuaEncoding::Cp1251);
    setScriptEncoding(vm_->state(), *mode.effective);
    journal_.setHeader(std::move(header));
}

namespace {

// Only chunks loaded as game scripts are tracked. CoreScripts, the console,
// frame tests and editor plugins can keep using Lua's protected calls.
constexpr auto kGameScripts = "aoui.gameScripts";
constexpr auto kLoadingScript = "aoui.loadingScript";

void recordScriptPolicy(lua_State* L, const std::string& chunk, const io::lua::Policy& policy) {
    if (!policy.game)
        return;
    lua_getfield(L, LUA_REGISTRYINDEX, kGameScripts);
    lua_newtable(L);
    const auto allow = [L](const char* name, const QSet<int>& lines) {
        lua_newtable(L);
        for (const int line : lines) {
            lua_pushboolean(L, 1);
            lua_rawseti(L, -2, line);
        }
        lua_setfield(L, -2, name);
    };
    allow("pcall", policy.pcallLines);
    allow("xpcall", policy.xpcallLines);
    lua_setfield(L, -2, chunk.c_str());
    lua_pop(L, 1);
}

int noteProtectedCall(lua_State* L) {
    lua_Debug caller{};
    const char* file = nullptr;
    if (lua_getstack(L, 2, &caller) != 0 && lua_getinfo(L, "Sl", &caller) != 0) {
        if (!caller.source || !std::string_view(caller.source).starts_with('@'))
            return 0;
        file = std::string_view(caller.source).substr(1).data();
    } else {
        // A top-level "return pcall(...)" has replaced the chunk's stack slot.
        lua_getfield(L, LUA_REGISTRYINDEX, kLoadingScript);
        file = lua_tostring(L, -1);
        if (!file)
            return 0;
        caller.currentline = 0;
    }
    const char* const name = lua_tostring(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, kGameScripts);
    lua_getfield(L, -1, file);
    if (!lua_istable(L, -1))
        return 0;
    lua_getfield(L, -1, name);
    lua_rawgeti(L, -1, caller.currentline);
    if (lua_toboolean(L, -1) != 0)
        return 0;
    // Once per call site, even when the violation is in a frame handler.
    lua_pushboolean(L, 1);
    lua_rawseti(L, -3, caller.currentline);
    logLine(L, LogLine{.level = LogLine::Level::Error,
                       .kind = LogLine::Kind::Remark,
                       .subject = QStringLiteral("Lua E.1"),
                       .text = QStringLiteral("%1:%2: %3")
                                   .arg(QString::fromUtf8(file))
                                   .arg(caller.currentline)
                                   .arg(io::lua::explanation(QString::fromLatin1(name)))});
    return 0;
}

} // namespace

void AddonRuntime::runAddonScripts(const std::vector<ScriptFile>& scripts, LoadReport& report) {
    // A Lua tail call keeps varargs, all results and coroutine yields intact.
    constexpr std::string_view observer = R"(
        local function observe(name, original)
            return function(...)
                noteCall(name)
                return original(...)
            end
        end
        pcall = observe("pcall", pcall)
        xpcall = observe("xpcall", xpcall)
    )";
    if (auto installed = vm_->runWithExtras(observer, "E.1",
                                            [](lua_State* L, int env) {
                                                lua_newtable(L);
                                                lua_setfield(L, LUA_REGISTRYINDEX, kGameScripts);
                                                lua_newtable(L);
                                                for (const char* name : {"pcall", "xpcall"}) {
                                                    lua_getglobal(L, name);
                                                    lua_setfield(L, -2, name);
                                                }
                                                lua_setfield(L, LUA_REGISTRYINDEX,
                                                             "aoui.nativeCalls");
                                                lua_pushcfunction(L, noteProtectedCall);
                                                lua_setfield(L, env, "noteCall");
                                            });
        !installed) {
        report.errors.push_back(std::move(installed.error()));
        return;
    }
    // OwnChunk leaves a nested call's location in the message. Only promote
    // native method calls in addon code. Lua's own error() also has a C
    // frame, but is a global function (see buildTraceback in lua_vm.cpp).
    const auto locateAddonError = [this, &scripts](ScriptError& error) {
        if (error.line != 0 || !error.traceback.startsWith(QStringLiteral("  [C]:? in method ")))
            return;
        const auto at = parseLocation(error.message.section(u'\n', 0, 0));
        if (!at || at->line <= 0 || !error.traceback.contains(error.message.left(at->messageFrom)))
            return;
        const auto shown = at->file.toStdString();
        const auto* const full = onlyChunkEndingWith(shown);
        const auto& file = full != nullptr ? *full : shown;
        if (!std::ranges::contains(chunksLoaded_, file))
            return;
        for (const ScriptFile& source : scripts) {
            if (!source.common && io::pathToUtf8(source.path) == file) {
                error.chunk = file;
                error.line = at->line;
                error.message = error.message.mid(at->messageFrom + 1).trimmed();
                return;
            }
        }
    };
    for (const ScriptFile& script : scripts) {
        if (script.path.empty()) {
            ++report.scriptsMissing;
            report.errors.push_back(ScriptError{
                .chunk = script.href,
                .line = 0,
                .message =
                    script.common
                        ? QStringLiteral(
                              "SampleCommon script unavailable (check --common or game root)")
                        : QStringLiteral("script not found on disk"),
                .traceback = {}});
            continue;
        }
        const auto bytes = readScriptBytes(script.path);
        if (!bytes) {
            report.errors.push_back(ScriptError{.chunk = io::pathToUtf8(script.path),
                                                .line = 0,
                                                .message = QStringLiteral("cannot read script"),
                                                .traceback = {}});
            continue;
        }
        // Raw bytes on purpose: Lua strings are byte strings and the client
        // reads scripts as bytes, so transcoding a cp1251 source would change
        // its string literals.
        const std::string chunk = io::pathToUtf8(script.path);
        auto* L = vm_->state();
        const auto source = QString::fromUtf8(bytes->data(), static_cast<qsizetype>(bytes->size()));
        const auto policy = io::lua::policyFor(script.path, source);
        // A registered reference may be passed to another function, or tail-called.
        // In both cases the VM can report a different line. If every reference
        // is registered, give this chunk the original native functions instead.
        const bool registered = (!policy.pcallLines.empty() || !policy.xpcallLines.empty()) &&
                                io::lua::violations(source, policy).empty();
        recordScriptPolicy(L, chunk, policy);
        lua_pushstring(L, chunk.c_str());
        lua_setfield(L, LUA_REGISTRYINDEX, kLoadingScript);
        noteLoadedChunk(chunk, *bytes);
        const SeamScope seam{*vm_, SiteKind::ScriptLoad, chunk};
        const auto nativeCalls = [](lua_State* state, int env) {
            for (const char* name : {"pcall", "xpcall"}) {
                lua_getfield(state, LUA_REGISTRYINDEX, "aoui.nativeCalls");
                lua_getfield(state, -1, name);
                lua_setfield(state, env, name);
                lua_pop(state, 1);
            }
        };
        auto ran = registered && script.kind == ChunkKind::Source
                       ? vm_->runWithExtras(*bytes, chunk, nativeCalls)
                       : vm_->run(*bytes, chunk, script.kind);
        lua_pushnil(L);
        lua_setfield(L, LUA_REGISTRYINDEX, kLoadingScript);
        if (!ran) {
            locateAddonError(ran.error());
            report.errors.push_back(std::move(ran.error()));
        } else if (script.common)
            ++report.commonScriptsRun;
        else
            ++report.scriptsRun;
    }
}

LoadReport AddonRuntime::loadAddon(model::UIAddon& addon, const Options& options) {
    LoadReport report;

    // One runtime runs one addon, and says so rather than half-reloading.
    // Replacing the graph would leave the widget registry, the effect runner,
    // the text values and the Lua-side widget cache holding addresses from the
    // arena about to be destroyed -- and a fresh widget landing on a freed
    // address would silently inherit the old one's identity. Every caller
    // (the dock, the CLI, the tests) builds a new runtime per run, so this is a
    // contract, not a limitation.
    if (loaded_) {
        report.errors.push_back(
            ScriptError{.chunk = addon.Name,
                        .line = 0,
                        .message = QStringLiteral("this runtime has already loaded an addon; "
                                                  "create a new one for another run"),
                        .traceback = {}});
        return report;
    }
    loaded_ = true;

    // Armed before the first chunk runs, because loading the scripts is part of
    // what a run costs -- and it is armed here rather than in create(), because
    // the mode arrives with the run's options, and the host's own setup (the
    // wall, the world, the guards) is not the addon's cost to carry.
    armInstruments(options);

    // Everything the scripts touch is a private copy; the edited document is
    // never reached from here.
    cloneIntoSandbox(addon, report);

    declareIdentity(addon);
    if (sandboxAddon_ != nullptr)
        styles_.configure(*sandboxAddon_);
    bindAddonStyles(*vm_, styles_);
    joinBinding();
    setUpStage(addon, options);

    // The world goes up in two layers, and the order matters: the wall first,
    // so every documented library exists and announces what it cannot do, then
    // the fixture-backed functions over it, so the handful the emulator really
    // answers win.
    installApiWall(*vm_);
    installWorld(options);
    // Last of the three, and it has to be: both layers above look their own
    // tables up through lua_getglobal, which honours __index, so a guard set
    // any earlier would report the emulator to itself.
    // The Esc manager goes up with the world and before the guards, like every
    // other library: it replaces two userMods entries the wall stubbed.
    esc_ = std::make_unique<EscSequenceHost>(*vm_, *bus_);
    esc_->install();
    installReadGuards(*vm_);
    // After every library is in place and before a single script runs: this is
    // the one moment at which the whole API is present and none of it has been
    // called yet, so the names a profile shows are the installed ones.
    // Built at most once, and only for a run that asked for an instrument: the
    // walk allocates, and allocation moves the userdata addresses a corpus run
    // walks pairs() over. A run with neither a profile nor a debugger must
    // allocate exactly what it always allocated.
    indexApiForInstruments();
    declareMainForm();
    if (!setUpClientHud(options, report))
        return report;

    // Read the script list off the copy when there is one, so a script that
    // edits it cannot reach the document.
    const model::UIAddon& scriptSource = sandboxAddon_ != nullptr ? *sandboxAddon_ : addon;
    const std::vector<ScriptFile> scripts = scriptsOf(scriptSource, options.commonScriptsDir);

    // The encoding of the addon's plain strings (emu/lua_string.h), decided
    // from its own sources before the first chunk -- common or its own --
    // runs, so ToWString / FromWString read and write what its literals are.
    detectEncoding(scripts, report);

    // ADDON_NAME is a name, not one of the wall's numbered constants; the
    // client's AddonBase declares it, and addons filter events on it. «ADDON_NAME
    // - string - системное имя аддона», and the CoreScripts' own AddonBase.lua
    // declares it from common.GetAddonSysName() -- so the system name here too,
    // in the addon's encoding as GetAddonSysName speaks it (which is why it is
    // declared only now), or an addon would see one ADDON_NAME without the
    // CoreScripts and another with them.
    vm_->declareGlobal("ADDON_NAME", [this](lua_State* L) { pushLuaText(L, addonSysName_); });

    // The client loads its CoreScripts for an addon that asked for them, and
    // for nobody else -- `useCommonScripts` in the descriptor, reported back by
    // common.GetAddonInfo as "аддон использует CoreScripts". Absent means no:
    // the official samples all set it to true explicitly, and none of the four
    // corpus addons carry the field at all (UniverseMeter writes false).
    //
    // Running them for everyone was the emulator's own invention, and it put
    // the corpus in an environment the game never gives it: TWidget, advEvent
    // and advReaction on top of the native layer. It also made the run STRICTER
    // than the client in a way that produced false findings -- the DEBUG asserts
    // in WidgetCore ("Recursive search is no longer supported", "Already contain
    // widget with same name") come from those very scripts, and an in-game check
    // of one of them found it does not reproduce there at all.
    report.commonScriptsUsed = addon.userAddonInfo.useCommonScripts.value_or(false);
    setCommonScriptsUsed(*vm_, report.commonScriptsUsed);
    if (report.commonScriptsUsed && !options.commonScriptsDir.empty())
        runCommonScripts(options.commonScriptsDir, report);

    runAddonScripts(scripts, report);
    // The same display-form pass handlerErrors() gives its funnel: a load error
    // raised inside a common script keeps that script's LuaJIT-cut path in its
    // message, and every consumer of the report deserves the full name.
    for (ScriptError& error : report.errors)
        unabbreviate(error);
    return report;
}

// ---- input ----------------------------------------------------------------

namespace {

[[nodiscard]] ReactionTrigger triggerFor(AddonRuntime::MouseButton button,
                                         AddonRuntime::ClickKind kind) {
    if (button == AddonRuntime::MouseButton::Middle)
        return ReactionTrigger::MiddleClick;
    if (button == AddonRuntime::MouseButton::Right)
        return ReactionTrigger::RightClick;
    return kind == AddonRuntime::ClickKind::Double ? ReactionTrigger::DoubleClick
                                                   : ReactionTrigger::Click;
}

// ReactionProbe on the 18.0 client reports zero for a single button click.
// ReactionOnUp changes when the click fires, not the payload.
[[nodiscard]] int clickCount(AddonRuntime::ClickKind kind) {
    return kind == AddonRuntime::ClickKind::Double ? 2 : 0;
}

// A cursor position in real pixels. Saturated rather than cast: the position
// can come out of a journal file, and std::lround of a float beyond long is
// unspecified.
[[nodiscard]] int toPixels(float realUnits) {
    return base::saturateToInteger<int>(std::round(static_cast<double>(realUnits)));
}

} // namespace

model::Widget* AddonRuntime::resolveTarget(float vx, float vy, ReactionTrigger trigger) {
    // Climb from the widget the cursor is over: a button's own text child takes
    // no input of its own, so the click belongs to the button behind it.
    for (const model::Widget* step = layout_.pickAt(vx, vy); step != nullptr;) {
        const WidgetRegistry::Record* const record = widgets_.find(*step);
        if (record == nullptr)
            return nullptr;
        if (!reactionFor(*step, trigger, widgets_.variantOf(*step)).empty())
            return record->widget;
        step = record->parent;
    }
    return nullptr;
}

void AddonRuntime::deliverPointing(model::Widget& widget, PointingPhase phase, float vx,
                                   float vy) {
    const std::string_view reaction = reactionFor(widget, ReactionTrigger::Pointing);
    if (reaction.empty())
        return;
    reactions_->deliver(std::string(reaction),
                        ReactionParams{.widget = &widget,
                                       .sender = widget.Name,
                                       .x = toPixels(vx * layout_.geometry().pixelsPerUnit()),
                                       .y = toPixels(vy * layout_.geometry().pixelsPerUnit()),
                                       .active = phase == PointingPhase::Entering});
}

void AddonRuntime::updateHover() {
    // Nothing under a still cursor can change while the graph does not, and the
    // registry's revision is exactly that question -- already the way the run's
    // layout decides whether to rebuild. hoverStale_ is the other half: the
    // cursor itself moved, or the dock took a hover, and neither of those shows
    // up as a graph change.
    if (!hoverStale_ && hoverRevision_ == widgets_.revision())
        return;
    hoverStale_ = false;
    hoverRevision_ = widgets_.revision();

    std::vector<model::Widget*> now;
    if (cursorOnCanvas_)
        for (const model::Widget* target : layout_.pointingTargets(cursorX_, cursorY_))
            if (const WidgetRegistry::Record* const record = widgets_.find(*target);
                record != nullptr)
                now.push_back(record->widget);
    // A hover taken from the dock's reaction list is held until it is let go:
    // it is not under the cursor, so every re-pick would otherwise drop it, and
    // in a live addon the graph changes on the very next frame.
    // `held` stays a pointer-to-mutable: `now` is a std::vector<model::Widget*>
    // and its push_back does not accept a const model::Widget*
    // (см. docs/guideline-exceptions.md#20).
    // NOLINTNEXTLINE(misc-const-correctness)
    for (model::Widget* const held : held_)
        if (widgets_.alive(*held) && !std::ranges::contains(now, held))
            now.push_back(held);

    // Leaving is reported before entering, so an addon that shares one tooltip
    // between two widgets tears the old one down before building the new one.
    const std::vector<model::Widget*> before = hovered_;
    hovered_ = now;
    for (model::Widget* const widget : before)
        if (!std::ranges::contains(now, widget) && widgets_.alive(*widget))
            deliverPointing(*widget, PointingPhase::Leaving, cursorX_, cursorY_);
    for (model::Widget* const widget : now)
        if (!std::ranges::contains(before, widget) && widgets_.alive(*widget))
            deliverPointing(*widget, PointingPhase::Entering, cursorX_, cursorY_);
}

void AddonRuntime::moveCursor(float vx, float vy, CursorOutside outside, int modifiers) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Cursor,
                    .a = static_cast<double>(vx),
                    .b = static_cast<double>(vy),
                    .c = outside == CursorOutside::Yes ? 1 : 0,
                    .e = modifiers});
    cursorX_ = vx;
    cursorY_ = vy;
    cursorOnCanvas_ = outside == CursorOutside::No;
    // The drag hears about the move first: EVENT_DND_DRAG_TO is the engine
    // reporting where the cursor went, and a pointing reaction is the addon's
    // own window reacting to where it already is.
    dnd_->moved(vx, vy, modifiers, outside);
    if (clientHud_)
        clientHud_->movePointer(vx, vy);
    // A real cursor beats a hover held from the dock: moving the mouse is how
    // the person says they are done looking at it.
    held_.clear();
    hoverStale_ = true;
    updateHover();
}

void AddonRuntime::clearCursor(CursorExit exit) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::CursorOff,
                    .c = exit == CursorExit::HoverOnly ? 1 : 0});
    // Qt delivers real motion during a grab. Older journals carry the
    // synthesized final motion at the last known position.
    if (exit == CursorExit::LegacyMotion)
        dnd_->moved(cursorX_, cursorY_, 0, CursorOutside::Yes);
    cursorOnCanvas_ = false;
    held_.clear();
    hoverStale_ = true;
    const std::vector<model::Widget*> before = hovered_;
    hovered_.clear();
    // Reported where the cursor last was, not at the origin: the widget being
    // left is entitled to the same coordinates every other half of the pair
    // carries, and 0,0 is a place the cursor was never at.
    for (model::Widget* const widget : before)
        if (widgets_.alive(*widget))
            deliverPointing(*widget, PointingPhase::Leaving, cursorX_, cursorY_);
}

void AddonRuntime::cancelPointerGesture() {
    if (!pendingClick_ && !dnd_->dragging() && !(clientHud_ && clientHud_->hasPointerGesture()))
        return;
    pendingClick_.reset();
    note(InputEntry{.atMs = bus_->nowMs(), .verb = InputEntry::Verb::PointerCancel});
    if (clientHud_)
        clientHud_->cancelDrag();
    dnd_->cancelDrag();
}

bool AddonRuntime::click(float vx, float vy, MouseButton button, ClickKind kind,
                         int modifiers) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Click,
                    .a = static_cast<double>(vx),
                    .b = static_cast<double>(vy),
                    .c = std::to_underlying(button),
                    .d = kind == ClickKind::Double ? 1 : 0,
                    .e = modifiers});
    // Press and release with nothing in between. No cursor moved, so a drag-only
    // widget never sees an attempt; one registered for clicks as well gets its
    // attempt and, unconfirmed or dropped in place, its ending inside this one
    // call -- which is what clicking a draggable window in the game does.
    const bool declared = doPress(vx, vy, button, kind, modifiers);
    doRelease(vx, vy, button, modifiers, CursorOutside::No);
    return declared;
}

bool AddonRuntime::press(float vx, float vy, MouseButton button, ClickKind kind,
                         int modifiers) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Press,
                    .a = static_cast<double>(vx),
                    .b = static_cast<double>(vy),
                    .c = std::to_underlying(button),
                    .d = kind == ClickKind::Double ? 1 : 0,
                    .e = modifiers});
    return doPress(vx, vy, button, kind, modifiers);
}

void AddonRuntime::release(float vx, float vy, MouseButton button, int modifiers,
                           CursorOutside outside) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Release,
                    .a = static_cast<double>(vx),
                    .b = static_cast<double>(vy),
                    .c = std::to_underlying(button),
                    .d = outside == CursorOutside::Yes ? 1 : 0,
                    .e = modifiers});
    doRelease(vx, vy, button, modifiers, outside);
}

bool AddonRuntime::doPress(float vx, float vy, MouseButton button, ClickKind kind,
                           int modifiers) {
    cursorX_ = vx;
    cursorY_ = vy;
    cursorOnCanvas_ = true; // clicking somewhere is knowing the cursor is there
    hoverStale_ = true;
    if (button == MouseButton::Left) {
        pendingClick_.reset();
        // A fresh press supersedes a gesture whose release was lost.
        if (clientHud_)
            clientHud_->cancelDrag();
        dnd_->cancelDrag();
    }
    if (clientHud_) {
        const auto* picked = layout_.pickAt(vx, vy);
        if (clientHud_->dismissPopupOutside(picked)) {
            updateHover();
            return true;
        }
        if (!clientHud_->acceptsPointer(picked))
            return true;
    }
    // A press on an edit field puts the keyboard there, before anything the
    // click itself does. A press anywhere else leaves the focus where it was:
    // nothing documents the client taking it away, so the run does not either.
    if (button == MouseButton::Left)
        focusFieldUnder(vx, vy);
    const bool declared = deliverClick(vx, vy, button, kind, modifiers);
    // Only the left button drags: no documented DnD event carries which button
    // started the gesture, and the right one belongs to context menus.
    if (button == MouseButton::Left)
        dnd_->pressed(vx, vy, modifiers);
    // A click closes menus and opens windows, so what the cursor is over is
    // rarely what it was over a moment ago.
    updateHover();
    return declared;
}

void AddonRuntime::doRelease(float vx, float vy, MouseButton button, int modifiers,
                             CursorOutside outside) {
    cursorX_ = vx;
    cursorY_ = vy;
    cursorOnCanvas_ = outside == CursorOutside::No;
    hoverStale_ = true;
    if (button == MouseButton::Left) {
        const auto pending = std::exchange(pendingClick_, std::nullopt);
        dnd_->released(vx, vy, modifiers, outside);
        if (clientHud_)
            clientHud_->drop(cursorOnCanvas_ ? layout_.pickAt(vx, vy) : nullptr, vx, vy, modifiers);
        if (pending && cursorOnCanvas_ && widgets_.alive(*pending->widget) &&
            resolveTarget(vx, vy, pending->trigger) == pending->widget &&
            widgets_.variantOf(*pending->widget) == pending->variant) {
            const auto& [widget, trigger, kind, variant] = *pending;
            reactions_->deliver(
                std::string(reactionFor(*widget, trigger, variant)),
                ReactionParams{.origin = SeamOrigin::MouseButton,
                               .widget = widget,
                               .sender = widget->Name,
                               .kbFlags = modifiers,
                               .x = toPixels(vx * layout_.geometry().pixelsPerUnit()),
                               .y = toPixels(vy * layout_.geometry().pixelsPerUnit()),
                               .count = clickCount(kind),
                               .active = true});
        }
    }
    updateHover();
}

void AddonRuntime::focusFieldUnder(float vx, float vy) {
    if (binding_ == nullptr)
        return;
    // Climb from what the cursor is over: the field's own text or caret child
    // takes no input, the field behind it does.
    for (const model::Widget* step = layout_.pickAt(vx, vy); step != nullptr;) {
        const WidgetRegistry::Record* const record = widgets_.find(*step);
        if (record == nullptr)
            return;
        if (dynamic_cast<const model::WidgetEditBase*>(step) != nullptr) {
            binding_->setFocused(record->widget);
            return;
        }
        step = record->parent;
    }
}

bool AddonRuntime::deliverClick(float vx, float vy, MouseButton button, ClickKind kind,
                                int modifiers) {
    ReactionTrigger trigger = triggerFor(button, kind);
    model::Widget* target = resolveTarget(vx, vy, trigger);
    // A widget that declares no double-click reaction still gets the click:
    // the second press is an ordinary one as far as it is concerned.
    if (target == nullptr && trigger == ReactionTrigger::DoubleClick) {
        trigger = ReactionTrigger::Click;
        target = resolveTarget(vx, vy, trigger);
    }
    if (button != MouseButton::Middle && clientHud_ &&
        (target == nullptr || !binding_->clientOwner(*target).isEmpty()) &&
        clientHud_->click(layout_.pickAt(vx, vy), button == MouseButton::Right, vx, vy, modifiers))
        return true;
    // A track click selects the nearest step. Only user input fires
    // reactionChanged, never a Lua SetPos or a repeat at the same step.
    if (button == MouseButton::Left) {
        const auto* slider =
            dynamic_cast<const model::WidgetDiscreteSlider*>(layout_.pickAt(vx, vy));
        if (slider && slider->Enabled.value_or(true) && slider->stepsCount.value_or(0) > 0) {
            const auto rect = layout_.rectOf(*slider);
            const auto* record = widgets_.find(*slider);
            if (!rect || rect->w <= 0 || rect->h <= 0 || !record)
                return false;
            using enum model::WidgetsArrangement;
            const auto direction = slider->moveArrangement.value_or(WIDGETS_ARRANGEMENT_L2R);
            const bool vertical =
                direction == WIDGETS_ARRANGEMENT_T2B || direction == WIDGETS_ARRANGEMENT_B2T;
            float fraction = vertical ? (vy - rect->y) / rect->h : (vx - rect->x) / rect->w;
            if (direction == WIDGETS_ARRANGEMENT_B2T || direction == WIDGETS_ARRANGEMENT_R2L)
                fraction = 1.0F - fraction;
            const float pos = std::round(std::clamp(fraction, 0.0F, 1.0F) *
                                         static_cast<float>(*slider->stepsCount));
            if (pos != widgets_.sliderPos(*slider)) {
                widgets_.setSliderPos(*slider, pos);
                if (!slider->reactionChanged.empty())
                    reactions_->deliver(
                        std::string(slider->reactionChanged),
                        ReactionParams{.origin = SeamOrigin::MouseButton,
                                       .widget = record->widget,
                                       .sender = slider->Name,
                                       .kbFlags = modifiers,
                                       .x = toPixels(vx * layout_.geometry().pixelsPerUnit()),
                                       .y = toPixels(vy * layout_.geometry().pixelsPerUnit()),
                                       .active = true});
            }
            return true;
        }
    }
    if (target == nullptr)
        return false;
    const int selected = widgets_.variantOf(*target);
    if (const auto* variant = detail::variantOf(*target, selected);
        button == MouseButton::Left && variant && variant->ReactionOnUp.value_or(false)) {
        pendingClick_ =
            PendingClick{.widget = target, .trigger = trigger, .kind = kind, .variant = selected};
        return true;
    }
    reactions_->deliver(std::string(reactionFor(*target, trigger, widgets_.variantOf(*target))),
                        ReactionParams{.origin = SeamOrigin::MouseButton,
                                       .widget = target,
                                       .sender = target->Name,
                                       .kbFlags = modifiers,
                                       .x = toPixels(vx * layout_.geometry().pixelsPerUnit()),
                                       .y = toPixels(vy * layout_.geometry().pixelsPerUnit()),
                                       .count = clickCount(kind),
                                       .active = true});
    return true;
}

bool AddonRuntime::wheel(float vx, float vy, WheelDirection direction) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Wheel,
                    .a = static_cast<double>(vx),
                    .b = static_cast<double>(vy),
                    .c = direction == WheelDirection::Down ? 1 : 0});
    if (clientHud_ && !clientHud_->acceptsPointer(layout_.pickAt(vx, vy)))
        return true;
    cursorX_ = vx;
    cursorY_ = vy;
    cursorOnCanvas_ = true;
    const ReactionTrigger trigger =
        direction == WheelDirection::Up ? ReactionTrigger::WheelUp : ReactionTrigger::WheelDown;
    model::Widget* const target = resolveTarget(vx, vy, trigger);
    if (target == nullptr) {
        const bool scrolled =
            (clientHud_ && clientHud_->wheel(layout_.pickAt(vx, vy),
                                             direction == WheelDirection::Down ? 1 : -1)) ||
            scrollUnderCursor(vx, vy, direction);
        // Scrolling moves the content, not the cursor: a different row is under
        // it afterwards, and the addon has to hear about both halves of that.
        updateHover();
        return scrolled;
    }
    reactions_->deliver(std::string(reactionFor(*target, trigger)),
                        ReactionParams{.widget = target,
                                       .sender = target->Name,
                                       .x = toPixels(vx * layout_.geometry().pixelsPerUnit()),
                                       .y = toPixels(vy * layout_.geometry().pixelsPerUnit()),
                                       .active = true});
    updateHover();
    return true;
}

// A wheel notch nobody declared a reaction for is not lost: the engine scrolls
// whatever list is under the cursor, and an addon whose rows are longer than
// its window relies on that rather than on writing a handler.
//
// The step is ours. The docs say nothing about how far one notch scrolls, so it
// is a named constant with its reasoning attached, in the same spirit as the
// container flow arithmetic: three rows of a typical list, which is what a
// mouse wheel moves in most interfaces.
bool AddonRuntime::scrollUnderCursor(float vx, float vy, WheelDirection direction) {
    constexpr float kNotchPixels = 60.0F;

    // Up the parent chain from whatever is under the cursor: the cursor is
    // usually over a row, and the row is not the thing that scrolls.
    const model::Widget* widget = layout_.pickAt(vx, vy);
    while (widget != nullptr) {
        if (dynamic_cast<const model::WidgetScrollableContainer*>(widget) != nullptr) {
            const std::optional<SandboxLayout::ContainerGeometry> geometry =
                layout_.containerGeometry(*widget);
            if (geometry.has_value() && geometry->flow.scrollable()) {
                const float step = direction == WheelDirection::Up ? -kNotchPixels : kNotchPixels;
                widgets_.setRequestedOffset(*widget, geometry->offset + step);
                return true;
            }
        }
        const WidgetRegistry::Record* const record = widgets_.find(*widget);
        widget = record == nullptr ? nullptr : record->parent;
    }
    return false;
}

AddonRuntime::PointingHold AddonRuntime::togglePointing(const DeclaredReaction& reaction) {
    if (reaction.widget == nullptr)
        return PointingHold::Left;
    const WidgetRegistry::Record* const record = widgets_.find(*reaction.widget);
    if (record == nullptr || !widgets_.alive(*record->widget))
        return PointingHold::Left;
    // `widget` stays a pointer-to-mutable: it is pushed into held_, a
    // std::vector<model::Widget*>, further down
    // (см. docs/guideline-exceptions.md#20).
    // NOLINTNEXTLINE(misc-const-correctness)
    model::Widget* const widget = record->widget;

    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Reaction,
                    .text = QString::fromStdString(reaction.name)});
    // Both halves go through the ordinary hover bookkeeping rather than
    // straight to the handler: that way the run has exactly one answer to "who
    // is hovered", and the entering half cannot be sent twice to a widget the
    // cursor is already over.
    const auto held = std::ranges::find(held_, widget);
    const bool letGo = held != held_.end() || std::ranges::contains(hovered_, widget);
    if (letGo) {
        if (held != held_.end())
            held_.erase(held);
    } else {
        held_.push_back(widget);
    }
    hoverStale_ = true;
    updateHover();
    return letGo ? PointingHold::Left : PointingHold::Entered;
}

bool AddonRuntime::isPointingHeld(const model::Widget& widget) const {
    return std::ranges::contains(held_, &widget);
}

const model::Widget* AddonRuntime::focusedWidget() const {
    return binding_ == nullptr ? nullptr : binding_->focused();
}

void AddonRuntime::typeText(const QString& text) {
    if (text.isEmpty())
        return;
    note(InputEntry{.atMs = bus_->nowMs(), .verb = InputEntry::Verb::Type, .text = text});
    if (clientHud_ && focusedWidget() == nullptr && clientHud_->key(text))
        return;
    insertTyped(text);
}

void AddonRuntime::insertTyped(const QString& text) {
    model::Widget* const field = binding_ == nullptr ? nullptr : binding_->focusedField();
    if (field == nullptr)
        return; // nobody is listening for a keystroke, as in the client
    const QString before = values_.value(*field, QStringView{}).value_or(QString());
    const int caret = std::clamp(widgets_.cursorPos(*field), 0, static_cast<int>(before.size()));
    QString after = before;
    QString insertion = text;
    if (clientHud_ &&
        (clientHud_->editingGuild() || clientHud_->editingAuction() || clientHud_->editingCraft() ||
         clientHud_->editingAlchemy() || clientHud_->editingCalendar() ||
         clientHud_->editingTrade() || clientHud_->quantityOpen())) {
        const auto* box = dynamic_cast<const model::WidgetEditBase*>(field);
        if (!box)
            return;
        insertion.truncate(
            std::max<qsizetype>(0, box->maxSymbolsCount.value_or(0) - before.size()));
        if (!insertion.isEmpty() && insertion.back().isHighSurrogate())
            insertion.chop(1);
        if (insertion.isEmpty())
            return;
    }
    after.insert(caret, insertion);
    values_.set(*field, QString(), after);
    widgets_.setCursorPos(*field, caret + static_cast<int>(insertion.size()));
    widgets_.touch();
    fieldEdited(*field, after);
    // "В поле ввода изменилось значение" -- by the player. A script's SetText
    // does not send it: a handler that normalises the text it is told about
    // would otherwise be told about its own normalising, forever.
    deliverOwn(*field, ReactionTrigger::Changed, Activity::On);
}

void AddonRuntime::pressEditKey(InputEntry::EditingKey key) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::EditKey,
                    .c = static_cast<int>(key)});
    editField(key);
}

void AddonRuntime::editField(InputEntry::EditingKey key) {
    model::Widget* const field = binding_ == nullptr ? nullptr : binding_->focusedField();
    if (field == nullptr)
        return;
    QString text = values_.value(*field, QStringView{}).value_or(QString());
    const int length = static_cast<int>(text.size());
    const int caret = std::clamp(widgets_.cursorPos(*field), 0, length);
    // The same three edits the script-facing methods make, through the same
    // store: a person typing and a script assigning are talking about one text.
    bool edited = false;
    switch (key) {
        case InputEntry::EditingKey::Backspace:
            if (caret > 0) {
                text.remove(caret - 1, 1);
                values_.set(*field, QString(), text);
                widgets_.setCursorPos(*field, caret - 1);
                edited = true;
            }
            break;
        case InputEntry::EditingKey::Delete:
            if (caret < length) {
                text.remove(caret, 1);
                values_.set(*field, QString(), text);
                edited = true;
            }
            break;
        case InputEntry::EditingKey::Left:
            widgets_.setCursorPos(*field, std::max(0, caret - 1));
            break;
        case InputEntry::EditingKey::Right:
            widgets_.setCursorPos(*field, std::min(length, caret + 1));
            break;
        case InputEntry::EditingKey::Home: widgets_.setCursorPos(*field, 0); break;
        case InputEntry::EditingKey::End: widgets_.setCursorPos(*field, length); break;
    }
    widgets_.touch();
    // Only an edit changes the value; a caret that moved did not.
    if (edited) {
        fieldEdited(*field, text);
        deliverOwn(*field, ReactionTrigger::Changed, Activity::On);
    }
}

void AddonRuntime::pressControlKey(InputEntry::ControlKey key) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Key,
                    .c = static_cast<int>(key)});
    controlKey(key);
}

bool AddonRuntime::claimsKeyStroke(const QString& key) const {
    if (key.isEmpty())
        return false;
    if ((clientHud_ && clientHud_->hasKey(key)) ||
        (world() != nullptr && world()->services().waitingRebind()))
        return true;
    return resolveBind(BindLookup::Key, key).has_value();
}

bool AddonRuntime::hasStockChat() const {
    return clientHud_ && clientHud_->canOpenChat();
}

void AddonRuntime::fieldEdited(const model::Widget& field, const QString& text) {
    if (clientHud_ && clientHud_->quantityOpen())
        clientHud_->updateQuantity();
    else if (clientHud_ && clientHud_->editingTrade())
        clientHud_->tradeMoneyChanged();
    else if (clientHud_ && clientHud_->editingCraft())
        clientHud_->updateCraft();
    else if (clientHud_ && clientHud_->editingAlchemy())
        clientHud_->updateAlchemy();
    else if (clientHud_ && clientHud_->editingCalendar())
        clientHud_->updateCalendar();
    else if (clientHud_ && clientHud_->ownsChatField(&field))
        parseChatDraft(vm_->state(), text);
}

void AddonRuntime::pressKeyStroke(const QString& key, const QString& text,
                                 InputEntry::KeyRepeat repeat) {
    if (key.isEmpty())
        return;
    note(InputEntry{.atMs = bus_->nowMs(), .verb = InputEntry::Verb::KeyStroke,
                    .c = static_cast<int>(repeat), .text = key + u'\t' + text});
    if (world() != nullptr && world()->services().waitingRebind()) {
        if (repeat == InputEntry::KeyRepeat::First) {
            if (clientHud_) {
                // A captured key is consumed even when the UI rejects the new binding.
                static_cast<void>(clientHud_->captureKey(key));
            } else {
                auto& services = world()->services();
                if (key == u"Esc")
                    services.cancelRebind();
                else if (reservedBindKey(key) || !services.deliverRebindKey(key))
                    return;
                world()->fireEvent("EVENT_BINDING_CHANGED");
            }
        }
        return;
    }
    using Control = InputEntry::ControlKey;
    using Edit = InputEntry::EditingKey;
    if (const auto control = controlKeyFor(key)) {
        if (repeat == InputEntry::KeyRepeat::First &&
            (*control == Control::Escape || !clientHud_ ||
             clientHud_->acceptsPointer(nullptr) ||
             (*control == Control::Enter &&
              (clientHud_->socialInputOpen() || clientHud_->editingGuild() ||
               clientHud_->quantityOpen()))))
            controlKey(*control);
        return;
    }
    if (clientHud_ && !clientHud_->acceptsPointer(nullptr) && !clientHud_->editingSocialName() &&
        !clientHud_->editingGuild() && !clientHud_->quantityOpen())
        return;
    if (focusedWidget() == nullptr && repeat == InputEntry::KeyRepeat::First) {
        if (clientHud_) {
            if ((key == u"/" || text == u"/") && clientHud_->openChat(QStringLiteral("/")))
                return;
            if (clientHud_->key(key))
                return;
        }
        if (deliverBind(BindLookup::Key, key))
            return;
    }
    if (clientHud_ && clientHud_->ownsChatField(focusedWidget()) &&
        (key == u"Up" || key == u"Down")) {
        const auto direction = key == u"Up" ? ChatHistoryDirection::Older : ChatHistoryDirection::Newer;
        if (const auto history = walkChatHistory(vm_->state(), direction))
            clientHud_->setChatDraft(*history);
        return;
    }
    constexpr std::array edits{
        std::pair{"Backspace", Edit::Backspace}, std::pair{"Del", Edit::Delete},
        std::pair{"Left", Edit::Left}, std::pair{"Right", Edit::Right},
        std::pair{"Home", Edit::Home}, std::pair{"End", Edit::End}};
    const auto baseKey = QStringView(key).sliced(key.lastIndexOf(u'+') + 1);
    if (const auto found = std::ranges::find_if(edits, [baseKey](const auto& entry) {
            return baseKey == QLatin1StringView(entry.first);
        }); found != edits.end()) {
        editField(found->second);
        return;
    }
    if (!text.isEmpty())
        insertTyped(text);
}

void AddonRuntime::controlKey(InputEntry::ControlKey key) {
    model::Widget* const field = binding_ == nullptr ? nullptr : binding_->focusedField();
    switch (key) {
        case InputEntry::ControlKey::Enter:
            if (clientHud_ && clientHud_->quantityOpen()) {
                clientHud_->submitQuantity();
                return;
            }
            if (clientHud_ && clientHud_->editingTrade()) {
                clientHud_->tradeMoneyChanged();
                binding_->setFocused(nullptr);
                return;
            }
            if (clientHud_ && clientHud_->socialInputOpen()) {
                clientHud_->acceptSocialInput();
                return;
            }
            if (clientHud_ && (clientHud_->editingCraft() || clientHud_->editingAlchemy())) {
                binding_->setFocused(nullptr);
                return;
            }
            if (clientHud_ && clientHud_->editingCalendar()) {
                binding_->setFocused(nullptr);
                clientHud_->updateCalendar();
                return;
            }
            if (clientHud_ && clientHud_->editingAuction()) {
                clientHud_->submitAuction();
                return;
            }
            if (field == nullptr) {
                if (clientHud_)
                    static_cast<void>(clientHud_->openChat());
                return;
            }
            if (clientHud_ && clientHud_->ownsChatField(field)) {
                const QString line = clientHud_->takeChat();
                if (!line.trimmed().isEmpty()) {
                    deliverChatLine(line);
                    if (peerChat_ && recording_)
                        peerChat_(line);
                }
                return;
            }
            // "Клавиша Enter служит для переноса ввода на новую строку" in the
            // multi-line box; the single line has a reaction for it instead.
            if (dynamic_cast<model::WidgetEditBox*>(field) != nullptr)
                insertTyped(QStringLiteral("\n"));
            else
                deliverOwn(*field, ReactionTrigger::Enter, Activity::On);
            return;
        case InputEntry::ControlKey::Escape:
            if (clientHud_ && clientHud_->hasPointerGesture()) {
                clientHud_->cancelDrag();
                dnd_->cancelDrag();
                return;
            }
            // The field that asked for Esc gets it; otherwise it is the Esc
            // manager's, whose top lock is closed (esc_sequence.h).
            if (clientHud_ && clientHud_->ownsChatField(field)) {
                clientHud_->closeChat();
                return;
            }
            if (clientHud_ && (clientHud_->editingGuild() || clientHud_->editingAuction() ||
                               clientHud_->editingCraft() || clientHud_->editingAlchemy() ||
                               clientHud_->editingCalendar() || clientHud_->editingTrade() ||
                               clientHud_->quantityOpen())) {
                static_cast<void>(clientHud_->escape());
                return;
            }
            if (field != nullptr && !reactionFor(*field, ReactionTrigger::Escape).empty()) {
                deliverOwn(*field, ReactionTrigger::Escape, Activity::On);
                return;
            }
            // The CLOSE names the addon as GetAddonSysName does. Stock windows
            // handle Esc once the addon no longer holds a lock.
            if (esc_ && esc_->escape(addonSysName_))
                return;
            if (clientHud_)
                static_cast<void>(clientHud_->escape());
            return;
        case InputEntry::ControlKey::Tab: cycleFocus(Direction::Forward); return;
        case InputEntry::ControlKey::BackTab: cycleFocus(Direction::Backward); return;
    }
}

void AddonRuntime::resizeScreen(float realWidth, float realHeight) {
    if (!ScreenGeometry::isWindowSize(realWidth, realHeight))
        return;
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Resize,
                    .a = static_cast<double>(realWidth),
                    .b = static_cast<double>(realHeight)});
    ScreenGeometry screen = layout_.geometry();
    screen.realWidth = realWidth;
    screen.realHeight = realHeight;
    layout_.setScreen(screen);
    // Everything cached against the graph -- the hover set above all -- was
    // computed on the old screen.
    widgets_.touch();
    // "Уведомление об изменении игрового окна", with no fields: an addon asks
    // GetPosConverterParams for the numbers, and they are already the new ones.
    bus_->fire("EVENT_POS_CONVERTER_CHANGED");
    if (clientHud_)
        clientHud_->updateQuestPanels();
}

// "TabOrder ... задаёт порядок обхода контролов по клавише Tab. По умолчанию
// 0 (не участвует в обходе)." Round the ring of shown, enabled widgets whose
// order is above zero, lowest first, ties in tree order; from nothing, Tab
// lands on the first and Shift+Tab on the last.
void AddonRuntime::cycleFocus(Direction direction) {
    if (sandboxForm_ == nullptr || binding_ == nullptr)
        return;
    const auto tabOrderOf = [](const model::Widget& widget) {
        for (const model::Widget* step : render::prototypeChain(widget))
            if (step->TabOrder.has_value())
                return *step->TabOrder;
        return 0;
    };
    struct Stop {
        int order = 0;
        model::Widget* widget = nullptr;
    };
    std::vector<Stop> ring;
    const auto collect = [&](this const auto& self, const model::Widget& widget) -> void {
        if (const WidgetRegistry::Record* const record = widgets_.find(widget);
            record != nullptr && widgets_.alive(widget) && layout_.isShown(widget) &&
            render::effectiveFlag(widget, &model::Widget::Enabled, render::WhenUnset::On))
            if (const int order = tabOrderOf(widget); order > 0)
                ring.push_back(Stop{.order = order, .widget = record->widget});
        for (const render::EffectiveChild& child : render::effectiveChildren(widget))
            if (child.widget != nullptr)
                self(*child.widget);
    };
    collect(*sandboxForm_);
    if (ring.empty())
        return;
    std::ranges::stable_sort(ring, {}, &Stop::order);
    const auto at = std::ranges::find(ring, binding_->focused(), &Stop::widget);
    const auto size = static_cast<std::ptrdiff_t>(ring.size());
    std::ptrdiff_t next = 0;
    if (at == ring.end())
        next = direction == Direction::Forward ? 0 : size - 1;
    else
        next = (std::ranges::distance(ring.begin(), at) +
                (direction == Direction::Forward ? 1 : size - 1)) %
               size;
    binding_->setFocused(ring.at(static_cast<std::size_t>(next)).widget);
}

void AddonRuntime::deliverOwn(model::Widget& widget, ReactionTrigger trigger, Activity activity) {
    const std::string_view reaction = reactionFor(widget, trigger);
    if (reaction.empty())
        return;
    reactions_->deliver(std::string(reaction),
                        ReactionParams{.widget = &widget,
                                       .sender = widget.Name,
                                       .active = activity == Activity::On});
}

void AddonRuntime::focusMoved(model::Widget* lost, model::Widget* got) {
    // A handler that moves the focus again from inside one of these would
    // recurse without end. The move itself still happens -- it is bookkeeping
    // -- but its reactions are not sent from inside the ones being sent.
    if (inFocusMove_)
        return;
    inFocusMove_ = true;
    // No goodbye to a widget that is gone: DestroyWidget takes the focus off
    // it, and the engine sends nothing to something destroyed.
    if (lost != nullptr && widgets_.alive(*lost))
        deliverOwn(*lost, ReactionTrigger::FocusChanged, Activity::Off);
    if (got != nullptr)
        deliverOwn(*got, ReactionTrigger::FocusChanged, Activity::On);
    inFocusMove_ = false;
}

void AddonRuntime::sendChatLine(const QString& line, ChatOrigin origin) {
    if (line.isEmpty())
        return;
    note(InputEntry{.atMs = bus_->nowMs(), .verb = InputEntry::Verb::Chat, .text = line});
    deliverChatLine(line, origin);
}

void AddonRuntime::deliverChatLine(const QString& line, ChatOrigin origin) {
    auto* const host = world();
    if (!loaded_ || host == nullptr)
        return; // no addon, no chat box to type into
    lua_State* const L = vm_->state();
    rememberSentChatLine(L, line);
    if (const auto emote = emoteCommand(line, host->services().emotes())) {
        // Peers share one avatar. A mood handler may already have cleared the
        // new mood, so a second VM must never run the command again.
        if (origin == ChatOrigin::Player) {
            const auto message = host->playEmote(*emote);
            if (clientHud_)
                clientHud_->addChatLine(message);
        }
        updateClientHud();
        return;
    }
    switch (classifyChatLine(line, host->settings().slashCommands)) {
        case ChatLine::UnknownCommand:
            // The line as typed, slash and all: "text: WString - строка, которую
            // не удалось разобрать как слеш-команду". AceConsole, which most
            // addons route this through, takes the slash as optional.
            bus_->fire("EVENT_UNKNOWN_SLASH_COMMAND",
                       EventPayload{}.set("text", Wide{.text = line}));
            break;
        case ChatLine::KnownCommand:
        case ChatLine::Text:
            if (clientHud_) {
                clientHud_->addChatLine(QStringLiteral("%1: %2").arg(host->avatar().name, line));
                break;
            }
            // Both go to a channel in the client -- a plain line to the current
            // one, a known command to the one it names -- and a run has no
            // channels: nothing comes back as EVENT_CHAT_MESSAGE. Said once.
            if (firstSighting(L, QStringLiteral("chat channels")))
                logLine(L, LogLine{.level = LogLine::Level::Warning,
                                   .kind = LogLine::Kind::StandIn,
                                   .subject = QStringLiteral("chat channels"),
                                   .text = QStringLiteral(
                                       "a chat line goes to a channel, and a run has none: the "
                                       "line is kept in the chat box, but no addon hears it as "
                                       "a message")});
            break;
    }
}

void AddonRuntime::poke(InputEntry::PokeKind kind, SlotId unit, const QString& label) {
    // -1 for a slot no int can name, which a replay then refuses to resolve.
    const std::uint32_t slotIndex = index(unit);
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Poke,
                    .c = static_cast<int>(kind),
                    .d = std::in_range<int>(slotIndex) ? static_cast<int>(slotIndex) : -1,
                    .text = label});
    WorldHost* const host = world();
    const WorldRoster::UnitSlot* const slot = host != nullptr ? host->roster().find(unit) : nullptr;
    if (slot == nullptr)
        return;
    // A tenth, so one press shows on any bar and ten of them are a death.
    constexpr int kTenth = 10;
    const int tenth = std::max(1, slot->unit.maxHealth / kTenth);
    // The test effect: a minute long, recognisable by name, so the same button
    // can take it off again and the stack button can find it.
    static const QString kTestBuff = QStringLiteral("EmulatorTestBuff");
    constexpr std::int64_t kMinute = 60'000;
    const auto held = [slot]() -> const FixtureBuff* {
        for (const WorldRoster::BuffSlot& buff : slot->buffs)
            if (buff.buff.sysName == kTestBuff)
                return &buff.buff;
        return nullptr;
    };
    const auto testEffect = [&label](int stacks) {
        return FixtureBuff{.sysName = kTestBuff,
                           .name = label,
                           .positive = true,
                           .stackCount = stacks,
                           .durationMs = kMinute,
                           .remainingMs = kMinute};
    };
    switch (kind) {
    case InputEntry::PokeKind::ExchangeInvite:
        host->receiveExchange(unit);
        updateClientHud();
        break;
    case InputEntry::PokeKind::Hit:
        host->damage(host->roster().avatarId(), unit, tenth, label);
        break;
    case InputEntry::PokeKind::Heal:
        host->heal(host->roster().avatarId(), unit, tenth, label);
        break;
    case InputEntry::PokeKind::Buff:
        // One button for one two-state thing: on, and off again.
        if (held() == nullptr)
            static_cast<void>(host->addBuff(unit, testEffect(1)));
        else
            for (const WorldRoster::BuffSlot& buff : slot->buffs)
                if (buff.buff.sysName == kTestBuff) {
                    host->removeBuff(unit, buff.id);
                    break;
                }
        break;
    case InputEntry::PokeKind::Stack:
        // Put on again with one stack more -- which is how a stack grows in
        // the client, and what EVENT_OBJECT_BUFF_CHANGED is for. With no
        // effect held, the first stack.
        static_cast<void>(
            host->addBuff(unit, testEffect(held() != nullptr ? held()->stackCount + 1 : 1)));
        break;
    }
}

void AddonRuntime::fireEvent(const std::string& name) {
    if (name.empty())
        return;
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Event,
                    .text = QString::fromStdString(name)});
    bus_->fire(name);
}

void AddonRuntime::sendReaction(const DeclaredReaction& reaction, const ReactionParams& params) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Reaction,
                    .text = QString::fromStdString(reaction.name)});
    deliverReaction(reaction, params);
}

void AddonRuntime::deliverReaction(const DeclaredReaction& reaction, ReactionParams full) {
    if (full.widget == nullptr && reaction.widget != nullptr)
        if (const WidgetRegistry::Record* const record = widgets_.find(*reaction.widget);
            record != nullptr)
            full.widget = record->widget;
    // Click is also the default trigger for arbitrary synthetic reactions.
    // Only supply a click count for the actual buttons in exercise and replay.
    if (full.count == ReactionParams{}.count &&
        dynamic_cast<const model::WidgetButton*>(full.widget) != nullptr &&
        (reaction.trigger == ReactionTrigger::Click ||
         reaction.trigger == ReactionTrigger::RightClick ||
         reaction.trigger == ReactionTrigger::MiddleClick))
        full.count = clickCount(ClickKind::Single);
    if (full.sender.empty() && full.widget != nullptr)
        full.sender = full.widget->Name;
    reactions_->deliver(reaction.name, full);
}

void AddonRuntime::replay(const InputJournal& journal) {
    // Nothing a replay does records ITSELF -- see note() -- but what it replays
    // is written down, entry by entry as it is applied, fight and all. A
    // journal saved after a replay used to be empty: replayed in the dock and
    // saved, the run came back as a run in which nothing had been done.
    recording_ = false;
    if (!journal.header().scenarioJson.isEmpty()) {
        InputJournal::Header header = journal_.header();
        header.scenarioJson = journal.header().scenarioJson;
        journal_.setHeader(std::move(header));
    }
    for (const InputEntry& entry : journal.entries()) {
        journal_.record(entry);
        const auto button = enumAt(entry.c, MouseButton::Middle).value_or(MouseButton::Left);
        const auto kind = entry.d == 1 ? ClickKind::Double : ClickKind::Single;
        switch (entry.verb) {
            case InputEntry::Verb::Step:
                // Bounded where the journal was read; saturated all the same, because
                // an entry can also be recorded by a caller rather than parsed.
                step(base::saturateToInteger<std::int64_t>(entry.a));
                break;
            case InputEntry::Verb::Cursor:
                moveCursor(base::saturateToFloat(entry.a), base::saturateToFloat(entry.b),
                           entry.c == 1 ? CursorOutside::Yes : CursorOutside::No, entry.e);
                break;
            case InputEntry::Verb::CursorOff:
                clearCursor(entry.c == 1 ? CursorExit::HoverOnly : CursorExit::LegacyMotion);
                break;
            case InputEntry::Verb::PointerCancel: cancelPointerGesture(); break;
            case InputEntry::Verb::Click:
                static_cast<void>(click(base::saturateToFloat(entry.a), base::saturateToFloat(entry.b),
                                        button, kind, entry.e));
                break;
            case InputEntry::Verb::Press:
                static_cast<void>(press(base::saturateToFloat(entry.a), base::saturateToFloat(entry.b),
                                        button, kind, entry.e));
                break;
            case InputEntry::Verb::Release:
                release(base::saturateToFloat(entry.a), base::saturateToFloat(entry.b),
                        button, entry.e, entry.d == 1 ? CursorOutside::Yes : CursorOutside::No);
                break;
            case InputEntry::Verb::Wheel:
                static_cast<void>(wheel(base::saturateToFloat(entry.a), base::saturateToFloat(entry.b),
                                        entry.c == 1 ? WheelDirection::Down : WheelDirection::Up));
                break;
            case InputEntry::Verb::Reaction:
                for (const DeclaredReaction& declared : declaredReactions())
                    if (declared.name == entry.text.toStdString()) {
                        deliverReaction(declared, ReactionParams{});
                        break;
                    }
                break;
            case InputEntry::Verb::Bind:
                static_cast<void>(pressBind(entry.text.toStdString()));
                break;
            case InputEntry::Verb::Event:
                fireEvent(entry.text.toStdString());
                break;
            case InputEntry::Verb::Chat: sendChatLine(entry.text); break;
            case InputEntry::Verb::Resize:
                resizeScreen(base::saturateToFloat(entry.a), base::saturateToFloat(entry.b));
                break;
            case InputEntry::Verb::Key:
                // Out of range: a key from a build that knew one this does not.
                if (entry.c >= 0 && entry.c <= static_cast<int>(InputEntry::ControlKey::BackTab))
                    pressControlKey(static_cast<InputEntry::ControlKey>(entry.c));
                break;
            case InputEntry::Verb::KeyStroke:
                if (const auto split = entry.text.indexOf(u'\t'); split > 0)
                    pressKeyStroke(entry.text.left(split), entry.text.mid(split + 1),
                                   entry.c == 0 ? InputEntry::KeyRepeat::First :
                                                  InputEntry::KeyRepeat::Repeat);
                break;
            case InputEntry::Verb::Poke:
                // Ignore unknown buttons and invalid slots from other journal versions.
                if (entry.c >= 0 &&
                    entry.c <= static_cast<int>(InputEntry::PokeKind::ExchangeInvite) &&
                    entry.d >= 0)
                    poke(static_cast<InputEntry::PokeKind>(entry.c),
                         SlotId{static_cast<std::uint32_t>(entry.d)}, entry.text);
                break;
            case InputEntry::Verb::Eval:
                // Run again exactly as it ran: an expression can move the graph
                // as surely as a click can, and a replay that skipped it would
                // diverge from the run it claims to repeat. It goes through the
                // Console seam because that is what it was -- somebody poking
                // the run from outside it. What it raised is the run's business
                // and was already reported when it first happened.
                static_cast<void>(evaluate(entry.text));
                break;
            case InputEntry::Verb::Probe:
                // Not run: it was asked in a frame that is not standing now. A
                // replay under the same breakpoints asks it again by itself.
                break;
            case InputEntry::Verb::Zone:
                if (world_ != nullptr) {
                    const QStringList parts = entry.text.split(u'\t');
                    world_->setZone(parts.value(0), parts.value(1));
                }
                break;
            case InputEntry::Verb::Target:
                if (world_ != nullptr)
                    world_->setTarget(entry.c < 0 ? std::nullopt
                                                  : std::optional{static_cast<std::size_t>(entry.c)});
                break;
            case InputEntry::Verb::Combat:
                if (world_ != nullptr)
                    world_->setCombat(entry.c == 1 ? WorldHost::CombatState::Fighting
                                                   : WorldHost::CombatState::Idle);
                break;
            case InputEntry::Verb::Health:
                if (world_ != nullptr)
                    world_->setHealth(entry.c);
                break;
            case InputEntry::Verb::Mana:
                if (world_ != nullptr)
                    world_->setMana(entry.c);
                break;
            case InputEntry::Verb::Rage:
                if (world_ != nullptr)
                    world_->setRage(entry.c);
                break;
            case InputEntry::Verb::PvPFlag:
                if (world_ != nullptr)
                    world_->setPvPFlag(entry.c == 1 ? WorldHost::PvPFlag::On
                                                    : WorldHost::PvPFlag::Off);
                break;
            case InputEntry::Verb::Type: typeText(entry.text); break;
            case InputEntry::Verb::EditKey:
                // Out of range means a journal from a build that knew a key
                // this one does not: skipped rather than folded onto some other
                // key, which would replay a different keystroke than was made.
                if (entry.c >= 0
                    && entry.c <= static_cast<int>(InputEntry::EditingKey::End))
                    pressEditKey(static_cast<InputEntry::EditingKey>(entry.c));
                break;
            case InputEntry::Verb::Scenario:
            case InputEntry::Verb::ScenarioInline:
                if (combat_) {
                    const auto& json = entry.verb == InputEntry::Verb::Scenario
                                           ? journal.header().scenarioJson
                                           : entry.text;
                    const auto script = CombatScript::fromJson(json.toUtf8());
                    if (script.has_value())
                        combat_->play(*script, bus_->nowMs());
                }
                break;
        }
    }
    recording_ = true;
}

bool AddonRuntime::playScenario(CombatScript script, QString sourceJson) {
    if (!combat_)
        return false;
    if (sourceJson.isEmpty())
        sourceJson = QString::fromUtf8(script.sourceJson);
    if (sourceJson.isEmpty())
        return false;
    InputEntry start{.atMs = bus_->nowMs(), .verb = InputEntry::Verb::Scenario};
    if (journal_.header().scenarioJson.isEmpty()) {
        InputJournal::Header header = journal_.header();
        header.scenarioJson = std::move(sourceJson);
        journal_.setHeader(std::move(header));
    } else if (sourceJson != journal_.header().scenarioJson) {
        start.verb = InputEntry::Verb::ScenarioInline;
        start.text = std::move(sourceJson);
    }
    note(start);
    combat_->play(std::move(script), bus_->nowMs());
    return true;
}

AddonRuntime::ExerciseReport AddonRuntime::exerciseAll(ExerciseScope scope) {
    // One virtual frame between reactions, so a handler's DelayedCall( 0 ) --
    // the usual way an addon defers work out of a click -- actually comes due
    // inside the pass instead of after it.
    constexpr std::int64_t kFrameMs = 33;

    ExerciseReport report;
    // Taken once: a handler may create or destroy widgets, and re-reading the
    // list mid-pass would either miss the tail or chase a growing one.
    const std::vector<DeclaredReaction> declared = declaredReactions();
    const std::size_t errorsBefore = handlerErrors().size();

    for (const DeclaredReaction& reaction : declared) {
        if (scope == ExerciseScope::ReactionsOnly && reaction.trigger == ReactionTrigger::Bind)
            continue;
        ++report.declared;
        // The pointer stays valid either way -- the sandbox arena frees nothing
        // until the run ends -- but a destroyed widget must not be poked, the
        // client would not deliver to one.
        if (reaction.widget == nullptr || !widgets_.alive(*reaction.widget)) {
            ++report.skipped;
            continue;
        }
        if (reactions_->hasHandlers(reaction.name)) {
            ++report.delivered;
        } else {
            ++report.inert;
            if (std::ranges::find(report.inertNames, reaction.name) == report.inertNames.end())
                report.inertNames.push_back(reaction.name);
        }
        // Whether a player could have reached this at all. The pass pokes
        // everything on purpose -- most of an addon's handlers hang off windows
        // that open later, and skipping them would measure nothing -- but a
        // handler that raises because it was called with its own window closed
        // is a different animal from one that is broken, and the report has to
        // be able to tell them apart. UniverseMeter's details panel raises on
        // six of them, and its XDB says Visible=false.
        const bool onScreen = layout_.isShown(*reaction.widget);
        if (!onScreen)
            ++report.offScreen;
        const std::size_t errorsHere = handlerErrors().size();

        ReactionParams params;
        if (const std::optional<render::Rect> rect = layout_.rectOf(*reaction.widget)) {
            // A rect is as large as an addon's own placement made it.
            params.x = base::saturateToInteger<int>(double{rect->x + rect->w / 2.0F});
            params.y = base::saturateToInteger<int>(double{rect->y + rect->h / 2.0F});
        }
        if (reaction.trigger == ReactionTrigger::Pointing ||
            reaction.trigger == ReactionTrigger::FocusChanged) {
            // A hover is a pair, as it is on the canvas: the addon that shows a
            // tooltip on the way in hides it on the way out, and delivering
            // only the entering half would leave every such run mid-hover. The
            // focus is the same pair ("active = true - появился, false - исчез").
            params.active = true;
            sendReaction(reaction, params);
            // Unless the entering half destroyed the widget -- a menu that
            // closes itself on hover does exactly that, and the engine sends no
            // leave to something that is gone.
            params.active = false;
            if (widgets_.alive(*reaction.widget))
                sendReaction(reaction, params);
        } else {
            sendReaction(reaction, params);
        }
        step(kFrameMs);
        if (!onScreen && handlerErrors().size() > errorsHere)
            report.offScreenErrors +=
                static_cast<int>(handlerErrors().size() - errorsHere);
    }

    const std::size_t errorsAfter = handlerErrors().size();
    report.errors = static_cast<int>(errorsAfter - errorsBefore);
    return report;
}

bool AddonRuntime::pressBind(const std::string& reaction) {
    note(InputEntry{.atMs = bus_->nowMs(),
                    .verb = InputEntry::Verb::Bind,
                    .text = QString::fromStdString(reaction)});
    if (clientHud_ && clientHud_->bind(reaction))
        return true;
    return deliverBind(BindLookup::Name, QString::fromStdString(reaction));
}

std::optional<DeclaredReaction> AddonRuntime::resolveBind(BindLookup by,
                                                          const QString& value) const {
    if (value.isEmpty() || (by == BindLookup::Key && controlKeyFor(value)) ||
        world() == nullptr || focusedWidget() != nullptr || world()->services().waitingRebind())
        return std::nullopt;
    const auto& services = world()->services();
    // Unbound keys are common. Avoid walking every widget on each one.
    if (by == BindLookup::Key &&
        !std::ranges::any_of(services.bindings(), [&](const FixtureBindSection& section) {
            return std::ranges::any_of(section.binds, [&](const FixtureBind& bind) {
                return bind.keys.contains(value, Qt::CaseInsensitive);
            });
        }))
        return std::nullopt;
    const auto matches = [&](const DeclaredReaction& reaction) {
        const auto name = QString::fromStdString(reaction.bindName);
        if (by == BindLookup::Name)
            return value == name;
        const auto* bind = services.bind(QString::fromStdString(reaction.section), name);
        return bind != nullptr && bind->keys.contains(value, Qt::CaseInsensitive);
    };
    const auto available = [&](const model::Widget& widget) {
        for (const auto* step = &widget; step != nullptr;) {
            const auto* record = widgets_.find(*step);
            if (record == nullptr || !record->alive || !layout_.shownHere(*step) ||
                !render::effectiveFlag(*step, &model::Widget::Enabled, render::WhenUnset::On))
                return false;
            step = record->parent;
        }
        return true;
    };
    // Until measured in the client, preserve the original first direct
    // reaction on a collision. A pushing bind is a fallback, never a second
    // delivery, even if it appeared earlier in the tree.
    std::optional<DeclaredReaction> pushed;
    for (const auto& reaction : declaredReactions()) {
        if (reaction.trigger != ReactionTrigger::Bind || reaction.name.empty() ||
            reaction.widget == nullptr || !matches(reaction) || !available(*reaction.widget))
            continue;
        if (reaction.delivery == BindDelivery::Direct)
            return reaction;
        if (!pushed)
            pushed = reaction;
    }
    return pushed;
}

bool AddonRuntime::deliverBind(BindLookup by, const QString& value) {
    const auto reaction = resolveBind(by, value);
    if (!reaction)
        return false;
    const bool pushing = reaction->delivery == BindDelivery::PushButton;
    unsigned flags = keyboardMask(KeyboardFlag::None);
    if (by == BindLookup::Key) {
        if (value.contains(u"Ctrl+", Qt::CaseInsensitive))
            flags |= keyboardMask(KeyboardFlag::Ctrl);
        if (value.contains(u"Shift+", Qt::CaseInsensitive))
            flags |= keyboardMask(KeyboardFlag::Shift);
        if (value.contains(u"Alt+", Qt::CaseInsensitive))
            flags |= keyboardMask(KeyboardFlag::Alt);
    }
    // A logical key stroke includes its release. Both ReactionOnUp settings
    // therefore emit one activation and leave no pending pointer gesture.
    ReactionParams params;
    params.origin = pushing ? SeamOrigin::PushingBind : SeamOrigin::KeyboardBind;
    params.kbFlags = static_cast<int>(flags);
    if (pushing)
        params.count = clickCount(ClickKind::Single);
    deliverReaction(*reaction, params);
    return true;
}

std::vector<DeclaredReaction> AddonRuntime::declaredReactions() const {
    if (sandboxForm_ == nullptr)
        return {};
    auto reactions = emu::declaredReactions(*sandboxForm_);
    for (auto& reaction : reactions)
        if (reaction.delivery == BindDelivery::PushButton && reaction.widget != nullptr)
            reaction.name = reactionFor(*reaction.widget, ReactionTrigger::Click,
                                        widgets_.variantOf(*reaction.widget));
    return reactions;
}

std::vector<ScriptError> AddonRuntime::takeHandlerErrors() {
    std::vector<ScriptError> out = handlerErrors();
    bus_->clearErrors();
    reactions_->clearErrors();
    return out;
}

std::vector<ScriptError> AddonRuntime::handlerErrors() const {
    std::vector<ScriptError> out = bus_->errors();
    const std::vector<ScriptError>& fromReactions = reactions_->errors();
    out.insert(out.end(), fromReactions.begin(), fromReactions.end());
    // One funnel, so one place to spell the cut names in full: both buses name
    // where a handler raised from the message LuaJIT built, and that name is a
    // display form (see unabbreviate).
    for (ScriptError& error : out)
        unabbreviate(error);
    return out;
}

} // namespace aoui::emu
