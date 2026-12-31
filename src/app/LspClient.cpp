#include "app/LspClient.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <tuple>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

namespace aoui::app {

namespace {

[[nodiscard]] QJsonObject positionJson(int line, int character) {
    return {{QStringLiteral("line"), line}, {QStringLiteral("character"), character}};
}

// Location | Location[] | LocationLink[] → resolved local-file locations.
[[nodiscard]] std::vector<LspClient::Location> parseLocations(const QJsonValue& result) {
    std::vector<LspClient::Location> out;
    const auto parseOne = [&out](const QJsonObject& o) {
        const bool link = o.contains(QStringLiteral("targetUri"));
        const QUrl uri(o.value(link ? QStringLiteral("targetUri")
                                    : QStringLiteral("uri"))
                           .toString());
        const QJsonObject range =
            o.value(link ? QStringLiteral("targetSelectionRange")
                         : QStringLiteral("range"))
                .toObject();
        const QJsonObject start = range.value(QStringLiteral("start")).toObject();
        const QJsonObject end = range.value(QStringLiteral("end")).toObject();
        if (!uri.isLocalFile())
            return;
        LspClient::Location loc;
        loc.filePath = uri.toLocalFile();
        loc.line = std::max(0, start.value(QStringLiteral("line")).toInt());
        loc.startCol = std::max(0, start.value(QStringLiteral("character")).toInt());
        loc.endLine = std::max(loc.line, end.value(QStringLiteral("line")).toInt());
        loc.endCol = std::max(0, end.value(QStringLiteral("character")).toInt());
        out.push_back(std::move(loc));
    };
    if (result.isObject())
        parseOne(result.toObject());
    else if (result.isArray())
        for (const auto& v : result.toArray())
            parseOne(v.toObject());
    return out;
}

// WorkspaceEdit wire form → per-file edit lists. Both encodings are
// handled: changes {uri: TextEdit[]} and documentChanges [{textDocument,
// edits}]; file operations (create/rename/delete) are dropped.
[[nodiscard]] LspClient::WorkspaceEdit parseWorkspaceEdit(const QJsonObject& o) {
    LspClient::WorkspaceEdit out;
    const auto addEdits = [&out](const QString& uriText, const QJsonArray& edits) {
        const QUrl uri(uriText);
        if (!uri.isLocalFile())
            return;
        std::vector<LspClient::TextEditOp>& list = out[uri.toLocalFile()];
        for (const auto& v : edits) {
            const QJsonObject e = v.toObject();
            const QJsonObject range = e.value(QStringLiteral("range")).toObject();
            const QJsonObject start = range.value(QStringLiteral("start")).toObject();
            const QJsonObject end = range.value(QStringLiteral("end")).toObject();
            LspClient::TextEditOp op;
            op.startLine = std::max(0, start.value(QStringLiteral("line")).toInt());
            op.startChar = std::max(0, start.value(QStringLiteral("character")).toInt());
            op.endLine = std::max(op.startLine, end.value(QStringLiteral("line")).toInt());
            op.endChar = std::max(0, end.value(QStringLiteral("character")).toInt());
            op.newText = e.value(QStringLiteral("newText")).toString();
            list.push_back(std::move(op));
        }
    };
    const QJsonObject changes = o.value(QStringLiteral("changes")).toObject();
    for (auto it = changes.constBegin(); it != changes.constEnd(); ++it)
        addEdits(it.key(), it.value().toArray());
    for (const auto& v : o.value(QStringLiteral("documentChanges")).toArray()) {
        const QJsonObject dc = v.toObject();
        if (!dc.contains(QStringLiteral("edits")))
            continue; // a file operation, not a text edit
        addEdits(dc.value(QStringLiteral("textDocument"))
                     .toObject()
                     .value(QStringLiteral("uri"))
                     .toString(),
                 dc.value(QStringLiteral("edits")).toArray());
    }
    out.removeIf([](const auto& it) { return it.value().empty(); });
    return out;
}

} // namespace

LspClient::LspClient(QObject* parent) : QObject(parent) {
    qRegisterMetaType<std::vector<Diagnostic>>();
    qRegisterMetaType<std::vector<CompletionItem>>();
    qRegisterMetaType<std::vector<Location>>();
    qRegisterMetaType<std::vector<SymbolInfo>>();
    qRegisterMetaType<SignatureHelp>();
    qRegisterMetaType<WorkspaceEdit>();
    qRegisterMetaType<EditReply>();
    qRegisterMetaType<std::vector<CodeAction>>();
    qRegisterMetaType<std::vector<SemanticToken>>();
    qRegisterMetaType<std::vector<InlayHint>>();
    qRegisterMetaType<State>();
}

void LspClient::attachProcess() {
    m_proc = new QProcess(QCoreApplication::instance());
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            setState(State::FailedToStart, m_program);
    });
    m_proc->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &LspClient::onReadyRead);
    connect(m_proc, &QProcess::finished, this, [this] {
        m_ready = false;
        m_pending.clear();
        m_buffer.clear();
        m_openVersions.clear();
        m_shadow.clear();
        m_queuedOpens.clear();
        emit progressChanged(QString());
        // The server died on its own: relaunch a few times with backoff.
        constexpr int kMaxRestarts = 3;
        constexpr std::chrono::milliseconds kBackoff{2000};
        if (++m_restartAttempts > kMaxRestarts) {
            setState(State::Exhausted, m_program);
            return;
        }
        // A manual restart or an addon switch invalidates this exact retry,
        // even if the new process also happens to be waiting for a retry.
        const QPointer<QProcess> failed(m_proc);
        QTimer::singleShot(kBackoff * m_restartAttempts, this, [this, failed] {
            if (m_state == State::Retrying && failed == m_proc)
                launch();
        });
        setState(State::Retrying, m_program);
    });
}

