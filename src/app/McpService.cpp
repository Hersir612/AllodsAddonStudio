#include "app/McpService.h"

#include <chrono>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QRandomGenerator>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "app/AddonDocument.h"
#include "app/EmulatorSession.h"
#include "app/MainWindow.h"
#include "app/document_lookup.h"
#include "app/issue.h"
#include "app/mcp_json.h"
#include "app/validator.h"
#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/debugger.h"
#include "emu/host_common.h"
#include "emu/perf_report.h"
#include "emu/profiler.h"
#include "emu/report_labels.h"
#include "emu/run_report.h"
#include "emu/screen_geometry.h"
#include "io/project.h"
#include "io/text_search.h"
#include "mcp/http_server.h"
#include "mcp/server.h"
#include "mcp/tool_catalog.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/xdb_object.h"

namespace aoui::app {

using namespace Qt::Literals::StringLiterals;
namespace fs = std::filesystem;

namespace {

// How many bytes of randomness a token carries. Long enough that guessing it
// is not a strategy, short enough to paste.
constexpr int kTokenBytes = 24;
// What run_log answers when the caller did not say.
constexpr int kDefaultLogLines = 200;
// How long debug_wait waits when the caller did not say, and the bounds it is
// held to. The ceiling is below a client's own request timeout on purpose: an
// answer that says "no stop came" beats a connection that times out, because
// only one of the two tells the agent the run is still going.
constexpr int kDefaultWaitMs = 10000;
constexpr int kMinWaitMs = 100;
constexpr int kMaxWaitMs = 120000;
// How long run_start gives the run to reach a state worth reporting.
constexpr std::chrono::milliseconds kStartTimeout{30000};

// Compared byte by byte to the end, always. A comparison that stops at the
// first difference tells a caller, in time, how much of the token it got
// right -- and a local process has all the time it needs.
[[nodiscard]] bool sameSecret(QByteArrayView given, QByteArrayView wanted) {
    if (given.size() != wanted.size())
        return false;
    unsigned char diff = 0;
    for (qsizetype at = 0; at < given.size(); ++at)
        diff |= static_cast<unsigned char>(static_cast<unsigned char>(given.at(at)) ^
                                           static_cast<unsigned char>(wanted.at(at)));
    return diff == 0;
}

[[nodiscard]] QLatin1StringView stateName(EmulatorSession::State state) {
    switch (state) {
    case EmulatorSession::State::Stopped:
        return "stopped"_L1;
    case EmulatorSession::State::Running:
        return "running"_L1;
    case EmulatorSession::State::Paused:
        return "paused"_L1;
    case EmulatorSession::State::Broken:
        return "broken"_L1;
    }
    return "stopped"_L1;
}

// A path an agent gave, resolved to the descriptor the editor opens. A folder
// is accepted because that is what an addon looks like to a person -- and
// because refusing it would send the agent guessing at file names.
[[nodiscard]] std::expected<fs::path, QString> descriptorAt(const QString& given) {
    fs::path path = io::toPath(given);
    std::error_code failed;
    if (!fs::exists(path, failed))
        return std::unexpected(QStringLiteral("no such path: %1").arg(given));
    if (!fs::is_directory(path, failed))
        return path;
    const QDir dir(given);
    const QStringList found =
        dir.entryList({QStringLiteral("*.(UIAddon).xdb")}, QDir::Files | QDir::Readable);
    if (found.isEmpty())
        return std::unexpected(
            QStringLiteral("no *.(UIAddon).xdb in %1 -- name the descriptor outright").arg(given));
    if (found.size() > 1)
        return std::unexpected(
            QStringLiteral("%1 holds %2 descriptors -- name one").arg(given).arg(found.size()));
    return io::toPath(dir.filePath(found.first()));
}

// The run's identity. collectReport and collectPerf both leave it to their
// caller -- the CLI fills it from the file it was pointed at -- and an agent
// asking two addons the same question needs the answers told apart.
//
// Returned as a pair rather than filled through the report, because the two
// reports are unrelated types with the same two fields, and a template over
// them would need a concept that earns nothing.
struct RunIdentity {
    QString addon{};
    QString path{};
};

[[nodiscard]] RunIdentity identityOf(const AddonDocument& document) {
    RunIdentity out;
    if (const auto* addon = dynamic_cast<const model::UIAddon*>(document.root()); addon != nullptr)
        out.addon = QString::fromStdString(addon->Name);
    if (document.root() != nullptr)
        out.path = io::toQString(document.root()->fullPath());
    return out;
}

} // namespace

McpService::McpService(MainWindow& window, AddonDocument& document, EmulatorSession& session,
                       QObject* parent)
    : QObject(parent), m_http(new mcp::HttpServer(this)), m_rpc(new mcp::McpServer(this)),
      m_window(&window), m_document(&document), m_session(&session), m_waitTimer(new QTimer(this)),
      m_startTimer(new QTimer(this)) {
#ifdef AOUI_VERSION
    m_rpc->setIdentity(QStringLiteral("Allods Addon Studio"), QStringLiteral(AOUI_VERSION));
#else
    m_rpc->setIdentity(QStringLiteral("Allods Addon Studio"), QStringLiteral("unversioned"));
#endif
    m_rpc->setGate([this](const mcp::ToolSpec& spec) { return allowed(spec); });
    m_http->setHandler([this](const mcp::HttpRequest& request, const mcp::Responder& responder) {
        answer(request, responder);
    });
    connect(m_http, &mcp::HttpServer::refused, this, [this](const QString& why) {
        emit logged(tr("MCP: refused a request (%1)").arg(why));
    });
    connect(m_rpc, &mcp::McpServer::traffic, this,
            [this](const QString& line) { emit logged(QStringLiteral("MCP: %1").arg(line)); });

    // The stop has to be noticed here, not asked for later: a StopEvent lives
    // only while the run is standing still.
    connect(m_session, &EmulatorSession::stoppedAt, this, &McpService::noteStop);
    connect(m_session, &EmulatorSession::resumedRun, this, &McpService::forgetStop);
    m_waitTimer->setSingleShot(true);
    connect(m_waitTimer, &QTimer::timeout, this, [this] {
        if (m_waiting.answered())
            return;
        m_waiting.ok(QJsonObject{{"stopped"_L1, false},
                                 {"state"_L1, QString(stateName(m_session->state()))}});
    });

    // A pending run_start is answered by the run reaching a state worth
    // reporting -- Running, or Broken when a breakpoint fired in top-level
    // code before the run was ever announced.
    connect(m_session, &EmulatorSession::stateChanged, this, [this](EmulatorSession::State state) {
        // A run that ended is an answer to whoever is waiting for it to stop
        // at a breakpoint: it never will, and the timeout is the wrong way to
        // find that out.
        if (state == EmulatorSession::State::Stopped && !m_waiting.answered()) {
            m_waitTimer->stop();
            m_waiting.ok(
                QJsonObject{{"stopped"_L1, false}, {"state"_L1, QString(stateName(state))}});
        }
        if (m_starting.answered() || state == EmulatorSession::State::Stopped)
            return;
        m_startTimer->stop();
        m_starting.ok(QJsonObject{{"state"_L1, QString(stateName(state))},
                                  {"stopped"_L1, state == EmulatorSession::State::Broken}});
    });
    m_startTimer->setSingleShot(true);
    connect(m_startTimer, &QTimer::timeout, this, [this] {
        if (m_starting.answered())
            return;
        m_starting.no(
            QStringLiteral("the run did not reach a reportable state -- see the Output log"));
    });

    registerEditorTools();
    registerRunTools();
    registerDebugTools();
    registerDocumentTools();
}

McpService::~McpService() = default;

QString McpService::token() {
    const QSettings settings;
    QString stored = settings.value(kTokenKey).toString();
    if (!stored.isEmpty())
        return stored;
    mintToken();
    return QSettings().value(kTokenKey).toString();
}

void McpService::mintToken() {
    QByteArray raw(kTokenBytes, '\0');
    QRandomGenerator::system()->generate(raw.begin(), raw.end());
    QSettings().setValue(kTokenKey,
                         QString::fromLatin1(raw.toBase64(QByteArray::Base64UrlEncoding |
                                                          QByteArray::OmitTrailingEquals)));
}

bool McpService::listening() const {
    return m_http->listening();
}

quint16 McpService::port() const {
    return m_http->port();
}

quint16 McpService::configuredPort() {
    bool numeric = false;
    const qulonglong stored =
        QSettings().value(kPortKey, qulonglong{kDefaultPort}).toULongLong(&numeric);
    return numeric ? portOrDefault(stored) : kDefaultPort;
}

void McpService::applySettings() {
    if (m_forced)
        return; // --mcp-serve wins for this launch
    const QSettings settings;
    if (!settings.value(kEnabledKey, false).toBool()) {
        stop();
        return;
    }
    const quint16 wanted = configuredPort();
    if (listening() && port() == wanted)
        return;
    start(wanted);
}

void McpService::serveOnce(quint16 wanted) {
    m_forced = true;
    start(wanted);
}

void McpService::start(quint16 wanted) {
    stop();
    const std::expected<quint16, QString> bound = m_http->listen(wanted);
    if (!bound) {
        emit logged(tr("MCP: cannot listen on port %1 (%2)").arg(wanted).arg(bound.error()));
        return;
    }
    // The token is minted here rather than lazily on the first request: a
    // server that is listening and has no secret yet is a server anyone can
    // talk to for as long as nobody asked.
    static_cast<void>(token());
    emit logged(tr("MCP: listening on http://127.0.0.1:%1/mcp").arg(*bound));
}

void McpService::stop() {
    if (!m_http->listening())
        return;
    m_http->close();
    emit logged(tr("MCP: stopped."));
}

bool McpService::allowed(const mcp::ToolSpec& spec) const {
    const QSettings settings;
    if (spec.effect == mcp::ToolEffect::Document &&
        !settings.value(kAllowWritesKey, false).toBool())
        return false;
    return settings.value(QString(kToolPrefix) + QString(spec.name), true).toBool();
}

void McpService::answer(const mcp::HttpRequest& request, const mcp::Responder& responder) {
    // The path is not checked. A person writes it once into .mcp.json, and
    // there is exactly one thing on this port -- refusing /mcp/ because the
    // configuration said /mcp would be a puzzle with no reward at the end.
    if (request.method == QByteArrayLiteral("OPTIONS")) {
        responder.send(200, QByteArrayLiteral("text/plain"), {});
        return;
    }
    if (request.method != QByteArrayLiteral("POST")) {
        responder.sendStatus(405, QByteArrayLiteral("only POST carries MCP here"));
        return;
    }

    const QByteArray offered = request.header("authorization");
    const QByteArray expected = QByteArrayLiteral("Bearer ") + token().toLatin1();
    if (!sameSecret(offered, expected)) {
        emit logged(tr("MCP: refused a request without the right token."));
        responder.sendStatus(401, QByteArrayLiteral("bearer token required"));
        return;
    }

    m_rpc->handle(request.body, [responder](const QByteArray& payload) {
        // Nothing to say is a real answer: MCP notifications are acknowledged
        // and not replied to.
        if (payload.isEmpty())
            responder.send(202, QByteArrayLiteral("text/plain"), {});
        else
            responder.sendJson(payload);
    });
}

// --- the editor and its document --------------------------------------------

void McpService::registerEditorTools() {
    static_cast<void>(m_rpc->addTool(
        "editor_status"_L1, [this](const mcp::ToolCall&, const mcp::ToolReply& reply) {
            QJsonObject addon{{"open"_L1, m_document->isOpen()}};
            if (m_document->project() != nullptr)
                addon.insert("path"_L1, io::toQString(m_document->project()->location()));
            if (const model::Widget* form = formOf(*m_document); form != nullptr)
                addon.insert("form"_L1, QString::fromStdString(form->Name));
            const QSettings settings;
            QJsonObject run{{"state"_L1, QString(stateName(m_session->state()))},
                            {"virtualMs"_L1, static_cast<double>(m_session->nowMs())},
                            {"insideLua"_L1, m_session->busy()}};
            if (stopped())
                run.insert("stop"_L1, m_stopJson);
            reply.ok(QJsonObject{
#ifdef AOUI_VERSION
                {"version"_L1, QStringLiteral(AOUI_VERSION)},
#endif
                {"addon"_L1, addon},
                {"run"_L1, run},
                {"writesAllowed"_L1, settings.value(kAllowWritesKey, false).toBool()}});
        }));

    static_cast<void>(m_rpc->addTool(
        "open_addon"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (m_session->active()) {
                reply.no(QStringLiteral("a run is in progress -- stop it before opening another "
                                        "addon (run_stop)"));
                return;
            }
            if (m_window->isWindowModified()) {
                reply.no(QStringLiteral("save or discard the current edits in the editor first"));
                return;
            }
            const std::expected<fs::path, QString> file = descriptorAt(call.text("path"_L1));
            if (!file) {
                reply.no(file.error());
                return;
            }
            m_window->openProjectAsync(*file, [this, reply, file](bool ok) {
                if (!ok) {
                    reply.no(
                        QStringLiteral("the editor could not open %1").arg(io::toQString(*file)));
                    return;
                }
                const model::Widget* form = formOf(*m_document);
                reply.ok(QJsonObject{
                    {"path"_L1, io::toQString(*file)},
                    {"form"_L1, form == nullptr ? QString() : QString::fromStdString(form->Name)}});
            });
        }));

