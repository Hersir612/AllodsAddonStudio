#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "emu/debugger.h"
#include "emu/report_labels.h" // siteKindLabel: shared with the perf report

// What a watched run stopped for, as data rather than as prose.
//
// Deliberately NOT part of RunReport, for the reason perf_report.h gives:
// two gates require that report to be a function of its inputs, and where a
// person chose to stop is a function of the person. A debugger that folded its
// stops into the run report would make every debugged run look like a different
// addon.
namespace aoui::emu {

[[nodiscard]] inline QString breakKindLabel(BreakKind kind) {
    switch (kind) {
        case BreakKind::Line: return QStringLiteral("line");
        case BreakKind::Seam: return QStringLiteral("seam");
        case BreakKind::ApiCall: return QStringLiteral("api");
        case BreakKind::Error: return QStringLiteral("error");
    }
    return QStringLiteral("?");
}

[[nodiscard]] inline QString stopReasonLabel(StopReason reason) {
    switch (reason) {
        case StopReason::Breakpoint: return QStringLiteral("breakpoint");
        case StopReason::Step: return QStringLiteral("step");
        case StopReason::Error: return QStringLiteral("error");
        case StopReason::Seam: return QStringLiteral("seam");
        case StopReason::ApiCall: return QStringLiteral("api");
        case StopReason::RunTo:
            return QStringLiteral("run-to");
        }
    return QStringLiteral("?");
}

// One armed breakpoint and what became of it.
struct DebugBreakpoint {
    BreakKind kind = BreakKind::Line;
    QString where;   // "Scripts/Main.lua:12", "event:EVENT_SECOND_TIMER", "avatar.GetId"
    QString condition;
    QString logMessage;
    std::int64_t hits = 0;
    // Why it can never fire, when that is knowable. A line breakpoint in
    // stripped bytecode is the case that matters, and the reason it is REPORTED
    // rather than left silent: a breakpoint that never fires and never explains
    // itself sends its owner looking for a bug in their addon.
    QString refusal;
    // What it bound to (the absolute chunk, the number of C functions), when
    // the run got that far -- the "obtained" beside the "requested" above.
    QString resolved;
};

struct DebugStop {
    QString reason;
    QString chunk;
    int line = 0;
    QString detail;
    std::int64_t virtualMs = 0;
    QStringList frames;
};

struct DebugReport {
    QString addon;
    QString path;
    std::vector<DebugBreakpoint> breakpoints;
    std::vector<DebugStop> stops;
    QStringList log; // logpoint output and the debugger's own complaints
    // True once anything ran Lua the run itself did not ask for: a watch, a
    // condition, a logpoint's interpolation. Such a run is no longer a function
    // of its inputs, and a report that hid it would let a poked run be mistaken
    // for a clean one.
    bool touchedTheRun = false;

    [[nodiscard]] QJsonObject toJson() const {
        QJsonArray armed;
        for (const DebugBreakpoint& breakpoint : breakpoints) {
            // Through double, like the perf report: std::int64_t is `long`
            // here and QJsonValue takes `int` or `double`, so the conversion is
            // ambiguous unless it is named.
            QJsonObject one{{"kind", breakKindLabel(breakpoint.kind)},
                            {"where", breakpoint.where},
                            {"hits", static_cast<double>(breakpoint.hits)}};
            if (!breakpoint.condition.isEmpty())
                one.insert("condition", breakpoint.condition);
            if (!breakpoint.logMessage.isEmpty())
                one.insert("logMessage", breakpoint.logMessage);
            if (!breakpoint.refusal.isEmpty())
                one.insert("refusal", breakpoint.refusal);
            if (!breakpoint.resolved.isEmpty())
                one.insert("resolved", breakpoint.resolved);
            armed.append(one);
        }
        QJsonArray stopped;
        for (const DebugStop& stop : stops) {
            QJsonObject one{{"reason", stop.reason},
                            {"chunk", stop.chunk},
                            {"line", stop.line},
                            {"virtualMs", static_cast<double>(stop.virtualMs)}};
            if (!stop.detail.isEmpty())
                one.insert("detail", stop.detail);
            QJsonArray frames;
            for (const QString& frame : stop.frames)
                frames.append(frame);
            one.insert("frames", frames);
            stopped.append(one);
        }
        QJsonArray lines;
        for (const QString& line : log)
            lines.append(line);
        return QJsonObject{{"addon", addon},
                           {"path", path},
                           {"breakpoints", armed},
                           {"stops", stopped},
                           {"log", lines},
                           {"touchedTheRun", touchedTheRun}};
    }

