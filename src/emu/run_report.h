#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "emu/addon_runtime.h"
#include "emu/frame_test.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/lua_mode.h"
#include "emu/lua_vm.h"
#include "emu/sandbox_layout.h"
#include "emu/spell_input.h"
#include "io/cur.h"
#include "model/widget.h"
#include "render/inherit.h"

// What a run amounted to, as data rather than as prose.
//
// The human transcript is the right thing for a person watching a run, and the
// wrong thing for everything else: an addon's CI wants to compare two runs, and
// a milestone wants to know whether the list of gaps got shorter. Both were
// reduced to grepping English sentences, which also meant the sentences could
// never be translated. The kinds and subjects a LogLine now carries are what
// this reads, so the prose stays free to change and to be localised.
namespace aoui::emu {

// One distinct error, and how many times the run raised it.
//
// A handler that raises on every EVENT_SECOND_TIMER raises eighty times in a
// forty-second raid run, and the report used to print eighty lines. That is one
// finding with a number, not eighty findings: the fold is what makes two runs
// diffable at all, because otherwise a run one tick longer differs from its
// predecessor in every repetition. The traceback kept is the FIRST one -- they
// are the same stack by construction, and keeping the last would make the field
// depend on how long the run went on.
struct FoldedError {
    ScriptError error;
    int count = 1;
};

namespace detail {

// Folds by (chunk, line, message) and keeps first-seen order. Order is part of
// the report: the first error is the one that usually explains the rest.
[[nodiscard]] inline std::vector<FoldedError> foldErrors(const std::vector<ScriptError>& raised) {
    std::vector<FoldedError> folded;
    folded.reserve(raised.size());
    for (const ScriptError& error : raised) {
        const auto same = std::ranges::find_if(folded, [&error](const FoldedError& seen) {
            return seen.error.chunk == error.chunk && seen.error.line == error.line
                   && seen.error.message == error.message;
        });
        if (same == folded.end())
            folded.push_back(FoldedError{.error = error, .count = 1});
        else
            ++same->count;
    }
    return folded;
}

} // namespace detail

// One run's outcome. Deliberately flat: it is a report, not a model.
struct RunReport {
    LuaMode luaMode{};
    SpellInputPolicy spellInputPolicy = SpellInputPolicy::Compatible;
    QStringList mixedEncodingFiles{};
    QString addon;    // the descriptor's Name
    QString path;     // the descriptor's path on disk
    int scriptsRun = 0;
    int scriptsMissing = 0;
    std::int64_t virtualMs = 0;
    // Folded: see FoldedError. `count` is how often the run raised that exact
    // error, so the tally below and the list can disagree in length and both be
    // right.
    std::vector<FoldedError> loadErrors;
    std::vector<FoldedError> handlerErrors;
    // Distinct subjects, sorted: what the emulator has no model for, and what
    // it answered with a stand-in. Sorted so two runs can be diffed at all.
    std::vector<QString> unimplemented;
    std::vector<QString> standIns;
    // The client's OWN addons this run reached into, and which the map of the
    // client's interface knew (stock_interface.h). Kept apart from standIns on
    // purpose: a stand-in that stands where the client really has a widget is
    // not a guess, and counting the two together would leave the list of
    // guesses unable to reach zero however much of the client gets mapped.
    std::vector<QString> stockForms;
    // EVENT_* names the addon subscribed to that no doc knows and no script of
    // this run sent: a handler nothing will ever call, in the game as here.
    // Sorted. Not a gap of the emulator's and not an error either -- the name
    // may be real and undocumented -- so it never touches the exit code.
    std::vector<QString> undocumentedEvents;
    // How many distinct texture ids the addon was handed with no picture
    // behind them (texture_ids.h): each one draws as an empty square.
    int texturesWithoutPicture = 0;
    // How many personal-event claims the addon holds at the end of the run.
    // Zero for an addon that watches only the avatar and its target (the stock
    // interface already claims those); anything else means it asked.
    int personalClaims = 0;
    // The fight that was played, if any, and how much of it got to happen: a
    // run cut short by --ticks did not see the end of its own scenario, and a
    // report that hid that would be comparing two different fights.
    QString scenario;
    int scenarioSteps = 0;
    int scenarioDone = 0;
    // How many widgets the addon registered for drag-and-drop. Zero for an
    // addon that vendors LibDnD means it never got as far as DnD.Init -- the
    // window is on screen and cannot be moved, which is a complaint the run can
    // make before a person ever tries to drag it.
    int dndRegistrations = 0;
    // The cursor the addon left up (common.SetCursor), when it is not the
    // client's default. Written only then, so the field is absent from every
    // run that never took the pointer over -- which a drag abandoned half-way,
    // for one, does not.
    QString cursor;
    // What the addon DID with all of it: how many widgets it wrote text into,
    // and how many values it wrote. Zero after a fight means the addon watched
    // it in silence, which no report should call a success.
    int widgetsWritten = 0;
    int valuesWritten = 0;
    // How much of the addon's graph is actually on screen when the run ends,
    // out of how much there is. A run draws what the game draws, so an addon
    // with fifteen windows and one of them shown reports it -- and the day the
    // canvas starts painting every settings dialog again, this is the number
    // that says so without anyone having to look.
    int widgetsShown = 0;
    int widgetsInGraph = 0;
    QJsonObject configDiff;
    std::optional<TestReport> test;
    std::optional<QJsonObject> layoutCheck;
    QJsonArray policyErrors;
    bool exercised = false;
    AddonRuntime::ExerciseReport exercise;

