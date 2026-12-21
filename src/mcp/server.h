#pragma once

// The MCP endpoint: initialize, ping, tools/list, tools/call.
//
// It knows nothing about sockets. A body of JSON goes in, a body of JSON comes
// out -- possibly later, because one tool (debug_wait) answers when the run
// stops rather than when it was asked. That separation is what lets the whole
// protocol be tested without a port, a window or a running addon.
//
// What it deliberately does NOT implement: resources, prompts, completions,
// server-initiated notifications, sessions, and the SSE half of Streamable
// HTTP. Claude Code documents none of those as supported on its side, and a
// capability that is advertised but untested is a promise nobody checked.

#include <functional>
#include <memory>
#include <span>

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>
#include <QObject>
#include <QString>

#include "mcp/jsonrpc.h"
#include "mcp/tool_catalog.h"

namespace aoui::mcp {

// The revisions this server will agree to, newest first. `initialize` echoes
// back the one the client asked for when it is on this list, and the newest
// otherwise -- which is what the specification asks for and what saves us
// from having to know which revision any given client speaks.
[[nodiscard]] std::span<const QLatin1StringView> protocolVersions();

// A call whose arguments already fit the tool's schema.
struct ToolCall {
    const ToolSpec* spec = nullptr;
    QJsonObject arguments{};

    [[nodiscard]] QString text(QLatin1StringView key, const QString& fallback = {}) const;
    [[nodiscard]] int number(QLatin1StringView key, int fallback = 0) const;
    [[nodiscard]] bool flag(QLatin1StringView key, bool fallback = false) const;
    [[nodiscard]] bool has(QLatin1StringView key) const;
};

// The right to answer one tool call, exactly once, whenever the answer exists.
// Copyable for the same reason Responder is: the tool that waits for a stop
// keeps one and lets its handler return.
class ToolReply {
public:
    ToolReply() = default;
    ToolReply(QJsonValue id, std::function<void(const QByteArray&)> answer);

    // The tool did what was asked. `content` becomes both structuredContent
    // and, serialised, the text content block -- older clients read one, newer
    // ones the other, and MCP allows both in the same result.
    void ok(const QJsonObject& content) const;
    // The tool refused. This is isError inside a normal result, not a JSON-RPC
    // error: the difference matters to an agent, which can read a refusal and
    // try something else but can only give up on a protocol error.
    void no(const QString& why) const;

    [[nodiscard]] bool answered() const;

private:
    struct Slot {
        QJsonValue id{};
        std::function<void(const QByteArray&)> answer{};
        bool answered = false;
    };
    std::shared_ptr<Slot> m_slot{};
};

using ToolHandler = std::function<void(const ToolCall&, const ToolReply&)>;

class McpServer : public QObject {
    Q_OBJECT

public:
    explicit McpServer(QObject* parent = nullptr);
    ~McpServer() override;

    McpServer(const McpServer&) = delete ("the server owns its handlers");
    McpServer& operator=(const McpServer&) = delete ("the server owns its handlers");
    McpServer(McpServer&&) = delete ("the server owns its handlers");
    McpServer& operator=(McpServer&&) = delete ("the server owns its handlers");

    // False when `name` is in no catalog entry. The catalog is the contract:
    // a handler for a tool nobody documented would be invisible to tools/list
    // and unreachable from an agent, which is a bug worth failing loudly for.
    [[nodiscard]] bool addTool(QLatin1StringView name, ToolHandler handler);

    // Whether a registered tool is offered right now. This is where the
    // settings gates land -- a tool the gate rejects is neither listed nor
    // callable, so an agent never sees a door it may not open.
    using Gate = std::function<bool(const ToolSpec&)>;
    void setGate(Gate gate);

    // The server's name and version in `initialize`.
    void setIdentity(QString name, QString version);

    // How an answer leaves. An EMPTY payload means there is nothing to say --
    // the frame was a notification, and MCP answers those with 202 and no body.
    using Answer = std::function<void(const QByteArray& payload)>;
    void handle(const QByteArray& body, const Answer& answer);

    // Every tool currently offered, as tools/list would describe them.
    [[nodiscard]] QJsonArray offeredTools() const;

signals:
    // One line of traffic for the Output dock: what was asked and how it went.
    void traffic(const QString& line);

private:
    [[nodiscard]] bool offers(const ToolSpec& spec) const;
    void callTool(const RpcRequest& request, const Answer& answer);

    QHash<QString, ToolHandler> m_handlers{};
    Gate m_gate{};
    QString m_name{};
    QString m_version{};
};

} // namespace aoui::mcp
