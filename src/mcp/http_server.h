#pragma once

// The smallest HTTP/1.1 server that can carry MCP, built on QTcpServer.
//
// Not a general web server and never to become one. MCP's Streamable HTTP
// transport needs exactly one shape: a POST whose body is a JSON-RPC frame,
// answered with a JSON body. The spec lets a server refuse the streaming half
// (GET for a server-initiated channel) with 405, and this one does -- nothing
// in the editor pushes messages at an agent.
//
// Qt has no HTTP server module on this toolchain: neither the host Qt nor the
// mingw cross-Qt ships QtHttpServer, and there is no QtWebSockets either. Qt
// Creator hit the same wall and carries its own minihttpserver.h for it.
//
// EVERY BYTE THAT ARRIVES HERE IS UNTRUSTED INPUT (docs/conventions.md): a
// truncated frame, a header without a colon, a Content-Length of 2^40, a body
// that never finishes -- each is answered with a refusal or a status code, and
// none may abort the editor. Hence the named ceilings below and a parser that
// is a pure function over a buffer, testable without a socket.
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>

class QTcpServer;
class QTcpSocket;

namespace aoui::mcp {

// Ceilings on what a request may be. Named, because a bare number in a parser
// is a security decision with no one's name on it. The body ceiling matches
// the LSP client's (src/app/LspClient.cpp) -- the same question, answered the
// same way twice would only drift.
inline constexpr qsizetype kMaxRequestLine = qsizetype{8} * 1024;
inline constexpr qsizetype kMaxHeaderBytes = qsizetype{64} * 1024;
inline constexpr qsizetype kMaxHeaderCount = 100;
inline constexpr qsizetype kMaxBody = qsizetype{16} * 1024 * 1024;

// One request, after the parser was satisfied with it. Header names are
// lowercased on the way in: HTTP says they are case-insensitive, and a reader
// that remembers that at every call site eventually forgets once.
struct HttpRequest {
    QByteArray method{};
    QByteArray target{};
    std::vector<std::pair<QByteArray, QByteArray>> headers{};
    QByteArray body{};
    // Whether the connection survives this exchange. HTTP/1.1 keeps it unless
    // told otherwise; HTTP/1.0 is the other way round.
    enum class KeepAlive : std::uint8_t { No, Yes } keepAlive = KeepAlive::Yes;

    // Empty when absent. A header sent twice answers with the first: MCP sends
    // none of these twice, and picking a rule beats picking whichever arrived
    // last.
    [[nodiscard]] QByteArray header(QByteArrayView name) const;
};

// What the parser made of the bytes it has been given so far.
enum class ParseState : std::uint8_t {
    NeedMore, // a complete request is not in the buffer yet
    Ready,    // `request` is filled, its bytes are gone from the buffer
    Failed,   // the stream is unusable; `refusal` says why and `status` answers
};

struct ParseResult {
    ParseState state = ParseState::NeedMore;
    HttpRequest request{};
    QString refusal{}; // filled when Failed
    int status = 400;  // the status code the refusal deserves
};

// Takes one complete request out of `buffer`, consuming exactly its bytes.
// A pure function over the buffer on purpose: the cases worth being wrong
// about -- a frame split across TCP packets, two requests in one packet, a
// Content-Length that lies -- are questions about bytes, and answering them
// should not need a socket, a port or a running editor.
[[nodiscard]] ParseResult takeRequest(QByteArray& buffer);

// The right to answer one request, exactly once, whenever the answer is ready.
//
// Copyable and shared because of the rule the whole subsystem rests on: a tool
// handler must never block. The one tool that waits for something (the next
// debugger stop) keeps a Responder, returns immediately, and answers later
// from a signal or a timer. A Responder whose socket died just goes quiet.
class Responder {
public:
    Responder() = default;
    // `onAnswered` lets the server know the exchange is over so it may read the
    // next request off the same connection. Defaulted away for tests, which
    // answer into a socket pair and have no connection bookkeeping.
    explicit Responder(QTcpSocket* socket, HttpRequest::KeepAlive keepAlive,
                       std::function<void()> onAnswered = {});

    void send(int status, QByteArrayView contentType, const QByteArray& body) const;
    // 200 with a JSON body, the answer almost every call wants.
    void sendJson(const QByteArray& json) const;
    // A status with a one-line text body -- 401, 404, 405, 413.
    void sendStatus(int status, QByteArrayView text) const;

    [[nodiscard]] bool answered() const;
    // False once the peer hung up: an answer nobody will read is not an error,
    // and a deferred answer has to be able to ask.
    [[nodiscard]] bool alive() const;

private:
    struct Channel {
        QPointer<QTcpSocket> socket{};
        HttpRequest::KeepAlive keepAlive = HttpRequest::KeepAlive::Yes;
        std::function<void()> onAnswered{};
        bool answered = false;
    };
    std::shared_ptr<Channel> m_channel{};
};

// The listener. Loopback only, and that is not a setting: an editor for game
// addons has no business answering the network, and an option to do it would
// only ever be turned on by someone who did not need it.
class HttpServer : public QObject {
    Q_OBJECT

public:
    explicit HttpServer(QObject* parent = nullptr);
    ~HttpServer() override;

    HttpServer(const HttpServer&) = delete ("the server owns its socket");
    HttpServer& operator=(const HttpServer&) = delete ("the server owns its socket");
    HttpServer(HttpServer&&) = delete ("the server owns its socket");
    HttpServer& operator=(HttpServer&&) = delete ("the server owns its socket");

    // Called for every well-formed request. The handler owns the answer: it
    // may respond inside the call or keep the Responder and answer later.
    using Handler = std::function<void(const HttpRequest&, const Responder&)>;
    void setHandler(Handler handler);

    // The port actually bound, or why it could not be. Port 0 asks the OS for
    // a free one -- which the self-test wants and a person does not, because
    // it would change under the .mcp.json they wrote once.
    [[nodiscard]] std::expected<quint16, QString> listen(quint16 port);
    void close();
    [[nodiscard]] bool listening() const;
    [[nodiscard]] quint16 port() const;

signals:
    // A malformed request, for the Output dock. Not an error of the editor's:
    // somebody spoke the wrong thing at the socket, and the log is where that
    // belongs.
    void refused(const QString& why);

private:
    // Per connection: what has arrived, and whether we are still waiting to
    // answer the last request. HTTP/1.1 responses must come back in the order
    // the requests came in, so a connection with an unanswered request does
    // not get parsed further -- pipelining stays correct by never starting.
    struct Connection {
        QByteArray buffer{};
        Responder pending{};
        bool awaitingAnswer = false;
    };

    void acceptPending();
    void readFrom(QTcpSocket* socket);
    void drain(QTcpSocket* socket, Connection& conn);

    QTcpServer* m_server = nullptr;
    QHash<QTcpSocket*, Connection> m_connections{};
    Handler m_handler{};
};

} // namespace aoui::mcp
