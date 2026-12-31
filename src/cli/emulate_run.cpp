#include "cli/emulate_run.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <iostream> // the debugger's interactive front reads its commands from stdin
#include <memory>
#include <optional>
#include <string> // std::getline, for the same front
#include <type_traits>
#include <utility>
#include <vector>

#include <QByteArrayView>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <QTextStream>

#include "app/EmulatorSession.h"
#include "app/PluginService.h"
#include "app/runtime_layout.h"
#include "base/fs_util.h"
#include "cli/common.h"
#include "emu/addon_runtime.h"
#include "emu/addon_set.h"
#include "emu/api_coverage.h"
#include "emu/class_action_presets.h"
#include "emu/combat_director.h"
#include "emu/combat_script.h"
#include "emu/config_json.h"
#include "emu/debug_report.h"
#include "emu/debugger.h"
#include "emu/esc_sequence.h"
#include "emu/frame_test.h"
#include "emu/host_common.h"
#include "emu/input_journal.h"
#include "emu/load_report.h"
#include "emu/lua_mode.h"
#include "emu/lua_vm.h"
#include "emu/perf_report.h"
#include "emu/profiler.h"
#include "emu/report_labels.h"
#include "emu/run_report.h"
#include "emu/session_config.h"
#include "emu/texture_ids.h"
#include "emu/world_fixture.h"
#include "io/client_interface.h"
#include "io/game_texture_source.h"
#include "io/project.h"
#include "render/addon_context.h"
#include "render/canvas_style.h"
#include "render/layout.h"
#include "render/offscreen.h"
#include "render/scene_build.h"
#include "render/text.h"

namespace aoui::cli {

namespace fs = std::filesystem;

namespace {

// Answers a stop from the terminal -- or, when nobody asked for that, from
// nobody at all.
//
// The second half is not a convenience. A gate runs with stdin closed, and a
// front that waited for a command there would hang for ever; so the interactive
// half is opt-in (--debug-interactive) and the default records every stop and
// carries on. That also happens to be exactly what a batch session wants: a
// trace of every place the run went, with the stack at each of them.
class TerminalFront final : public aoui::emu::DebugFront {
public:
    TerminalFront(QTextStream& out, DebugInteractive interactive, int stopLimit)
        : out_(&out), interactive_(interactive), stopLimit_(stopLimit) {}

    aoui::emu::DebugCommand awaitCommand(const aoui::emu::StopEvent& stop) override {
        announce(stop);
        if (stop.index >= stopLimit_) {
            *out_ << "  (stop limit " << stopLimit_ << " reached: tearing the run down)\n";
            out_->flush();
            return aoui::emu::DebugCommand::StopRun;
        }
        if (interactive_ == DebugInteractive::No)
            return aoui::emu::DebugCommand::Continue;
        return ask(stop);
    }

private:
    void announce(const aoui::emu::StopEvent& stop) const {
        *out_ << "\n-- stop " << stop.index << ": "
              << aoui::emu::stopReasonLabel(stop.reason);
        if (!stop.detail.empty())
            *out_ << " (" << QString::fromStdString(stop.detail) << ")";
        *out_ << " at " << stop.virtualMs << " ms\n";
        printFrames(stop);
        out_->flush();
    }

    void printFrames(const aoui::emu::StopEvent& stop) const {
        for (const aoui::emu::StackFrame& frame : stop.frames) {
            *out_ << "   " << QString::fromStdString(frame.chunk) << ":" << frame.line;
            if (!frame.name.empty())
                *out_ << " in " << QString::fromStdString(frame.name);
            *out_ << "\n";
            for (const aoui::emu::Variable& local : frame.locals)
                *out_ << "      " << QString::fromStdString(local.name) << " = "
                      << QString::fromStdString(local.value) << "\n";
        }
    }

    [[nodiscard]] aoui::emu::DebugCommand ask(const aoui::emu::StopEvent& stop) {
        while (true) {
            *out_ << "(debug) ";
            out_->flush();
            std::string typed;
            if (!std::getline(std::cin, typed))
                return aoui::emu::DebugCommand::Continue; // input ended: let it run
            if (!QByteArrayView(typed).isValidUtf8()) {
                *out_ << "  Invalid UTF-8 in debugger command\n";
                continue;
            }
            const QString line = QString::fromStdString(typed).trimmed();
            if (line == QLatin1String("c") || line == QLatin1String("continue"))
                return aoui::emu::DebugCommand::Continue;
            if (line == QLatin1String("s") || line == QLatin1String("step"))
                return aoui::emu::DebugCommand::StepInto;
            if (line == QLatin1String("n") || line == QLatin1String("next"))
                return aoui::emu::DebugCommand::StepOver;
            if (line == QLatin1String("f") || line == QLatin1String("finish"))
                return aoui::emu::DebugCommand::StepOut;
            if (line == QLatin1String("q") || line == QLatin1String("quit"))
                return aoui::emu::DebugCommand::StopRun;
            if (line == QLatin1String("bt")) {
                printFrames(stop);
                continue;
            }
            if (line.startsWith(QLatin1String("p ")) && stop.debugger != nullptr) {
                const aoui::emu::Variable value =
                    stop.debugger->evaluate(0, line.mid(2).trimmed().toStdString());
                *out_ << "  " << QString::fromStdString(value.value) << "\n";
                continue;
            }
            *out_ << "  c continue | s step in | n step over | f step out | bt | p <expr> | q\n";
        }
    }