void LspClient::setState(State state, const QString& detail) {
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(state, detail);
}

void LspClient::restart(const QString& program) {
    if (!m_rootDir.isEmpty())
        start(program, m_rootDir, m_configuration);
}

LspClient::~LspClient() {
    // Retire the process independently of the editor and its next workspace.
    blockSignals(true);
    stop();
}

QString LspClient::findServer() {
    // Not const: a const local cannot be moved out of the return.
    QString configured = QSettings().value(QStringLiteral("lsp/luaServer")).toString();
    if (!configured.isEmpty())
        return configured;
    return QStandardPaths::findExecutable(QStringLiteral("lua-language-server"));
}

void LspClient::start(const QString& program, const QString& rootDir,
                      QJsonObject configuration) {
    m_restartAttempts = 0;
    m_configuration = std::move(configuration);
    m_program = program;
    m_rootDir = rootDir;
    launch();
}

void LspClient::launch() {
    stop();
    if (m_program.isEmpty()) {
        setState(State::Off, QString());
        return;
    }
    setState(State::Starting, m_program);
    attachProcess();
    m_proc->start(m_program, {});
    if (m_state == State::FailedToStart)
        return; // Windows can report the failure synchronously.
    // QProcess buffers writes made while Starting.
    const QUrl rootUri = QUrl::fromLocalFile(m_rootDir);
    request(QStringLiteral("initialize"),
            {{QStringLiteral("processId"), QCoreApplication::applicationPid()},
             {QStringLiteral("rootUri"), rootUri.toString()},
             {QStringLiteral("capabilities"),
              QJsonObject{
                  {QStringLiteral("textDocument"),
                   QJsonObject{{QStringLiteral("publishDiagnostics"), QJsonObject{}},
                               {QStringLiteral("completion"),
                                QJsonObject{
                                    {QStringLiteral("contextSupport"), true},
                                    {QStringLiteral("completionItem"),
                                     QJsonObject{
                                         {QStringLiteral("snippetSupport"), true},
                                         {QStringLiteral("documentationFormat"),
                                          QJsonArray{QStringLiteral("plaintext"),
                                                     QStringLiteral("markdown")}}}}}},
                               {QStringLiteral("hover"),
                                QJsonObject{{QStringLiteral("contentFormat"),
                                             QJsonArray{QStringLiteral("plaintext"),
                                                        QStringLiteral("markdown")}}}},
                               {QStringLiteral("documentSymbol"),
                                QJsonObject{{QStringLiteral(
                                                 "hierarchicalDocumentSymbolSupport"),
                                             true}}},
                               {QStringLiteral("signatureHelp"),
                                QJsonObject{
                                    {QStringLiteral("signatureInformation"),
                                     QJsonObject{
                                         {QStringLiteral("documentationFormat"),
                                          QJsonArray{QStringLiteral("plaintext"),
                                                     QStringLiteral("markdown")}},
                                         {QStringLiteral("parameterInformation"),
                                          QJsonObject{{QStringLiteral("labelOffsetSupport"),
                                                       true}}}}}}},
                               {QStringLiteral("codeAction"),
                                QJsonObject{{QStringLiteral("codeActionLiteralSupport"),
                                             QJsonObject{{QStringLiteral("codeActionKind"),
                                                          QJsonObject{{QStringLiteral("valueSet"),
                                                                       QJsonArray{
                                                                           QStringLiteral("quickfix"),
                                                                           QStringLiteral("refactor"),
                                                                           QStringLiteral("source")}}}}}}}},
                               {QStringLiteral("semanticTokens"),
                                QJsonObject{
                                    {QStringLiteral("requests"),
                                     QJsonObject{{QStringLiteral("full"), true}}},
                                    {QStringLiteral("tokenTypes"),
                                     QJsonArray{QStringLiteral("namespace"),
                                                QStringLiteral("type"),
                                                QStringLiteral("class"),
                                                QStringLiteral("parameter"),
                                                QStringLiteral("variable"),
                                                QStringLiteral("property"),
                                                QStringLiteral("function"),
                                                QStringLiteral("method"),
                                                QStringLiteral("keyword"),
                                                QStringLiteral("comment"),
                                                QStringLiteral("string"),
                                                QStringLiteral("number"),
                                                QStringLiteral("operator")}},
                                    {QStringLiteral("tokenModifiers"),
                                     QJsonArray{QStringLiteral("declaration"),
                                                QStringLiteral("definition"),
                                                QStringLiteral("readonly"),
                                                QStringLiteral("static"),
                                                QStringLiteral("deprecated"),
                                                QStringLiteral("global"),
                                                QStringLiteral("defaultLibrary")}},
                                    {QStringLiteral("formats"),
                                     QJsonArray{QStringLiteral("relative")}}}}}},
                  {QStringLiteral("workspace"),
                   QJsonObject{{QStringLiteral("applyEdit"), true}}},
              }},
             {QStringLiteral("workspaceFolders"),
              QJsonArray{QJsonObject{{QStringLiteral("uri"), rootUri.toString()},
                                     {QStringLiteral("name"), QStringLiteral("addon")}}}}},
            [this](const QJsonValue& result) {
                // textDocumentSync: 2 = incremental, as a number or an
                // options object ({change: 2}).
                const QJsonValue sync = result.toObject()
                                            .value(QStringLiteral("capabilities"))
                                            .toObject()
                                            .value(QStringLiteral("textDocumentSync"));
                constexpr int kIncremental = 2;
                m_incrementalSync =
                    (sync.isObject()
                         ? sync.toObject().value(QStringLiteral("change")).toInt()
                         : sync.toInt()) == kIncremental;
                // The semantic-token legend: index → type/modifier name.
                const QJsonObject legend = result.toObject()
                                               .value(QStringLiteral("capabilities"))
                                               .toObject()
                                               .value(QStringLiteral("semanticTokensProvider"))
                                               .toObject()
                                               .value(QStringLiteral("legend"))
                                               .toObject();
                m_tokenTypes.clear();
                for (const auto& v :
                     legend.value(QStringLiteral("tokenTypes")).toArray())
                    m_tokenTypes << v.toString();
                m_tokenModifiers.clear();
                for (const auto& v :
                     legend.value(QStringLiteral("tokenModifiers")).toArray())
                    m_tokenModifiers << v.toString();
                notify(QStringLiteral("initialized"), QJsonObject{});
                if (!m_configuration.isEmpty())
                    notify(QStringLiteral("workspace/didChangeConfiguration"),
                           {{QStringLiteral("settings"), m_configuration}});
                m_ready = true;
                m_restartAttempts = 0;
                const QJsonObject serverInfo =
                    result.toObject().value(QStringLiteral("serverInfo")).toObject();
                setState(State::Ready,
                         (serverInfo.value(QStringLiteral("name")).toString() +
                          QLatin1Char(' ') +
                          serverInfo.value(QStringLiteral("version")).toString())
                             .trimmed());
                for (const QueuedOpen& queued : std::exchange(m_queuedOpens, {}))
                    openImpl(queued.path, queued.text, queued.activation);
                emit serverReady();
            });
}