    static_cast<void>(m_rpc->addTool(
        "widget_tree"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            model::Widget* const form = formOf(*m_document);
            if (form == nullptr) {
                reply.no(QStringLiteral("no addon is open"));
                return;
            }
            const model::Widget* root = form;
            if (call.has("root"_L1)) {
                root = widgetNamed(form, call.text("root"_L1));
                if (root == nullptr) {
                    reply.no(QStringLiteral("no widget named \"%1\"").arg(call.text("root"_L1)));
                    return;
                }
            }
            const int depth = call.number("depth"_L1, mcpjson::kDefaultTreeDepth);
            reply.ok(QJsonObject{{"tree"_L1, mcpjson::widgetJson(*root, depth)}});
        }));

    static_cast<void>(m_rpc->addTool(
        "widget_properties"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            model::Widget* const widget = widgetNamed(formOf(*m_document), call.text("widget"_L1));
            if (widget == nullptr) {
                reply.no(QStringLiteral("no widget named \"%1\"").arg(call.text("widget"_L1)));
                return;
            }
            reply.ok(QJsonObject{{"widget"_L1, call.text("widget"_L1)},
                                 {"properties"_L1, mcpjson::propertiesJson(*widget)}});
        }));

    static_cast<void>(m_rpc->addTool(
        "validate_addon"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (!m_document->isOpen() || m_document->project() == nullptr) {
                reply.no(QStringLiteral("no addon is open"));
                return;
            }
            const std::vector<validate::Issue> issues =
                validate::validateAddon(m_document->root(), *m_document->project());
            QJsonArray rows;
            int errors = 0;
            int warnings = 0;
            for (const validate::Issue& issue : issues) {
                rows.append(mcpjson::issueJson(issue));
                if (issue.severity == validate::Issue::Severity::Error)
                    ++errors;
                else if (issue.severity == validate::Issue::Severity::Warning)
                    ++warnings;
            }
            const bool strict = call.flag("strict"_L1);
            reply.ok(QJsonObject{{"issues"_L1, rows},
                                 {"errors"_L1, errors},
                                 {"warnings"_L1, warnings},
                                 {"clean"_L1, errors == 0 && (!strict || warnings == 0)}});
        }));

    static_cast<void>(m_rpc->addTool(
        "search_text"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (m_document->project() == nullptr) {
                reply.no(QStringLiteral("no addon is open"));
                return;
            }
            const io::search::Query query{
                .pattern = call.text("query"_L1),
                .kind = call.flag("regex"_L1) ? io::search::MatchKind::Regex
                                              : io::search::MatchKind::Substring,
                .caseSensitivity = call.flag("match_case"_L1)
                                       ? io::search::CaseSensitivity::Sensitive
                                       : io::search::CaseSensitivity::Insensitive,
                // Every searchable kind: an agent asking "where is this string"
                // means the addon, not a corner of it.
                .fileMask = {}};
            const std::expected<std::vector<io::search::Match>, QString> found =
                io::search::findInAddon(m_document->project()->location(), query);
            if (!found) {
                // An unparsable expression is a different state from "nothing
                // found", and must never read as one.
                reply.no(found.error());
                return;
            }
            const auto limit = static_cast<qsizetype>(std::max(1, call.number("limit"_L1, 100)));
            QJsonArray rows;
            for (const io::search::Match& match : *found) {
                if (rows.size() >= limit)
                    break;
                rows.append(QJsonObject{{"file"_L1, match.relative},
                                        {"line"_L1, match.line},
                                        {"column"_L1, match.column},
                                        {"text"_L1, match.context}});
            }
            reply.ok(QJsonObject{{"matches"_L1, rows},
                                 {"total"_L1, static_cast<double>(found->size())},
                                 {"truncated"_L1, std::cmp_greater(found->size(), limit)}});
        }));
}