    QTextStream* out_ = nullptr;
    DebugInteractive interactive_ = DebugInteractive::No;
    std::int64_t stopLimit_ = 0;
};

// A seam's name as --break-seam spells it, from the same table the reports
// print: one spelling, so a person can copy what a profile showed them.
[[nodiscard]] std::optional<aoui::emu::SiteKind> seamFrom(const QString& name) {
    return aoui::emu::siteKindFrom(name);
}

} // namespace

// Reads every --break* out of the command line, in order, attaching a
// --break-if or a --log-point to the one it follows. Answers with the exit code
// instead when the line is bad input.
//
// Walked rather than asked for by name because breakpoints REPEAT: "stop here
// and here" is the ordinary request, and the option() helper of
// cli/emulate_cli.cpp answers with one value.
[[nodiscard]] std::expected<std::vector<aoui::emu::Breakpoint>, int>
readBreakpoints(const QStringList& args, QTextStream& err) {
    std::vector<aoui::emu::Breakpoint> out;
    // Each flag that takes a value steps over it: a logpoint whose text happens
    // to read "--break-error" is a text, not a second breakpoint.
    for (qsizetype at = 0; at < args.size(); ++at) {
        const QString& flag = args.at(at);
        const QString value = args.value(at + 1); // by value: value() answers with a temporary
        if (flag == QLatin1String("--break")) {
            const qsizetype colon = value.lastIndexOf(u':');
            bool ok = false;
            const int line = colon < 0 ? 0 : value.mid(colon + 1).toInt(&ok);
            if (colon <= 0 || !ok || line <= 0) {
                err << "--break wants <file:line>, got " << value << "\n";
                return std::unexpected(kBadInputExit);
            }
            out.push_back(
                aoui::emu::Breakpoint::onLine(value.left(colon).toStdString(), line));
            ++at;
        } else if (flag == QLatin1String("--break-seam")) {
            const qsizetype colon = value.indexOf(u':');
            const std::optional<aoui::emu::SiteKind> kind =
                seamFrom(colon < 0 ? value : value.left(colon));
            if (!kind) {
                err << "--break-seam wants <kind[:subject]> where kind is one of script, event, "
                       "reaction, delayed, frame, console; got "
                    << value << "\n";
                return std::unexpected(kBadInputExit);
            }
            out.push_back(aoui::emu::Breakpoint::onSeam(
                *kind, colon < 0 ? std::string{} : value.mid(colon + 1).toStdString()));
            ++at;
        } else if (flag == QLatin1String("--break-api")) {
            if (value.isEmpty() || value.startsWith(QLatin1String("--"))) {
                err << "--break-api wants a documented name, e.g. avatar.GetId\n";
                return std::unexpected(kBadInputExit);
            }
            out.push_back(aoui::emu::Breakpoint::onApi(value.toStdString()));
            ++at;
        } else if (flag == QLatin1String("--break-error")) {
            out.push_back(aoui::emu::Breakpoint::onError());
        } else if (flag == QLatin1String("--break-if") || flag == QLatin1String("--log-point")) {
            if (out.empty()) {
                err << flag << " belongs to the --break* before it, and there is none\n";
                return std::unexpected(kBadInputExit);
            }
            if (flag == QLatin1String("--break-if"))
                out.back().condition = value.toStdString();
            else
                out.back().logMessage = value.toStdString();
            ++at;
        }
    }
    return out;
}

namespace {

// Where an error came from matters more than the message: the call stack
// is what names the addon's own function behind a failure raised inside the
// client's shared scripts.
void printScriptError(QTextStream& out, EmulateSettings::Output output, const char* kind,
                      const aoui::emu::ScriptError& error, int count = 1) {
    if (output != EmulateSettings::Output::Human)
        return;
    out << "error [" << kind << "] " << QString::fromStdString(error.chunk);
    if (error.line > 0) // 0 = raised elsewhere; the stack below says where
        out << ":" << error.line;
    out << ": " << error.message;
    // A handler that raises on every second timer raises once per second,
    // and the transcript used to say so eighty times over.
    if (count > 1)
        out << "  (raised " << count << " times)";
    out << "\n";
    const QStringList frames = error.traceback.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& frame : frames)
        out << "    " << frame.trimmed() << "\n";
}

// What the runtime is told about this run. `front` is borrowed by the debugger
// for as long as the run lasts.
[[nodiscard]] aoui::emu::RunOptions runOptionsFor(const EmulateSettings& settings,
                                                  aoui::io::GameTextureSource* gameTextures,
                                                  TerminalFront& front) {
    aoui::emu::RunOptions options;
    options.commonScriptsDir = settings.commonScriptsDir;
    options.world = settings.world;
    options.fixtureJson = settings.fixtureJson;
    if (settings.startScreen.has_value()) {
        options.screenWidth = static_cast<float>(settings.startScreen->width());
        options.screenHeight = static_cast<float>(settings.startScreen->height());
    }
    options.luaMode = settings.luaMode;
    options.spellInputPolicy = settings.spellInputPolicy;
    options.stockPolicy = settings.stockPolicy;
    options.stockUi = settings.stockUi;
    options.expectedStockUi = settings.expectedStockUi;
    options.profile = settings.profile;
    options.profileTicks = settings.profileTicks;
    options.profileDetail = settings.profileDetail;
    if (!settings.testFile.isEmpty()) {
        options.profile = emu::ProfileMode::Count;
        options.profileDetail = emu::CallDetail::Functions;
    }
    options.gameTexture = resolverOver(gameTextures);
    if (settings.debug == aoui::emu::DebugMode::On) {
        options.debugFront = &front;
        options.breakpoints = settings.breakpoints;
    }
    return options;
}

void useDefaultStockWorld(aoui::emu::RunOptions& options, const EmulateSettings& settings) {
    using namespace aoui;
    if (settings.replay || !options.fixtureJson.isEmpty() || options.stockUi == io::StockUiSource::Map ||
        !io::ClientInterface::open(options.gameRoot))
        return;
    const auto json = emu::demoClassWorld();
    if (auto parsed = emu::WorldFixture::fromJson(json)) {
        options.world = std::move(*parsed);
        options.fixtureJson = QString::fromUtf8(json);
    }
}

// Starts the written fight and puts the run in its window. False when the run
// has no fight to play the scenario in, which is bad input.
//
// The fight starts before the first frame: its own timeline counts from
// zero, so a step at 0 ms happens on the first tick rather than before it.
// Neither goes with a replay (the flags refuse it): the journal carries its
// own fight and its own resizes.
[[nodiscard]] bool startFightAndWindow(aoui::emu::AddonRuntime& runtime,
                                       const EmulateSettings& settings) {
    if (settings.scenario.has_value() &&
        !runtime.playScenario(*settings.scenario, settings.scenarioJson)) {
        std::fputs("--scenario: the run has no fight of its own to play it in\n", stderr);
        return false;
    }
    if (settings.screen.has_value())
        runtime.resizeScreen(static_cast<float>(settings.screen->width()),
                             static_cast<float>(settings.screen->height()));
    return true;
}

struct FrameChecks {
    QJsonArray frames;
    QJsonArray issues;
    bool seenModal = false;