void LspClient::stop() {
    if (m_proc == nullptr)
        return;
    disconnect(m_proc, nullptr, this, nullptr);
    if (running()) {
        // Starting can fail without emitting finished(). Both exit paths pass
        // through NotRunning, including a failed spawn after stop().
        connect(m_proc, &QProcess::stateChanged, m_proc,
                [process = m_proc](QProcess::ProcessState state) {
                    if (state == QProcess::NotRunning)
                        process->deleteLater();
                });
        notify(QStringLiteral("exit"), QJsonObject{});
        m_proc->closeWriteChannel();
        QTimer::singleShot(1500, m_proc, &QProcess::kill);
    } else {
        m_proc->deleteLater();
    }
    m_proc = nullptr;
    setState(State::Off, {});
    m_ready = false;
    m_pending.clear();
    m_buffer.clear();
    m_openVersions.clear();
    m_shadow.clear();
    m_queuedOpens.clear();
}

void LspClient::openDocument(const QString& filePath, const QString& text) {
    openImpl(filePath, text, Activation::Activate);
}

void LspClient::openBackgroundDocument(const QString& filePath, const QString& text) {
    openImpl(filePath, text, Activation::Background);
}

QString LspClient::shadowText(const QString& path) const {
    return m_shadow.value(QUrl::fromLocalFile(path).toString());
}

void LspClient::openImpl(const QString& filePath, const QString& text,
                         Activation activation) {
    if (!running())
        return;
    if (!m_ready) { // LSP ordering: nothing before the initialize handshake
        m_queuedOpens.push_back({.path = filePath, .text = text, .activation = activation});
        return;
    }
    const QUrl uri = QUrl::fromLocalFile(filePath);
    if (activation == Activation::Activate && uri != m_docUri) {
        m_pending.clear(); // replies for the previous document must not land here
        m_docUri = uri;
    }
    if (m_openVersions.contains(uri.toString())) {
        sendChange(uri, text); // already open on the server: re-sync
        return;
    }
    m_openVersions.insert(uri.toString(), 1);
    m_shadow.insert(uri.toString(), text);
    notify(QStringLiteral("textDocument/didOpen"),
           {{QStringLiteral("textDocument"),
             QJsonObject{{QStringLiteral("uri"), uri.toString()},
                         {QStringLiteral("languageId"), QStringLiteral("lua")},
                         {QStringLiteral("version"), 1},
                         {QStringLiteral("text"), text}}}});
}

void LspClient::changeDocument(const QString& text) {
    if (!m_ready) {
        // Fold the edit into the queued ACTIVE open, if any.
        for (QueuedOpen& queued : m_queuedOpens)
            if (queued.activation == Activation::Activate)
                queued.text = text;
        return;
    }
    if (m_docUri.isEmpty())
        return;
    sendChange(m_docUri, text);
}