// --- the run -----------------------------------------------------------------

void McpService::registerRunTools() {
    static_cast<void>(m_rpc->addTool(
        "run_start"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (m_session->active()) {
                reply.no(QStringLiteral("a run is already in progress"));
                return;
            }
            if (formOf(*m_document) == nullptr) {
                reply.no(QStringLiteral("no addon is open"));
                return;
            }
            if (call.has("fixture"_L1))
                m_session->setFixturePath(call.text("fixture"_L1));
            m_session->setProfiling(call.flag("profiling"_L1) ? EmulatorSession::Profiling::On
                                                              : EmulatorSession::Profiling::Off);
            m_session->setDebugging(call.flag("debugging"_L1) ? EmulatorSession::Debugging::On
                                                              : EmulatorSession::Debugging::Off);
            if (!m_starting.answered()) {
                reply.no(QStringLiteral("a run_start is already under way"));
                return;
            }
            // POSTED, not called. Through the window's own Run -- it clears the
            // issue sources and hands the canvas to the sandbox graph, and a run
            // started past that would leave the editor showing a document the run
            // is not moving -- but from the event loop, so this handler returns
            // and frees its connection. Measured: with a breakpoint in top-level
            // code startEmulator does not RETURN until the stop is let go (the
            // scripts execute inside loadAddon), and a handler that called it
            // straight held its connection for the whole debugging session.
            // The answer comes from the stateChanged watcher in the constructor.
            m_starting = reply;
            m_startTimer->start(kStartTimeout);
            QTimer::singleShot(0, this, [this] { m_window->startEmulator(); });
        }));

    static_cast<void>(
        m_rpc->addTool("run_stop"_L1, [this](const mcp::ToolCall&, const mcp::ToolReply& reply) {
            if (!m_session->active()) {
                reply.no(QStringLiteral("nothing is running"));
                return;
            }
            m_window->stopEmulator();
            reply.ok(QJsonObject{{"state"_L1, QString(stateName(m_session->state()))}});
        }));

    static_cast<void>(m_rpc->addTool("run_status"_L1, [this](const mcp::ToolCall&,
                                                             const mcp::ToolReply& reply) {
        QJsonObject out{{"state"_L1, QString(stateName(m_session->state()))},
                        {"virtualMs"_L1, static_cast<double>(m_session->nowMs())},
                        {"insideLua"_L1, m_session->busy()},
                        {"profiling"_L1, m_session->profiling() == EmulatorSession::Profiling::On},
                        {"debugging"_L1, m_session->debugging() == EmulatorSession::Debugging::On}};
        if (const emu::AddonRuntime* runtime = m_session->runtime(); runtime != nullptr) {
            out.insert("logLines"_L1, static_cast<double>(runtime->transcript().size()));
            out.insert("touchedTheRun"_L1, runtime->touchedTheRun());
        }
        if (stopped())
            out.insert("stop"_L1, m_stopJson);
        reply.ok(out);
    }));

    static_cast<void>(m_rpc->addTool(
        "run_step"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (!m_session->active() || m_session->busy()) {
                reply.no(QStringLiteral("the run is not in a state that can be stepped"));
                return;
            }
            const bool second = call.text("unit"_L1, QStringLiteral("frame")) == u"second";
            const int count = std::max(1, call.number("count"_L1, 1));
            for (int done = 0; done < count && m_session->active() && !m_session->busy(); ++done) {
                if (second)
                    m_session->stepSecond();
                else
                    m_session->stepFrame();
            }
            reply.ok(QJsonObject{{"state"_L1, QString(stateName(m_session->state()))},
                                 {"virtualMs"_L1, static_cast<double>(m_session->nowMs())}});
        }));

    static_cast<void>(m_rpc->addTool(
        "run_exercise"_L1, [this](const mcp::ToolCall&, const mcp::ToolReply& reply) {
            if (!m_session->active() || m_session->busy()) {
                reply.no(QStringLiteral("nothing is running"));
                return;
            }
            m_session->exerciseAll();
            reply.ok(QJsonObject{{"virtualMs"_L1, static_cast<double>(m_session->nowMs())}});
        }));

    static_cast<void>(m_rpc->addTool(
        "run_eval"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            const emu::AddonRuntime* const runtime = m_session->runtime();
            if (!m_session->active() || m_session->busy() || runtime == nullptr) {
                reply.no(QStringLiteral("nothing is running (a stopped run answers through "
                                        "debug_evaluate instead)"));
                return;
            }
            // What the line said comes back out of the runtime's own transcript,
            // which is where the console's pretty-printer already put it. Reading
            // the delta beats a second evaluation path that could disagree with
            // what the dock shows.
            const std::size_t before = runtime->transcript().size();
            m_session->evaluate(call.text("lua"_L1));
            QJsonArray said;
            for (std::size_t at = before; at < runtime->transcript().size(); ++at)
                said.append(mcpjson::logLineJson(runtime->transcript().at(at)));
            // Out loud, as debug_evaluate says it: the line is journalled and a
            // replay repeats it, but the run is no longer the one its addon and
            // its fixture alone would have produced.
            reply.ok(
                QJsonObject{{"output"_L1, said}, {"touchedTheRun"_L1, runtime->touchedTheRun()}});
        }));

    static_cast<void>(m_rpc->addTool(
        "run_chat"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            const emu::AddonRuntime* const runtime = m_session->runtime();
            if (!m_session->active() || m_session->busy() || runtime == nullptr) {
                reply.no(QStringLiteral("nothing is running"));
                return;
            }
            // What the addon said back comes out of the transcript, as with
            // run_eval: the one record the dock shows too.
            const std::size_t before = runtime->transcript().size();
            m_session->sendChatLine(call.text("line"_L1));
            QJsonArray said;
            for (std::size_t at = before; at < runtime->transcript().size(); ++at)
                said.append(mcpjson::logLineJson(runtime->transcript().at(at)));
            reply.ok(QJsonObject{{"output"_L1, said}});
        }));

    static_cast<void>(m_rpc->addTool(
        "run_resize"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            const emu::AddonRuntime* const runtime = m_session->runtime();
            if (!m_session->active() || m_session->busy() || runtime == nullptr) {
                reply.no(QStringLiteral("nothing is running"));
                return;
            }
            const int width = call.number("width"_L1, 0);
            const int height = call.number("height"_L1, 0);
            if (!emu::ScreenGeometry::isWindowSize(static_cast<float>(width),
                                                   static_cast<float>(height))) {
                reply.no(QStringLiteral("%1x%2 is not a window size").arg(width).arg(height));
                return;
            }
            m_session->resizeScreen(width, height);
            // What the addon now reads back from GetPosConverterParams.
            const emu::ScreenGeometry& screen = runtime->layout().geometry();
            reply.ok(QJsonObject{
                {"fullVirtualSizeX"_L1, static_cast<double>(screen.fullVirtualWidth())},
                {"fullVirtualSizeY"_L1, static_cast<double>(screen.fullVirtualHeight())},
                {"realSizeX"_L1, static_cast<double>(screen.realWidth)},
                {"realSizeY"_L1, static_cast<double>(screen.realHeight)}});
        }));

    static_cast<void>(
        m_rpc->addTool("run_report"_L1, [this](const mcp::ToolCall&, const mcp::ToolReply& reply) {
            const emu::AddonRuntime* const runtime = m_session->runtime();
            if (runtime == nullptr) {
                reply.no(QStringLiteral("nothing is running"));
                return;
            }
            emu::RunReport report = emu::collectReport(*runtime, m_session->loadReport());
            const RunIdentity named = identityOf(*m_document);
            report.addon = named.addon;
            report.path = named.path;
            report.virtualMs = m_session->nowMs();
            reply.ok(report.toJson());
        }));

    static_cast<void>(
        m_rpc->addTool("run_profile"_L1, [this](const mcp::ToolCall&, const mcp::ToolReply& reply) {
            const std::optional<emu::PerfReport> profile = m_session->profile();
            if (!profile) {
                reply.no(QStringLiteral("the run was not measured -- start it with "
                                        "profiling:true"));
                return;
            }
            emu::PerfReport named = *profile;
            const RunIdentity who = identityOf(*m_document);
            named.addon = who.addon;
            named.path = who.path;
            reply.ok(named.toJson());
        }));

    static_cast<void>(m_rpc->addTool(
        "run_log"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            const emu::AddonRuntime* const runtime = m_session->runtime();
            if (runtime == nullptr) {
                reply.no(QStringLiteral("nothing is running"));
                return;
            }
            const std::vector<emu::LogLine>& lines = runtime->transcript();
            const auto from = static_cast<std::size_t>(std::max(0, call.number("since"_L1, 0)));
            const auto limit =
                static_cast<qsizetype>(std::max(1, call.number("limit"_L1, kDefaultLogLines)));
            const QString level = call.text("level"_L1, QStringLiteral("info"));
            const auto floor = level == u"error"     ? emu::LogLine::Level::Error
                               : level == u"warning" ? emu::LogLine::Level::Warning
                                                     : emu::LogLine::Level::Info;
            QJsonArray rows;
            std::size_t at = from;
            for (; at < lines.size() && rows.size() < limit; ++at)
                if (lines.at(at).level >= floor)
                    rows.append(mcpjson::logLineJson(lines.at(at)));
            QJsonObject out{{"lines"_L1, rows},
                            {"next"_L1, static_cast<double>(at)},
                            {"total"_L1, static_cast<double>(lines.size())}};
            // What the debugger wrote itself -- a logpoint's line, a condition
            // that did not answer -- is not the addon's speech and is not in
            // its transcript. The window reads it in its log; an agent that
            // armed a logpoint has only this answer to read it in.
            if (const emu::Debugger* const debugger = runtime->debugger(); debugger != nullptr) {
                QJsonArray said;
                for (const std::string& line : debugger->log())
                    said.append(QString::fromStdString(line));
                out.insert("debugger"_L1, said);
            }
            reply.ok(out);
        }));
}

