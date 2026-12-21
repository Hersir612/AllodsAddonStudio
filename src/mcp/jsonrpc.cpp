#include "mcp/jsonrpc.h"

#include <expected>
#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLatin1StringView>

namespace aoui::mcp {

namespace {

constexpr auto kVersion = "2.0";

} // namespace

std::expected<RpcRequest, RpcFault> parseFrame(const QByteArray& body) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError)
        return std::unexpected(RpcFault{.code = RpcError::Parse, .message = error.errorString()});

    if (document.isArray())
        return std::unexpected(
            RpcFault{.code = RpcError::InvalidRequest,
                     .message = QStringLiteral("batched frames are not accepted")});
    if (!document.isObject())
        return std::unexpected(RpcFault{.code = RpcError::InvalidRequest,
                                        .message = QStringLiteral("frame is not an object")});

    const QJsonObject frame = document.object();
    // The id is read FIRST and travels with every refusal below: a client that
    // gets an answer without its id has no way to match it and waits for ever.
    QJsonValue id = frame.value(QLatin1StringView("id"));
    if (!id.isDouble() && !id.isString())
        id = QJsonValue(); // absent, or a shape JSON-RPC does not allow for an id

    if (frame.value(QLatin1StringView("jsonrpc")).toString() != QLatin1StringView(kVersion))
        return std::unexpected(RpcFault{.code = RpcError::InvalidRequest,
                                        .message = QStringLiteral("jsonrpc must be \"2.0\""),
                                        .id = id});

    const QJsonValue method = frame.value(QLatin1StringView("method"));
    if (!method.isString() || method.toString().isEmpty())
        return std::unexpected(RpcFault{.code = RpcError::InvalidRequest,
                                        .message = QStringLiteral("method must be a string"),
                                        .id = id});

    // Absent params is the same as empty params. An array of positional
    // arguments is legal JSON-RPC but appears nowhere in MCP, so it is refused
    // rather than silently read as nothing.
    const QJsonValue params = frame.value(QLatin1StringView("params"));
    if (!params.isUndefined() && !params.isNull() && !params.isObject())
        return std::unexpected(RpcFault{.code = RpcError::InvalidParams,
                                        .message = QStringLiteral("params must be an object"),
                                        .id = id});

    return RpcRequest{.id = id, .method = method.toString(), .params = params.toObject()};
}

QJsonObject rpcResult(const QJsonValue& id, QJsonObject result) {
    return QJsonObject{{QLatin1StringView("jsonrpc"), QLatin1StringView(kVersion)},
                       {QLatin1StringView("id"), id},
                       {QLatin1StringView("result"), std::move(result)}};
}

QJsonObject rpcFault(const RpcFault& fault) {
    const QJsonObject error{{QLatin1StringView("code"), std::to_underlying(fault.code)},
                            {QLatin1StringView("message"), fault.message}};
    return QJsonObject{{QLatin1StringView("jsonrpc"), QLatin1StringView(kVersion)},
                       {QLatin1StringView("id"), fault.id},
                       {QLatin1StringView("error"), error}};
}

QJsonObject rpcFault(const QJsonValue& id, RpcError code, const QString& message) {
    return rpcFault(RpcFault{.code = code, .message = message, .id = id});
}

} // namespace aoui::mcp