LspClient::ContentChange LspClient::diffChange(const QString& oldText,
                                               const QString& newText) {
    // Common prefix, backed off a low surrogate so a pair never splits.
    qsizetype prefix = 0;
    const qsizetype maxPrefix = std::min(oldText.size(), newText.size());
    while (prefix < maxPrefix && oldText.at(prefix) == newText.at(prefix))
        ++prefix;
    while (prefix > 0 && oldText.at(prefix - 1).isHighSurrogate())
        --prefix;
    // Common suffix over the remainders, same surrogate care.
    qsizetype suffix = 0;
    const qsizetype maxSuffix = maxPrefix - prefix;
    while (suffix < maxSuffix &&
           oldText.at(oldText.size() - 1 - suffix) == newText.at(newText.size() - 1 - suffix))
        ++suffix;
    while (suffix > 0 && oldText.at(oldText.size() - suffix).isLowSurrogate())
        --suffix;

    const auto position = [&oldText](qsizetype offset) {
        int line = 0;
        qsizetype lineStart = 0;
        for (qsizetype i = 0; i < offset; ++i)
            if (oldText.at(i) == u'\n') {
                ++line;
                lineStart = i + 1;
            }
        return std::pair{line, static_cast<int>(offset - lineStart)};
    };
    ContentChange change;
    change.incremental = true;
    std::tie(change.startLine, change.startChar) = position(prefix);
    std::tie(change.endLine, change.endChar) = position(oldText.size() - suffix);
    change.text = newText.mid(prefix, newText.size() - prefix - suffix);
    return change;
}

void LspClient::sendChange(const QUrl& uri, const QString& text) {
    const auto it = m_openVersions.find(uri.toString());
    if (it == m_openVersions.end())
        return; // never opened: nothing to change
    QString& shadow = m_shadow[uri.toString()];
    if (shadow == text)
        return; // the server is already up to date
    QJsonObject change{{QStringLiteral("text"), text}};
    if (m_incrementalSync) {
        const ContentChange diff = diffChange(shadow, text);
        change = QJsonObject{
            {QStringLiteral("range"),
             QJsonObject{{QStringLiteral("start"),
                          positionJson(diff.startLine, diff.startChar)},
                         {QStringLiteral("end"),
                          positionJson(diff.endLine, diff.endChar)}}},
            {QStringLiteral("text"), diff.text}};
    }
    shadow = text;
    notify(QStringLiteral("textDocument/didChange"),
           {{QStringLiteral("textDocument"),
             QJsonObject{{QStringLiteral("uri"), uri.toString()},
                         {QStringLiteral("version"), ++(*it)}}},
            {QStringLiteral("contentChanges"), QJsonArray{change}}});
}

void LspClient::closeDocument() {
    if (!running() || m_docUri.isEmpty())
        return;
    notify(QStringLiteral("textDocument/didClose"),
           {{QStringLiteral("textDocument"),
             QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}}});
    m_openVersions.remove(m_docUri.toString());
    m_shadow.remove(m_docUri.toString());
    m_docUri.clear();
}

void LspClient::requestCompletion(int line, int character, CompletionTrigger trigger,
                                  const QString& triggerCharacter) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    QJsonObject context{
        {QStringLiteral("triggerKind"),
         trigger == CompletionTrigger::TriggerCharacter ? 2 : 1}};
    if (!triggerCharacter.isEmpty())
        context.insert(QStringLiteral("triggerCharacter"), triggerCharacter);
    request(
        QStringLiteral("textDocument/completion"),
        {{QStringLiteral("textDocument"),
          QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
         {QStringLiteral("position"), positionJson(line, character)},
         {QStringLiteral("context"), context}},
        [this](const QJsonValue& result) {
            constexpr int kSnippetFormat = 2; // LSP InsertTextFormat.Snippet
            std::vector<CompletionItem> items;
            const QJsonArray array = result.isArray()
                                         ? result.toArray()
                                         : result.toObject()
                                               .value(QStringLiteral("items"))
                                               .toArray();
            items.reserve(static_cast<std::size_t>(array.size()));
            for (const auto& v : array) {
                const QJsonObject o = v.toObject();
                CompletionItem item;
                item.label = o.value(QStringLiteral("label")).toString();
                item.insertText =
                    o.value(QStringLiteral("insertText")).toString(item.label);
                item.detail = o.value(QStringLiteral("detail")).toString();
                item.sortText = o.value(QStringLiteral("sortText")).toString();
                item.kind = o.value(QStringLiteral("kind")).toInt(0);
                item.snippet = o.value(QStringLiteral("insertTextFormat")).toInt(1) ==
                               kSnippetFormat;
                item.raw = o;
                if (!item.label.isEmpty())
                    items.push_back(std::move(item));
            }
            std::ranges::stable_sort(items, [](const CompletionItem& a,
                                               const CompletionItem& b) {
                const QString& ka = a.sortText.isEmpty() ? a.label : a.sortText;
                const QString& kb = b.sortText.isEmpty() ? b.label : b.sortText;
                return ka < kb;
            });
            emit completionsReceived(items);
        });
}

void LspClient::resolveCompletion(const QJsonObject& rawItem,
                                  std::function<void(const QString&)> onDocumentation) {
    if (!m_ready || rawItem.isEmpty()) {
        if (onDocumentation)
            onDocumentation(QString());
        return;
    }
    request(QStringLiteral("completionItem/resolve"), rawItem,
            [onDocumentation = std::move(onDocumentation)](const QJsonValue& result) {
                if (!onDocumentation)
                    return;
                const QJsonObject o = result.toObject();
                // documentation: string | MarkupContent.
                const QJsonValue doc = o.value(QStringLiteral("documentation"));
                const QString text = doc.isObject()
                                         ? doc.toObject().value(QStringLiteral("value")).toString()
                                         : doc.toString();
                onDocumentation(text.trimmed());
            });
}

