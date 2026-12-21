#pragma once

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "emu/profiler.h"
#include "emu/report_labels.h" // siteKindLabel: shared with the debug report

// What a profiled run cost, as data rather than as prose -- the same discipline
// run_report.h keeps, and for the same reason: a person wants a table, and an
// addon's CI wants two profiles it can diff.
//
// Deliberately NOT part of RunReport. Two gates (cli_emulate_deterministic,
// cli_emulate_replay) require that report to be a function of its inputs, and
// wall-clock nanoseconds are a function of the machine. Keeping the profile in
// its own document is what lets Time mode exist at all.
namespace aoui::emu {

// Nanoseconds in a millisecond: the unit a person reads a time profile in.
inline constexpr double kNanosPerMs = 1e6;

// Whether a function row carries the line it was defined on. An API name has
// no line of its own (its C function is not in any script), and printing a zero
// there would read as "line 0" rather than "not applicable".
enum class WithLine : std::uint8_t { No, Yes };

// One named site of one kind, with what it cost.
struct PerfSite {
    SiteKind kind = SiteKind::Event;
    QString subject;
    SiteCost cost;
};

struct PerfReport {
    ProfileMode mode = ProfileMode::Off;
    QString addon;
    QString path;
    // Instructions behind one tick. A tick count is meaningless without it, so
    // it travels with the numbers rather than living in the documentation.
    int tickInstructions = 0;
    std::int64_t ticksInSeams = 0;
    // Ticks the VM spent with no seam open: the host's own setup, the coverage
    // walk, anything that is not the addon answering a call. Reported because a
    // profile whose parts do not add up to the whole invites the reader to
    // assume the difference is measurement error.
    std::int64_t ticksOutside = 0;
    std::int64_t nanosInSeams = 0;
    std::vector<PerfSite> sites; // sorted by (kind, subject): two runs diff cleanly
    // Only filled when the run followed calls. The functions are ordered by
    // cost and the API names by call count, because that is the order each of
    // them answers a question in.
    std::vector<emu::Profiler::NamedFunction> functions;
    std::vector<emu::Profiler::NamedFunction> apiCalls;
    // Who called whom, among the functions and API names kept above: an edge
    // into something the cap dropped would name what the reader cannot look
    // up. Most-called first. Only filled when the run followed calls.
    std::vector<emu::Profiler::CallEdge> edges;
    // A frame's phases in nanoseconds, Time mode only. Inclusive of the Lua
    // each phase calls, which is what makes "the addon against the host"
    // readable: the seams above are the addon, and the difference is us.
    std::vector<std::pair<QString, std::int64_t>> phases;
    std::vector<QString> warnings;

    [[nodiscard]] static QString modeName(ProfileMode mode) {
        switch (mode) {
        case ProfileMode::Off:
            return QStringLiteral("off");
        case ProfileMode::Count:
            return QStringLiteral("count");
        case ProfileMode::Time:
            return QStringLiteral("time");
        }
        return QStringLiteral("unknown");
    }

