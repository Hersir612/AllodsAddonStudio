#pragma once

// Everything the MCP tools answer with, as JSON.
//
// Its own header, and free of widgets, because these are questions about
// values: does a cp1251 string survive the trip, does a deep tree stop where
// it was told to, does a table say that it was cut. None of that needs a
// window to answer, and the suite says so.
//
// Half of what an agent asks for already knows how to serialise itself
// (RunReport, PerfReport, DebugReport all carry toJson). What is collected
// here is the other half -- the types that never needed JSON before, because
// until now the only reader was a person looking at a dock.

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <QByteArrayView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QString>

#include "app/issue.h"
#include "emu/debug_report.h"
#include "emu/debugger.h"
#include "emu/host_common.h"
#include "emu/report_labels.h"
#include "io/lua_text.h"
#include "model/widget.h"
#include "model/xdb_object.h"
#include "model/inspect.h"

namespace aoui::app::mcpjson {

namespace ar = aoui::reflect;

// How deep a widget tree goes when the caller did not say. Deep enough for a
// real addon's form, shallow enough that "show me the tree" is not a megabyte.
inline constexpr int kDefaultTreeDepth = 6;

// A byte string out of the run, as text.
//
// Lua strings are byte strings and a .lua source is loaded untranscoded, so a
// literal written in the Russian client arrives as cp1251. The same "decode
// once" rule the script editor, the global search and the emulator dock share
// -- and here it is not cosmetic: JSON must be valid UTF-8, and handing
// QJsonValue raw cp1251 bytes loses them silently.
[[nodiscard]] inline QString readable(const std::string& bytes) {
    return io::decodeLuaBytes(QByteArrayView(bytes.data(), static_cast<qsizetype>(bytes.size())))
        .text;
}

[[nodiscard]] inline QLatin1StringView severityName(validate::Issue::Severity severity) {
    switch (severity) {
    case validate::Issue::Severity::Error:
        return QLatin1StringView("error");
    case validate::Issue::Severity::Warning:
        return QLatin1StringView("warning");
    case validate::Issue::Severity::Info:
        return QLatin1StringView("info");
    }
    return QLatin1StringView("error");
}

[[nodiscard]] inline QJsonObject issueJson(const validate::Issue& issue) {
    QJsonObject out{{QLatin1StringView("severity"), QString(severityName(issue.severity))},
                    {QLatin1StringView("category"), issue.category},
                    {QLatin1StringView("message"), issue.message}};
    if (!issue.target.isEmpty()) {
        out.insert(QLatin1StringView("target"), issue.target);
        if (issue.line > 0)
            out.insert(QLatin1StringView("line"), issue.line);
    }
    return out;
}

[[nodiscard]] inline QLatin1StringView levelName(emu::LogLine::Level level) {
    switch (level) {
    case emu::LogLine::Level::Info:
        return QLatin1StringView("info");
    case emu::LogLine::Level::Warning:
        return QLatin1StringView("warning");
    case emu::LogLine::Level::Error:
        return QLatin1StringView("error");
    }
    return QLatin1StringView("info");
}

[[nodiscard]] inline QJsonObject logLineJson(const emu::LogLine& line) {
    QJsonObject out{{QLatin1StringView("level"), QString(levelName(line.level))},
                    {QLatin1StringView("text"), line.text}};
    if (!line.subject.isEmpty())
        out.insert(QLatin1StringView("subject"), line.subject);
    return out;
}

[[nodiscard]] inline QJsonObject variableJson(const emu::Variable& value) {
    QJsonObject out{{QLatin1StringView("name"), readable(value.name)},
                    {QLatin1StringView("type"), QString::fromStdString(value.type)},
                    {QLatin1StringView("value"), readable(value.value)}};
    // The handle is worth having only while it is valid, and it stops being
    // valid the moment the run resumes -- which is why debug_expand says so in
    // its description rather than leaving an agent to find out.
    if (value.ref != 0)
        out.insert(QLatin1StringView("ref"), value.ref);
    if (value.number)
        out.insert(QLatin1StringView("number"), *value.number);
    return out;
}

[[nodiscard]] inline QJsonArray variablesJson(const std::vector<emu::Variable>& values) {
    QJsonArray out;
    for (const emu::Variable& value : values)
        out.append(variableJson(value));
    return out;
}

[[nodiscard]] inline QJsonObject frameJson(const emu::StackFrame& frame) {
    return QJsonObject{{QLatin1StringView("chunk"), QString::fromStdString(frame.chunk)},
                       {QLatin1StringView("line"), frame.line},
                       {QLatin1StringView("name"), QString::fromStdString(frame.name)},
                       {QLatin1StringView("what"), QString::fromStdString(frame.what)},
                       {QLatin1StringView("locals"), variablesJson(frame.locals)},
                       {QLatin1StringView("upvalues"), variablesJson(frame.upvalues)}};
}

[[nodiscard]] inline QJsonObject stopJson(const emu::StopEvent& stop) {
    QJsonArray frames;
    for (const emu::StackFrame& frame : stop.frames)
        frames.append(frameJson(frame));
    QJsonObject out{{QLatin1StringView("reason"), emu::stopReasonLabel(stop.reason)},
                    {QLatin1StringView("index"), static_cast<double>(stop.index)},
                    {QLatin1StringView("virtualMs"), static_cast<double>(stop.virtualMs)},
                    {QLatin1StringView("frames"), frames}};
    if (!stop.detail.empty())
        out.insert(QLatin1StringView("detail"), readable(stop.detail));
    if (stop.breakpoint >= 0)
        out.insert(QLatin1StringView("breakpoint"), static_cast<double>(stop.breakpoint));
    return out;
}

[[nodiscard]] inline QLatin1StringView breakKindName(emu::BreakKind kind) {
    switch (kind) {
    case emu::BreakKind::Line:
        return QLatin1StringView("line");
    case emu::BreakKind::Seam:
        return QLatin1StringView("seam");
    case emu::BreakKind::ApiCall:
        return QLatin1StringView("api");
    case emu::BreakKind::Error:
        return QLatin1StringView("error");
    }
    return QLatin1StringView("line");
}

[[nodiscard]] inline QJsonObject breakpointJson(const emu::Breakpoint& point, std::size_t index) {
    QJsonObject out{{QLatin1StringView("index"), static_cast<double>(index)},
                    {QLatin1StringView("kind"), QString(breakKindName(point.kind))},
                    {QLatin1StringView("armed"), point.armed == emu::Breakpoint::Armed::Yes},
                    {QLatin1StringView("hits"), static_cast<double>(point.hits)}};
    switch (point.kind) {
    case emu::BreakKind::Line:
        out.insert(QLatin1StringView("chunk"), QString::fromStdString(point.chunk));
        out.insert(QLatin1StringView("line"), point.line);
        break;
    case emu::BreakKind::Seam:
        out.insert(QLatin1StringView("seam"), emu::siteKindLabel(point.seam));
        if (!point.subject.empty())
            out.insert(QLatin1StringView("subject"), QString::fromStdString(point.subject));
        break;
    case emu::BreakKind::ApiCall:
        out.insert(QLatin1StringView("member"), QString::fromStdString(point.member));
        break;
    case emu::BreakKind::Error:
        break;
    }
    if (!point.condition.empty())
        out.insert(QLatin1StringView("condition"), QString::fromStdString(point.condition));
    if (!point.logMessage.empty())
        out.insert(QLatin1StringView("log_message"), QString::fromStdString(point.logMessage));
    if (point.ignoreBefore != 0)
        out.insert(QLatin1StringView("ignore_before"), static_cast<double>(point.ignoreBefore));
    // The two fields worth more than all the rest: a breakpoint that can never
    // fire, and what one actually bound to. Both are how the debugger avoids
    // the tool that silently does nothing.
    if (!point.refusal.empty())
        out.insert(QLatin1StringView("refusal"), QString::fromStdString(point.refusal));
    if (!point.resolved.empty())
        out.insert(QLatin1StringView("resolved"), QString::fromStdString(point.resolved));
    return out;
}

// One axis of a declared placement, as the XDB holds it -- not as the canvas
// lays it out. An agent asking for the tree wants what the file says; the
// laid-out rectangle is a question about a run and belongs to the run.
inline void insertAxis(QJsonObject& out, QLatin1StringView pos, QLatin1StringView size,
                       const model::WidgetPlacement& axis) {
    if (axis.Pos)
        out.insert(pos, static_cast<double>(*axis.Pos));
    if (axis.Size)
        out.insert(size, static_cast<double>(*axis.Size));
}

[[nodiscard]] inline QJsonObject widgetJson(const model::Widget& widget, int depth) {
    QJsonObject out{{QLatin1StringView("name"), QString::fromStdString(widget.Name)},
                    {QLatin1StringView("class"),
                     QString::fromUtf8(widget.xdbType().data(),
                                       static_cast<qsizetype>(widget.xdbType().size()))}};
    insertAxis(out, QLatin1StringView("x"), QLatin1StringView("width"), widget.Placement.X);
    insertAxis(out, QLatin1StringView("y"), QLatin1StringView("height"), widget.Placement.Y);
    if (widget.Visible)
        out.insert(QLatin1StringView("visible"), *widget.Visible);
    if (widget.Enabled)
        out.insert(QLatin1StringView("enabled"), *widget.Enabled);

    if (widget.Children.empty())
        return out;
    out.insert(QLatin1StringView("childCount"), static_cast<double>(widget.Children.size()));
    // Depth 0 means "as deep as it goes"; a depth that ran out says so rather
    // than pretending the widget is a leaf.
    if (depth == 1) {
        out.insert(QLatin1StringView("truncated"), true);
        return out;
    }
    QJsonArray children;
    for (const model::Ref<model::Widget>& child : widget.Children) {
        const auto* target = dynamic_cast<const model::Widget*>(child.target);
        if (target != nullptr)
            children.append(widgetJson(*target, depth <= 0 ? 0 : depth - 1));
    }
    out.insert(QLatin1StringView("children"), children);
    return out;
}

// One row of the inspector. Only what an agent can act on: the label, the text
// it shows, whether it may be written, and the choices when there is a fixed
// set of them.
[[nodiscard]] inline QJsonObject propertyJson(const ar::PropertyNode& node) {
    QJsonObject out{{QLatin1StringView("name"), node.name},
                    {QLatin1StringView("value"), node.value},
                    {QLatin1StringView("type"), node.typeName},
                    {QLatin1StringView("editable"), node.editable}};
    if (!node.enumValues.isEmpty()) {
        QJsonArray choices;
        for (const QString& choice : node.enumValues)
            choices.append(choice);
        out.insert(QLatin1StringView("choices"), choices);
    }
    if (!node.inheritedValue.isEmpty())
        out.insert(QLatin1StringView("inherited"), node.inheritedValue);
    if (!node.children.empty()) {
        QJsonArray children;
        for (const std::unique_ptr<ar::PropertyNode>& child : node.children)
            if (child != nullptr)
                children.append(propertyJson(*child));
        out.insert(QLatin1StringView("children"), children);
    }
    return out;
}

[[nodiscard]] inline QJsonArray propertiesJson(model::XdbObject& object) {
    QJsonArray out;
    for (const std::unique_ptr<ar::PropertyNode>& node : object.propertyNodes())
        if (node != nullptr)
            out.append(propertyJson(*node));
    return out;
}

} // namespace aoui::app::mcpjson
