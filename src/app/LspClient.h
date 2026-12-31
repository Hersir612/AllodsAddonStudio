#pragma once

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QUrl>

namespace aoui::app {

// A minimal Language Server Protocol client over stdio (Content-Length
// framing), sized for the script dock: one server, one open document.
// Lifecycle: start() → initialize/initialized (+ a configuration push),
// openDocument / changeDocument (full sync) / closeDocument;
// textDocument/completion and hover on demand; publishDiagnostics arrives
// as a signal. Positions are LSP UTF-16 code units — QString's native unit.
// No server on the box = the object simply never becomes ready; the
// editor's own features keep working.
class LspClient : public QObject {
    Q_OBJECT

public:
    struct Diagnostic {
        int line = 0;      // 0-based
        int startCol = 0;  // UTF-16 units
        int endCol = 0;
        int severity = 1;  // 1 error, 2 warning, 3 info, 4 hint
        QString message;
        QJsonObject raw;   // the wire diagnostic — code-action context wants it
    };
    struct CompletionItem {
        QString label;
        QString insertText;  // may equal label
        QString detail;
        QString sortText;    // server ordering hint ("" = use label)
        int kind = 0;        // LSP CompletionItemKind (0 = unknown)
        bool snippet = false; // insertText uses the snippet grammar ($1, $0…)
        QJsonObject raw;      // the wire item, for completionItem/resolve
    };

    // How a completion request came about (LSP CompletionTriggerKind).
    enum class CompletionTrigger : std::uint8_t { Invoked, TriggerCharacter };

    // A resolved wire Location/LocationLink: local file + 0-based range.
    struct Location {
        QString filePath;
        int line = 0;
        int startCol = 0;
        int endLine = 0;
        int endCol = 0;
    };

    // One flattened document/workspace symbol.
    struct SymbolInfo {
        QString name;
        QString container; // enclosing symbol or container name ("" at top level)
        int kind = 0;      // LSP SymbolKind
        int line = 0;      // 0-based line of the selection range
    };

    // One didChange payload: a whole-document replacement or a minimal
    // range edit (common prefix/suffix diff against the previous text).
    struct ContentChange {
        bool incremental = false;
        int startLine = 0; // range in the OLD text, UTF-16 columns
        int startChar = 0;
        int endLine = 0;
        int endChar = 0;
        QString text;
    };
    // The minimal edit turning oldText into newText; surrogate-pair safe.
    [[nodiscard]] static ContentChange diffChange(const QString& oldText,
                                                  const QString& newText);

    // One server-proposed text edit, 0-based positions in the CURRENT text.
    struct TextEditOp {
        int startLine = 0;
        int startChar = 0;
        int endLine = 0;
        int endChar = 0;
        QString newText;
    };
    // A WorkspaceEdit resolved to local files (create/rename/delete file
    // operations are not supported and get dropped).
    using WorkspaceEdit = QHash<QString /*filePath*/, std::vector<TextEditOp>>;
    using EditReply = std::function<void(bool applied)>;

    // One quick fix / refactoring the server offers at a position: either a
    // ready WorkspaceEdit, a command to execute (the server then sends
    // workspace/applyEdit back), or both.
    struct CodeAction {
        QString title;
        QString kind;      // "quickfix", "refactor…", may be empty
        bool preferred = false;
        WorkspaceEdit edit;   // may be empty
        QJsonObject command;  // LSP Command; empty when the edit says it all
    };

    // One decoded semantic token (absolute position, legend-resolved names).
    struct SemanticToken {
        int line = 0;
        int startCol = 0;
        int length = 0;
        QString type;          // "parameter", "variable", "property", …
        QStringList modifiers; // "global", "readonly", …
    };

    // One inlay hint (a parameter name or an inferred type at a position).
    struct InlayHint {
        int line = 0;
        int character = 0;
        QString label;
        int kind = 0; // 1 = type, 2 = parameter, 0 = unspecified
    };

