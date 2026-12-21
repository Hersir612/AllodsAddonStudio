#include "mcp/server.h"

#include <algorithm>
#include <array>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <utility>

#include <QJsonDocument>
#include <QStringList>

#include "base/narrow_number.h"
#include "mcp/jsonrpc.h"
#include "mcp/tool_catalog.h"

namespace aoui::mcp {

using namespace Qt::Literals::StringLiterals;

namespace {

constexpr std::array kVersions{"2025-11-25"_L1, "2025-06-18"_L1, "2025-03-26"_L1, "2024-11-05"_L1};

[[nodiscard]] QByteArray encode(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

// Whether a JSON value is of the type a field declares. Absent is handled by
// the caller: a missing optional field is not a type error.
[[nodiscard]] bool fits(const QJsonValue& value, QLatin1StringView type) {
    if (type == "string"_L1)
        return value.isString();
    if (type == "boolean"_L1)
        return value.isBool();
    if (type == "integer"_L1) {
        if (!value.isDouble())
            return false;
        // A double that is not a whole number is not an integer, whatever JSON
        // thinks. Agents do send 1.0; they do not send 1.5 for a line number.
        // The test also refuses what no integer field could hold (1e300, a NaN
        // spelled as a huge literal): the client is one we did not write, and
        // narrowing such a value is undefined behaviour, not a large number.
        return base::representsExactInteger(value.toDouble());
    }
    return false;
}

// The arguments against the tool's schema. Returns the complaint, or nothing.
//
// Checked here rather than trusted, because "the client validated it" is a
// sentence about a client we did not write. The wording is aimed at an agent:
// it says which field and what was expected, so the next call can be right.
[[nodiscard]] QString mismatch(const ToolSpec& spec, const QJsonObject& arguments) {
    for (const QString& given : arguments.keys()) {
        const bool known = std::ranges::any_of(
            spec.fields, [&given](const Field& field) { return given == field.name; });
        if (!known)
            return QStringLiteral("unknown argument \"%1\"").arg(given);
    }
    for (const Field& field : spec.fields) {
        const QJsonValue value = arguments.value(QString(field.name));
        if (value.isUndefined() || value.isNull()) {
            if (field.required == Required::Yes)
                return QStringLiteral("\"%1\" is required").arg(QString(field.name));
            continue;
        }
        if (!fits(value, field.type))
            return QStringLiteral("\"%1\" must be %2")
                .arg(QString(field.name), QString(field.type));
        if (!field.choices.isEmpty()) {
            const QStringList choices = QString(field.choices).split(QLatin1Char(','));
            if (!choices.contains(value.toString()))
                return QStringLiteral("\"%1\" must be one of: %2")
                    .arg(QString(field.name), choices.join(QStringLiteral(", ")));
        }
    }
    return {};
}

} // namespace

std::span<const QLatin1StringView> protocolVersions() {
    return kVersions;
}

// --- ToolCall ---------------------------------------------------------------

bool ToolCall::has(QLatin1StringView key) const {
    const QJsonValue value = arguments.value(QString(key));
    return !value.isUndefined() && !value.isNull();
}

QString ToolCall::text(QLatin1StringView key, const QString& fallback) const {
    return has(key) ? arguments.value(QString(key)).toString() : fallback;
}

int ToolCall::number(QLatin1StringView key, int fallback) const {
    return has(key) ? arguments.value(QString(key)).toInt(fallback) : fallback;
}

bool ToolCall::flag(QLatin1StringView key, bool fallback) const {
    return has(key) ? arguments.value(QString(key)).toBool(fallback) : fallback;
}

// --- ToolReply --------------------------------------------------------------

ToolReply::ToolReply(QJsonValue id, std::function<void(const QByteArray&)> answer)
    : m_slot(std::make_shared<Slot>(
          Slot{.id = std::move(id), .answer = std::move(answer), .answered = false})) {}

bool ToolReply::answered() const {
    return m_slot == nullptr || m_slot->answered;
}

void ToolReply::ok(const QJsonObject& content) const {
    if (m_slot == nullptr || m_slot->answered)
        return;
    m_slot->answered = true;
    // Both shapes on purpose: structuredContent is the modern one, the text
    // block is what every revision since 2024-11-05 understands, and the
    // specification allows a result to carry the two together.
    const QJsonObject block{{"type"_L1, "text"_L1},
                            {"text"_L1, QString::fromUtf8(encode(content))}};
    const QJsonObject result{{"content"_L1, QJsonArray{block}},
                             {"structuredContent"_L1, content},
                             {"isError"_L1, false}};
    if (m_slot->answer)
        m_slot->answer(encode(rpcResult(m_slot->id, result)));
}

void ToolReply::no(const QString& why) const {
    if (m_slot == nullptr || m_slot->answered)
        return;
    m_slot->answered = true;
    const QJsonObject block{{"type"_L1, "text"_L1}, {"text"_L1, why}};
    const QJsonObject result{{"content"_L1, QJsonArray{block}}, {"isError"_L1, true}};
    if (m_slot->answer)
        m_slot->answer(encode(rpcResult(m_slot->id, result)));
}

// --- McpServer --------------------------------------------------------------

McpServer::McpServer(QObject* parent)
    : QObject(parent), m_name(QStringLiteral("Allods Addon Studio")), m_version(QStringLiteral("0")) {}

McpServer::~McpServer() = default;

bool McpServer::addTool(QLatin1StringView name, ToolHandler handler) {
    if (findTool(QString(name)) == nullptr)
        return false;
    m_handlers.insert(QString(name), std::move(handler));
    return true;
}

void McpServer::setGate(Gate gate) {
    m_gate = std::move(gate);
}

void McpServer::setIdentity(QString name, QString version) {
    m_name = std::move(name);
    m_version = std::move(version);
}

bool McpServer::offers(const ToolSpec& spec) const {
    if (!m_handlers.contains(QString(spec.name)))
        return false;
    return !m_gate || m_gate(spec);
}

QJsonArray McpServer::offeredTools() const {
    QJsonArray tools;
    for (const ToolSpec& spec : toolCatalog())
        if (offers(spec))
            tools.append(toolDescription(spec));
    return tools;
}

void McpServer::handle(const QByteArray& body, const Answer& answer) {
    const std::expected<RpcRequest, RpcFault> parsed = parseFrame(body);
    if (!parsed) {
        emit traffic(QStringLiteral("refused: %1").arg(parsed.error().message));
        answer(encode(rpcFault(parsed.error())));
        return;
    }
    const RpcRequest& request = *parsed;

    // A notification is answered by saying nothing at all. MCP sends
    // notifications/initialized right after the handshake and cancellations
    // later; replying to one is itself a protocol error.
    if (request.isNotification()) {
        emit traffic(QStringLiteral("note %1").arg(request.method));
        answer({});
        return;
    }

    emit traffic(request.method);

    if (request.method == QLatin1StringView("initialize")) {
        const QString asked = request.params.value("protocolVersion"_L1).toString();
        const bool known = std::ranges::any_of(
            kVersions, [&asked](QLatin1StringView version) { return asked == version; });
        const QJsonObject result{
            {"protocolVersion"_L1, known ? asked : QString(kVersions.front())},
            {"capabilities"_L1, QJsonObject{{"tools"_L1, QJsonObject{{"listChanged"_L1, false}}}}},
            {"serverInfo"_L1, QJsonObject{{"name"_L1, m_name}, {"version"_L1, m_version}}}};
        answer(encode(rpcResult(request.id, result)));
        return;
    }

    if (request.method == QLatin1StringView("ping")) {
        answer(encode(rpcResult(request.id, QJsonObject{})));
        return;
    }

    if (request.method == QLatin1StringView("tools/list")) {
        answer(encode(rpcResult(request.id, QJsonObject{{"tools"_L1, offeredTools()}})));
        return;
    }

    if (request.method == QLatin1StringView("tools/call")) {
        callTool(request, answer);
        return;
    }

    answer(encode(rpcFault(request.id, RpcError::MethodNotFound,
                           QStringLiteral("no such method: %1").arg(request.method))));
}

void McpServer::callTool(const RpcRequest& request, const Answer& answer) {
    const QString name = request.params.value("name"_L1).toString();
    const ToolSpec* spec = findTool(name);
    // An unknown tool is a protocol error, not a refusal: the agent asked for
    // something that does not exist, and no retry of the same call can work.
    // A gated-off tool answers the same way, and on purpose -- "you may not"
    // and "there is no such thing" are the same sentence to a caller who was
    // never shown the tool in tools/list.
    if (spec == nullptr || !offers(*spec)) {
        answer(encode(rpcFault(request.id, RpcError::InvalidParams,
                               QStringLiteral("no such tool: %1").arg(name))));
        return;
    }

    const QJsonValue arguments = request.params.value("arguments"_L1);
    if (!arguments.isUndefined() && !arguments.isNull() && !arguments.isObject()) {
        answer(encode(rpcFault(request.id, RpcError::InvalidParams,
                               QStringLiteral("arguments must be an object"))));
        return;
    }

    const ToolCall call{.spec = spec, .arguments = arguments.toObject()};
    const ToolReply reply(request.id, answer);

    // Arguments that do not fit answer as isError rather than as a protocol
    // error: an agent can read the complaint and call again, which is exactly
    // what we want it to do.
    const QString complaint = mismatch(*spec, call.arguments);
    if (!complaint.isEmpty()) {
        reply.no(complaint);
        return;
    }

    m_handlers.value(name)(call, reply);
}

} // namespace aoui::mcp
