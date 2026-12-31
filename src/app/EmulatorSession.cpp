#include "app/EmulatorSession.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QEventLoop>
#include <QFile>
#include <QScopedValueRollback>
#include <QSettings>
#include <QTimer>

#include "app/addon_context.h"
#include "app/addon_settings_key.h"
#include "app/game_root.h"
#include "app/run_cursor.h"
#include "app/tasks.h"
#include "base/contracts.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "emu/addon_runtime.h"
#include "emu/addon_set.h"
#include "emu/class_action_presets.h"
#include "emu/combat_script.h"
#include "emu/debugger.h"
#include "emu/host_common.h"
#include "emu/input_journal.h"
#include "emu/journal_setup.h"
#include "emu/load_report.h"
#include "emu/lua_mode.h"
#include "emu/lua_vm.h"
#include "emu/perf_report.h"
#include "emu/prepared_sandbox.h"
#include "emu/profiler.h"
#include "emu/sandbox_layout.h"
#include "emu/screen_geometry.h"
#include "emu/texture_ids.h"
#include "emu/world_fixture.h"
#include "io/client_interface.h"
#include "io/client_preparation.h"
#include "io/game_resources.h"
#include "io/game_texture_source.h"
#include "io/project.h"
#include "io/project_snapshot.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/text.h"

namespace aoui::app {
namespace {

// How often the editor asks for a step. Matches the nominal frame the addon is
// told about, so at 1x speed the run tracks the wall clock.
constexpr std::chrono::milliseconds kTickInterval{33};

// How many event names one tick may hand a plugin. An addon can fire thousands
// in a frame (ModernUI's own reaction storm does), and nobody reads a list that
// long -- a cap is a fact the reader can be told, a queue that grows until the
// machine notices is not.
constexpr qsizetype kMaxFiredEvents = 256;

[[nodiscard]] render::LayoutOptions::ClipPolicy clipPolicyFor(EmulatorSession::ClipFidelity mode) {
    using enum render::LayoutOptions::ClipPolicy;
    return mode == EmulatorSession::ClipFidelity::AsTheGameDoes ? Documented : Declared;
}

// Where the client's common scripts live. They belong to the game, so the
// editor cannot ship them: the path is a setting, with a look next to the addon
// for the folder the official samples are distributed in.
[[nodiscard]] std::filesystem::path commonScriptsDir(const model::UIAddon& addon) {
    const QString configured =
        QSettings().value(QStringLiteral("emu/commonScriptsDir")).toString();
    if (!configured.isEmpty())
        return io::toPath(configured);
    // They live in the game's own tree, so the folder the canvas resolves
    // "/Mods/..." against knows where they are -- one setting, one answer.
    if (const std::optional<std::filesystem::path> root = gameRootFor(addon.directory))
        if (const auto scripts = io::GameResources::commonScriptsIn(*root))
            return *scripts;
    return {};
}

// The world a run stands in when nobody chose one, as the document it is read
// from: the one whose comments make a saved copy readable.
[[nodiscard]] QByteArray shippedWorldDocument() {
    QFile shipped(QStringLiteral(":/emu/world_default.json"));
    return shipped.open(QIODevice::ReadOnly) ? shipped.readAll() : QByteArray();
}

// The game's own icons for a run of the addon in `addonDir`: the same resources
// (loose files, then the client's paks) the canvas resolves "/..." against.
[[nodiscard]] std::unique_ptr<io::GameTextureSource>
gameTexturesFor(const std::filesystem::path& addonDir) {
    std::optional<io::GameResources> resources = gameResourcesFor(addonDir);
    if (!resources.has_value())
        return nullptr;
    return std::make_unique<io::GameTextureSource>(std::move(*resources));
}

// What RunOptions::gameTexture wants, over a source that may be absent.
[[nodiscard]] emu::GameTextureResolver resolverOver(io::GameTextureSource* source) {
    if (source == nullptr)
        return {};
    return [source](std::string_view href) { return source->find(href); };
}

[[nodiscard]] io::StockUiSource stockUiSource() {
    const auto source = QSettings().value(QStringLiteral("emu/stockUi")).toString();
    if (source == QLatin1StringView("client"))
        return io::StockUiSource::Client;
    if (source == QLatin1StringView("map"))
        return io::StockUiSource::Map;
    return io::StockUiSource::Auto;
}

} // namespace

// The run's way of asking the window what to do next. It owns no policy at all
// -- the session does -- because the answer has to come from an event loop, and
// the session is what has one.
class EmulatorSession::Front final : public emu::DebugFront {
public:
    explicit Front(EmulatorSession& session) : session_(&session) {}