    // The active signature of a call site ("" label = no help here).
    struct SignatureHelp {
        QString label;         // e.g. "GetChildChecked(name, recursive)"
        QString documentation; // plain text, may be empty
        std::vector<std::pair<int, int>> parameters; // [start,end) into label
        int activeParameter = -1; // index into parameters, -1 = none
    };

    explicit LspClient(QObject* parent = nullptr);
    ~LspClient() override;

    // Owns the server process (and a QObject): copying/moving is meaningless.
    LspClient(const LspClient&) = delete("the client owns the server process");
    LspClient& operator=(const LspClient&) = delete("the client owns the server process");
    LspClient(LspClient&&) = delete("the client owns the server process");
    LspClient& operator=(LspClient&&) = delete("the client owns the server process");

    // Only Retrying promises an automatic relaunch. A failed spawn does
    // not emit finished(), and a repeatedly failing server has a retry cap.
    enum class State : std::uint8_t { Off, Starting, Ready, FailedToStart, Retrying, Exhausted };
    [[nodiscard]] State state() const { return m_state; }
    void restart(const QString& program);

    // The configured server program: the lsp/luaServer setting when set,
    // else lua-language-server from PATH ("" = none).
    [[nodiscard]] static QString findServer();

    // Spawn + initialize against `rootDir`; `configuration` is pushed as
    // workspace/didChangeConfiguration right after `initialized`.
    void start(const QString& program, const QString& rootDir, QJsonObject configuration);
    void stop();
    [[nodiscard]] bool running() const {
        return m_proc != nullptr && m_proc->state() != QProcess::NotRunning;
    }
    [[nodiscard]] bool ready() const { return m_ready; }

    // Open (or re-sync) a document and make it the ACTIVE one — position
    // requests (completion, hover, definition…) go against it. Documents
    // stay open on the server when the editor switches away, so the whole
    // addon keeps its diagnostics live.
    void openDocument(const QString& filePath, const QString& text);
    // Open without touching the active document (the addon's other scripts).
    void openBackgroundDocument(const QString& filePath, const QString& text);
    [[nodiscard]] QString shadowText(const QString& path) const;
    void changeDocument(const QString& text); // active document, full sync
    void closeDocument(); // didClose the active document (rarely needed)
    [[nodiscard]] QUrl documentUri() const { return m_docUri; }

    void requestCompletion(int line, int character,
                           CompletionTrigger trigger = CompletionTrigger::Invoked,
                           const QString& triggerCharacter = {});
    // completionItem/resolve: fetch the lazy documentation of a popup item;
    // the callback gets plain text ("" when the server adds nothing).
    void resolveCompletion(const QJsonObject& rawItem,
                           std::function<void(const QString&)> onDocumentation);
    void requestHover(int line, int character);
    void requestDefinition(int line, int character);
    void requestReferences(int line, int character); // declarations included
    void requestDocumentSymbols();
    void requestSignatureHelp(int line, int character);
    void requestRename(int line, int character, const QString& newName);
    // Quick fixes at the cursor; `diagnostics` = the wire diagnostics that
    // overlap it (the request context the server matches its fixes against).
    void requestCodeActions(int line, int character,
                            const std::vector<QJsonObject>& diagnostics);
    void executeCommand(const QJsonObject& command); // an action without an edit
    // Whole-document formatting, or a line range of it (end exclusive at
    // endChar). Tabs, width 4 — the Allods scripts' convention.
    void requestFormatting();
    void requestRangeFormatting(int startLine, int startChar, int endLine, int endChar);
    void requestSemanticTokens(); // full, for the active document
    // Occurrences of the symbol at the position, in the active document.
    void requestDocumentHighlight(int line, int character);
    // Inlay hints for the active document's line range (end exclusive).
    void requestInlayHints(int endLine);

signals:
    void serverReady();
    // Lifecycle for the status widget; detail = server name/version (Ready),
    // the program path (Starting) or empty.
    void stateChanged(State state, const QString& detail);
    // $/progress: a human line while the server works ("" when done).
    void progressChanged(const QString& text);
    void diagnosticsReceived(const QUrl& uri, const std::vector<Diagnostic>& diagnostics);
    void completionsReceived(const std::vector<CompletionItem>& items);
    void hoverReceived(const QString& text); // plain text, "" = nothing to show
    void definitionReceived(const std::vector<Location>& locations);
    void referencesReceived(const std::vector<Location>& locations);
    void documentSymbolsReceived(const std::vector<SymbolInfo>& symbols);
    void signatureHelpReceived(const SignatureHelp& help); // empty label = hide
    void renameReceived(const WorkspaceEdit& edit); // empty = nothing to rename
    void codeActionsReceived(const std::vector<CodeAction>& actions);
    // Formatting edits for the ACTIVE document (empty = nothing to reformat).
    void formattingReceived(const WorkspaceEdit& edit);
    void semanticTokensReceived(const std::vector<SemanticToken>& tokens);
    // Ranges of the active document (filePath filled from it).
    void documentHighlightsReceived(const std::vector<Location>& ranges);
    void inlayHintsReceived(const std::vector<InlayHint>& hints);
    // The server asked to apply an edit (workspace/applyEdit, e.g. after
    // executeCommand). Acknowledge it only once the editor commits the batch.
    void applyEditRequested(const WorkspaceEdit& edit, const EditReply& reply);

private:
    void send(const QJsonObject& message);
    void request(const QString& method, const QJsonObject& params,
                 std::function<void(const QJsonValue&)> onResult);
    void notify(const QString& method, const QJsonObject& params);
    void onReadyRead();
    void dispatch(const QJsonObject& message);

