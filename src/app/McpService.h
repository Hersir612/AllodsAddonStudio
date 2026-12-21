#pragma once

// The MCP server as the editor runs it.
//
// Two jobs, and they are separate on purpose. Everything about the protocol
// lives in src/mcp and knows nothing about this editor; everything about THIS
// editor lives here and knows nothing about HTTP. What is left in the middle
// is policy, and policy is the part worth reading:
//
//   * the socket answers 127.0.0.1 and nothing else, and that is not a
//     setting. An editor for game addons has no business on the network, and
//     an option to put it there would only ever be switched on by somebody who
//     did not need it;
//   * a request without the bearer token is 401. Without one, every local
//     process of this user -- an addon's build script, somebody else's tool --
//     could drive the open editor;
//   * the server is OFF until a person turns it on, as Qt Creator's own MCP
//     plugin is;
//   * the tools that change the addon are hidden, not merely refused, until a
//     second switch says otherwise. An agent never sees a door it may not open.
//
// The tools drive the editor through the SAME doors a person uses -- Run is
// MainWindow::runEmulator, not EmulatorSession::start -- because the shortcuts
// leave the window showing a run it is not attached to.

#include <functional>
#include <limits>
#include <vector>

#include <QJsonObject>
#include <QLatin1StringView>
#include <QObject>
#include <QString>

#include "emu/debugger.h"
#include "mcp/http_server.h"
#include "mcp/server.h"

class QTimer;

namespace aoui::app {

class AddonDocument;
class EmulatorSession;
class MainWindow;

class McpService : public QObject {
    Q_OBJECT

public:
    McpService(MainWindow& window, AddonDocument& document, EmulatorSession& session,
               QObject* parent = nullptr);
    ~McpService() override;

    McpService(const McpService&) = delete ("the service owns its listener");
    McpService& operator=(const McpService&) = delete ("the service owns its listener");
    McpService(McpService&&) = delete ("the service owns its listener");
    McpService& operator=(McpService&&) = delete ("the service owns its listener");

    // The settings keys, named once: a key the Options page spells differently
    // from the service is a switch that flips nothing, and nothing rebuilds to
    // notice.
    static constexpr QLatin1StringView kEnabledKey{"mcp/enabled"};
    static constexpr QLatin1StringView kPortKey{"mcp/port"};
    static constexpr QLatin1StringView kTokenKey{"mcp/token"};
    static constexpr QLatin1StringView kAllowWritesKey{"mcp/allowWrites"};
    static constexpr QLatin1StringView kToolPrefix{"mcp/tools/"};
    // Fixed rather than picked by the OS: the port goes into a .mcp.json a
    // person writes once, and a port that moves every launch would make that
    // file wrong every launch.
    static constexpr quint16 kDefaultPort = 8765;

    // The port the settings name. The settings file is one anybody can edit,
    // and a number outside 1..65535 is not a port: it answers the default
    // rather than being wrapped into one (65616 would have listened on 80).
    // The one reader of the key -- the service, the Options page and the
    // --mcp-serve fallback all ask here.
    [[nodiscard]] static quint16 configuredPort();
    // The rule itself, apart from where the number came from.
    [[nodiscard]] static constexpr quint16 portOrDefault(qulonglong stored) noexcept {
        return stored >= 1 && stored <= std::numeric_limits<quint16>::max()
                   ? static_cast<quint16>(stored)
                   : kDefaultPort;
    }

    // Reads the settings and starts or stops to match. Called at startup and
    // again whenever the Options page applies.
    void applySettings();
    // Serve on this port for this launch whatever the setting says (the
    // --mcp-serve switch and the self-test). Port 0 asks the OS for a free one.
    void serveOnce(quint16 port);

    [[nodiscard]] bool listening() const;
    [[nodiscard]] quint16 port() const;

    // The bearer token, minted on first use so that turning the server on is
    // never the same as leaving it open.
    [[nodiscard]] static QString token();
    static void mintToken();

signals:
    // One line for the Output dock. The traffic is worth showing: a refused
    // token and a malformed frame look identical from the agent's side, and
    // only the editor can tell them apart.
    void logged(const QString& line);
    // An agent armed, removed or switched a breakpoint. It was written to the
    // session already; the window still has to redraw the gutter and the table
    // and store the set, exactly as it does for an edit made by hand.
    void breakpointsEdited();

private:
    void start(quint16 wanted);
    void stop();
    void answer(const mcp::HttpRequest& request, const mcp::Responder& responder);
    [[nodiscard]] bool allowed(const mcp::ToolSpec& spec) const;

    void registerEditorTools();
    void registerRunTools();
    void registerDebugTools();
    void registerDocumentTools();

    // The run stopped. The frames are COPIED and the debugger pointer kept,
    // exactly as the Emulator dock does it: a StopEvent lives only while the
    // run is standing still, and an answer written after it resumed would be
    // reading a dead stack.
    void noteStop(const emu::StopEvent& stop);
    void forgetStop();
    // Whether the run is stopped inside Lua right now, with a debugger to ask.
    [[nodiscard]] bool stopped() const { return m_stopped != nullptr; }

    mcp::HttpServer* m_http = nullptr;
    mcp::McpServer* m_rpc = nullptr;
    MainWindow* m_window = nullptr;
    AddonDocument* m_document = nullptr;
    EmulatorSession* m_session = nullptr;
    // --mcp-serve outranks the stored setting for this launch, and must keep
    // outranking it when the Options dialog applies something else.
    bool m_forced = false;

    // The current stop, as much of it as outlives the signal.
    std::vector<emu::StackFrame> m_frames{};
    emu::Debugger* m_stopped = nullptr;
    QJsonObject m_stopJson{};

    // debug_wait: the one tool that answers later. It holds a reply while the
    // run keeps going and lets its handler return -- blocking inside a handler
    // would park the whole connection inside the nested event loop a stop
    // spins.
    mcp::ToolReply m_waiting{};
    QTimer* m_waitTimer = nullptr;

    // run_start answers later for the same reason. Starting a run is not
    // quick and, with a breakpoint in a script's top-level code, does not
    // RETURN at all until the person (or the agent) lets it go: the scripts
    // execute inside loadAddon, so the stop happens with start() still on the
    // stack. A handler that waited for it would hold its connection for the
    // whole debugging session.
    mcp::ToolReply m_starting{};
    QTimer* m_startTimer = nullptr;
};

static_assert(McpService::portOrDefault(8080) == 8080);
static_assert(McpService::portOrDefault(65535) == 65535);
static_assert(McpService::portOrDefault(0) == McpService::kDefaultPort, "0 is not a port to listen on");
static_assert(McpService::portOrDefault(65616) == McpService::kDefaultPort,
              "a number past 65535 is not wrapped into a port (this one would be 80)");

} // namespace aoui::app