    [[nodiscard]] QJsonObject toJson() const {
        QJsonArray sitesJson;
        for (const PerfSite& site : sites) {
            QJsonObject one{
                {QStringLiteral("kind"), siteKindLabel(site.kind)},
                {QStringLiteral("subject"), site.subject},
                {QStringLiteral("calls"), static_cast<double>(site.cost.calls)},
            };
            // The shape follows the mode: a count profile has no nanoseconds to
            // report, and a time profile has no ticks. Printing zeros for the
            // other mode's fields would invite them to be compared.
            if (mode == ProfileMode::Count) {
                one.insert(QStringLiteral("ticks"), static_cast<double>(site.cost.ticks));
                one.insert(QStringLiteral("ticksInclusive"),
                           static_cast<double>(site.cost.ticksInclusive));
                one.insert(QStringLiteral("heapDelta"), static_cast<double>(site.cost.heapDelta));
            } else {
                one.insert(QStringLiteral("nanos"), static_cast<double>(site.cost.nanos));
                one.insert(QStringLiteral("nanosInclusive"),
                           static_cast<double>(site.cost.nanosInclusive));
            }
            sitesJson.append(one);
        }

        // Both lists are capped when they are written, not here: a profile of a
        // real addon names thousands of functions, and a document nobody can
        // read is not a report.
        // A named state rather than a bare literal at the call site: namedJson
        // (functions, true) says nothing, namedJson(functions, WithLine::Yes)
        // says what the true was for.
        const auto namedJson = [](const std::vector<emu::Profiler::NamedFunction>& list,
                                  WithLine withLine) {
            QJsonArray out;
            for (const emu::Profiler::NamedFunction& function : list) {
                QJsonObject one{
                    {QStringLiteral("name"), QString::fromStdString(function.name)},
                    {QStringLiteral("calls"), static_cast<double>(function.cost.calls)},
                    {QStringLiteral("ticks"), static_cast<double>(function.cost.ticks)},
                };
                if (withLine == WithLine::Yes) {
                    one.insert(QStringLiteral("line"), function.line);
                    // Only a Lua function has an inclusive cost and a spread:
                    // an API call is charged nothing of its own. The old keys
                    // above stay as they were; a reader of last release's JSON
                    // still finds every one of them.
                    const PerCallStats spread = perCallStats(function.cost);
                    one.insert(QStringLiteral("ticksInclusive"),
                               static_cast<double>(function.cost.ticksInclusive));
                    one.insert(QStringLiteral("median"), static_cast<double>(spread.median));
                    one.insert(QStringLiteral("max"), static_cast<double>(spread.max));
                    one.insert(QStringLiteral("min"), static_cast<double>(spread.min));
                }
                out.append(one);
            }
            return out;
        };

        QJsonArray edgesJson;
        for (const emu::Profiler::CallEdge& edge : edges) {
            edgesJson.append(QJsonObject{
                {QStringLiteral("from"), QString::fromStdString(edge.from)},
                {QStringLiteral("fromLine"), edge.fromLine},
                {QStringLiteral("to"), QString::fromStdString(edge.to)},
                {QStringLiteral("toLine"), edge.toLine},
                {QStringLiteral("api"), edge.toIsApi},
                {QStringLiteral("calls"), static_cast<double>(edge.calls)},
                {QStringLiteral("ticksInclusive"), static_cast<double>(edge.ticksInclusive)},
            });
        }

        QJsonArray warningsJson;
        for (const QString& warning : warnings)
            warningsJson.append(warning);

        QJsonObject out{
            {QStringLiteral("mode"), modeName(mode)},
            {QStringLiteral("addon"), addon},
            {QStringLiteral("path"), path},
            {QStringLiteral("sites"), sitesJson},
            {QStringLiteral("warnings"), warningsJson},
        };
        if (!phases.empty()) {
            QJsonObject phasesJson;
            for (const auto& [name, nanos] : phases)
                phasesJson.insert(name, static_cast<double>(nanos));
            out.insert(QStringLiteral("phases"), phasesJson);
        }
        if (!functions.empty())
            out.insert(QStringLiteral("functions"), namedJson(functions, WithLine::Yes));
        if (!apiCalls.empty())
            out.insert(QStringLiteral("apiCalls"), namedJson(apiCalls, WithLine::No));
        if (!edgesJson.isEmpty())
            out.insert(QStringLiteral("edges"), edgesJson);
        if (mode == ProfileMode::Count) {
            out.insert(QStringLiteral("tickInstructions"), tickInstructions);
            out.insert(QStringLiteral("ticksInSeams"), static_cast<double>(ticksInSeams));
            out.insert(QStringLiteral("ticksOutside"), static_cast<double>(ticksOutside));
        } else {
            out.insert(QStringLiteral("nanosInSeams"), static_cast<double>(nanosInSeams));
        }
        return out;
    }

    // The sites, dearest first -- the one ordering a table of costs is read in.
    // Shared with the dock's tree rather than written twice: ranking the same
    // data two ways is how two views of one run start disagreeing, and the
    // tie-break matters because std::ranges::sort is not stable (equal rows
    // would otherwise shuffle between two refreshes of the same run).
    [[nodiscard]] std::vector<PerfSite> ranked() const {
        const bool counting = mode == ProfileMode::Count;
        std::vector<PerfSite> out = sites;
        std::ranges::sort(out, [counting](const PerfSite& a, const PerfSite& b) {
            const std::int64_t left = counting ? a.cost.ticks : a.cost.nanos;
            const std::int64_t right = counting ? b.cost.ticks : b.cost.nanos;
            if (left != right)
                return left > right;
            if (a.cost.calls != b.cost.calls)
                return a.cost.calls > b.cost.calls;
            return a.subject < b.subject;
        });
        return out;
    }