// --- the debugger ------------------------------------------------------------

void McpService::noteStop(const emu::StopEvent& stop) {
    m_frames = stop.frames;
    m_stopped = stop.debugger;
    m_stopJson = mcpjson::stopJson(stop);
    if (m_waiting.answered())
        return;
    m_waitTimer->stop();
    QJsonObject answered = m_stopJson;
    answered.insert("stopped"_L1, true);
    m_waiting.ok(answered);
}

void McpService::forgetStop() {
    m_frames.clear();
    m_stopped = nullptr;
    m_stopJson = QJsonObject{};
}

void McpService::registerDebugTools() {
    static_cast<void>(m_rpc->addTool(
        "break_add"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            const QString kind = call.text("kind"_L1);
            std::optional<emu::Breakpoint> point;
            if (kind == u"line") {
                if (!call.has("chunk"_L1) || call.number("line"_L1, 0) <= 0) {
                    reply.no(QStringLiteral("kind=line needs \"chunk\" and a positive \"line\""));
                    return;
                }
                point = emu::Breakpoint::onLine(call.text("chunk"_L1).toStdString(),
                                                call.number("line"_L1, 0));
            } else if (kind == u"seam") {
                const std::optional<emu::SiteKind> seam =
                    emu::siteKindFrom(call.text("seam"_L1, QStringLiteral("event")));
                if (!seam) {
                    reply.no(QStringLiteral("kind=seam needs a \"seam\" the run knows"));
                    return;
                }
                point = emu::Breakpoint::onSeam(*seam, call.text("subject"_L1).toStdString());
            } else if (kind == u"api") {
                if (!call.has("member"_L1)) {
                    reply.no(QStringLiteral("kind=api needs \"member\", e.g. avatar.GetId"));
                    return;
                }
                point = emu::Breakpoint::onApi(call.text("member"_L1).toStdString());
            } else {
                point = emu::Breakpoint::onError();
            }
            point->condition = call.text("condition"_L1).toStdString();
            point->logMessage = call.text("log_message"_L1).toStdString();
            point->ignoreBefore = call.number("ignore_before"_L1, 0);

            std::vector<emu::Breakpoint> armed = m_session->breakpoints();
            armed.push_back(*point);
            const std::size_t index = armed.size() - 1;
            m_session->setBreakpoints(std::move(armed));
            QJsonObject out = mcpjson::breakpointJson(m_session->breakpoints().at(index), index);
            // A breakpoint added mid-run does not travel into it: the running
            // debugger holds a copy taken at start, and a stop names its
            // breakpoint by index. Saying so beats a tool that silently does
            // nothing.
            out.insert("live"_L1, !m_session->active());
            if (m_session->active())
                out.insert("note"_L1,
                           QStringLiteral("armed for the NEXT run -- a run already under way "
                                          "keeps the set it started with"));
            emit breakpointsEdited();
            reply.ok(out);
        }));

    static_cast<void>(
        m_rpc->addTool("break_list"_L1, [this](const mcp::ToolCall&, const mcp::ToolReply& reply) {
            const std::vector<emu::Breakpoint> points = m_session->liveBreakpoints();
            QJsonArray rows;
            for (std::size_t at = 0; at < points.size(); ++at)
                rows.append(mcpjson::breakpointJson(points.at(at), at));
            reply.ok(QJsonObject{{"breakpoints"_L1, rows}, {"live"_L1, m_session->active()}});
        }));

    static_cast<void>(m_rpc->addTool("break_remove"_L1, [this](const mcp::ToolCall& call,
                                                               const mcp::ToolReply& reply) {
        if (m_session->active()) {
            reply.no(QStringLiteral("a run is under way -- removing a breakpoint would move "
                                    "the indices a stop names itself by (break_set_armed "
                                    "works live)"));
            return;
        }
        std::vector<emu::Breakpoint> armed = m_session->breakpoints();
        const int index = call.number("index"_L1, -1);
        if (index < 0 || std::cmp_greater_equal(index, armed.size())) {
            reply.no(QStringLiteral("no breakpoint at index %1").arg(index));
            return;
        }
        armed.erase(armed.begin() + index);
        m_session->setBreakpoints(std::move(armed));
        emit breakpointsEdited();
        reply.ok(
            QJsonObject{{"remaining"_L1, static_cast<double>(m_session->breakpoints().size())}});
    }));

    static_cast<void>(m_rpc->addTool("break_set_armed"_L1, [this](const mcp::ToolCall& call,
                                                                  const mcp::ToolReply& reply) {
        const int index = call.number("index"_L1, -1);
        if (index < 0 || std::cmp_greater_equal(index, m_session->breakpoints().size())) {
            reply.no(QStringLiteral("no breakpoint at index %1").arg(index));
            return;
        }
        m_session->setArmedAt(static_cast<std::size_t>(index), call.flag("armed"_L1)
                                                                   ? emu::Breakpoint::Armed::Yes
                                                                   : emu::Breakpoint::Armed::No);
        emit breakpointsEdited();
        // Answered from the LIVE list: the armed one knows nothing about hits
        // or refusals, and those are what an agent came to read.
        const std::vector<emu::Breakpoint> live = m_session->liveBreakpoints();
        const auto at = static_cast<std::size_t>(index);
        reply.ok(mcpjson::breakpointJson(
            at < live.size() ? live.at(at) : m_session->breakpoints().at(at), at));
    }));

    static_cast<void>(m_rpc->addTool(
        "debug_wait"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (stopped()) {
                QJsonObject answered = m_stopJson;
                answered.insert("stopped"_L1, true);
                reply.ok(answered);
                return;
            }
            if (!m_session->active()) {
                reply.no(QStringLiteral("nothing is running"));
                return;
            }
            if (!m_waiting.answered()) {
                reply.no(QStringLiteral("another debug_wait is already pending"));
                return;
            }
            // Kept, not waited on. The handler returns at once and the answer is
            // written from noteStop or from the timer; a handler that blocked here
            // would sit inside the nested event loop the next stop spins.
            m_waiting = reply;
            m_waitTimer->start(
                std::clamp(call.number("timeout_ms"_L1, kDefaultWaitMs), kMinWaitMs, kMaxWaitMs));
        }));

    static_cast<void>(m_rpc->addTool(
        "debug_resume"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (!stopped()) {
                reply.no(QStringLiteral("the run is not stopped"));
                return;
            }
            const QString what = call.text("command"_L1);
            const emu::DebugCommand command = what == u"step_in"     ? emu::DebugCommand::StepInto
                                              : what == u"step_over" ? emu::DebugCommand::StepOver
                                              : what == u"step_out"  ? emu::DebugCommand::StepOut
                                              : what == u"stop"      ? emu::DebugCommand::StopRun
                                                                     : emu::DebugCommand::Continue;
            m_session->resumeWith(command);
            // No state in the answer, and that is the point: resumeWith only ASKS
            // the nested event loop to end, and it ends after this handler
            // returns. A state read now still says "broken", which reads as "the
            // resume did nothing". Where the run went next is debug_wait's answer.
            reply.ok(QJsonObject{{"resumed"_L1, true}, {"command"_L1, what}});
        }));

    static_cast<void>(m_rpc->addTool(
        "debug_run_to"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (!stopped()) {
                reply.no(QStringLiteral("the run is not stopped"));
                return;
            }
            if (!m_session->runTo(call.text("chunk"_L1), call.number("line"_L1, 0))) {
                reply.no(QStringLiteral("cannot run to %1:%2 -- see the Output log")
                             .arg(call.text("chunk"_L1))
                             .arg(call.number("line"_L1, 0)));
                return;
            }
            reply.ok(QJsonObject{{"resumed"_L1, true}});
        }));

    static_cast<void>(m_rpc->addTool(
        "debug_stack"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (!stopped()) {
                reply.no(QStringLiteral("the run is not stopped"));
                return;
            }
            QJsonArray frames;
            if (call.has("frame"_L1)) {
                const int which = call.number("frame"_L1, 0);
                if (which < 0 || std::cmp_greater_equal(which, m_frames.size())) {
                    reply.no(QStringLiteral("no frame %1 (the stack is %2 deep)")
                                 .arg(which)
                                 .arg(m_frames.size()));
                    return;
                }
                frames.append(mcpjson::frameJson(m_frames.at(static_cast<std::size_t>(which))));
            } else {
                for (const emu::StackFrame& frame : m_frames)
                    frames.append(mcpjson::frameJson(frame));
            }
            reply.ok(QJsonObject{{"frames"_L1, frames},
                                 {"depth"_L1, static_cast<double>(m_frames.size())}});
        }));

    static_cast<void>(m_rpc->addTool("debug_evaluate"_L1, [this](const mcp::ToolCall& call,
                                                                 const mcp::ToolReply& reply) {
        if (!stopped()) {
            reply.no(QStringLiteral("the run is not stopped"));
            return;
        }
        const emu::Variable value = m_stopped->evaluate(call.number("frame"_L1, 0),
                                                        call.text("expression"_L1).toStdString());
        // touchedTheRun, out loud: from here on the run is no longer a
        // function of its inputs, and a report that hid that would let a poked
        // run be mistaken for a clean one. Asked of the run when there is one
        // to ask, so an earlier run_eval is not forgotten by this answer.
        const emu::AddonRuntime* const runtime = m_session->runtime();
        reply.ok(
            QJsonObject{{"value"_L1, mcpjson::variableJson(value)},
                        {"touchedTheRun"_L1, runtime != nullptr ? runtime->touchedTheRun()
                                                                : m_stopped->touchedTheRun()}});
    }));

    static_cast<void>(m_rpc->addTool(
        "debug_expand"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            if (!stopped()) {
                reply.no(QStringLiteral("the run is not stopped"));
                return;
            }
            const std::vector<emu::Variable> entries = m_stopped->expand(call.number("ref"_L1, 0));
            QJsonObject out{{"entries"_L1, mcpjson::variablesJson(entries)}};
            // A table opened to the brim was probably cut. Saying so is the
            // difference between "this is the table" and "this is as much of it as
            // you get" -- a widget graph reached through a table has no end.
            if (std::cmp_greater_equal(entries.size(), emu::Debugger::kMaxTableEntries))
                out.insert("truncated"_L1, true);
            reply.ok(out);
        }));
}

