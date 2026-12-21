// The MCP endpoint, everything below the socket.
//
// Three things are worth being wrong about here, and each has its own block.
//
// The HTTP parser reads bytes off a network: a frame arrives split across
// packets, or two arrive in one, or one lies about its length, or its head
// never ends. Every one of those must answer -- with a request, with "not yet"
// or with a status -- and none may hang or abort the editor.
//
// The JSON-RPC envelope decides whether an agent can match an answer to its
// question at all. A refusal that loses the id leaves a client waiting for
// ever, which looks like a hung editor and is not one.
//
// The catalog is the contract four readers share (the wire, the dispatcher,
// the settings table, the guide). A tool with no description, a duplicate
// name or a choice list the handler does not know about are all bugs that
// only an invariant catches -- nothing else rebuilds to check them.

#include <cstddef>
#include <expected>
#include <optional>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QtTest/QtTest>

#include "mcp/http_server.h"
#include "mcp/jsonrpc.h"
#include "mcp/server.h"
#include "mcp/tool_catalog.h"

using namespace aoui::mcp;
using namespace Qt::Literals::StringLiterals;

namespace {

[[nodiscard]] QByteArray frame(const QByteArray& body, const QByteArray& extraHeaders = {},
                               const QByteArray& version = "HTTP/1.1") {
    return "POST /mcp " + version + "\r\nHost: 127.0.0.1\r\n" + extraHeaders +
           "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

[[nodiscard]] QByteArray rpc(const QByteArray& method, const QByteArray& id = "1",
                             const QByteArray& params = "{}") {
    return R"({"jsonrpc":"2.0","id":)" + id + R"(,"method":")" + method + R"(","params":)" +
           params + "}";
}

// One request in, one answer out. Empty means the server said nothing, which
// is what a notification deserves.
[[nodiscard]] QByteArray ask(McpServer& server, const QByteArray& body) {
    QByteArray answer;
    server.handle(body, [&answer](const QByteArray& payload) { answer = payload; });
    return answer;
}

[[nodiscard]] QJsonObject asObject(const QByteArray& payload) {
    return QJsonDocument::fromJson(payload).object();
}

// A server offering one read-only tool that echoes its arguments back.
void addEcho(McpServer& server) {
    const bool added =
        server.addTool("editor_status"_L1, [](const ToolCall& call, const ToolReply& reply) {
            reply.ok(QJsonObject{{"echo"_L1, call.arguments}});
        });
    QVERIFY(added);
}

class TestMcp : public QObject {
    Q_OBJECT

private slots:
    // --- the HTTP parser ---------------------------------------------------

    void aWholeRequestIsTakenAndItsBytesAreGone() {
        QByteArray buffer = frame(R"({"a":1})");
        const ParseResult parsed = takeRequest(buffer);
        QCOMPARE(parsed.state, ParseState::Ready);
        QCOMPARE(parsed.request.method, QByteArrayLiteral("POST"));
        QCOMPARE(parsed.request.target, QByteArrayLiteral("/mcp"));
        QCOMPARE(parsed.request.body, QByteArrayLiteral(R"({"a":1})"));
        QVERIFY(buffer.isEmpty());
    }

    void aFrameSplitAcrossPacketsWaitsForTheRest() {
        const QByteArray whole = frame(R"({"a":1})");
        // Split inside the head, then inside the body: both halves of the
        // parser have to be able to say "not yet".
        for (const qsizetype cut : {qsizetype{10}, whole.size() - 3}) {
            QByteArray buffer = whole.left(cut);
            QCOMPARE(takeRequest(buffer).state, ParseState::NeedMore);
            QCOMPARE(buffer.size(), cut); // nothing consumed while waiting
            buffer += whole.mid(cut);
            const ParseResult parsed = takeRequest(buffer);
            QCOMPARE(parsed.state, ParseState::Ready);
            QCOMPARE(parsed.request.body, QByteArrayLiteral(R"({"a":1})"));
        }
    }

    void twoRequestsInOnePacketComeOutInOrder() {
        QByteArray buffer = frame(R"({"n":1})") + frame(R"({"n":2})");
        const ParseResult first = takeRequest(buffer);
        QCOMPARE(first.state, ParseState::Ready);
        QCOMPARE(first.request.body, QByteArrayLiteral(R"({"n":1})"));
        const ParseResult second = takeRequest(buffer);
        QCOMPARE(second.state, ParseState::Ready);
        QCOMPARE(second.request.body, QByteArrayLiteral(R"({"n":2})"));
        QVERIFY(buffer.isEmpty());
    }

    void headerNamesAreCaseInsensitive() {
        QByteArray buffer = frame("{}", "AuThOrIzAtIoN: Bearer abc\r\n");
        const ParseResult parsed = takeRequest(buffer);
        QCOMPARE(parsed.state, ParseState::Ready);
        QCOMPARE(parsed.request.header("authorization"), QByteArrayLiteral("Bearer abc"));
        QCOMPARE(parsed.request.header("AUTHORIZATION"), QByteArrayLiteral("Bearer abc"));
        QVERIFY(parsed.request.header("nothing").isEmpty());
    }

    void aMalformedRequestIsRefusedWithAStatusAndNeverHangs() {
        struct Case {
            QByteArray bytes;
            int status = 0;
            const char* what = nullptr;
        };
        const QList<Case> cases{
            {.bytes = "POST /mcp\r\n\r\n", .status = 400, .what = "request line of two tokens"},
            {.bytes = "POST /mcp HTTP/1.1\r\nbroken\r\n\r\n",
             .status = 400,
             .what = "header without a colon"},
            {.bytes = "POST /mcp HTTP/1.1\r\nContent-Length: nine\r\n\r\n",
             .status = 400,
             .what = "Content-Length that is not a number"},
            {.bytes = "POST /mcp HTTP/1.1\r\nContent-Length: -1\r\n\r\n",
             .status = 400,
             .what = "negative Content-Length"},
            {.bytes = "POST /mcp HTTP/1.1\r\nContent-Length: 99999999999\r\n\r\n",
             .status = 413,
             .what = "body past the ceiling"},
            {.bytes = "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",
             .status = 501,
             .what = "chunked body"},
        };
        for (const Case& one : cases) {
            QByteArray buffer = one.bytes;
            const ParseResult parsed = takeRequest(buffer);
            QVERIFY2(parsed.state == ParseState::Failed, one.what);
            QCOMPARE(parsed.status, one.status);
            QVERIFY2(!parsed.refusal.isEmpty(), one.what);
        }
    }

    void aHeadThatNeverEndsIsRefusedRatherThanBuffered() {
        QByteArray buffer = "POST /mcp HTTP/1.1\r\nX: " + QByteArray(kMaxHeaderBytes, 'a');
        QCOMPARE(takeRequest(buffer).state, ParseState::NeedMore);
        buffer += QByteArray(kMaxRequestLine, 'a');
        const ParseResult parsed = takeRequest(buffer);
        QCOMPARE(parsed.state, ParseState::Failed);
        QCOMPARE(parsed.status, 431);
    }

    void keepAliveFollowsTheVersionThenTheHeader() {
        struct Case {
            QByteArray version;
            QByteArray header;
            HttpRequest::KeepAlive expected = HttpRequest::KeepAlive::Yes;
        };
        const QList<Case> cases{
            {.version = "HTTP/1.1", .header = {}, .expected = HttpRequest::KeepAlive::Yes},
            {.version = "HTTP/1.1",
             .header = "Connection: close\r\n",
             .expected = HttpRequest::KeepAlive::No},
            {.version = "HTTP/1.0", .header = {}, .expected = HttpRequest::KeepAlive::No},
            {.version = "HTTP/1.0",
             .header = "Connection: keep-alive\r\n",
             .expected = HttpRequest::KeepAlive::Yes},
        };
        for (const Case& one : cases) {
            QByteArray buffer = frame("{}", one.header, one.version);
            const ParseResult parsed = takeRequest(buffer);
            QCOMPARE(parsed.state, ParseState::Ready);
            QCOMPARE(parsed.request.keepAlive, one.expected);
        }
    }

    // --- the JSON-RPC envelope ---------------------------------------------

    void brokenJsonIsAParseError() {
        const std::expected<RpcRequest, RpcFault> parsed = parseFrame("{not json");
        QVERIFY(!parsed);
        QCOMPARE(parsed.error().code, RpcError::Parse);
    }

    void batchedFramesAreRefusedOutLoud() {
        const std::expected<RpcRequest, RpcFault> parsed = parseFrame(R"([{"jsonrpc":"2.0"}])");
        QVERIFY(!parsed);
        QCOMPARE(parsed.error().code, RpcError::InvalidRequest);
    }

    void aRefusalCarriesTheIdSoTheClientCanMatchIt() {
        // Without this the client has an answer it cannot attribute and waits
        // for ever -- which looks exactly like a hung editor.
        const std::expected<RpcRequest, RpcFault> parsed =
            parseFrame(R"({"jsonrpc":"1.0","id":7,"method":"ping"})");
        QVERIFY(!parsed);
        QCOMPARE(parsed.error().id.toInt(), 7);
        QCOMPARE(asObject(QJsonDocument(rpcFault(parsed.error())).toJson()).value("id"_L1).toInt(),
                 7);
    }

    void aFrameWithoutAnIdIsANotification() {
        const std::expected<RpcRequest, RpcFault> parsed =
            parseFrame(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        QVERIFY(parsed);
        QVERIFY(parsed->isNotification());
    }

    void paramsMustBeAnObject() {
        const std::expected<RpcRequest, RpcFault> parsed =
            parseFrame(R"({"jsonrpc":"2.0","id":1,"method":"ping","params":[1,2]})");
        QVERIFY(!parsed);
        QCOMPARE(parsed.error().code, RpcError::InvalidParams);
    }

    // --- the endpoint ------------------------------------------------------

    void initializeEchoesAKnownVersionAndSubstitutesAnUnknownOne() {
        McpServer server;
        const QJsonObject known =
            asObject(ask(server, rpc("initialize", "1", R"({"protocolVersion":"2024-11-05"})")));
        QCOMPARE(known.value("result"_L1).toObject().value("protocolVersion"_L1).toString(),
                 QStringLiteral("2024-11-05"));

        const QJsonObject unknown =
            asObject(ask(server, rpc("initialize", "1", R"({"protocolVersion":"1999-01-01"})")));
        QCOMPARE(unknown.value("result"_L1).toObject().value("protocolVersion"_L1).toString(),
                 QString(protocolVersions().front()));
    }

    void pingAnswersAndAnUnknownMethodDoesNot() {
        McpServer server;
        QVERIFY(asObject(ask(server, rpc("ping"))).contains("result"_L1));
        const QJsonObject missing = asObject(ask(server, rpc("nonesuch")));
        QCOMPARE(missing.value("error"_L1).toObject().value("code"_L1).toInt(),
                 static_cast<int>(RpcError::MethodNotFound));
    }

    void aNotificationIsAnsweredWithNothingAtAll() {
        McpServer server;
        QVERIFY(ask(server, R"({"jsonrpc":"2.0","method":"notifications/initialized"})").isEmpty());
    }

    void toolsListOffersOnlyWhatWasRegistered() {
        McpServer server;
        QVERIFY(asObject(ask(server, rpc("tools/list")))
                    .value("result"_L1)
                    .toObject()
                    .value("tools"_L1)
                    .toArray()
                    .isEmpty());
        addEcho(server);
        const QJsonArray tools = asObject(ask(server, rpc("tools/list")))
                                     .value("result"_L1)
                                     .toObject()
                                     .value("tools"_L1)
                                     .toArray();
        QCOMPARE(tools.size(), 1);
        QCOMPARE(tools.at(0).toObject().value("name"_L1).toString(),
                 QStringLiteral("editor_status"));
        QVERIFY(tools.at(0)
                    .toObject()
                    .value("annotations"_L1)
                    .toObject()
                    .value("readOnlyHint"_L1)
                    .toBool());
    }

    void aGateHidesAToolFromTheListAndFromCallsAlike() {
        // The two have to agree: a tool an agent cannot see but can call is a
        // door that is locked only in the picture of the house.
        McpServer server;
        addEcho(server);
        server.setGate([](const ToolSpec&) { return false; });
        QVERIFY(asObject(ask(server, rpc("tools/list")))
                    .value("result"_L1)
                    .toObject()
                    .value("tools"_L1)
                    .toArray()
                    .isEmpty());
        const QJsonObject called =
            asObject(ask(server, rpc("tools/call", "1", R"({"name":"editor_status"})")));
        QCOMPARE(called.value("error"_L1).toObject().value("code"_L1).toInt(),
                 static_cast<int>(RpcError::InvalidParams));
    }

    void addToolRefusesANameTheCatalogDoesNotKnow() {
        McpServer server;
        QVERIFY(!server.addTool("no_such_tool"_L1, [](const ToolCall&, const ToolReply&) {}));
    }

    void argumentsThatDoNotFitAnswerAsIsErrorSoTheAgentCanRetry() {
        McpServer server;
        const bool added =
            server.addTool("break_add"_L1, [](const ToolCall&, const ToolReply& reply) {
                reply.ok(QJsonObject{{"index"_L1, 0}});
            });
        QVERIFY(added);

        struct Case {
            QByteArray arguments;
            const char* what = nullptr;
        };
        const QList<Case> cases{
            {.arguments = "{}", .what = "a required argument is missing"},
            {.arguments = R"({"kind":"line","nonesuch":1})", .what = "an unknown argument"},
            {.arguments = R"({"kind":"sideways"})", .what = "a choice outside the list"},
            {.arguments = R"({"kind":"line","line":1.5})", .what = "a fraction for an integer"},
            {.arguments = R"({"kind":7})", .what = "a number where a string belongs"},
        };
        for (const Case& one : cases) {
            const QJsonObject result =
                asObject(
                    ask(server, rpc("tools/call", "1",
                                    R"({"name":"break_add","arguments":)" + one.arguments + "}")))
                    .value("result"_L1)
                    .toObject();
            QVERIFY2(result.value("isError"_L1).toBool(), one.what);
            QVERIFY2(!result.value("content"_L1).toArray().isEmpty(), one.what);
        }
    }

    void aGoodCallCarriesBothShapesOfTheAnswer() {
        // structuredContent for clients that read it, a text block for the
        // revisions that do not: the specification allows both together, and
        // we do not know which revision is on the other end.
        McpServer server;
        addEcho(server);
        const QJsonObject result =
            asObject(ask(server, rpc("tools/call", "1", R"({"name":"editor_status"})")))
                .value("result"_L1)
                .toObject();
        QVERIFY(!result.value("isError"_L1).toBool());
        QVERIFY(result.contains("structuredContent"_L1));
        QCOMPARE(result.value("content"_L1).toArray().at(0).toObject().value("type"_L1).toString(),
                 QStringLiteral("text"));
    }

    void aReplyKeptByItsHandlerAnswersLater() {
        // This is the whole reason ToolReply is copyable: debug_wait returns
        // long before the run stops, and answers from a signal.
        McpServer server;
        std::optional<ToolReply> kept;
        const bool added = server.addTool(
            "debug_wait"_L1, [&kept](const ToolCall&, const ToolReply& reply) { kept = reply; });
        QVERIFY(added);

        QByteArray answer;
        server.handle(rpc("tools/call", "5", R"({"name":"debug_wait"})"),
                      [&answer](const QByteArray& payload) { answer = payload; });
        QVERIFY(answer.isEmpty());
        QVERIFY(kept.has_value());
        QVERIFY(!kept->answered());

        kept->ok(QJsonObject{{"stopped"_L1, true}});
        QVERIFY(!answer.isEmpty());
        QCOMPARE(asObject(answer).value("id"_L1).toInt(), 5);
        QVERIFY(kept->answered());

        // A second answer to the same call must not reach the wire.
        answer.clear();
        kept->ok(QJsonObject{{"stopped"_L1, false}});
        QVERIFY(answer.isEmpty());
    }

    // --- the catalog as an invariant ---------------------------------------

    void everyToolIsNamedOnceAndFullyDescribed() {
        QSet<QString> seen;
        for (const ToolSpec& spec : toolCatalog()) {
            const QString name = QString(spec.name);
            QVERIFY2(!name.isEmpty(), "a tool without a name");
            QVERIFY2(!seen.contains(name), qPrintable(QStringLiteral("duplicate: %1").arg(name)));
            seen.insert(name);
            QVERIFY2(!QString(spec.summary).isEmpty(), qPrintable(name));
            for (const Field& field : spec.fields) {
                const QString where = QStringLiteral("%1.%2").arg(name, QString(field.name));
                QVERIFY2(!QString(field.name).isEmpty(), qPrintable(name));
                QVERIFY2(!QString(field.summary).isEmpty(), qPrintable(where));
                const QString type = QString(field.type);
                QVERIFY2(type == u"string" || type == u"integer" || type == u"boolean",
                         qPrintable(where));
                if (!field.choices.isEmpty())
                    QVERIFY2(type == u"string", qPrintable(where)); // enums are strings
            }
        }
        QVERIFY(!seen.isEmpty());
    }

    void theSchemaSaysWhatTheFieldsSay() {
        for (const ToolSpec& spec : toolCatalog()) {
            const QJsonObject schema = inputSchema(spec);
            const QJsonObject properties = schema.value("properties"_L1).toObject();
            QCOMPARE(schema.value("additionalProperties"_L1).toBool(true), false);
            QCOMPARE(static_cast<std::size_t>(properties.size()), spec.fields.size());
            const QJsonArray required = schema.value("required"_L1).toArray();
            for (const Field& field : spec.fields) {
                const QJsonObject property = properties.value(QString(field.name)).toObject();
                QCOMPARE(property.value("type"_L1).toString(), QString(field.type));
                QVERIFY(!property.value("description"_L1).toString().isEmpty());
                const bool listed = required.contains(QJsonValue(QString(field.name)));
                QCOMPARE(listed, field.required == Required::Yes);
                if (!field.choices.isEmpty())
                    QCOMPARE(property.value("enum"_L1).toArray().size(),
                             QString(field.choices).split(QLatin1Char(',')).size());
            }
        }
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestMcp)
#include "test_mcp.moc"