    [[nodiscard]] emu::DebugCommand awaitCommand(const emu::StopEvent& event) override {
        return session_->awaitCommand(event);
    }

private:
    EmulatorSession* session_ = nullptr;
};

EmulatorSession::EmulatorSession(QObject* parent) : QObject(parent), m_timer(new QTimer(this)) {
    m_timer->setInterval(kTickInterval);
    connect(m_timer, &QTimer::timeout, this, [this] { advance(kFrameMs); });
    // Every way the run moves ends in `advanced`, so this is the one place a
    // logpoint that fired without a stop gets from the debugger to the log.
    connect(this, &EmulatorSession::advanced, this, [this] { sayDebuggerLines(); });
}

// `event` rather than `stop`: the name would otherwise shadow this class's own
// stop(), which the deferred tear-down below calls.
emu::DebugCommand EmulatorSession::awaitCommand(const emu::StopEvent& event) {
    // Everything below is the re-entrancy guard, and it is the most dangerous
    // thing in this file. The addon's Lua frames are on the C++ stack right
    // now; the window stays alive so a person can read them, but Run, Stop,
    // Step and every canvas click have to be locked out, because each of them
    // would either run a handler inside a handler or free the graph those
    // frames are standing on.
    m_stateBeforeBreak = m_state;
    m_timer->stop();
    m_inLua = true;
    // Also the answer if the nested loop is left by anything OTHER than
    // resumeWith -- QApplication::quit() exits every loop on the thread,
    // nested ones included, and the run must carry on rather than be torn
    // down by a shutdown that was not about it.
    m_command = emu::DebugCommand::Continue;
    // NOT clearCursor(), which pause() does: it fires pointing reactions, and
    // running Lua from inside a stop is exactly what this is guarding against.
    setState(State::Broken);
    // What the logpoints on the way here wrote reads before the stop they led
    // up to, not after the run has moved on.
    sayDebuggerLines();
    m_inspectedFrame = 0;
    emit stoppedAt(event);

    QEventLoop loop;
    m_breakLoop = &loop;
    loop.exec();
    m_breakLoop = nullptr;

    sayDebuggerLines(); // a watch or a console line asked at the stop may have complained
    // A stop that came out of loadAddon broke a run nobody had announced yet
    // (m_stateBeforeBreak == Stopped). Going back to Stopped would tell the
    // window the run is gone while its Lua frames are still on the stack, so
    // the run stays Paused until start() names it Running a moment later.
    setState(m_stateBeforeBreak == State::Running ? State::Running : State::Paused);
    emit resumedRun();
    m_inLua = false;
    if (m_command == emu::DebugCommand::StopRun) {
        // Deferred, and it has to be: the run is torn down by raising through
        // Lua's own unwinding, and the runtime cannot be destroyed until that
        // has carried all the way back out of step(). A zero-delay timer runs
        // after this call chain has returned to the event loop, which is
        // exactly when that is true, whichever path the stop came in on.
        QTimer::singleShot(0, this, [this, generation = m_runGeneration] {
            if (m_runGeneration == generation)
                stop();
        });
    } else if (m_stateBeforeBreak == State::Running) {
        m_timer->start();
    }
    if (m_pointerCancelPending && m_command != emu::DebugCommand::StopRun) {
        QTimer::singleShot(0, this, [this, generation = m_runGeneration] {
            if (m_runGeneration == generation && m_pointerCancelPending && !m_inLua) {
                cancelPointerGesture();
                if (active())
                    emit advanced(nowMs());
            }
        });
    }
    return m_command;
}

void EmulatorSession::resumeWith(emu::DebugCommand command) {
    const QString label = [command] {
        switch (command) {
        case emu::DebugCommand::Continue:
            return tr("Continue");
        case emu::DebugCommand::StepInto:
            return tr("Step Into");
        case emu::DebugCommand::StepOver:
            return tr("Step Over");
        case emu::DebugCommand::StepOut:
            return tr("Step Out");
        case emu::DebugCommand::StopRun:
            return tr("Stop");
        }
        return QString();
    }();
    resumeSaying(command, label);
}

void EmulatorSession::resumeSaying(emu::DebugCommand command, const QString& label) {
    if (m_breakLoop == nullptr)
        return;
    m_command = command;
    emit commandIssued(label);
    m_breakLoop->quit();
}

bool EmulatorSession::runTo(const QString& absPath, int line) {
    if (m_state != State::Broken || m_runtime == nullptr || m_runtime->debugger() == nullptr)
        return false;
    if (const std::optional<std::string> refused =
            m_runtime->debugger()->runTo(absPath.toStdString(), line)) {
        note(tr("Cannot run to %1:%2 — %3")
                 .arg(absPath)
                 .arg(line)
                 .arg(QString::fromStdString(*refused)));
        return false;
    }
    resumeSaying(emu::DebugCommand::Continue, tr("Run to %1:%2").arg(absPath).arg(line));
    return true;
}

void EmulatorSession::stepOutOf(int frameIndex) {
    if (m_state != State::Broken || m_runtime == nullptr || m_runtime->debugger() == nullptr)
        return;
    m_runtime->debugger()->setStepOutFrame(frameIndex);
    resumeSaying(emu::DebugCommand::StepOut, tr("Step Out of frame %1").arg(frameIndex));
}

void EmulatorSession::setBreakpoints(std::vector<emu::Breakpoint> breakpoints) {
    m_breakpoints = std::move(breakpoints);
}

void EmulatorSession::setArmedAt(std::size_t index, emu::Breakpoint::Armed armed) {
    if (index >= m_breakpoints.size())
        return;
    m_breakpoints.at(index).armed = armed;
    if (m_runtime == nullptr || m_runtime->debugger() == nullptr)
        return;
    // The run holds a COPY taken when it started, and the armed list may have
    // moved on since. Forward only when the two still describe the same
    // breakpoint at that index -- checked, never assumed.
    const std::vector<emu::Breakpoint>& inRun = m_runtime->debugger()->breakpoints();
    if (index >= inRun.size())
        return;
    const emu::Breakpoint& here = m_breakpoints.at(index);
    const emu::Breakpoint& there = inRun.at(index);
    if (there.kind != here.kind || there.chunk != here.chunk || there.line != here.line ||
        there.seam != here.seam || there.subject != here.subject || there.member != here.member)
        return;
    m_runtime->debugger()->setArmed(index, armed);
}

std::vector<emu::Breakpoint> EmulatorSession::liveBreakpoints() const {
    // The run's own list once there is one: it carries the hit counts and the
    // refusals, which the armed list cannot know.
    if (m_runtime != nullptr && m_runtime->debugger() != nullptr)
        return m_runtime->debugger()->breakpoints();
    return m_breakpoints;
}

void EmulatorSession::setDebugging(Debugging debugging) {
    if (m_debugging == debugging)
        return;
    m_debugging = debugging;
    emit debuggingChanged(debugging);
}

void EmulatorSession::sayDebuggerLines() {
    if (m_runtime == nullptr || m_runtime->debugger() == nullptr)
        return;
    const std::vector<std::string>& lines = m_runtime->debugger()->log();
    for (; m_debuggerLinesSaid < lines.size(); ++m_debuggerLinesSaid)
        emit logged(emu::LogLine{
            .level = emu::LogLine::Level::Info,
            .text = tr("debugger: %1").arg(QString::fromStdString(lines.at(m_debuggerLinesSaid)))});
}

EmulatorSession::~EmulatorSession() = default;

std::int64_t EmulatorSession::nowMs() const {
    if (m_set != nullptr)
        return m_set->nowMs(); // one clock for the whole set
    return m_runtime == nullptr ? 0 : m_runtime->bus().nowMs();
}

bool EmulatorSession::playScenario(const emu::CombatScript& script, const QString& sourceJson) {
    // Not while stopped inside Lua: a fight starts by sending events.
    if (m_inLua)
        return false;
    if (m_set != nullptr)
        return m_set->playScenario(script);
    return m_runtime != nullptr && m_runtime->playScenario(script, sourceJson);
}

// The world a run starts in, with the text it was parsed from beside it.
struct EmulatorSession::ChosenWorld {
    emu::WorldFixture world;
    // Empty unless a file was named: a journal embeds the fixture it ran
    // against, and the shipped default is the one every run has anyway.
    QString fixtureJson;
    QByteArray document;
    std::vector<emu::LogLine> messages;
};

struct EmulatorSession::Preparation {
    struct Peer {
        std::unique_ptr<io::Project> project;
        model::UIAddon* addon = nullptr;
    };
    static Peer load(const std::filesystem::path& file) {
        auto project = std::make_unique<io::Project>(file.parent_path());
        project->setGameResources(gameResourcesFor(file.parent_path()));
        auto* addon = dynamic_cast<model::UIAddon*>(project->load(file));
        return {.project = std::move(project), .addon = addon};
    }
    std::map<std::filesystem::path, Peer> peers;
    std::optional<ChosenWorld> world;
    std::optional<std::filesystem::path> folder;
    io::ClientInterface::Result resources;
    emu::PreparedSandbox sandbox;
};

void EmulatorSession::prepare(model::UIAddon& addon, const QStringList& peers,
                              PreparationOptions options, std::function<void()> launch) {
    if (!Tasks::current()) {
        launch();
        return;
    }
    const auto fixture = m_fixturePath.isEmpty()
                             ? QSettings().value(QStringLiteral("emu/worldFixture")).toString()
                             : m_fixturePath;
    const auto data = std::make_shared<Preparation>();
    const auto directory = addon.directory;
    const auto detached = std::make_shared<io::ProjectSnapshot>(io::Project(directory), addon);
    data->sandbox.source = &addon; // identity only, never dereferenced by a worker
    const auto start = [this, data, launch = std::move(launch)] {
        const QScopedValueRollback prepared(m_prepared, data);
        const QScopedValueRollback graph(emu::PreparedSandbox::current(), &data->sandbox);
        if (data->folder) {
            const io::ClientInterface::PreparedScope scope(*data->folder, data->resources);
            launch();
        } else {
            launch();
        }
    };
    schedule(
        this,
        {.title = tr("Loading client resources…"),
         .work =
             [data, detached, directory, fixture, peers, options,
              prepareClient = io::prepareClientForCurrentThread()](base::Job& job) {
                 data->sandbox.primary = emu::PreparedSandbox::buildAddon(
                     data->sandbox.graph, dynamic_cast<const model::UIAddon&>(*detached->root()));
                 if (job.canceled())
                     return;
                 // Warm the fallback even when the map UI was chosen.
                 static_cast<void>(gameResourcesFor(directory));
                 if (job.canceled())
                     return;
                 if (options.useClient)
                     data->folder = gameRootFor(directory);
                 if (data->folder)
                     data->resources = prepareClient(*data->folder);
                 if (!options.replay && !job.canceled()) {
                     job.report(tr("Preparing world…"));
                     data->world = readWorld(fixture, data->folder && data->resources.has_value());
                 }
                 int done = 0;
                 for (const auto& peer : peers) {
                     if (job.canceled())
                         return;
                     job.report(peer, done++, static_cast<int>(peers.size()));
                     const auto path = io::toPath(peer);
                     data->peers.emplace(path, Preparation::load(path));
                 }
             },
         .ready =
             [this, data, start] {
                 if (!data->folder || !data->resources) {
                     start();
                     return;
                 }
                 // The store now belongs to the GUI thread. Resolve only prewarmed
                 // descriptors here. The worker reads these immutable trees, never
                 // the store's lazy cache or QFile. The shared lease keeps them alive.
                 std::vector<std::pair<QString, const model::Widget*>> forms;
                 for (const auto name : io::ClientInterface::gameplayForms())
                     if (const auto* form = (*data->resources)->form(name))
                         forms.emplace_back(QString::fromUtf8(name), form);
                 schedule(this, {.title = tr("Loading client resources…"),
                                 .work =
                                     [data, forms = std::move(forms)](base::Job& job) {
                                         int done = 0;
                                         auto& sandbox = data->sandbox;
                                         for (const auto& [name, descriptor] : forms) {
                                             if (job.canceled())
                                                 return;
                                             job.report(name, done++,
                                                        static_cast<int>(forms.size()));
                                             sandbox.stock.emplace(descriptor,
                                                                   emu::PreparedSandbox::buildForm(
                                                                       sandbox.graph, *descriptor));
                                         }
                                     },
                                 .ready = start,
                                 .access = Access::Document});
             },
         .access = Access::Document});
}

EmulatorSession::ChosenWorld EmulatorSession::chooseWorld(const emu::RunOptions& options) {
    const auto fixture = m_fixturePath.isEmpty()
                             ? QSettings().value(QStringLiteral("emu/worldFixture")).toString()
                             : m_fixturePath;
    auto chosen =
        m_prepared && m_prepared->world
            ? std::move(*m_prepared->world)
            : readWorld(fixture, options.stockUi != io::StockUiSource::Map &&
                                     io::ClientInterface::open(options.gameRoot).has_value());
    m_worldDocument = chosen.document;
    for (const auto& message : chosen.messages)
        emit logged(message);
    return chosen;
}

EmulatorSession::ChosenWorld EmulatorSession::readWorld(const QString& fixturePath, bool client) {
    ChosenWorld chosen;
    emu::WorldFixture& world = chosen.world;
    QString& fixtureJson = chosen.fixtureJson;
    world = emu::WorldFixture::builtin();
    const bool classSelected = fixturePath.startsWith(u"class:");
    const bool defaultSelected = fixturePath.isEmpty() || fixturePath == u":/emu/world_default.json";
    if (classSelected || (defaultSelected && client)) {
        QByteArray bytes = classSelected ? emu::demoClassWorld(QStringView(fixturePath).sliced(6))
                                         : emu::demoClassWorld();
        if (auto parsed = emu::WorldFixture::fromJson(bytes)) {
            world = std::move(*parsed);
            fixtureJson = QString::fromUtf8(bytes);
            chosen.document = std::move(bytes);
        }
    } else if (!fixturePath.isEmpty()) {
        QFile file(fixturePath);
        if (!file.open(QIODevice::ReadOnly)) {
            chosen.messages.push_back(
                emu::LogLine{.level = emu::LogLine::Level::Warning,
                             .text = tr("cannot read the world fixture %1 — using the "
                                        "default world")
                                         .arg(fixturePath)});
        } else {
            const QByteArray bytes = emu::expandClassActionDocument(file.readAll());
            if (auto parsed = emu::WorldFixture::fromJson(bytes); !parsed) {
                chosen.messages.push_back(
                    emu::LogLine{.level = emu::LogLine::Level::Warning,
                                 .text = tr("world fixture %1: %2 — using the default world")
                                             .arg(fixturePath, parsed.error())});
            } else {
                world = std::move(*parsed);
                // The BYTES, not just the parsed world: a journal embeds its
                // fixture verbatim so a replay is of the same run
                // (addon_runtime.h says why), and the CLI has always done this.
                // Without it a journal saved from the dock replayed against
                // whatever fixture happened to be configured at playback time.
                fixtureJson = QString::fromUtf8(bytes);
                chosen.document = bytes;
                chosen.messages.push_back(
                    emu::LogLine{.level = emu::LogLine::Level::Info,
                                 .text = tr("world fixture: %1").arg(fixturePath)});
            }
        }
    }

    // The document this run's world came out of, kept so that saving the world
    // can EDIT it rather than regenerate it (world_document.h says why). With
    // no file chosen the run is in the shipped world, and that is a document
    // too -- the one whose comments make a saved copy readable.
    if (chosen.document.isEmpty())
        chosen.document = shippedWorldDocument();
    return chosen;
}

const emu::LoadReport& EmulatorSession::loadReport() const {
    if (m_set != nullptr && m_shownMember < m_set->members().size())
        return m_set->members().at(m_shownMember).load;
    return m_load;
}

emu::AddonRuntime* EmulatorSession::runtime() const {
    if (m_set == nullptr)
        return m_runtime.get();
    // The member the canvas is showing. A set holds several graphs and the
    // canvas draws one root, so "the run" downstream means "the run being
    // looked at" -- which is what every dock has always asked for.
    const std::vector<emu::AddonSet::Member>& members = m_set->members();
    return m_shownMember < members.size() ? members.at(m_shownMember).runtime.get() : nullptr;
}

std::size_t EmulatorSession::memberCount() const {
    return m_set != nullptr ? m_set->members().size() : (m_runtime != nullptr ? 1U : 0U);
}

QString EmulatorSession::memberName(std::size_t at) const {
    if (m_set == nullptr)
        return {};
    const std::vector<emu::AddonSet::Member>& members = m_set->members();
    return at < members.size() ? members.at(at).name : QString();
}

void EmulatorSession::showMember(std::size_t at) {
    if (m_inLua || m_set == nullptr || at >= m_set->members().size() || at == m_shownMember)
        return;
    cancelPointerGesture();
    if (auto* run = inputRuntime())
        run->clearCursor(emu::AddonRuntime::CursorExit::HoverOnly);
    m_shownMember = at;
    emit shownMemberChanged();
    // The docks also refresh their controls from the newly selected runtime.
    emit stateChanged(m_state);
}

emu::AddonRuntime* EmulatorSession::pointerRuntime() {
    if (m_pointerCancelPending && !m_inLua)
        cancelPointerGesture();
    return active() ? inputRuntime() : nullptr;
}

void EmulatorSession::cancelPointerGesture() {
    if (!active())
        return;
    m_pointerCancelPending = m_inLua;
    if (auto* run = inputRuntime())
        run->cancelPointerGesture();
}

render::TextContext EmulatorSession::shownTextContext() {
    const auto* run = runtime();
    if (run == nullptr)
        return {};
    // Strings and font registrations belong to this member for the run, not
    // to a visit to its tab. Only the effective CSS can change after load.
    auto& context = m_memberText[m_shownMember];
    if (!context) {
        context = std::make_unique<render::TextContext>(
            contextFromAddon(run->sandboxAddon(), &run->styles().effective()));
        context->runtimeValue = run->textHook();
        context->runtimeLines = run->linesHook();
        context->runtimeFormat = run->formatHook();
    } else {
        context->styles = run->styles().effective();
    }
    return *context;
}

QString EmulatorSession::logSource() const {
    if (m_set)
        return m_set->emitter();
    return m_runtime ? m_runtime->addonSysName() : QString{};
}

std::vector<EmulatorSession::Crossing> EmulatorSession::crossings() const {
    std::vector<Crossing> out;
    if (m_set == nullptr)
        return out;
    for (const emu::AddonSet::Crossing& one : m_set->crossings())
        out.push_back(Crossing{.event = one.event,
                               .from = one.from,
                               .to = one.to,
                               .times = one.times,
                               .latest = one.latest});
    return out;
}

// Several addons in one world. The peers are loaded here rather than handed in
// already open, because their projects have to outlive the run and the session
// is what the run belongs to.
bool EmulatorSession::startTogether(model::UIAddon& primary,
                                    const std::vector<std::filesystem::path>& peers) {
    if (busy()) {
        emit failed(tr("Resume or stop the debugger before starting another run."));
        return false;
    }
    stop();
    ++m_runGeneration;
    m_lastProfile.reset();
    emu::RunOptions options;
    options.commonScriptsDir = commonScriptsDir(primary);
    options.luaMode.requested = m_luaEncoding;
    options.spellInputPolicy = m_spellInputPolicy;
    options.stockUi = stockUiSource();
    options.gameRoot = gameRootFor(primary.directory).value_or(std::filesystem::path{});
    ChosenWorld chosen = chooseWorld(options);

    m_set = emu::AddonSet::create(std::move(chosen.world), [this](const emu::LogLine& line) {
        emit logged(line);
    });
    if (m_set == nullptr) {
        emit failed(tr("cannot make the run: no Lua state to hold what crosses between "
                       "the addons"));
        return false;
    }

    m_set->enablePreviews();
    m_gameTextures = gameTexturesFor(primary.directory);
    options.clipPolicy = clipPolicyFor(m_clipFidelity);
    options.fixtureJson = chosen.fixtureJson;
    options.gameTexture = resolverOver(m_gameTextures.get());
    const std::expected<emu::LoadReport, QString> first = m_set->add(primary, options);
    if (!first.has_value()) {
        emit failed(first.error());
        // Nothing runs, so nothing of a run is kept: stop() would not come
        // back for these, finding the session already stopped.
        m_set.reset();
        m_gameTextures.reset();
        return false;
    }
    if (!first->setupError.isEmpty()) {
        emit failed(first->setupError);
        m_set.reset();
        m_gameTextures.reset();
        return false;
    }
    m_load = *first;
    m_runCursors = makeRunCursors(primary.directory);

    for (const std::filesystem::path& descriptor : peers) {
        auto [project, addon] = m_prepared && m_prepared->peers.contains(descriptor)
                                    ? std::move(m_prepared->peers.at(descriptor))
                                    : Preparation::load(descriptor);
        if (addon == nullptr) {
            emit logged(emu::LogLine{.level = emu::LogLine::Level::Warning,
                                     .text = tr("cannot open %1")
                                                 .arg(io::toQString(descriptor))});
            continue;
        }
        // Each peer has its own VM and its own per-project encoding.
        const auto key = addonSettingsKey(project.get(), QLatin1StringView("emuLuaEncoding"));
        options.luaMode.requested = emu::explicitEncoding(QSettings().value(key).toString());
        if (const std::expected<emu::LoadReport, QString> added = m_set->add(*addon, options);
            !added.has_value()) {
            emit logged(emu::LogLine{.level = emu::LogLine::Level::Warning,
                                     .text = tr("cannot run %1: %2")
                                                 .arg(io::toQString(descriptor), added.error())});
            continue;
        }
        // Kept only for members that actually arrived: a project whose addon is
        // not in the set holds a graph nothing points at.
        m_peerProjects.push_back(std::move(project));
    }
    m_set->seal();
    // Every member, not only the primary, and only once they are all in: an
    // event delivered to the addon nobody is looking at is still an event the
    // run fired.
    for (const emu::AddonSet::Member& member : m_set->members()) {
        watchRuntime(*member.runtime);
        if (!member.load.mixedEncodingFiles.isEmpty())
            emit logged(emu::LogLine{
                .level = emu::LogLine::Level::Warning,
                .text = member.name + QStringLiteral(" — ") +
                        tr("Possible mixed Lua encodings in %1")
                            .arg(member.load.mixedEncodingFiles.join(QStringLiteral(", ")))});
    }
    m_shownMember = 0;
    // One window for the whole set, as in the CLI: every member lays out in it.
    applyStartWindow();
    // The three that name ONE run, said rather than half-done: a profile and a
    // debugger are armed with the runtime they measure, and a journal is a
    // record of one graph. The CLI refuses them outright next to --together;
    // here the run is what somebody asked for, so the run happens and what it
    // will not carry is named.
    if (m_profiling == Profiling::On || m_debugging == Debugging::On)
        emit logged(emu::LogLine{
            .level = emu::LogLine::Level::Warning,
            .text = tr("a set is not measured or debugged as one run — the profile, the "
                       "debugger and the journal answer for a single addon")});
    setState(State::Running);
    m_timer->start();
    emit logged(emu::LogLine{
        .level = emu::LogLine::Level::Info,
        .text = tr("%1 addon(s) in one world").arg(m_set->members().size())});
    return true;
}

bool EmulatorSession::start(model::UIAddon& addon) {
    if (const std::expected<void, QString> launched = launch(addon, nullptr); !launched) {
        emit failed(launched.error());
        return false;
    }
    return true;
}

std::expected<void, QString> EmulatorSession::launch(model::UIAddon& addon,
                                                     const emu::InputJournal* replaying) {
    if (busy())
        return std::unexpected(tr("Resume or stop the debugger before starting another run."));
    emu::RunOptions options{
        .commonScriptsDir = commonScriptsDir(addon),
        .stockUi = stockUiSource(),
        .gameRoot = gameRootFor(addon.directory).value_or(std::filesystem::path{}),
        .clipPolicy = clipPolicyFor(m_clipFidelity),
        .profile = m_profiling == Profiling::On ? emu::ProfileMode::Count : emu::ProfileMode::Off,
        .profileDetail =
            m_profiling == Profiling::On ? emu::CallDetail::Functions : emu::CallDetail::Off,
        .breakpoints = m_breakpoints,
        .luaMode = {.requested = m_luaEncoding},
        .spellInputPolicy = m_spellInputPolicy};
    // A replay stands where the recorded run stood -- its world, the window it
    // began in, its CoreScripts folder -- whatever the dock has chosen since:
    // replayed into another world it would be a different run under the same
    // name. Decided before anything is stopped or created, so a journal no
    // replay can honour is refused with the run the dock already had still
    // running, and nothing half-built behind it.
    std::vector<QString> remarks;
    if (replaying != nullptr) {
        auto applied = emu::applyJournalHeader(replaying->header(), options);
        if (!applied)
            return std::unexpected(applied.error());
        remarks = std::move(*applied);
    }

    stop();
    ++m_runGeneration;
    m_lastProfile.reset(); // a new run's numbers, not the old run's
    if (replaying == nullptr) {
        ChosenWorld chosen = chooseWorld(options);
        options.world = std::move(chosen.world);
        options.fixtureJson = std::move(chosen.fixtureJson);
    } else {
        // The dock's world has no say in a replay, so it is not read at all.
        for (const QString& remark : remarks)
            emit logged(emu::LogLine{.level = emu::LogLine::Level::Warning, .text = remark});
        // "Save world" edits the document the run's world came out of.
        m_worldDocument =
            options.fixtureJson.isEmpty() ? shippedWorldDocument() : options.fixtureJson.toUtf8();
    }

    auto runtime = emu::AddonRuntime::create([this](const emu::LogLine& line) {
        emit logged(line);
    });
    if (!runtime)
        return std::unexpected(runtime.error());
    m_runtime = std::move(*runtime);
    watchRuntime(*m_runtime);

    const std::filesystem::path& common = options.commonScriptsDir;
    // Which environment this addon is about to get, said up front. The
    // descriptor decides: the client loads its CoreScripts only for an addon
    // that asked (useCommonScripts), and most published addons do not -- so
    // "no common scripts" is the normal case, not a misconfiguration. It is
    // still worth a warning when the addon DID ask and the folder is missing,
    // because such an addon dies on its first TWidget line.
    const bool wants = addon.userAddonInfo.useCommonScripts.value_or(false);
    emit logged(emu::LogLine{
        .level = wants && common.empty() ? emu::LogLine::Level::Warning
                                         : emu::LogLine::Level::Info,
        .text = !wants ? tr("the addon does not ask for the client's CoreScripts "
                            "(useCommonScripts) — running against the native API layer, "
                            "as the game does")
                : common.empty()
                    ? tr("the addon asks for the client's CoreScripts but none are configured "
                         "(Emulator ▸ Common Scripts Folder…)")
                    : tr("common scripts: %1").arg(io::toQString(common))});
    // Following calls as well as ticks: the dock's table is read to find the
    // dear FUNCTION, and the cost of the second hook was measured on the corpus
    // (ModernUI, 120 frames) as being inside the noise of the run itself.
    //
    // The debugger goes up with the run for the same reason the profile does:
    // an addon's top-level code is the first thing anybody wants to stop in,
    // and by the time loadAddon returns it has already run.
    m_front = m_debugging == Debugging::On ? std::make_unique<Front>(*this) : nullptr;
    m_gameTextures = gameTexturesFor(addon.directory);
    m_runCursors = makeRunCursors(addon.directory);
    options.debugFront = m_front.get();
    options.gameTexture = resolverOver(m_gameTextures.get());
    m_load = m_runtime->loadAddon(addon, options);
    if (!m_load.setupError.isEmpty()) {
        const QString message = m_load.setupError;
        m_runtime.reset();
        m_gameTextures.reset();
        m_front.reset();
        return std::unexpected(message);
    }
    if (!m_load.mixedEncodingFiles.isEmpty())
        emit logged(
            emu::LogLine{.level = emu::LogLine::Level::Warning,
                         .text = tr("Possible mixed Lua encodings in %1")
                                     .arg(m_load.mixedEncodingFiles.join(QStringLiteral(", ")))});
    if (m_load.widgetsUnshared > 0)
        emit logged(emu::LogLine{
            .level = emu::LogLine::Level::Info,
            .text = tr("%1 widget(s) referenced from more than one parent were given their own "
                       "instance, as the game does")
                        .arg(m_load.widgetsUnshared)});
    if (!m_load.errors.empty())
        emit scriptErrors(m_load.errors);
    // An addon whose root form starts hidden draws nothing until a script shows
    // it, and a blank canvas reads as a broken emulator rather than as a
    // faithful one. Say it once, and name the way out.
    if (const model::Widget* const form = m_runtime->sandboxForm();
        form != nullptr && !render::effectiveFlag(*form, &model::Widget::Visible, render::WhenUnset::On))
        emit logged(emu::LogLine{
            .level = emu::LogLine::Level::Info,
            .text = tr("the addon's main form starts hidden, so a run draws nothing until a "
                       "script shows it — tick “Show hidden” to see it anyway")});
    // A replay starts in the window its journal recorded, and replays the
    // resizes that followed; only a fresh run is put into the chosen one.
    if (replaying == nullptr)
        applyStartWindow();
    // A script that failed to load is reported, not fatal: the client runs the
    // rest of the addon too, and seeing the half that works is the point.
    setState(State::Running);
    m_timer->start();
    emit advanced(nowMs());
    return {};
}

QByteArray EmulatorSession::journalText() const {
    // A set has no ONE journal: every member records its own, and a replay
    // reproduces a single run against a single graph. Offering one member's
    // journal as "the run's" would be offering a record of something that did
    // not happen -- the CLI refuses --record with --together for this reason.
    if (m_set != nullptr)
        return {};
    return m_runtime == nullptr ? QByteArray() : m_runtime->journal().toText();
}

bool EmulatorSession::startReplay(model::UIAddon& addon, const QByteArray& journal, QString& why) {
    const std::expected<emu::InputJournal, QString> read = emu::InputJournal::fromText(journal);
    if (!read.has_value()) {
        why = read.error();
        return false;
    }
    if (const std::expected<void, QString> launched = launch(addon, &*read); !launched) {
        why = launched.error();
        return false;
    }
    // Paused BEFORE the journal is applied, not after: the clock must not add
    // steps of its own between the ones the journal describes, or the replay
    // would be the journal plus whatever the timer managed to slip in. Not
    // through pause(): that also takes the cursor off the canvas and writes it
    // down, and a run launched a moment ago never had it there -- the journal
    // kept after the replay would open with a cursor-off the recorded run never
    // had, and stop being the journal that was replayed.
    m_timer->stop();
    setState(State::Paused);
    m_runtime->replay(*read);
    static_cast<void>(m_runtime->takeClientCommand());
    emit advanced(nowMs());
    return true;
}

void EmulatorSession::stop() {
    if (m_state == State::Broken) {
        // The addon's frames are on the C++ stack. Destroying the runtime here
        // would free the graph they are standing on, so the run is torn down
        // the only way that is safe: the debugger raises, Lua unwinds, and the
        // deferred stop in awaitCommand does this properly a moment later.
        resumeWith(emu::DebugCommand::StopRun);
        return;
    }
    // Resume hooks run before the Lua frame has returned to its caller.
    if (m_inLua) {
        m_command = emu::DebugCommand::StopRun;
        return;
    }
    if (m_state == State::Stopped && m_runtime == nullptr)
        return;
    m_pointerCancelPending = false;
    m_timer->stop();
    // The profile is folded BEFORE the runtime goes: it lives in the profiler
    // the runtime owns, and a Profile tab refreshed after Stop would otherwise
    // find nothing where a full table had just been.
    if (m_runtime != nullptr && m_runtime->profiler() != nullptr)
        m_lastProfile = emu::collectPerf(*m_runtime->profiler());
    sayDebuggerLines();
    m_debuggerLinesSaid = 0;
    // The runtime owns the sandbox graph the canvas is pointed at, so the
    // window must have taken the canvas back before this returns; stateChanged
    // is emitted first for exactly that reason.
    setState(State::Stopped);
    m_front.reset();
    m_memberText.clear();
    m_runtime.reset();
    // The set before the projects: a member's widgets are its project's, and
    // the set is what points at them.
    m_set.reset();
    m_peerProjects.clear();
    // Last: every runtime above pointed into it.
    m_gameTextures.reset();
    m_runCursors.reset();
    m_shownMember = 0;
}

std::unique_ptr<RunCursors> EmulatorSession::makeRunCursors(const std::filesystem::path& addonDir) {
    // A client cursor that is there but does not read is said once, with the
    // reason: the canvas then shows a system pointer, and without the line
    // nobody would know it is not the client's.
    return std::make_unique<RunCursors>(gameResourcesFor(addonDir), [this](const QString& why) {
        emit logged(emu::LogLine{.level = emu::LogLine::Level::Warning, .text = why});
    });
}

std::optional<QCursor> EmulatorSession::runCursor() {
    const emu::AddonRuntime* const run = runtime();
    if (run == nullptr || m_runCursors == nullptr)
        return std::nullopt;
    const QString alias = emu::cursorAlias(run->vm());
    if (alias.isEmpty())
        return std::nullopt;
    return m_runCursors->cursorFor(alias);
}

void EmulatorSession::pause() {
    if (m_state != State::Running)
        return;
    m_timer->stop();
    // The cursor stops belonging to the addon here, so whatever it was hovering
    // hears that it lost it -- otherwise a paused run keeps a tooltip up that
    // nothing will ever take down.
    if (m_runtime != nullptr)
        m_runtime->clearCursor(emu::AddonRuntime::CursorExit::HoverOnly);
    setState(State::Paused);
}

void EmulatorSession::resume() {
    if (m_state != State::Paused)
        return;
    m_timer->start();
    setState(State::Running);
}

void EmulatorSession::stepFrame() {
    if (m_state == State::Stopped || m_inLua)
        return;
    advance(kFrameMs);
}

void EmulatorSession::exerciseAll() {
    if (m_state == State::Stopped || m_inLua || m_runtime == nullptr)
        return;
    const emu::AddonRuntime::ExerciseReport report = m_runtime->exerciseAll();
    emit logged(emu::LogLine{
        .level = emu::LogLine::Level::Info,
        .text = tr("exercised %1 declared reaction(s): %2 delivered, %3 inert, %4 skipped")
                    .arg(report.declared)
                    .arg(report.delivered)
                    .arg(report.inert)
                    .arg(report.skipped)});
    // The names, not the counts, are what an author can act on: one cloned
    // template can account for hundreds of declarations.
    for (const std::string& name : report.inertNames)
        emit logged(emu::LogLine{
            .level = emu::LogLine::Level::Warning,
            .text = tr("nobody listens to reaction: %1").arg(QString::fromStdString(name))});
    // The pass moved virtual time and very likely the graph with it.
    drainErrors();
    drainEvents();
    emit advanced(nowMs());
}

void EmulatorSession::watchRuntime(emu::AddonRuntime& runtime) {
    // A dock reaction can load a sheet while paused, with no advanced() and
    // no canvas input. Defer and coalesce paints; no Lua state or member
    // pointer escapes into the callback, even across Stop or a member switch.
    runtime.setStyleObserver([this] {
        if (m_styleRefreshQueued)
            return;
        m_styleRefreshQueued = true;
        QTimer::singleShot(0, this, [this] {
            m_styleRefreshQueued = false;
            if (active())
                emit stylesChanged();
        });
    });
    // Only Event seams: the hook is called `emulator.eventFired`, and a hook
    // that also fired for script loads and frame handlers would be a name that
    // lies. The other four kinds reach a plugin through the debugger, which is
    // where somebody who wants them is already looking.
    runtime.vm().setSeamObserver([this](emu::SiteKind kind, std::string_view subject) {
        if (kind != emu::SiteKind::Event || m_firedEvents.size() >= kMaxFiredEvents)
            return;
        m_firedEvents.append(
            QString::fromUtf8(subject.data(), static_cast<qsizetype>(subject.size())));
    });
}

void EmulatorSession::drainEvents() {
    if (m_firedEvents.isEmpty())
        return;
    emit eventsFired(std::exchange(m_firedEvents, QStringList{}));
}

void EmulatorSession::setClipFidelity(ClipFidelity fidelity) {
    if (m_clipFidelity == fidelity)
        return;
    m_clipFidelity = fidelity;
    const auto policy = clipPolicyFor(fidelity);
    if (m_set != nullptr) {
        for (const auto& member : m_set->members())
            member.runtime->layout().setClipPolicy(policy);
    } else if (m_runtime != nullptr) {
        m_runtime->layout().setClipPolicy(policy);
    }
    emit clipFidelityChanged(fidelity);
}

void EmulatorSession::setVisibilityFidelity(VisibilityFidelity fidelity) {
    if (m_visibilityFidelity == fidelity)
        return;
    m_visibilityFidelity = fidelity;
    // Nothing to tell the runtime: a hidden widget already takes no input and
    // answers no cursor (SandboxLayout::isShown), and it keeps its rectangle
    // either way, because a script routinely places a window before showing it.
    // This setting reaches the canvas and stops there.
    emit visibilityFidelityChanged(fidelity);
}

void EmulatorSession::evaluate(const QString& source) {
    auto* const run = runtime();
    if (m_state == State::Stopped || run == nullptr || source.trimmed().isEmpty())
        return;
    if (m_inLua) {
        // Stopped inside Lua: a chunk of its own would run in the state the
        // stopped frames are holding. The line is asked the way a watch is --
        // in the frame being looked at, through the debugger's own environment
        // -- and answered here rather than dropped without a word.
        emu::Debugger* const debugger = run->debugger();
        if (m_state != State::Broken || debugger == nullptr)
            return;
        const emu::Variable answer =
            debugger->evaluate(m_inspectedFrame, source.trimmed().toStdString());
        emit logged(emu::LogLine{
            .level = emu::LogLine::Level::Info,
            .text = tr("> %1  (frame %2)").arg(source.trimmed()).arg(m_inspectedFrame)});
        emit logged(emu::LogLine{.level = emu::LogLine::Level::Info,
                                 .text = QString::fromStdString(answer.value)});
        return;
    }
    emit logged(emu::LogLine{.level = emu::LogLine::Level::Info,
                             .text = QStringLiteral("> %1").arg(source.trimmed())});

    // Tried as an expression first, then as a statement; measured, watched and
    // journalled. All of that lives in the runtime, because a replay has to be
    // able to run the same line -- see AddonRuntime::evaluate.
    if (const std::optional<emu::ScriptError> failed = run->evaluate(source))
        emit logged(emu::LogLine{.level = emu::LogLine::Level::Error, .text = failed->message});
    // A console line can move the graph as surely as a handler can.
    emit advanced(nowMs());
}

void EmulatorSession::sendChatLine(const QString& line) {
    // Not while stopped inside Lua, for the same reason evaluate() is not: the
    // event would run handlers in the state the stopped frames are holding.
    if (m_state == State::Stopped || m_inLua || line.trimmed().isEmpty())
        return;
    emit logged(emu::LogLine{.level = emu::LogLine::Level::Info,
                             .text = QStringLiteral("chat> %1").arg(line)});
    if (m_set != nullptr)
        m_set->sendChatLine(line);
    else if (m_runtime != nullptr)
        m_runtime->sendChatLine(line);
    emit advanced(nowMs());
}

void EmulatorSession::resizeScreen(int width, int height) {
    if (m_state == State::Stopped || m_inLua)
        return;
    const auto realWidth = static_cast<float>(width);
    const auto realHeight = static_cast<float>(height);
    if (m_set != nullptr)
        for (const emu::AddonSet::Member& member : m_set->members())
            member.runtime->resizeScreen(realWidth, realHeight);
    else if (m_runtime != nullptr)
        m_runtime->resizeScreen(realWidth, realHeight);
    emit screenResized();
    emit advanced(nowMs());
}

void EmulatorSession::setStartWindow(std::optional<QSize> chosen) {
    if (chosen.has_value() &&
        !emu::ScreenGeometry::isWindowSize(static_cast<float>(chosen->width()),
                                           static_cast<float>(chosen->height())))
        return;
    if (chosen == m_startWindow)
        return;
    m_startWindow = chosen;
    emit startWindowChanged();
}

void EmulatorSession::chooseStartWindow(std::optional<QSize> chosen) {
    setStartWindow(chosen);
    const QSize window = resolvedStartWindow();
    resizeScreen(window.width(), window.height()); // no-op when stopped
}

void EmulatorSession::setMonitorSize(QSize physical) {
    if (physical == m_monitor)
        return;
    m_monitor = physical;
    // Only "Auto" reads the monitor, but its label names what it resolves to.
    emit startWindowChanged();
}

QSize EmulatorSession::autoStartWindow() const {
    const emu::ScreenGeometry::WindowSize window = emu::ScreenGeometry::startWindowFor(
        static_cast<float>(m_monitor.width()), static_cast<float>(m_monitor.height()));
    // Whole pixels by construction: the clamp returns one of its integral inputs.
    return {static_cast<int>(window.width), static_cast<int>(window.height)};
}

void EmulatorSession::applyStartWindow() {
    const QSize window = resolvedStartWindow();
    emit logged(emu::LogLine{.level = emu::LogLine::Level::Info,
                             .text = (m_startWindow.has_value()
                                          ? tr("game window %1×%2")
                                          : tr("game window %1×%2 (Auto — from the monitor)"))
                                         .arg(window.width())
                                         .arg(window.height())});
    // A run is born one-to-one at the reference size; any other window is the
    // player's window being that size, which is a resize -- the same step
    // `--screen` takes, and the journal records it as one.
    if (window == QSize(static_cast<int>(emu::SandboxLayout::kDefaultScreenWidth),
                        static_cast<int>(emu::SandboxLayout::kDefaultScreenHeight)))
        return;
    const auto realWidth = static_cast<float>(window.width());
    const auto realHeight = static_cast<float>(window.height());
    if (m_set != nullptr)
        for (const emu::AddonSet::Member& member : m_set->members())
            member.runtime->resizeScreen(realWidth, realHeight);
    else if (m_runtime != nullptr)
        m_runtime->resizeScreen(realWidth, realHeight);
}

emu::ChunkStatus EmulatorSession::consoleChunkStatus(const QString& source) const {
    const auto* const run = runtime();
    return run != nullptr ? run->consoleChunkStatus(source) : emu::ChunkStatus::Complete;
}

std::optional<emu::PerfReport> EmulatorSession::profile() const {
    if (m_runtime == nullptr || m_runtime->profiler() == nullptr)
        return m_lastProfile;
    return emu::collectPerf(*m_runtime->profiler());
}

void EmulatorSession::note(const QString& text) {
    if (text.isEmpty())
        return;
    emit logged(emu::LogLine{.level = emu::LogLine::Level::Warning, .text = text});
}

void EmulatorSession::stepSecond() {
    if (m_state == State::Stopped || m_inLua)
        return;
    // Frame by frame rather than one big jump: a frame handler that animates
    // must see the same sequence of small steps it would see live.
    //
    // The loop also has to be able to give up half way. A breakpoint inside one
    // of these frames stops the run, and when the person resumes with "stop",
    // the remaining frames must not be delivered to a run that is being torn
    // down -- so every pass asks whether there is still a run to step.
    for (std::int64_t elapsed = 0; elapsed < kSecondMs && m_state != State::Stopped;
         elapsed += kFrameMs)
        advance(std::min(kFrameMs, kSecondMs - elapsed));
}

void EmulatorSession::setSpeed(double factor) {
    m_speed = std::clamp(factor, kMinSpeed, kMaxSpeed);
}

void EmulatorSession::advance(std::int64_t elapsedMs) {
    // The guard that makes the nested loop safe. While a stop is open the
    // window keeps running, and its timer keeps firing -- a tick delivered
    // then would step the run from inside one of its own handlers.
    if ((m_runtime == nullptr && m_set == nullptr) || m_inLua)
        return;
    const auto scaled = static_cast<std::int64_t>(std::lround(
        static_cast<double>(elapsedMs) * m_speed));
    const std::int64_t step = std::max<std::int64_t>(scaled, 1);
    // ONE step for the set, not one per member: the set advances its world and
    // its fight once and then walks the members, so stepping each of them here
    // would play the clock N times.
    if (m_set != nullptr)
        m_set->step(step);
    else
        m_runtime->step(step);
    drainErrors();
    drainEvents();
    emit advanced(nowMs());
}

void EmulatorSession::drainErrors() {
    // Every member, not just the one on screen: an addon nobody is looking at
    // still raises, and its errors are the ones a set exists to find.
    std::vector<emu::ScriptError> errors;
    if (m_set != nullptr) {
        for (const emu::AddonSet::Member& member : m_set->members()) {
            std::vector<emu::ScriptError> mine = member.runtime->takeHandlerErrors();
            errors.insert(errors.end(), std::make_move_iterator(mine.begin()),
                          std::make_move_iterator(mine.end()));
        }
    } else if (m_runtime != nullptr) {
        errors = m_runtime->takeHandlerErrors();
    }
    if (!errors.empty())
        emit scriptErrors(errors);
}

void EmulatorSession::setState(State state) {
    if (m_state == state)
        return;
    // An invariant of this class, not of anything an addon can reach: every
    // caller is one of the transitions drawn beside the enum.
    AOUI_EXPECTS(canTransition(m_state, state));
    m_state = state;
    emit stateChanged(m_state);
}

} // namespace aoui::app