    enum class Activation : std::uint8_t { Activate, Background };
    void openImpl(const QString& filePath, const QString& text, Activation activation);
    void setState(State state, const QString& detail);
    // didChange for an open uri: an incremental range edit when the server
    // supports it (and the shadow differs), a full-text push otherwise;
    // identical content sends nothing.
    void sendChange(const QUrl& uri, const QString& text);

    QProcess* m_proc = nullptr;
    void attachProcess();
    void launch();
    QByteArray m_buffer;
    int m_nextId = 1;
    QHash<int, std::function<void(const QJsonValue&)>> m_pending;
    QJsonObject m_configuration;
    QUrl m_docUri;                     // the active document
    QHash<QString, int> m_openVersions; // uri string -> didChange version
    QHash<QString, QString> m_shadow;   // uri string -> last text on the server
    bool m_ready = false;
    bool m_incrementalSync = false; // server capability (textDocumentSync = 2)
    QStringList m_tokenTypes;     // semantic-token legend from initialize
    QStringList m_tokenModifiers;
    State m_state = State::Off;
    QString m_program;            // last start() parameters, for relaunching
    QString m_rootDir;
    int m_restartAttempts = 0;    // resets on Ready / manual restart
    // Opens that arrived before the initialize handshake finished; flushed
    // in order the moment the server is ready (LSP forbids earlier traffic).
    struct QueuedOpen {
        QString path;
        QString text;
        Activation activation = Activation::Activate;
    };
    std::vector<QueuedOpen> m_queuedOpens;
};

} // namespace aoui::app

// QSignalSpy / queued delivery need the signal payloads registered.
Q_DECLARE_METATYPE(std::vector<aoui::app::LspClient::Diagnostic>)
Q_DECLARE_METATYPE(std::vector<aoui::app::LspClient::CompletionItem>)
Q_DECLARE_METATYPE(std::vector<aoui::app::LspClient::Location>)
Q_DECLARE_METATYPE(std::vector<aoui::app::LspClient::SymbolInfo>)
Q_DECLARE_METATYPE(aoui::app::LspClient::SignatureHelp)
Q_DECLARE_METATYPE(aoui::app::LspClient::WorkspaceEdit)
Q_DECLARE_METATYPE(std::vector<aoui::app::LspClient::CodeAction>)
Q_DECLARE_METATYPE(std::vector<aoui::app::LspClient::SemanticToken>)
Q_DECLARE_METATYPE(std::vector<aoui::app::LspClient::InlayHint>)
Q_DECLARE_METATYPE(aoui::app::LspClient::State)