// --- editing the document ----------------------------------------------------

void McpService::registerDocumentTools() {
    // Every one of these is hidden unless mcp/allowWrites says otherwise (see
    // allowed()), and every one of them goes through MainWindow's own door, so
    // it lands on the same undo stack as the equivalent gesture and refuses in
    // the same places a person is refused.
    static_cast<void>(m_rpc->addTool(
        "widget_add"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            model::Widget* const parent = widgetNamed(formOf(*m_document), call.text("parent"_L1));
            if (parent == nullptr) {
                reply.no(QStringLiteral("no widget named \"%1\"").arg(call.text("parent"_L1)));
                return;
            }
            const std::expected<QString, QString> added =
                m_window->addChildWidget(*parent, call.text("tag"_L1), call.text("name"_L1));
            if (!added) {
                reply.no(added.error());
                return;
            }
            reply.ok(QJsonObject{
                {"name"_L1, *added}, {"parent"_L1, call.text("parent"_L1)}, {"undoable"_L1, true}});
        }));

    static_cast<void>(m_rpc->addTool(
        "widget_delete"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            model::Widget* const widget = widgetNamed(formOf(*m_document), call.text("widget"_L1));
            if (widget == nullptr) {
                reply.no(QStringLiteral("no widget named \"%1\"").arg(call.text("widget"_L1)));
                return;
            }
            const std::expected<void, QString> gone = m_window->removeWidget(*widget);
            if (!gone) {
                reply.no(gone.error());
                return;
            }
            // The files stay: only the reference is dropped, so undo can put
            // the widget back. Said out loud because "deleted" reads as
            // "gone from disk" and it is not.
            reply.ok(QJsonObject{{"detached"_L1, call.text("widget"_L1)},
                                 {"filesRemoved"_L1, false},
                                 {"undoable"_L1, true}});
        }));

    static_cast<void>(m_rpc->addTool(
        "widget_rename"_L1, [this](const mcp::ToolCall& call, const mcp::ToolReply& reply) {
            model::Widget* const widget = widgetNamed(formOf(*m_document), call.text("widget"_L1));
            if (widget == nullptr) {
                reply.no(QStringLiteral("no widget named \"%1\"").arg(call.text("widget"_L1)));
                return;
            }
            const std::expected<MainWindow::RenameOutcome, QString> done =
                m_window->renameWidgetTo(*widget, call.text("name"_L1));
            if (!done) {
                reply.no(done.error());
                return;
            }
            reply.ok(QJsonObject{{"name"_L1, call.text("name"_L1)},
                                 {"scriptReplacements"_L1, done->replacements},
                                 {"scriptFiles"_L1, done->files},
                                 {"saveErrors"_L1, done->saveErrors},
                                 {"undoable"_L1, false}});
        }));

    static_cast<void>(m_rpc->addTool("property_set"_L1, [this](const mcp::ToolCall& call,
                                                               const mcp::ToolReply& reply) {
        model::Widget* const widget = widgetNamed(formOf(*m_document), call.text("widget"_L1));
        if (widget == nullptr) {
            reply.no(QStringLiteral("no widget named \"%1\"").arg(call.text("widget"_L1)));
            return;
        }
        const std::expected<void, QString> set =
            m_window->setWidgetProperty(*widget, call.text("property"_L1), call.text("value"_L1));
        if (!set) {
            reply.no(set.error());
            return;
        }
        reply.ok(QJsonObject{{"widget"_L1, call.text("widget"_L1)},
                             {"property"_L1, call.text("property"_L1)},
                             {"value"_L1, call.text("value"_L1)},
                             {"undoable"_L1, true}});
    }));

    static_cast<void>(m_rpc->addTool(
        "document_save"_L1, [this](const mcp::ToolCall&, const mcp::ToolReply& reply) {
            if (!m_document->isOpen()) {
                reply.no(QStringLiteral("no addon is open"));
                return;
            }
            if (m_document->isTemporary()) {
                reply.no(
                    QStringLiteral("save a permanent copy of the archive in the editor first"));
                return;
            }
            m_window->saveAsync(
                [reply] { reply.ok(QJsonObject{{"writeErrors"_L1, 0}, {"clean"_L1, true}}); },
                {QStringLiteral("graph")},
                [reply] { reply.no(QStringLiteral("save canceled or failed")); });
        }));
}

} // namespace aoui::app