    // 0 = the addon loaded and nothing raised, 1 = something raised. Gaps in
    // the emulator never fail a run: that list is a property of the emulator,
    // not of the addon.
    [[nodiscard]] int exitCode() const {
        const bool layoutOk =
            !layoutCheck || layoutCheck->value(QStringLiteral("issues")).toArray().isEmpty();
        return loadErrors.empty() && handlerErrors.empty() && (!test || test->passed()) && layoutOk
                   ? 0
                   : 1;
    }

    [[nodiscard]] QJsonObject toJson() const {
        const auto errorsJson = [](const std::vector<FoldedError>& errors) {
            QJsonArray out;
            for (const FoldedError& folded : errors)
                out.append(QJsonObject{{QStringLiteral("chunk"),
                                        QString::fromStdString(folded.error.chunk)},
                                       {QStringLiteral("line"), folded.error.line},
                                       {QStringLiteral("message"), folded.error.message},
                                       {QStringLiteral("count"), folded.count}});
            return out;
        };
        const auto namesJson = [](const std::vector<QString>& names) {
            QJsonArray out;
            for (const QString& name : names)
                out.append(name);
            return out;
        };

        QJsonObject out{
            {QStringLiteral("addon"), addon},
            {QStringLiteral("path"), path},
            {QStringLiteral("scriptsRun"), scriptsRun},
            {QStringLiteral("scriptsMissing"), scriptsMissing},
            {QStringLiteral("virtualMs"), static_cast<double>(virtualMs)},
            {QStringLiteral("loadErrors"), errorsJson(loadErrors)},
            {QStringLiteral("handlerErrors"), errorsJson(handlerErrors)},
            {QStringLiteral("unimplemented"), namesJson(unimplemented)},
            {QStringLiteral("standIns"), namesJson(standIns)},
            {QStringLiteral("stockForms"), namesJson(stockForms)},
            {QStringLiteral("undocumentedEvents"), namesJson(undocumentedEvents)},
            {QStringLiteral("texturesWithoutPicture"), texturesWithoutPicture},
        {QStringLiteral("personalClaims"), personalClaims},
        {QStringLiteral("dndRegistrations"), dndRegistrations},
        {QStringLiteral("widgetsWritten"), widgetsWritten},
        {QStringLiteral("valuesWritten"), valuesWritten},
        {QStringLiteral("widgetsShown"), widgetsShown},
        {QStringLiteral("widgetsInGraph"), widgetsInGraph},
            {QStringLiteral("exitCode"), exitCode()},
        };
        if (!policyErrors.isEmpty())
            out.insert(QStringLiteral("policyErrors"), policyErrors);
        if (!configDiff.isEmpty())
            out.insert(QStringLiteral("configDiff"), configDiff);
        if (layoutCheck)
            out.insert(QStringLiteral("layout"), *layoutCheck);
        if (luaMode.effective) {
            QJsonObject encoding{{QStringLiteral("requested"), encodingName(luaMode.requested)},
                                 {QStringLiteral("effective"), encodingName(luaMode.effective)}};
            if (!mixedEncodingFiles.empty())
                encoding.insert(QStringLiteral("mixedSources"),
                                QJsonArray::fromStringList(mixedEncodingFiles));
            out.insert(QStringLiteral("luaEncoding"), encoding);
            out.insert(QStringLiteral("spellInputPolicy"), spellPolicyName(spellInputPolicy));
        }
        if (test)
            out.insert(QStringLiteral("test"), test->toJson());
        if (!cursor.isEmpty() && !io::isDefaultCursor(cursor))
            out.insert(QStringLiteral("cursor"), cursor);
        if (!scenario.isEmpty() || scenarioSteps > 0)
            out.insert(QStringLiteral("scenario"),
                       QJsonObject{{QStringLiteral("name"), scenario},
                                   {QStringLiteral("steps"), scenarioSteps},
                                   {QStringLiteral("done"), scenarioDone}});
        if (exercised)
            out.insert(QStringLiteral("exercise"),
                       QJsonObject{{QStringLiteral("declared"), exercise.declared},
                                   {QStringLiteral("delivered"), exercise.delivered},
                                   {QStringLiteral("inert"), exercise.inert},
                                   {QStringLiteral("skipped"), exercise.skipped},
                                   // The pass's own error count. It was the one
                                   // field of ExerciseReport the JSON dropped,
                                   // while writing the offScreen SUBSET of it --
                                   // so a reader could see how many of the
                                   // errors were an artefact of the pass and not
                                   // how many there were.
                                   {QStringLiteral("errors"), exercise.errors},
                                   {QStringLiteral("offScreen"), exercise.offScreen},
                                   {QStringLiteral("offScreenErrors"), exercise.offScreenErrors},
                                   {QStringLiteral("inertNames"), [&] {
                                        QJsonArray names;
                                        for (const std::string& name : exercise.inertNames)
                                            names.append(QString::fromStdString(name));
                                        return names;
                                    }()}});
        return out;
    }
};

namespace detail {

// How much of a graph there is, and how much of it a player would see.
struct WidgetCount {
    int total = 0;
    int shown = 0;