    void inspect(emu::AddonRuntime& runtime, const EmulateSettings& settings, int frame) {
        if (!settings.checkFrames)
            return;
        const auto check = app::validate::checkRuntimeLayout(runtime, settings.modal);
        seenModal |= check.modalShown;
        frames.append(QJsonObject{{QStringLiteral("frame"), frame},
                                  {QStringLiteral("escLocks"), runtime.heldEscLocks()},
                                  {QStringLiteral("modalShown"), check.modalShown},
                                  {QStringLiteral("checked"), check.checked}});
        for (const auto& issue : check.issues)
            issues.append(QJsonObject{{QStringLiteral("frame"), frame},
                                      {QStringLiteral("category"), issue.category},
                                      {QStringLiteral("widget"), issue.target},
                                      {QStringLiteral("message"), issue.message}});
    }

    [[nodiscard]] QJsonObject finish(const EmulateSettings& settings, QTextStream& out) {
        if (!settings.modal.isEmpty() && !seenModal)
            issues.append(QJsonObject{
                {QStringLiteral("widget"), settings.modal},
                {QStringLiteral("message"), QStringLiteral("Modal never became visible")}});
        if (settings.output == EmulateSettings::Output::Human) {
            for (const auto& issue : issues) {
                const auto row = issue.toObject();
                out << "frame " << row.value(QStringLiteral("frame")).toInt(-1) << " "
                    << row.value(QStringLiteral("widget")).toString() << " "
                    << row.value(QStringLiteral("message")).toString() << "\n";
            }
            out << frames.size() << " frames checked, " << issues.size() << " layout issues\n";
        }
        return {{QStringLiteral("frames"), frames},
                {QStringLiteral("issues"), issues},
                {QStringLiteral("modal"), settings.modal}};
    }
};

void failureCapture(emu::AddonRuntime& runtime, const QString& path) {
    const auto* root = runtime.screenRoot();
    if (!root || path.isEmpty())
        return;
    const auto& screen = runtime.layout();
    const float scale = screen.geometry().pixelsPerUnit();
    render::LayoutOptions options;
    options.run = runtime.canvasHooks();
    options.visibilityPolicy = render::LayoutOptions::VisibilityPolicy::Honour;
    options.clipPolicy = screen.clipPolicy();
    options.pixelScale = screen.pixelScale();
    const auto layout =
        render::layoutWidget(*root, screen.screenWidth(), screen.screenHeight(), options);
    auto context = render::contextFromAddon(runtime.sandboxAddon());
    context.runtimeValue = runtime.textHook();
    context.runtimeLines = runtime.linesHook();
    context.runtimeFormat = runtime.formatHook();
    const QSize size(qRound(screen.geometry().realWidth), qRound(screen.geometry().realHeight));
    render::OffscreenRenderer renderer;
    QImage image;
    if (renderer.valid()) {
        renderer.setTextContext(context);
        image = renderer.render(layout, size, render::Wireframe::Hidden);
    }
    if (image.isNull()) {
        // With no GL backend, preserve labels and geometry in a diagnostic image.
        image = QImage(size, QImage::Format_ARGB32);
        image.fill(Qt::darkGray);
        QPainter paint(&image);
        paint.scale(double{scale}, double{scale});
        const auto bounds = [](const render::Rect& r) {
            return QRectF(double{r.x}, double{r.y}, double{r.w}, double{r.h});
        };
        paint.setPen(Qt::gray);
        for (const auto& pick : layout.picks)
            paint.drawRect(bounds(pick.rect));
        for (const auto& item : layout.draws.texts()) {
            const auto text = render::resolveTextFor(*item.widget, context, item.rect, options);
            if (!text.valid)
                continue;
            const auto& r = item.rect;
            const auto glyphs =
                render::rasterizeTextImage(text, qRound(std::clamp(r.w * scale, 1.F, 4096.F)),
                                           qRound(std::clamp(r.h * scale, 1.F, 4096.F)), scale);
            paint.drawImage(bounds(r), glyphs);
        }
    }
    if (!image.save(path, "PNG"))
        std::fputs("Could not save failure screenshot\n", stderr);
}

// The run itself: the journal's steps, or so many frames.
[[nodiscard]] std::optional<aoui::emu::TestReport>
driveRun(aoui::emu::AddonRuntime& runtime, const EmulateSettings& settings, FrameChecks& checks) {
    if (settings.replay) {
        runtime.replay(*settings.replay);
        return std::nullopt;
    }
    std::optional<aoui::emu::FrameTest> test;
    bool captured = false;
    const auto runStage = [&](int frame) {
        if (test && !test->runFrame(frame) && !captured) {
            failureCapture(runtime, settings.failureScreenshot);
            captured = true;
        }
    };
    if (!settings.testFile.isEmpty()) {
        test.emplace(runtime, settings.testFile, settings.testSource);
        runStage(0);
    }
    checks.inspect(runtime, settings, 0);
    for (int frame = 0; frame < settings.ticks; ++frame) {
        runtime.step(aoui::app::EmulatorSession::kFrameMs);
        runStage(frame + 1);
        checks.inspect(runtime, settings, frame + 1);
    }
    if (test) {
        auto report = std::move(*test).finish();
        if (!captured && !report.passed())
            failureCapture(runtime, settings.failureScreenshot);
        return report;
    }
    return std::nullopt;
}

void collectLayout(aoui::emu::AddonRuntime& runtime, aoui::emu::RunReport& report,
                   const EmulateSettings& settings, QTextStream& out) {
    const auto check = app::validate::checkRuntimeLayout(runtime);
    const auto& screen = runtime.layout().geometry();
    QJsonArray issues;
    for (const auto& issue : check.issues) {
        issues.append(QJsonObject{{QStringLiteral("category"), issue.category},
                                  {QStringLiteral("widget"), issue.target},
                                  {QStringLiteral("message"), issue.message}});
        if (settings.output == EmulateSettings::Output::Human)
            out << report.addon << " [" << issue.category << "] " << issue.message << "\n";
    }
    report.layoutCheck = QJsonObject{
        {QStringLiteral("checked"), check.checked},
        {QStringLiteral("width"), static_cast<double>(screen.realWidth)},
        {QStringLiteral("height"), static_cast<double>(screen.realHeight)},
        {QStringLiteral("virtualWidth"), static_cast<double>(screen.fullVirtualWidth())},
        {QStringLiteral("virtualHeight"), static_cast<double>(screen.fullVirtualHeight())},
        {QStringLiteral("issues"), issues}};
    if (settings.output == EmulateSettings::Output::Human)
        out << report.addon << ": checked " << check.checked << " buttons, " << issues.size()
            << " layout issues\n";
}

// Collected after the exercise pass, never before: poking the reactions is
// what makes an addon reach for the parts of the world a plain run never
// touches, and those are exactly the gaps worth counting.
[[nodiscard]] aoui::emu::RunReport
reportOf(const aoui::emu::AddonRuntime& runtime, const aoui::emu::LoadReport& load,
         const aoui::model::UIAddon& addon, const fs::path& rootFile,
         const EmulateSettings& settings,
         const aoui::emu::AddonRuntime::ExerciseReport& exercised) {
    aoui::emu::RunReport report = aoui::emu::collectReport(runtime, load);
    report.addon = QString::fromStdString(addon.Name);
    report.path = aoui::io::toQString(rootFile);
    report.virtualMs = runtime.bus().nowMs();
    if (const aoui::emu::CombatDirector* const combat = runtime.combat();
        combat != nullptr && !combat->script().steps.empty()) {
        report.scenario = combat->script().name;
        report.scenarioSteps = static_cast<int>(combat->script().steps.size());
        report.scenarioDone = static_cast<int>(combat->done());
    }
    if (settings.exercise == EmulateSettings::Exercise::Yes) {
        report.exercised = true;
        report.exercise = exercised;
    }
    return report;
}

// --record: the run's inputs, for a replay to be given.
void writeJournal(const aoui::emu::AddonRuntime& runtime, const EmulateSettings& settings,
                  QTextStream& out) {
    if (settings.recordTo.isEmpty())
        return;
    QFile file(settings.recordTo);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        out << "cannot write journal " << settings.recordTo << "\n";
    else
        file.write(runtime.journal().toText());
}

// What a person watching the run is told when it ends.
void printLuaMode(QTextStream& out, const emu::RunReport& report) {
    out << report.addon << ": Lua " << emu::encodingName(report.luaMode.effective) << " (requested "
        << emu::encodingName(report.luaMode.requested) << "), spell input "
        << emu::spellPolicyName(report.spellInputPolicy) << "\n";
    if (!report.mixedEncodingFiles.isEmpty())
        out << "warning: possible mixed Lua source encodings: "
            << report.mixedEncodingFiles.join(QStringLiteral(", ")) << "\n";
}

void printHumanSummary(QTextStream& out, const aoui::emu::RunReport& report,
                       const aoui::emu::AddonRuntime::ExerciseReport& exercised) {
    printLuaMode(out, report);
    if (report.exercised) {
        out << "exercised " << exercised.declared
            << " declared reaction(s): " << exercised.delivered << " delivered, " << exercised.inert
            << " inert, " << exercised.skipped << " skipped\n";
        // The pass reaches windows a player could not have opened, and an
        // addon is entitled to assume its own window is open. Saying so
        // here is what stops the reader hunting for a bug that is not one.
        if (exercised.offScreen > 0)
            out << "  " << exercised.offScreen << " of them on widgets that were not on screen"
                << (exercised.offScreenErrors > 0
                        ? QStringLiteral(", and %1 of the errors below come from those")
                              .arg(exercised.offScreenErrors)
                        : QString())
                << "\n";
        for (const std::string& name : exercised.inertNames)
            out << "  nobody listens to reaction: " << QString::fromStdString(name) << "\n";
    }
    for (const aoui::emu::FoldedError& folded : report.handlerErrors)
        printScriptError(out, EmulateSettings::Output::Human, "handler", folded.error,
                         folded.count);
    out << report.widgetsShown << " of " << report.widgetsInGraph
        << " widget(s) on screen, as the game would draw them\n";
    // Neither is an error of the addon's or a gap of the emulator's, and
    // both are invisible otherwise: a handler nothing will ever call, and
    // an icon that draws as an empty square.
    if (!report.undocumentedEvents.empty()) {
        QStringList names;
        for (const QString& name : report.undocumentedEvents)
            names << name;
        out << "handler(s) on " << report.undocumentedEvents.size()
            << " event(s) no documentation names: " << names.join(QStringLiteral(", ")) << "\n";
    }
    if (report.texturesWithoutPicture > 0)
        out << report.texturesWithoutPicture
            << " texture id(s) handed out with no picture behind them\n";
    // Distinct first, because that is the number of things to go and fix;
    // the total is there so a run that raised the same line a hundred times
    // does not read like a quiet one.
    const auto raised = [](const std::vector<aoui::emu::FoldedError>& errors) {
        int total = 0;
        for (const aoui::emu::FoldedError& folded : errors)
            total += folded.count;
        return total;
    };
    out << report.scriptsRun << " script(s) run, " << report.loadErrors.size() << " load error(s), "
        << report.handlerErrors.size() << " handler error(s)"
        << (raised(report.handlerErrors) > static_cast<int>(report.handlerErrors.size())
                ? QStringLiteral(" (%1 raised in all)").arg(raised(report.handlerErrors))
                : QString())
        << "\n";
}

// What the run cost when someone asked, and where it was stopped when someone
// was watching: each its own document beside the report in `outcome`.
void collectInstruments(const aoui::emu::AddonRuntime& runtime, const EmulateSettings& settings,
                        QTextStream& out, RunOutcome& outcome) {
    const bool human = settings.output == EmulateSettings::Output::Human;
    if (const aoui::emu::Profiler* const profiler = runtime.profiler();
        profiler != nullptr && settings.profile != emu::ProfileMode::Off) {
        aoui::emu::PerfReport profile = aoui::emu::collectPerf(*profiler);
        profile.addon = outcome.report.addon;
        profile.path = outcome.report.path;
        if (human)
            out << profile.toText(settings.profileTop);
        outcome.profile = std::move(profile);
    }
    if (const aoui::emu::Debugger* const debugger = runtime.debugger(); debugger != nullptr) {
        aoui::emu::DebugReport watched = aoui::emu::collectDebug(*debugger);
        watched.addon = outcome.report.addon;
        watched.path = outcome.report.path;
        // The report is about the run, and the debugger is only one of the two
        // doors into it: a replayed console line touched it as well.
        watched.touchedTheRun = runtime.touchedTheRun();
        if (human)
            out << watched.toText();
        outcome.debug = std::move(watched);
    }
}

struct LoginState {
    QString avatar;
    bool track = false;
    QJsonObject data, before;