void LspClient::requestHover(int line, int character) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    request(QStringLiteral("textDocument/hover"),
            {{QStringLiteral("textDocument"),
              QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
             {QStringLiteral("position"), positionJson(line, character)}},
            [this](const QJsonValue& result) {
                // contents: MarkupContent | MarkedString | MarkedString[]
                QString text;
                const QJsonValue contents =
                    result.toObject().value(QStringLiteral("contents"));
                if (contents.isObject())
                    text = contents.toObject().value(QStringLiteral("value")).toString();
                else if (contents.isString())
                    text = contents.toString();
                else if (contents.isArray() && !contents.toArray().isEmpty()) {
                    const QJsonValue first = contents.toArray().first();
                    text = first.isString()
                               ? first.toString()
                               : first.toObject().value(QStringLiteral("value")).toString();
                }
                emit hoverReceived(text.trimmed());
            });
}

void LspClient::requestDefinition(int line, int character) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    request(QStringLiteral("textDocument/definition"),
            {{QStringLiteral("textDocument"),
              QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
             {QStringLiteral("position"), positionJson(line, character)}},
            [this](const QJsonValue& result) {
                emit definitionReceived(parseLocations(result));
            });
}

void LspClient::requestReferences(int line, int character) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    request(QStringLiteral("textDocument/references"),
            {{QStringLiteral("textDocument"),
              QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
             {QStringLiteral("position"), positionJson(line, character)},
             {QStringLiteral("context"),
              QJsonObject{{QStringLiteral("includeDeclaration"), true}}}},
            [this](const QJsonValue& result) {
                emit referencesReceived(parseLocations(result));
            });
}

void LspClient::requestDocumentSymbols() {
    if (!m_ready || m_docUri.isEmpty())
        return;
    request(
        QStringLiteral("textDocument/documentSymbol"),
        {{QStringLiteral("textDocument"),
          QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}}},
        [this](const QJsonValue& result) {
            // DocumentSymbol[] (hierarchical) or SymbolInformation[] (flat).
            std::vector<SymbolInfo> symbols;
            constexpr int kMaxSymbols = 5000; // a hostile reply must stay bounded
            const auto walk = [&symbols](this auto&& self, const QJsonArray& arr,
                                         const QString& container) -> void {
                for (const auto& v : arr) {
                    if (std::cmp_greater_equal(symbols.size(), kMaxSymbols))
                        return;
                    const QJsonObject o = v.toObject();
                    SymbolInfo s;
                    s.name = o.value(QStringLiteral("name")).toString();
                    s.kind = o.value(QStringLiteral("kind")).toInt();
                    if (o.contains(QStringLiteral("selectionRange"))) { // DocumentSymbol
                        s.container = container;
                        s.line = o.value(QStringLiteral("selectionRange"))
                                     .toObject()
                                     .value(QStringLiteral("start"))
                                     .toObject()
                                     .value(QStringLiteral("line"))
                                     .toInt();
                        const QJsonArray children =
                            o.value(QStringLiteral("children")).toArray();
                        if (!s.name.isEmpty()) {
                            symbols.push_back(s);
                            self(children, s.name);
                        } else {
                            self(children, container);
                        }
                        continue;
                    }
                    // SymbolInformation
                    s.container = o.value(QStringLiteral("containerName")).toString();
                    s.line = o.value(QStringLiteral("location"))
                                 .toObject()
                                 .value(QStringLiteral("range"))
                                 .toObject()
                                 .value(QStringLiteral("start"))
                                 .toObject()
                                 .value(QStringLiteral("line"))
                                 .toInt();
                    if (!s.name.isEmpty())
                        symbols.push_back(std::move(s));
                }
            };
            walk(result.toArray(), QString());
            emit documentSymbolsReceived(symbols);
        });
}

void LspClient::requestSignatureHelp(int line, int character) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    request(
        QStringLiteral("textDocument/signatureHelp"),
        {{QStringLiteral("textDocument"),
          QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
         {QStringLiteral("position"), positionJson(line, character)}},
        [this](const QJsonValue& result) {
            SignatureHelp help;
            const QJsonObject o = result.toObject();
            const QJsonArray signatures = o.value(QStringLiteral("signatures")).toArray();
            const int active =
                std::clamp(o.value(QStringLiteral("activeSignature")).toInt(0), 0,
                           std::max(0, static_cast<int>(signatures.size()) - 1));
            if (!signatures.isEmpty()) {
                const QJsonObject sig = signatures.at(active).toObject();
                help.label = sig.value(QStringLiteral("label")).toString();
                const QJsonValue doc = sig.value(QStringLiteral("documentation"));
                help.documentation =
                    (doc.isObject()
                         ? doc.toObject().value(QStringLiteral("value")).toString()
                         : doc.toString())
                        .trimmed();
                for (const auto& pv :
                     sig.value(QStringLiteral("parameters")).toArray()) {
                    const QJsonValue label = pv.toObject().value(QStringLiteral("label"));
                    if (label.isArray() && label.toArray().size() == 2) {
                        const int start = label.toArray().at(0).toInt();
                        const int end = label.toArray().at(1).toInt();
                        if (start >= 0 && end >= start &&
                            end <= static_cast<int>(help.label.size()))
                            help.parameters.emplace_back(start, end);
                        continue;
                    }
                    // A plain-string parameter label: locate it in the signature.
                    const QString text = label.toString();
                    const qsizetype at = text.isEmpty() ? -1 : help.label.indexOf(text);
                    if (at >= 0)
                        help.parameters.emplace_back(static_cast<int>(at),
                                                     static_cast<int>(at + text.size()));
                }
                // activeParameter may live on the signature or the top level.
                const int fallback = o.value(QStringLiteral("activeParameter")).toInt(-1);
                help.activeParameter =
                    sig.value(QStringLiteral("activeParameter")).toInt(fallback);
                if (std::cmp_greater_equal(help.activeParameter, help.parameters.size()))
                    help.activeParameter = -1;
            }
            emit signatureHelpReceived(help);
        });
}

