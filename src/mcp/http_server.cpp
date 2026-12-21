#include "mcp/http_server.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include <QHostAddress>
#include <QList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace aoui::mcp {

namespace {

// The end of a request head, and the separator inside it.
constexpr auto kHeadEnd = "\r\n\r\n";
constexpr auto kLineEnd = "\r\n";
constexpr qsizetype kHeadEndLength = 4;

// The reason phrase for the handful of codes this server can produce. Not a
// table of all of HTTP: a code appearing here without a phrase is a code
// nothing sends, and the compiler cannot say that, so the default does.
[[nodiscard]] QByteArray reasonFor(int status) {
    switch (status) {
    case 200:
        return QByteArrayLiteral("OK");
    case 202: // a notification, acknowledged and not replied to
        return QByteArrayLiteral("Accepted");
    case 400:
        return QByteArrayLiteral("Bad Request");
    case 401:
        return QByteArrayLiteral("Unauthorized");
    case 404:
        return QByteArrayLiteral("Not Found");
    case 405:
        return QByteArrayLiteral("Method Not Allowed");
    case 413:
        return QByteArrayLiteral("Content Too Large");
    case 431:
        return QByteArrayLiteral("Request Header Fields Too Large");
    case 500:
        return QByteArrayLiteral("Internal Server Error");
    case 501:
        return QByteArrayLiteral("Not Implemented");
    default:
        return QByteArrayLiteral("Error");
    }
}

[[nodiscard]] ParseResult failure(QString why, int status) {
    return ParseResult{.state = ParseState::Failed, .refusal = std::move(why), .status = status};
}

// One header line into a lowercased name and a trimmed value. Nothing when the
// line carries no colon -- a continuation line (obs-fold) counts as that, and
// obs-fold has been deprecated for a decade.
[[nodiscard]] std::optional<std::pair<QByteArray, QByteArray>> splitHeader(const QByteArray& line) {
    const qsizetype colon = line.indexOf(':');
    if (colon <= 0)
        return std::nullopt;
    return std::pair{line.left(colon).toLower(), line.mid(colon + 1).trimmed()};
}

} // namespace

QByteArray HttpRequest::header(QByteArrayView name) const {
    const QByteArray wanted = name.toByteArray().toLower();
    const auto at = std::ranges::find_if(
        headers, [&wanted](const auto& entry) { return entry.first == wanted; });
    return at == headers.end() ? QByteArray{} : at->second;
}

ParseResult takeRequest(QByteArray& buffer) {
    const qsizetype headEnd = buffer.indexOf(kHeadEnd);
    if (headEnd < 0) {
        // Nothing usable yet -- but a head that never ends is a client wedging
        // the connection open, not a slow network.
        if (buffer.size() > kMaxRequestLine + kMaxHeaderBytes)
            return failure(QStringLiteral("request head never ended"), 431);
        return ParseResult{};
    }

    const QByteArray head = buffer.left(headEnd);
    const QList<QByteArray> lines = head.split('\n');
    // split('\n') leaves the \r on every line; the request line is lines[0].
    const QByteArray requestLine = lines.value(0).trimmed();
    if (requestLine.size() > kMaxRequestLine)
        return failure(QStringLiteral("request line too long"), 431);

    const QList<QByteArray> parts = requestLine.split(' ');
    if (parts.size() != 3)
        return failure(QStringLiteral("malformed request line"), 400);

    HttpRequest request;
    request.method = parts.at(0).toUpper();
    request.target = parts.at(1);
    const QByteArray version = parts.at(2).toUpper();

    if (head.size() - requestLine.size() > kMaxHeaderBytes)
        return failure(QStringLiteral("headers too large"), 431);

    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        if (line.isEmpty())
            continue;
        if (request.headers.size() >= static_cast<std::size_t>(kMaxHeaderCount))
            return failure(QStringLiteral("too many headers"), 431);
        std::optional<std::pair<QByteArray, QByteArray>> field = splitHeader(line);
        if (!field)
            return failure(QStringLiteral("header without a colon"), 400);
        request.headers.push_back(std::move(*field));
    }

    // Chunked bodies are refused out loud rather than half-read: an MCP client
    // has no reason to send one, and a half-implemented decoder is worse than
    // an honest 501.
    if (request.header("transfer-encoding").toLower().contains("chunked"))
        return failure(QStringLiteral("chunked bodies are not accepted"), 501);

    qsizetype length = 0;
    const QByteArray declared = request.header("content-length");
    if (!declared.isEmpty()) {
        bool numeric = false;
        const qlonglong parsed = declared.toLongLong(&numeric);
        if (!numeric || parsed < 0)
            return failure(QStringLiteral("malformed Content-Length"), 400);
        if (parsed > kMaxBody)
            return failure(QStringLiteral("body larger than the ceiling"), 413);
        length = static_cast<qsizetype>(parsed);
    }

    const qsizetype total = headEnd + kHeadEndLength + length;
    if (buffer.size() < total)
        return ParseResult{}; // the body is still arriving

    request.body = buffer.mid(headEnd + kHeadEndLength, length);

    const QByteArray connection = request.header("connection").toLower();
    const bool http11 = version == QByteArrayLiteral("HTTP/1.1");
    const bool closes = connection.contains("close");
    const bool keeps = connection.contains("keep-alive");
    request.keepAlive =
        (http11 ? !closes : keeps) ? HttpRequest::KeepAlive::Yes : HttpRequest::KeepAlive::No;

    buffer.remove(0, total);
    return ParseResult{.state = ParseState::Ready, .request = std::move(request)};
}