    [[nodiscard]] bool prepare(emu::AddonRuntime& runtime, model::UIAddon& addon,
                               const EmulateSettings& settings, emu::RunOptions& options,
                               const QStringList& args) {
        avatar = settings.character.isEmpty() ? options.world.avatar.name : settings.character;
        const auto firstAvatar =
            settings.previousCharacter.isEmpty() ? avatar : settings.previousCharacter;
        track = settings.relogin.has_value() || settings.replaySettings.has_value() ||
                !settings.configIn.isEmpty() || !settings.configOut.isEmpty();
        if (settings.replaySettings)
            data = *settings.replaySettings;
        if (!settings.configIn.isEmpty()) {
            constexpr qint64 kSettingsLimit = qint64{16} * 1024 * 1024;
            QFile input(settings.configIn);
            if (!input.open(QIODevice::ReadOnly) || input.size() > kSettingsLimit) {
                std::fputs("Cannot read settings or input larger than 16 MiB\n", stderr);
                return false;
            }
            const auto parsed = emu::parseSettings(input.readAll());
            if (!parsed) {
                std::fputs((parsed.error().toUtf8() + '\n').constData(), stderr);
                return false;
            }
            data = *parsed;
        }
        const auto failed = [](const QString& why) {
            if (!why.isEmpty())
                std::fputs((why.toUtf8() + '\n').constData(), stderr);
            return !why.isEmpty();
        };
        options.world.avatar.name = avatar;
        if (settings.relogin) {
            // The first runtime borrows resources owned by the previous project.
            std::unique_ptr<QTemporaryDir> scratch;
            std::unique_ptr<io::Project> previous;
            auto first = emu::AddonRuntime::create({});
            if (!first)
                return false;
            auto initial = options;
            initial.debugFront = nullptr;
            initial.profile = emu::ProfileMode::Off;
            initial.profileDetail = emu::CallDetail::Off;
            initial.world.avatar.name = firstAvatar;
            auto* old = &addon;
            if (!settings.previousAddon.isEmpty()) {
                QTextStream diagnostics(stderr);
                const auto file = resolveAddonArg(settings.previousAddon, scratch, diagnostics);
                if (!file)
                    return false;
                previous = std::make_unique<io::Project>(file->parent_path());
                previous->setGameResources(cliGameResources(args, file->parent_path()));
                old = dynamic_cast<model::UIAddon*>(previous->load(*file));
                if (!old)
                    return false;
            }
            if (failed(emu::restoreSettings((*first)->vm().state(), data, firstAvatar)))
                return false;
            const auto login = (*first)->loadAddon(*old, initial);
            if (!login.ok() || !login.setupError.isEmpty()) {
                std::fputs("relogin: initial addon load failed\n", stderr);
                return false;
            }
            for (int i = 0; i < *settings.relogin; ++i)
                (*first)->step(app::EmulatorSession::kFrameMs);
            if (!(*first)->handlerErrors().empty()) {
                std::fputs("relogin: initial handler failed\n", stderr);
                return false;
            }
            if (failed(emu::transferConfig((*first)->vm().state(), runtime.vm().state(), data,
                                           firstAvatar, avatar)))
                return false;
        } else if (track && failed(emu::restoreSettings(runtime.vm().state(), data, avatar))) {
            return false;
        }
        before = data;
        return true;
    }