void LspClient::requestCodeActions(int line, int character,
                                   const std::vector<QJsonObject>& diagnostics) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    QJsonArray diagArray;
    for (const QJsonObject& d : diagnostics)
        diagArray.append(d);
    request(
        QStringLiteral("textDocument/codeAction"),
        {{QStringLiteral("textDocument"),
          QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
         {QStringLiteral("range"),
          QJsonObject{{QStringLiteral("start"), positionJson(line, character)},
                      {QStringLiteral("end"), positionJson(line, character)}}},
         {QStringLiteral("context"), QJsonObject{{QStringLiteral("diagnostics"), diagArray}}}},
        [this, uri = m_docUri,
         version = m_openVersions.value(m_docUri.toString())](const QJsonValue& result) {
            if (uri != m_docUri || version != m_openVersions.value(uri.toString()))
                return;
            // Command | CodeAction, mixed in one array.
            std::vector<CodeAction> actions;
            for (const auto& v : result.toArray()) {
                const QJsonObject o = v.toObject();
                CodeAction action;
                action.title = o.value(QStringLiteral("title")).toString();
                if (action.title.isEmpty())
                    continue;
                if (o.contains(QStringLiteral("command")) &&
                    o.value(QStringLiteral("command")).isString()) {
                    action.command = o; // a bare Command object
                } else {
                    action.kind = o.value(QStringLiteral("kind")).toString();
                    action.preferred = o.value(QStringLiteral("isPreferred")).toBool();
                    action.edit =
                        parseWorkspaceEdit(o.value(QStringLiteral("edit")).toObject());
                    action.command = o.value(QStringLiteral("command")).toObject();
                }
                actions.push_back(std::move(action));
            }
            emit codeActionsReceived(actions);
        });
}

void LspClient::executeCommand(const QJsonObject& command) {
    if (!m_ready || command.isEmpty())
        return;
    request(QStringLiteral("workspace/executeCommand"),
            {{QStringLiteral("command"), command.value(QStringLiteral("command"))},
             {QStringLiteral("arguments"), command.value(QStringLiteral("arguments"))}},
            [](const QJsonValue&) {});
}

void LspClient::requestFormatting() {
    requestRangeFormatting(-1, -1, -1, -1);
}

void LspClient::requestRangeFormatting(int startLine, int startChar, int endLine,
                                       int endChar) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    const bool whole = startLine < 0;
    QJsonObject params{
        {QStringLiteral("textDocument"),
         QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
        {QStringLiteral("options"),
         QJsonObject{{QStringLiteral("tabSize"), 4},
                     {QStringLiteral("insertSpaces"), false}}}};
    if (!whole)
        params.insert(QStringLiteral("range"),
                      QJsonObject{{QStringLiteral("start"),
                                   positionJson(startLine, startChar)},
                                  {QStringLiteral("end"),
                                   positionJson(endLine, endChar)}});
    request(whole ? QStringLiteral("textDocument/formatting")
                  : QStringLiteral("textDocument/rangeFormatting"),
            params,
            [this, uri = m_docUri,
             version = m_openVersions.value(m_docUri.toString())](const QJsonValue& result) {
                if (uri != m_docUri || version != m_openVersions.value(uri.toString()))
                    return;
                // A bare TextEdit[] for one document → wrap as a WorkspaceEdit.
                emit formattingReceived(parseWorkspaceEdit(
                    QJsonObject{{QStringLiteral("changes"),
                                 QJsonObject{{uri.toString(), result.toArray()}}}}));
            });
}

void LspClient::requestSemanticTokens() {
    if (!m_ready || m_docUri.isEmpty() || m_tokenTypes.isEmpty())
        return;
    request(
        QStringLiteral("textDocument/semanticTokens/full"),
        {{QStringLiteral("textDocument"),
          QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}}},
        [this](const QJsonValue& result) {
            // data = [deltaLine, deltaStart, length, typeIdx, modifierBits]*.
            const QJsonArray data =
                result.toObject().value(QStringLiteral("data")).toArray();
            std::vector<SemanticToken> tokens;
            tokens.reserve(static_cast<std::size_t>(data.size() / 5));
            constexpr qsizetype kStride = 5;
            constexpr qsizetype kMaxTokens = 100000; // hostile-size guard
            int line = 0;
            int col = 0;
            for (qsizetype i = 0;
                 i + kStride <= data.size() && i / kStride < kMaxTokens; i += kStride) {
                const int deltaLine = data.at(i).toInt();
                const int deltaStart = data.at(i + 1).toInt();
                if (deltaLine < 0 || deltaStart < 0)
                    break; // malformed stream: stop rather than mis-place
                line += deltaLine;
                col = deltaLine > 0 ? deltaStart : col + deltaStart;
                SemanticToken token;
                token.line = line;
                token.startCol = col;
                token.length = std::max(0, data.at(i + 2).toInt());
                const int typeIdx = data.at(i + 3).toInt();
                if (typeIdx >= 0 && typeIdx < m_tokenTypes.size())
                    token.type = m_tokenTypes.at(typeIdx);
                const auto bits =
                    static_cast<quint32>(std::max(0, data.at(i + 4).toInt()));
                for (int b = 0; b < m_tokenModifiers.size() && b < 32; ++b)
                    if ((bits & (1u << static_cast<unsigned>(b))) != 0)
                        token.modifiers << m_tokenModifiers.at(b);
                if (!token.type.isEmpty() && token.length > 0)
                    tokens.push_back(std::move(token));
            }
            emit semanticTokensReceived(tokens);
        });
}