    // The same numbers for a person.
    [[nodiscard]] QString toText(int top) const {
        const bool counting = mode == ProfileMode::Count;
        const std::vector<PerfSite> ranked = this->ranked();

        const std::int64_t whole = counting ? ticksInSeams : nanosInSeams;
        QString text;
        text += counting
                    ? QStringLiteral("profile (count): %1 tick(s) of %2 instructions in seams, "
                                     "%3 outside\n")
                          .arg(ticksInSeams)
                          .arg(tickInstructions)
                          .arg(ticksOutside)
                    : QStringLiteral("profile (time): %1 ms in seams\n")
                          .arg(static_cast<double>(nanosInSeams) / kNanosPerMs, 0, 'f', 3);
        text += counting ? QStringLiteral("  cost%  ticks       calls  site\n")
                         : QStringLiteral("  cost%  ms          calls  site\n");

        int printed = 0;
        for (const PerfSite& site : ranked) {
            if (top > 0 && printed >= top)
                break;
            ++printed;
            const std::int64_t self = counting ? site.cost.ticks : site.cost.nanos;
            const double share =
                whole > 0 ? 100.0 * static_cast<double>(self) / static_cast<double>(whole) : 0.0;
            const QString amount = counting
                                       ? QString::number(self)
                                       : QString::number(static_cast<double>(self) / kNanosPerMs, 'f', 3);
            text += QStringLiteral("  %1  %2  %3  %4 %5\n")
                        .arg(share, 5, 'f', 1)
                        .arg(amount, -10)
                        .arg(site.cost.calls, 6)
                        .arg(siteKindLabel(site.kind), site.subject);
        }
        if (!phases.empty()) {
            text += QStringLiteral("  a frame's phases (host work included):\n");
            for (const auto& [name, nanos] : phases)
                text += QStringLiteral("    %1  %2\n")
                            .arg(static_cast<double>(nanos) / kNanosPerMs, 10, 'f', 3)
                            .arg(name);
        }
        if (!functions.empty()) {
            text += QStringLiteral("  the dearest functions (self, inclusive, median per call, "
                                   "calls):\n");
            int rows = 0;
            for (const emu::Profiler::NamedFunction& function : functions) {
                if (top > 0 && rows >= top)
                    break;
                ++rows;
                text += QStringLiteral("    %1  %2  %3  %4  %5:%6\n")
                            .arg(function.cost.ticks, 10)
                            .arg(function.cost.ticksInclusive, 10)
                            .arg(perCallStats(function.cost).median, 8)
                            .arg(function.cost.calls, 8)
                            .arg(QString::fromStdString(function.name))
                            .arg(function.line);
            }
        }
        if (!apiCalls.empty()) {
            text += QStringLiteral("  the most-called API:\n");
            int rows = 0;
            for (const emu::Profiler::NamedFunction& function : apiCalls) {
                if (top > 0 && rows >= top)
                    break;
                ++rows;
                text += QStringLiteral("    %1  %2\n")
                            .arg(function.cost.calls, 10)
                            .arg(QString::fromStdString(function.name));
            }
        }
        for (const QString& warning : warnings)
            text += QStringLiteral("  note: %1\n").arg(warning);
        return text;
    }
};

// Folds a profiler's tables into a report. Sites with no calls do not exist:
// the table only ever holds what was entered.
// `keep` caps the two by-function lists: a real addon defines thousands of
// functions, and a report has to stay a document a person can read. 0 = all.
[[nodiscard]] inline PerfReport collectPerf(const Profiler& profiler, int keep = 50) {
    PerfReport report;
    report.mode = profiler.mode();
    report.tickInstructions = profiler.tickInstructions();
    report.ticksInSeams = profiler.ticksInSeams();
    report.ticksOutside = profiler.ticksOutside();
    report.nanosInSeams = profiler.nanosInSeams();
    for (std::size_t index = 0; index < kSiteKindCount; ++index) {
        const auto kind = static_cast<SiteKind>(index);
        for (const auto& [subject, cost] : profiler.sites(kind))
            report.sites.push_back(PerfSite{.kind = kind,
                                            .subject = QString::fromStdString(subject),
                                            .cost = cost});
    }
    const auto capped = [keep](std::vector<Profiler::NamedFunction> list) {
        if (keep > 0 && list.size() > static_cast<std::size_t>(keep))
            list.resize(static_cast<std::size_t>(keep));
        return list;
    };
    report.functions = capped(profiler.luaFunctions());
    report.apiCalls = capped(profiler.apiFunctions());
    // Edges are kept where BOTH ends made the report.
    std::set<std::pair<std::string, int>> keptFunctions;
    for (const Profiler::NamedFunction& function : report.functions)
        keptFunctions.emplace(function.name, function.line);
    std::set<std::string> keptApi;
    for (const Profiler::NamedFunction& function : report.apiCalls)
        keptApi.insert(function.name);
    for (const Profiler::CallEdge& edge : profiler.callEdges()) {
        const bool fromKept = keptFunctions.contains({edge.from, edge.fromLine});
        const bool toKept = edge.toIsApi ? keptApi.contains(edge.to)
                                         : keptFunctions.contains({edge.to, edge.toLine});
        if (fromKept && toKept)
            report.edges.push_back(edge);
    }
    for (const auto& [name, nanos] : profiler.phases())
        report.phases.emplace_back(QString::fromStdString(name), nanos);
    for (const std::string& warning : profiler.warnings())
        report.warnings.push_back(QString::fromStdString(warning));
    return report;
}

} // namespace aoui::emu