    WidgetCount& operator+=(const WidgetCount& other) {
        total += other.total;
        shown += other.shown;
        return *this;
    }
};

// Counts both: a widget is on screen when it is shown and so is everything
// above it. Walked top-down, so the ancestor chain comes for free -- and through
// effectiveChildren, so a widget a prototype contributes is counted exactly as
// the canvas draws it.
//
// `shownAbove` is an enum rather than a bool because it is the recursion's own
// bookkeeping, and at a call site `Ancestry::Visible` says what `true` does not.
enum class Ancestry : std::uint8_t { Hidden, Visible };

[[nodiscard]] inline WidgetCount countShown(const model::Widget& widget, Ancestry above,
                                            const SandboxLayout& layout) {
    const bool here = above == Ancestry::Visible && layout.shownHere(widget);
    WidgetCount count{.total = 1, .shown = here ? 1 : 0};
    for (const render::EffectiveChild& child : render::effectiveChildren(widget))
        if (child.widget != nullptr)
            count += countShown(*child.widget, here ? Ancestry::Visible : Ancestry::Hidden, layout);
    return count;
}

} // namespace detail

// Reads the gaps out of a finished run's transcript. Kind and subject, never
// the wording -- that is the whole point of them.
[[nodiscard]] inline RunReport collectReport(const AddonRuntime& runtime,
                                             const LoadReport& load) {
    RunReport report;
    report.luaMode = runtime.journal().header().luaMode;
    report.spellInputPolicy = runtime.journal().header().spellInputPolicy;
    report.mixedEncodingFiles = load.mixedEncodingFiles;
    report.scriptsRun = load.scriptsRun;
    report.scriptsMissing = load.scriptsMissing;
    report.loadErrors = detail::foldErrors(load.errors);
    report.handlerErrors = detail::foldErrors(runtime.handlerErrors());
    if (WorldHost* const world = runtime.world())
        report.personalClaims = world->personalEvents().claimCount();
    report.dndRegistrations = runtime.dnd().registrationCount();
    report.cursor = cursorAlias(runtime.vm());
    report.widgetsWritten = runtime.textValues().widgetsWritten();
    report.valuesWritten = runtime.textValues().valuesWritten();
    if (const model::Widget* const form = runtime.sandboxForm(); form != nullptr) {
        const detail::WidgetCount counted =
            detail::countShown(*form, detail::Ancestry::Visible, runtime.layout());
        report.widgetsInGraph = counted.total;
        report.widgetsShown = counted.shown;
    }
    const auto remember = [](std::vector<QString>& into, const QString& subject) {
        if (std::ranges::find(into, subject) == into.end())
            into.push_back(subject);
    };
    for (const LogLine& line : runtime.transcript()) {
        if (line.subject.isEmpty())
            continue;
        switch (line.kind) {
            case LogLine::Kind::Unimplemented: remember(report.unimplemented, line.subject); break;
            case LogLine::Kind::StandIn: remember(report.standIns, line.subject); break;
            case LogLine::Kind::StockInterface:
                remember(report.stockForms, line.subject);
                break;
            case LogLine::Kind::UndocumentedEvent:
                // Sent by a script of this run after all: the addon's own event
                // borrowing the engine's prefix, not a misspelling.
                if (!runtime.bus().sentByScript(line.subject.toStdString()))
                    remember(report.undocumentedEvents, line.subject);
                break;
            case LogLine::Kind::Message: break; // the addon's own words: not a gap
            case LogLine::Kind::Remark:
                if (line.subject == u"Lua E.1")
                    report.policyErrors.append(line.text);
                break;
            }
    }
    std::ranges::sort(report.unimplemented);
    std::ranges::sort(report.standIns);
    std::ranges::sort(report.undocumentedEvents);
    report.texturesWithoutPicture =
        static_cast<int>(runtime.textureTally().withoutPicture.size());
    return report;
}

} // namespace aoui::emu