void LspClient::requestDocumentHighlight(int line, int character) {
    if (!m_ready || m_docUri.isEmpty())
        return;
    request(QStringLiteral("textDocument/documentHighlight"),
            {{QStringLiteral("textDocument"),
              QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
             {QStringLiteral("position"), positionJson(line, character)}},
            [this, path = m_docUri.toLocalFile()](const QJsonValue& result) {
                std::vector<Location> ranges;
                for (const auto& v : result.toArray()) {
                    const QJsonObject range =
                        v.toObject().value(QStringLiteral("range")).toObject();
                    const QJsonObject start =
                        range.value(QStringLiteral("start")).toObject();
                    const QJsonObject end = range.value(QStringLiteral("end")).toObject();
                    Location loc;
                    loc.filePath = path;
                    loc.line = std::max(0, start.value(QStringLiteral("line")).toInt());
                    loc.startCol =
                        std::max(0, start.value(QStringLiteral("character")).toInt());
                    loc.endLine =
                        std::max(loc.line, end.value(QStringLiteral("line")).toInt());
                    loc.endCol = std::max(0, end.value(QStringLiteral("character")).toInt());
                    ranges.push_back(std::move(loc));
                }
                emit documentHighlightsReceived(ranges);
            });
}

void LspClient::requestInlayHints(int endLine) {
    if (!m_ready || m_docUri.isEmpty() || endLine <= 0)
        return;
    request(
        QStringLiteral("textDocument/inlayHint"),
        {{QStringLiteral("textDocument"),
          QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
         {QStringLiteral("range"),
          QJsonObject{{QStringLiteral("start"), positionJson(0, 0)},
                      {QStringLiteral("end"), positionJson(endLine, 0)}}}},
        [this](const QJsonValue& result) {
            std::vector<InlayHint> hints;
            constexpr qsizetype kMaxHints = 20000; // hostile-size guard
            const QJsonArray array = result.toArray();
            hints.reserve(static_cast<std::size_t>(std::min(array.size(), kMaxHints)));
            for (const auto& v : array) {
                if (std::cmp_greater_equal(hints.size(), kMaxHints))
                    break;
                const QJsonObject o = v.toObject();
                const QJsonObject pos = o.value(QStringLiteral("position")).toObject();
                InlayHint hint;
                hint.line = std::max(0, pos.value(QStringLiteral("line")).toInt());
                hint.character =
                    std::max(0, pos.value(QStringLiteral("character")).toInt());
                hint.kind = o.value(QStringLiteral("kind")).toInt(0);
                const QJsonValue label = o.value(QStringLiteral("label"));
                if (label.isArray()) { // InlayHintLabelPart[]
                    QString text;
                    for (const auto& part : label.toArray())
                        text += part.toObject().value(QStringLiteral("value")).toString();
                    hint.label = text;
                } else {
                    hint.label = label.toString();
                }
                if (!hint.label.isEmpty())
                    hints.push_back(std::move(hint));
            }
            emit inlayHintsReceived(hints);
        });
}

void LspClient::requestRename(int line, int character, const QString& newName) {
    if (!m_ready || m_docUri.isEmpty() || newName.isEmpty())
        return;
    request(QStringLiteral("textDocument/rename"),
            {{QStringLiteral("textDocument"),
              QJsonObject{{QStringLiteral("uri"), m_docUri.toString()}}},
             {QStringLiteral("position"), positionJson(line, character)},
             {QStringLiteral("newName"), newName}},
            [this, uri = m_docUri,
             version = m_openVersions.value(m_docUri.toString())](const QJsonValue& result) {
                if (uri != m_docUri || version != m_openVersions.value(uri.toString()))
                    return;
                emit renameReceived(parseWorkspaceEdit(result.toObject()));
            });
}

// --- transport ----------------------------------------------------------

void LspClient::send(const QJsonObject& message) {
    const QByteArray body =
        QJsonDocument(message).toJson(QJsonDocument::Compact);
    m_proc->write("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
}

void LspClient::request(const QString& method, const QJsonObject& params,
                        std::function<void(const QJsonValue&)> onResult) {
    if (!running())
        return;
    const int id = m_nextId++;
    m_pending.insert(id, std::move(onResult));
    send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
          {QStringLiteral("id"), id},
          {QStringLiteral("method"), method},
          {QStringLiteral("params"), params}});
}

void LspClient::notify(const QString& method, const QJsonObject& params) {
    if (!running())
        return;
    send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
          {QStringLiteral("method"), method},
          {QStringLiteral("params"), params}});
}