// --- Responder --------------------------------------------------------------

Responder::Responder(QTcpSocket* socket, HttpRequest::KeepAlive keepAlive,
                     std::function<void()> onAnswered)
    : m_channel(std::make_shared<Channel>(Channel{.socket = socket,
                                                  .keepAlive = keepAlive,
                                                  .onAnswered = std::move(onAnswered),
                                                  .answered = false})) {}

bool Responder::answered() const {
    return m_channel == nullptr || m_channel->answered;
}

bool Responder::alive() const {
    return m_channel != nullptr && !m_channel->socket.isNull() &&
           m_channel->socket->state() == QAbstractSocket::ConnectedState;
}

void Responder::send(int status, QByteArrayView contentType, const QByteArray& body) const {
    if (m_channel == nullptr || m_channel->answered)
        return;
    m_channel->answered = true;

    // A dead peer is not a failure: a deferred answer outliving its asker is
    // the normal end of an agent that pressed Ctrl+C.
    if (!m_channel->socket.isNull() &&
        m_channel->socket->state() == QAbstractSocket::ConnectedState) {
        const bool keep = m_channel->keepAlive == HttpRequest::KeepAlive::Yes;
        QByteArray out;
        out += "HTTP/1.1 " + QByteArray::number(status) + ' ' + reasonFor(status) + kLineEnd;
        out += "Content-Type: " + contentType.toByteArray() + kLineEnd;
        out += "Content-Length: " + QByteArray::number(body.size()) + kLineEnd;
        out += QByteArrayLiteral("Connection: ") + (keep ? "keep-alive" : "close") + kLineEnd;
        out += kLineEnd;
        out += body;
        static_cast<void>(m_channel->socket->write(out)); // a short write is the socket's to retry
        if (!keep)
            m_channel->socket->disconnectFromHost();
    }

    if (m_channel->onAnswered)
        m_channel->onAnswered();
}

void Responder::sendJson(const QByteArray& json) const {
    send(200, QByteArrayLiteral("application/json"), json);
}

void Responder::sendStatus(int status, QByteArrayView text) const {
    send(status, QByteArrayLiteral("text/plain; charset=utf-8"), text.toByteArray());
}

// --- HttpServer -------------------------------------------------------------

HttpServer::HttpServer(QObject* parent) : QObject(parent), m_server(new QTcpServer(this)) {
    connect(m_server, &QTcpServer::newConnection, this, &HttpServer::acceptPending);
}

HttpServer::~HttpServer() = default;

void HttpServer::setHandler(Handler handler) {
    m_handler = std::move(handler);
}

std::expected<quint16, QString> HttpServer::listen(quint16 port) {
    close();
    if (!m_server->listen(QHostAddress::LocalHost, port))
        return std::unexpected(m_server->errorString());
    return m_server->serverPort();
}

void HttpServer::close() {
    m_server->close();
    for (auto it = m_connections.keyBegin(); it != m_connections.keyEnd(); ++it)
        (*it)->deleteLater();
    m_connections.clear();
}

bool HttpServer::listening() const {
    return m_server->isListening();
}

quint16 HttpServer::port() const {
    return m_server->serverPort();
}

void HttpServer::acceptPending() {
    while (QTcpSocket* socket = m_server->nextPendingConnection()) {
        m_connections.insert(socket, Connection{});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readFrom(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            m_connections.remove(socket);
            socket->deleteLater();
        });
    }
}

void HttpServer::readFrom(QTcpSocket* socket) {
    const auto at = m_connections.find(socket);
    if (at == m_connections.end())
        return;
    at->buffer += socket->readAll();
    drain(socket, *at);
}

void HttpServer::drain(QTcpSocket* socket, Connection& conn) {
    // One request at a time per connection. HTTP/1.1 wants responses back in
    // the order the requests arrived, and the cheapest way to never get that
    // wrong is to not read ahead while an answer is outstanding.
    while (!conn.awaitingAnswer) {
        const ParseResult parsed = takeRequest(conn.buffer);
        if (parsed.state == ParseState::NeedMore)
            return;
        if (parsed.state == ParseState::Failed) {
            emit refused(parsed.refusal);
            Responder{socket, HttpRequest::KeepAlive::No}.sendStatus(parsed.status,
                                                                     parsed.refusal.toUtf8());
            conn.buffer.clear();
            return;
        }

        conn.awaitingAnswer = true;
        const QPointer<QTcpSocket> guard(socket);
        const Responder responder(socket, parsed.request.keepAlive, [this, guard] {
            if (guard.isNull())
                return;
            // Queued, never direct: a handler that answered inside its own call
            // would otherwise re-enter drain() while still on its stack.
            QTimer::singleShot(0, this, [this, guard] {
                if (guard.isNull())
                    return;
                const auto next = m_connections.find(guard.data());
                if (next == m_connections.end())
                    return;
                next->awaitingAnswer = false;
                drain(guard.data(), *next);
            });
        });
        conn.pending = responder;

        if (m_handler)
            m_handler(parsed.request, responder);
        else
            responder.sendStatus(500, QByteArrayLiteral("no handler"));
        return; // the answer's callback resumes us
    }
}

} // namespace aoui::mcp
