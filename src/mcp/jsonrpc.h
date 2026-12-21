#pragma once

// JSON-RPC 2.0, the half of it MCP actually speaks.
//
// A frame arrives as the body of one POST and leaves as the body of its
// answer: no framing of our own, no Content-Length dance (that is LSP, and
// src/app/LspClient.cpp is where it lives). What is left is the envelope --
// which fields must be there, which id shape comes back, and which number
// names which failure.
//
// Batches are refused rather than half-supported. The 2025-06-18 revision of
// the MCP specification removed them, and a server that accepts an array it
// answers wrongly is worse than one that says no.
//
// Everything here treats its input as hostile: a body is bytes off a socket.
// Nothing raises, nothing asserts; a bad frame is a value that says so.

#include <cstdint>
#include <expected>

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace aoui::mcp {

// The standard codes. Named so a reader does not have to remember which of the
// five negative numbers means what.
//
// The base type is the protocol's, not the value set's: JSON-RPC reserves
// -32000..-32099 for implementation-defined server errors and MCP adds
// -32800 for a cancelled request, which int16_t (down to -32768) has no room
// for. Narrowing now would have to be undone by the first code we add.
// см. docs/guideline-exceptions.md#21
// NOLINTNEXTLINE(performance-enum-size)
enum class RpcError : std::int32_t {
    Parse = -32700,          // the body was not JSON
    InvalidRequest = -32600, // it was JSON, but not a JSON-RPC frame
    MethodNotFound = -32601,
    InvalidParams = -32602,
    Internal = -32603,
};

// A frame that could not be understood, and the id to blame it on. The id is
// carried because a client matches answers by it: a refusal with a null id is
// an answer the client cannot attribute, and it will wait for ever.
struct RpcFault {
    RpcError code = RpcError::InvalidRequest;
    QString message{};
    QJsonValue id{}; // null when the frame was too broken to hold one
};

struct RpcRequest {
    QJsonValue id{}; // number or string, echoed back verbatim; null = notification
    QString method{};
    QJsonObject params{};

    // A notification wants no answer at all. MCP sends several
    // (notifications/initialized, notifications/cancelled), and answering one
    // is a protocol error.
    [[nodiscard]] bool isNotification() const { return id.isNull(); }
};

[[nodiscard]] std::expected<RpcRequest, RpcFault> parseFrame(const QByteArray& body);

[[nodiscard]] QJsonObject rpcResult(const QJsonValue& id, QJsonObject result);
[[nodiscard]] QJsonObject rpcFault(const RpcFault& fault);
[[nodiscard]] QJsonObject rpcFault(const QJsonValue& id, RpcError code, const QString& message);

} // namespace aoui::mcp