    [[nodiscard]] QString toText() const {
        QString out;
        out += QStringLiteral("Breakpoints:\n");
        if (breakpoints.empty())
            out += QStringLiteral("  (none)\n");
        for (const DebugBreakpoint& breakpoint : breakpoints) {
            out += QStringLiteral("  %1 %2 -- %3 hit(s)")
                       .arg(breakKindLabel(breakpoint.kind), breakpoint.where)
                       .arg(breakpoint.hits);
            if (!breakpoint.refusal.isEmpty())
                out += QStringLiteral("  [%1]").arg(breakpoint.refusal);
            if (!breakpoint.resolved.isEmpty())
                out += QStringLiteral("  -> %1").arg(breakpoint.resolved);
            out += u'\n';
        }
        out += QStringLiteral("Stops: %1\n").arg(stops.size());
        for (const DebugStop& stop : stops) {
            out += QStringLiteral("  %1 at %2:%3")
                       .arg(stop.reason, stop.chunk)
                       .arg(stop.line);
            if (!stop.detail.isEmpty())
                out += QStringLiteral(" -- %1").arg(stop.detail);
            out += u'\n';
            for (const QString& frame : stop.frames)
                out += QStringLiteral("      %1\n").arg(frame);
        }
        for (const QString& line : log)
            out += QStringLiteral("  log: %1\n").arg(line);
        if (touchedTheRun)
            out += QStringLiteral("NB: expressions ran inside this run, so it is no longer a "
                                  "function of its inputs.\n");
        return out;
    }
};

// Folds what the debugger saw into a report. Free function for the reason
// collectPerf is one: the debugger is the run's instrument, and the report is a
// document about it -- keeping them apart is what lets a suite build a report
// from a debugger it drove by hand.
[[nodiscard]] inline DebugReport collectDebug(const Debugger& debugger) {
    DebugReport report;
    for (const Breakpoint& breakpoint : debugger.breakpoints()) {
        DebugBreakpoint one;
        one.kind = breakpoint.kind;
        switch (breakpoint.kind) {
            case BreakKind::Line:
                one.where = QStringLiteral("%1:%2")
                                .arg(QString::fromStdString(breakpoint.chunk))
                                .arg(breakpoint.line);
                break;
            case BreakKind::Seam:
                one.where = QStringLiteral("%1:%2")
                                .arg(siteKindLabel(breakpoint.seam),
                                     QString::fromStdString(breakpoint.subject));
                break;
            case BreakKind::ApiCall:
                one.where = QString::fromStdString(breakpoint.member);
                break;
            case BreakKind::Error:
                one.where = QStringLiteral("(any error)");
                break;
        }
        one.condition = QString::fromStdString(breakpoint.condition);
        one.logMessage = QString::fromStdString(breakpoint.logMessage);
        one.hits = breakpoint.hits;
        one.refusal = QString::fromStdString(breakpoint.refusal);
        one.resolved = QString::fromStdString(breakpoint.resolved);
        report.breakpoints.push_back(std::move(one));
    }
    for (const StopRecord& stop : debugger.stops()) {
        DebugStop one;
        one.reason = stopReasonLabel(stop.reason);
        one.chunk = QString::fromStdString(stop.chunk);
        one.line = stop.line;
        one.detail = QString::fromStdString(stop.detail);
        one.virtualMs = stop.virtualMs;
        for (const std::string& frame : stop.frames)
            one.frames.append(QString::fromStdString(frame));
        report.stops.push_back(std::move(one));
    }
    for (const std::string& line : debugger.log())
        report.log.append(QString::fromStdString(line));
    report.touchedTheRun = debugger.touchedTheRun();
    return report;
}

} // namespace aoui::emu