    // Only the active character participates in replay. In particular, do not
    // copy unrelated characters' configuration into a diagnostic snapshot.
    [[nodiscard]] QJsonObject snapshotSettings() const {
        QJsonObject seed;
        if (before.contains(QStringLiteral("global")))
            seed.insert(QStringLiteral("global"), before.value(QStringLiteral("global")));
        const auto sections = before.value(QStringLiteral("avatars")).toObject().value(avatar);
        if (!sections.isUndefined())
            seed.insert(QStringLiteral("avatars"), QJsonObject{{avatar, sections}});
        return seed;
    }

    [[nodiscard]] bool collect(emu::AddonRuntime& runtime, emu::RunReport& report) {
        if (!track)
            return true;
        if (const auto error = emu::saveSettings(runtime.vm().state(), data, avatar);
            !error.isEmpty()) {
            std::fputs((error.toUtf8() + '\n').constData(), stderr);
            return false;
        }
        report.configDiff = emu::compareSettings(before, data);
        return true;
    }

    [[nodiscard]] bool write(const QString& path) const {
        QSaveFile file(path);
        const auto bytes = QJsonDocument(data).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
            !file.commit()) {
            std::fputs("Cannot save settings\n", stderr);
            return false;
        }
        return true;
    }
};

} // namespace