void LspClient::onReadyRead() {
    // The framing constants; the length cap keeps a broken server from
    // OOM-ing us, and all offset math stays in qsizetype (a crafted huge
    // Content-Length must not overflow into a negative int).
    static constexpr const char* kHeaderSep = "\r\n\r\n";
    static constexpr qsizetype kHeaderSepLen = 4;
    static constexpr const char* kLengthKey = "content-length:";
    static constexpr qsizetype kLengthKeyLen = 15;
    static constexpr qsizetype kMaxBody = qsizetype{64} * 1024 * 1024;

    m_buffer += m_proc->readAllStandardOutput();
    while (true) {
        const qsizetype headerEnd = m_buffer.indexOf(kHeaderSep);
        if (headerEnd < 0)
            return;
        qlonglong length = -1;
        for (const QByteArray& line : m_buffer.left(headerEnd).split('\n'))
            if (line.toLower().startsWith(kLengthKey)) {
                bool ok = false;
                length = line.mid(kLengthKeyLen).trimmed().toLongLong(&ok);
                if (!ok)
                    length = -1;
            }
        if (length < 0 || length > kMaxBody) { // malformed header: give up on the stream
            stop();
            return;
        }
        const qsizetype bodyStart = headerEnd + kHeaderSepLen;
        if (m_buffer.size() < bodyStart + static_cast<qsizetype>(length))
            return; // body not complete yet
        const QByteArray body = m_buffer.mid(bodyStart, static_cast<qsizetype>(length));
        m_buffer.remove(0, bodyStart + static_cast<qsizetype>(length));
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (doc.isObject())
            dispatch(doc.object());
    }
}

void LspClient::dispatch(const QJsonObject& message) {
    if (message.contains(QStringLiteral("id")) &&
        !message.contains(QStringLiteral("method"))) {
        // A response to one of our requests.
        const int id = message.value(QStringLiteral("id")).toInt();
        if (const auto handler = m_pending.take(id))
            handler(message.value(QStringLiteral("result")));
        return;
    }
    const QString method = message.value(QStringLiteral("method")).toString();
    if (method == QLatin1String("textDocument/publishDiagnostics")) {
        const QJsonObject params = message.value(QStringLiteral("params")).toObject();
        const QUrl uri(params.value(QStringLiteral("uri")).toString());
        std::vector<Diagnostic> diags;
        for (const auto& v :
             params.value(QStringLiteral("diagnostics")).toArray()) {
            const QJsonObject o = v.toObject();
            const QJsonObject range = o.value(QStringLiteral("range")).toObject();
            const QJsonObject start = range.value(QStringLiteral("start")).toObject();
            const QJsonObject end = range.value(QStringLiteral("end")).toObject();
            Diagnostic d;
            // The client is the trust boundary: clamp whatever the server
            // sent before anything downstream indexes with it.
            d.line = std::max(0, start.value(QStringLiteral("line")).toInt());
            d.startCol = std::max(0, start.value(QStringLiteral("character")).toInt());
            d.endCol = end.value(QStringLiteral("line")).toInt() == d.line
                           ? end.value(QStringLiteral("character")).toInt()
                           : d.startCol + 1; // multi-line: underline the head only
            d.endCol = std::max(d.startCol, d.endCol);
            d.severity = std::clamp(o.value(QStringLiteral("severity")).toInt(1), 1, 4);
            d.message = o.value(QStringLiteral("message")).toString();
            d.raw = o;
            diags.push_back(std::move(d));
        }
        emit diagnosticsReceived(uri, diags);
        return;
    }
    if (method == QLatin1String("$/progress")) {
        const QJsonObject value = message.value(QStringLiteral("params"))
                                      .toObject()
                                      .value(QStringLiteral("value"))
                                      .toObject();
        const QString kind = value.value(QStringLiteral("kind")).toString();
        if (kind == QLatin1String("end")) {
            emit progressChanged(QString());
            return;
        }
        QString text = value.value(QStringLiteral("title")).toString();
        const QString detail = value.value(QStringLiteral("message")).toString();
        if (!detail.isEmpty())
            text = text.isEmpty() ? detail
                                  : text + QStringLiteral(" — ") + detail;
        if (const QJsonValue pct = value.value(QStringLiteral("percentage"));
            pct.isDouble())
            text += QStringLiteral(" %1%").arg(pct.toInt());
        emit progressChanged(text);
        return;
    }
    if (method == QLatin1String("workspace/applyEdit")) {
        // A late completion must never send an id to a replacement server.
        const EditReply reply = [client = QPointer<LspClient>(this),
                                 process = QPointer<QProcess>(m_proc),
                                 id = message.value(QStringLiteral("id"))](bool applied) {
            if (client.isNull() || process.isNull() || process.data() != client->m_proc ||
                !client->running())
                return;
            client->send(
                {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                 {QStringLiteral("id"), id},
                 {QStringLiteral("result"), QJsonObject{{QStringLiteral("applied"), applied}}}});
        };
        emit applyEditRequested(parseWorkspaceEdit(message.value(QStringLiteral("params"))
                                                       .toObject()
                                                       .value(QStringLiteral("edit"))
                                                       .toObject()),
                                reply);
        return;
    }
    if (message.contains(QStringLiteral("id"))) {
        // A server->client request we don't implement: answer null so the
        // server doesn't wait forever (workspace/configuration and friends).
        send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
              {QStringLiteral("id"), message.value(QStringLiteral("id"))},
              {QStringLiteral("result"), QJsonValue()}});
    }
}

} // namespace aoui::app