// Runs one addon and reports it. Nullopt means the addon could not be opened
// at all, which is bad input rather than a failing addon.
//
// The owners stay here, in this order: the project before the game's textures,
// those before the runtime, the debugger's front after it -- each is destroyed
// after whatever borrows it.
std::optional<RunOutcome> emulateOne(const fs::path& rootFile, const EmulateSettings& settings,
                                     const QStringList& args, QTextStream& out) {
    const bool human = settings.output == EmulateSettings::Output::Human;
    aoui::io::Project project{rootFile.parent_path()};
    project.setGameResources(cliGameResources(args, rootFile.parent_path()));
    auto* const addon = dynamic_cast<aoui::model::UIAddon*>(project.load(rootFile));
    if (addon == nullptr)
        return std::nullopt;
    // Before the runtime, so it is destroyed after it.
    const std::unique_ptr<aoui::io::GameTextureSource> gameTextures =
        cliGameTextures(args, rootFile.parent_path());

    auto runtime = aoui::emu::AddonRuntime::create([&out, human](const aoui::emu::LogLine& line) {
        if (!human)
            return;
        // if/else and not one ternary: a conditional over string literals has
        // an ARRAY lvalue for its composite type, and the decay of THAT is not
        // the string-literal decay the bounds profile lets through.
        const char* tag = "log   ";
        if (line.level == aoui::emu::LogLine::Level::Error)
            tag = "error ";
        else if (line.level == aoui::emu::LogLine::Level::Warning)
            tag = "warn  ";
        out << tag << line.text << "\n";
    });
    if (!runtime)
        return std::nullopt;

    // Outlives the run on purpose: the debugger borrows it, and the first stop
    // can happen while the addon's first script is still loading.
    TerminalFront front{out, settings.interactive, settings.stopLimit};

    aoui::emu::RunOptions options = runOptionsFor(settings, gameTextures.get(), front);
    if (project.gameResources())
        options.gameRoot = project.gameResources()->root();
    useDefaultStockWorld(options, settings);
    if (options.commonScriptsDir.empty() && !options.gameRoot.empty() &&
        !args.contains(QStringLiteral("--replay")))
        options.commonScriptsDir = aoui::io::GameResources::commonScriptsIn(options.gameRoot).value_or(fs::path{});
    LoginState login;
    if (!login.prepare(**runtime, *addon, settings, options, args))
        return std::nullopt;
    const aoui::emu::LoadReport load = (*runtime)->loadAddon(*addon, options);
    for (const aoui::emu::ScriptError& error : load.errors)
        printScriptError(out, settings.output, "script", error);

    if (!load.setupError.isEmpty()) {
        if (!human)
            std::fputs((load.setupError.toUtf8() + '\n').constData(), stderr);
        return std::nullopt;
    }
    if (!startFightAndWindow(**runtime, settings))
        return std::nullopt;
    FrameChecks checks;
    auto test = driveRun(**runtime, settings, checks);

    aoui::emu::AddonRuntime::ExerciseReport exercised;
    if (settings.exercise == EmulateSettings::Exercise::Yes)
        exercised = (*runtime)->exerciseAll();

    aoui::emu::RunReport report = reportOf(**runtime, load, *addon, rootFile, settings, exercised);
    report.test = std::move(test);
    if (!login.collect(**runtime, report))
        return std::nullopt;
    if (settings.checkFrames)
        report.layoutCheck = checks.finish(settings, out);
    else if (args.contains(QStringLiteral("--check-layout")))
        collectLayout(**runtime, report, settings, out);
    if (human && report.test) {
        out << "test " << report.test->file << "\n";
        if (report.test->loadError)
            printScriptError(out, settings.output, "test", *report.test->loadError);
        for (const auto& stage : report.test->stages) {
            out << "  frame " << stage.frame;
            if (!stage.reached)
                out << " not reached (--ticks " << settings.ticks << ")\n";
            else if (stage.error) {
                out << " failed\n";
                printScriptError(out, settings.output, "test", *stage.error);
            } else
                out << " passed\n";
        }
    }
    if (!settings.snapshot.isEmpty()) {
        QJsonArray log;
        for (const auto& line : (*runtime)->transcript())
            log.append(line.text);
        QJsonObject snapshot{
            {QStringLiteral("report"), report.toJson()},
            {QStringLiteral("arguments"), QJsonArray::fromStringList(args)},
            {QStringLiteral("log"), log},
            {QStringLiteral("journal"), QString::fromUtf8((*runtime)->journal().toText())}};
        if (login.track)
            snapshot.insert(QStringLiteral("initialSettings"), login.snapshotSettings());
        if (login.track || !settings.character.isEmpty())
            snapshot.insert(QStringLiteral("character"), login.avatar);
        if (!settings.testFile.isEmpty())
            snapshot.insert(QStringLiteral("testBase64"),
                            QString::fromLatin1(settings.testSource.toBase64()));
        QSaveFile file(settings.snapshot);
        const auto bytes = QJsonDocument(snapshot).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
            !file.commit()) {
            std::fputs(("snapshot: " + file.errorString().toUtf8() + '\n').constData(), stderr);
            return std::nullopt;
        }
    }
    // Commit only after all Lua stages, layout checks and snapshot writes
    // succeeded. In-place migrations must leave the input intact on failure.
    if (!settings.configOut.isEmpty() && report.exitCode() == 0 && report.scriptsMissing == 0 &&
        !login.write(settings.configOut))
        return std::nullopt;
    writeJournal(**runtime, settings, out);
    if (human)
        printHumanSummary(out, report, exercised);

    RunOutcome outcome{.report = std::move(report), .profile = std::nullopt, .debug = std::nullopt};
    collectInstruments(**runtime, settings, out, outcome);
    return outcome;
}

// Runs SEVERAL addons in one world, as a player has several installed.
//
// Not a loop over emulateOne: the point is everything they share -- one world,
// one clock, one fight, and an audience for common.SendUserModsEvent that is
// somebody other than the sender. A loop would give N runs that merely looked
// alike, which is exactly what --corpus already does.
//
// Deliberately narrower than the single-addon path: no journal, no profile, no
// debugger. Each of those names ONE run in its report, and answering "which of
// the four" is a question the report shapes have not been asked yet.
[[nodiscard]] QJsonObject emulateTogether(const std::vector<fs::path>& descriptors,
                                          const EmulateSettings& settings, const QStringList& args,
                                          QTextStream& out) {
    const bool human = settings.output == EmulateSettings::Output::Human;
    // One source for the whole set, and before it, so it outlives every member.
    const std::unique_ptr<aoui::io::GameTextureSource> gameTextures =
        descriptors.empty() ? nullptr : cliGameTextures(args, descriptors.front().parent_path());
    aoui::emu::RunOptions options;
    options.world = settings.world;
    options.commonScriptsDir = settings.commonScriptsDir;
    options.fixtureJson = settings.fixtureJson;
    options.luaMode = settings.luaMode;
    options.spellInputPolicy = settings.spellInputPolicy;
    options.stockPolicy = settings.stockPolicy;
    options.stockUi = settings.stockUi;
    options.expectedStockUi = settings.expectedStockUi;
    options.gameTexture = resolverOver(gameTextures.get());
    if (!descriptors.empty())
        if (const auto resources = cliGameResources(args, descriptors.front().parent_path()))
            options.gameRoot = resources->root();
    useDefaultStockWorld(options, settings);
    auto set = aoui::emu::AddonSet::create(std::move(options.world),
                                           [&out, human](const aoui::emu::LogLine& line) {
                                               if (human && !line.text.isEmpty())
                                                   out << "  " << line.text << "\n";
                                           });
    QJsonArray failures;
    const auto fail = [&](const QString& message) {
        failures.append(message);
        if (human)
            out << message << "\n";
    };
    if (set == nullptr) {
        fail(QStringLiteral("cannot create shared Lua state"));
        return {{QStringLiteral("exitCode"), kBadInputExit}, {QStringLiteral("errors"), failures}};
    }

    // The projects outlive the run: an addon's widgets are the project's, and
    // the set holds them until the last member is gone.
    std::vector<std::unique_ptr<aoui::io::Project>> projects;
    // NB no list of load reports beside this one: every member carries its own
    // (AddonSet::Member::load), and a second copy walked in step with members()
    // is a second thing that can fall out of step with it.
    std::vector<fs::path> loaded;
    for (const fs::path& descriptor : descriptors) {
        auto project = std::make_unique<aoui::io::Project>(descriptor.parent_path());
        project->setGameResources(cliGameResources(args, descriptor.parent_path()));
        auto* const addon = dynamic_cast<aoui::model::UIAddon*>(project->load(descriptor));
        if (addon == nullptr) {
            fail(QStringLiteral("failed to load %1").arg(aoui::io::toQString(descriptor)));
            continue;
        }
        if (human)
            out << "== " << aoui::io::toQString(descriptor) << "\n";
        // `loaded` is read positionally against set->members(), so a member that
        // did not arrive must not leave an entry in it -- every addon after it
        // would then be reported under somebody else's name.
        const std::expected<aoui::emu::LoadReport, QString> load = set->add(*addon, options);
        if (!load.has_value()) {
            fail(QStringLiteral("cannot run %1: %2")
                     .arg(aoui::io::toQString(descriptor), load.error()));
            continue;
        }
        if (!load->setupError.isEmpty()) {
            fail(load->setupError);
            return {{QStringLiteral("exitCode"), kBadInputExit},
                    {QStringLiteral("errors"), failures}};
        }
        loaded.push_back(descriptor);
        projects.push_back(std::move(project));
    }
    set->seal();
    // A set nobody joined has no world to fight in; the refusals above already
    // named why, and the run goes on to report that empty set.
    if (settings.scenario.has_value() && !set->playScenario(*settings.scenario))
        std::fputs("--scenario: no addon joined the set, so there is no fight\n", stderr);
    // One window for the whole set: every member lays out in it.
    if (settings.screen.has_value())
        for (const aoui::emu::AddonSet::Member& member : set->members())
            member.runtime->resizeScreen(static_cast<float>(settings.screen->width()),
                                         static_cast<float>(settings.screen->height()));
    for (int frame = 0; frame < settings.ticks; ++frame)
        set->step(aoui::app::EmulatorSession::kFrameMs);

    int exitCode = failures.isEmpty() ? 0 : kBadInputExit;
    QJsonArray reports;
    for (std::size_t at = 0; at < set->members().size(); ++at) {
        const aoui::emu::AddonSet::Member& member = set->members().at(at);
        aoui::emu::RunReport report = aoui::emu::collectReport(*member.runtime, member.load);
        report.addon = member.name;
        report.path = aoui::io::toQString(loaded.at(at));
        report.virtualMs = member.runtime->bus().nowMs();
        if (settings.exercise == EmulateSettings::Exercise::Yes) {
            report.exercised = true;
            report.exercise = member.runtime->exerciseAll();
            // Re-read after the pass, for the same reason the single run does:
            // poking the reactions is what reaches the parts of the world a
            // plain run never touches.
            const aoui::emu::RunReport after =
                aoui::emu::collectReport(*member.runtime, member.load);
            report.handlerErrors = after.handlerErrors;
            report.unimplemented = after.unimplemented;
            report.standIns = after.standIns;
            report.stockForms = after.stockForms;
            report.undocumentedEvents = after.undocumentedEvents;
            report.texturesWithoutPicture = after.texturesWithoutPicture;
        }
        if (args.contains(QStringLiteral("--check-layout")))
            collectLayout(*member.runtime, report, settings, out);
        const int status = report.scriptsMissing != 0 ? 1 : report.exitCode();
        exitCode = std::max(exitCode, status);
        if (human && status != 0)
            out << member.name << " failed (" << report.scriptsMissing << " missing scripts, "
                << report.loadErrors.size() << " load errors, " << report.handlerErrors.size()
                << " handler errors)\n";
        if (settings.output == EmulateSettings::Output::Human)
            printLuaMode(out, report);
        auto json = report.toJson();
        json.insert(QStringLiteral("exitCode"), status);
        reports.append(json);
    }
    QJsonArray crossings;
    for (const aoui::emu::AddonSet::Crossing& crossing : set->crossings())
        crossings.append(QJsonObject{{QStringLiteral("event"), crossing.event},
                                     {QStringLiteral("from"), crossing.from},
                                     {QStringLiteral("to"), crossing.to},
                                     {QStringLiteral("times"), crossing.times}});
    if (human) {
        out << "\n== what crossed between them ==\n";
        if (set->crossings().empty())
            out << "  nothing: no addon sent an event to the others\n";
        for (const aoui::emu::AddonSet::Crossing& crossing : set->crossings())
            out << QStringLiteral("  %1: %2 -> %3, %4 time(s)\n")
                       .arg(crossing.event, crossing.from, crossing.to)
                       .arg(crossing.times);
    }
    return QJsonObject{{QStringLiteral("exitCode"), exitCode},
                       {QStringLiteral("errors"), failures},
                       {QStringLiteral("addons"), reports},
                       {QStringLiteral("crossings"), crossings}};
}

} // namespace aoui::cli
