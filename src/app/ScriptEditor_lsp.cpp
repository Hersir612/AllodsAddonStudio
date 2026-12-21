// ScriptEditor's wiring to lua-language-server: what the dock does with
// every answer the server gives, step by step in the order the constructor
// takes them (ScriptEditor.cpp holds the widgets and the buffer). The steps
// were cut from the constructor verbatim, so three small pieces that stood
// among the server's wiring there stand in it here too, in their old order:
// the Ctrl+Tab walk's commit timer (wireLspSemanticHighlighting), the main
// view's zoom memory (wireLspInlayHints) and the last-edit position for
// Ctrl+Shift+Backspace, which rides the bulb's own edit hook (wireQuickFixBulb).

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include <highlightscrollbarcontroller.h>

#include <QAbstractItemView>
#include <QAction>
#include <QCompleter>
#include <QInputDialog>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QTextBlock>
#include <QTimer>
#include <QToolTip>

#include "app/CodeEdit.h"
#include "app/FindBar.h"
#include "app/LspClient.h"
#include "app/LuaHighlighter.h"
#include "app/ScriptEditor.h"
#include "app/hover_arbiter.h"
#include "app/issue.h"
#include "app/references.h"
#include "app/script_check.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"

namespace aoui::app {

namespace fs = std::filesystem;

void ScriptEditor::wireLspDiagnosticsAndCompletion() {
    // lua-language-server (optional): diagnostics into the highlighter +
    // scrollbar + EOL notes, completions merged into the popup, hover text.
    connect(m_lsp, &LspClient::diagnosticsReceived, this,
            [this](const QUrl& uri, const std::vector<LspClient::Diagnostic>& diags) {
                // Every open document reports here (the whole addon lives on
                // the server); the in-editor marks only follow the active one.
                std::vector<validate::Issue> issues;
                const QString absPath = uri.toLocalFile();
                std::error_code ec;
                const fs::path rel =
                    fs::relative(io::toPath(absPath), m_addonRoot, ec);
                const QString relText =
                    ec ? absPath : QString::fromStdString(io::pathToUtf8(rel));
                for (const LspClient::Diagnostic& d : diags) {
                    constexpr int kHint = 4; // hints stay in-editor only, or
                                             // they flood the Problems dock
                    if (d.severity == kHint)
                        continue;
                    issues.push_back(
                        {.severity = d.severity == 1
                                         ? validate::Issue::Severity::Error
                                         : validate::Issue::Severity::Warning,
                         .category = tr("Scripts (LSP)"),
                         .message = QStringLiteral("%1:%2 — %3")
                                        .arg(relText)
                                        .arg(d.line + 1)
                                        .arg(d.message),
                         .target = absPath,
                         .line = d.line + 1});
                }
                emit lspIssuesChanged(absPath, issues);

                if (uri != m_lsp->documentUri())
                    return;
                QHash<int, std::vector<std::tuple<int, int, int>>> ranges;
                QHash<int, QString> notes;
                std::vector<int> lines;
                for (const LspClient::Diagnostic& d : diags) {
                    ranges[d.line].emplace_back(d.startCol,
                                                std::max(1, d.endCol - d.startCol),
                                                d.severity);
                    lines.push_back(d.line);
                    if (!notes.contains(d.line))
                        notes.insert(d.line, QStringLiteral("← %1").arg(d.message));
                }
                m_highlighter->setLspRanges(std::move(ranges));
                m_lspAnnotations = std::move(notes);
                applyAnnotations();
                m_edit->setScrollMarks(QStringLiteral("lsp"), lines,
                                       QColor(240, 175, 50), qtc::Highlight::HighPriority);
                m_activeDiags = diags; // the code-action request context
            });
    connect(m_edit, &CodeEdit::completionContext, this, [this](int line, int character) {
        m_lsp->requestCompletion(line, character);
    });
    connect(m_edit, &CodeEdit::completionTriggered, this,
            [this](int line, int character, const QString& triggerChar) {
                if (!m_lsp->ready())
                    return;
                m_popupAfterLsp = true;
                m_lsp->requestCompletion(line, character,
                                         LspClient::CompletionTrigger::TriggerCharacter,
                                         triggerChar);
            });
    connect(m_lsp, &LspClient::completionsReceived, this,
            [this](const std::vector<LspClient::CompletionItem>& items) {
                const bool openPopup = std::exchange(m_popupAfterLsp, false);
                if (items.empty() && !openPopup)
                    return;
                m_lspItems = items;
                rebuildCompletionModel();
                if (openPopup || m_completer->popup()->isVisible())
                    m_edit->popupCompletions();
            });
    // The popup's lazy documentation: resolve the highlighted LSP item and
    // show it beside the list (guarded against stale replies by row check).
    connect(m_completer, qOverload<const QModelIndex&>(&QCompleter::highlighted), this,
            [this](const QModelIndex& index) {
                const QVariant rowData = index.data(CodeEdit::kResolveIndexRole);
                const int lspRow = rowData.isValid() ? rowData.toInt() : -1;
                if (lspRow < 0 || std::cmp_greater_equal(lspRow, m_lspItems.size()))
                    return;
                // почему это безопасно: строкой выше lspRow отсечён условием
                // `lspRow < 0 || cmp_greater_equal(lspRow, m_lspItems.size())`,
                // см. docs/guideline-exceptions.md#13.
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                const QJsonObject& rawItem = m_lspItems[static_cast<std::size_t>(lspRow)].raw;
                m_lsp->resolveCompletion(
                    rawItem,
                    [this, lspRow](const QString& doc) {
                        QAbstractItemView* popup = m_completer->popup();
                        if (doc.isEmpty() || !popup->isVisible())
                            return;
                        const QVariant cur =
                            popup->currentIndex().data(CodeEdit::kResolveIndexRole);
                        if (!cur.isValid() || cur.toInt() != lspRow)
                            return; // the selection moved on
                        constexpr int kMaxDocChars = 800;
                        QToolTip::showText(
                            popup->mapToGlobal(QPoint(popup->width() + 2, 0)),
                            doc.left(kMaxDocChars), popup);
                    });
            });
    connect(m_edit, &CodeEdit::hoverRequested, this,
            [this](int line, int character, const QPoint& globalPos) {
                m_hoverGlobalPos = globalPos;
                const int serial = m_hover.begin();
                m_hoverSerial = serial;
                // Highest rank first, each shown only when nothing above it
                // spoke: a stopped run's value, a diagnostic on the line, and
                // the server's text when it arrives.
                if (m_debugHover) {
                    const QString identifier = m_edit->identifierAt(line, character);
                    if (!identifier.isEmpty()) {
                        const std::optional<QString> value =
                            m_debugHover(currentFilePath(), line, identifier);
                        if (value && m_hover.accept(serial, HoverPriority::Debugger))
                            QToolTip::showText(globalPos, *value, m_edit);
                    }
                }
                for (const LspClient::Diagnostic& d : m_activeDiags) {
                    if (d.line != line)
                        continue;
                    if (m_hover.accept(serial, HoverPriority::Diagnostic))
                        QToolTip::showText(globalPos, d.message, m_edit);
                    break;
                }
                if (m_lsp->ready())
                    m_lsp->requestHover(line, character);
            });
    connect(m_lsp, &LspClient::hoverReceived, this, [this](const QString& text) {
        // A late answer to an earlier hover is dropped, and so is one that a
        // value or a diagnostic already answered.
        if (!text.isEmpty() && m_hover.accept(m_hoverSerial, HoverPriority::Tooltip))
            QToolTip::showText(m_hoverGlobalPos, text, m_edit);
    });
}

void ScriptEditor::wireLspNavigation() {
    // Navigation: F12/Ctrl+click → definition, Shift+F12 → references.
    connect(m_edit, &CodeEdit::definitionRequested, this, [this](int line, int ch) {
        m_lsp->requestDefinition(line, ch);
    });
    connect(m_lsp, &LspClient::definitionReceived, this,
            [this](const std::vector<LspClient::Location>& locations) {
                if (locations.empty())
                    return;
                const LspClient::Location& loc = locations.front();
                // The LSP stub library is documentation, not a destination.
                if (loc.filePath.contains(QLatin1String("lsp-stubs")))
                    return;
                if (loc.filePath == currentFilePath())
                    goToLine(loc.line + 1);
                else
                    emit openFileRequested(loc.filePath, loc.line + 1);
            });
    connect(m_edit, &CodeEdit::referencesRequested, this, [this](int line, int ch) {
        m_lsp->requestReferences(line, ch);
    });
    connect(m_lsp, &LspClient::referencesReceived, this,
            [this](const std::vector<LspClient::Location>& locations) {
                std::vector<refs::Usage> usages;
                usages.reserve(locations.size());
                for (const LspClient::Location& loc : locations) {
                    if (loc.filePath.contains(QLatin1String("lsp-stubs")))
                        continue;
                    refs::Usage u;
                    u.file = io::toPath(loc.filePath);
                    std::error_code ec;
                    const fs::path rel = fs::relative(u.file, m_addonRoot, ec);
                    u.relative = ec ? loc.filePath
                                    : QString::fromStdString(io::pathToUtf8(rel));
                    u.line = loc.line + 1;
                    u.context = lineText(loc.filePath, loc.line);
                    usages.push_back(std::move(u));
                }
                if (!usages.empty())
                    emit usagesFound(m_edit->symbolUnderCursor(), usages);
            });
}

void ScriptEditor::wireLspSession() {
    // Keep the locator's "@" symbol cache in step with the buffer.
    connect(m_lsp, &LspClient::documentSymbolsReceived, this,
            [this](const std::vector<LspClient::SymbolInfo>& symbols) {
                m_documentSymbols = symbols;
            });
    // serverReady fires once per server PROCESS — including the automatic
    // relaunch after a crash — so the document set is (re)built here, not in
    // setAddon: every addon script in the background, the buffer on top.
    connect(m_lsp, &LspClient::serverReady, this, [this] {
        const auto sources = std::make_shared<std::vector<std::pair<QString, QString>>>();
        schedule(this, {.title = tr("Scanning addon files…"),
                        .work =
                            [sources, paths = m_paths](base::Job& job) {
                                for (const auto& file : paths) {
                                    if (job.canceled())
                                        return;
                                    job.report(io::toQString(file.filename()),
                                               static_cast<int>(sources->size()),
                                               static_cast<int>(paths.size()));
                                    sources->emplace_back(io::toQString(file),
                                                          script::readLuaSource(file));
                                }
                            },
                        .ready =
                            [this, sources, paths = m_paths] {
                                if (!m_lsp->ready() || paths != m_paths)
                                    return;
                                const auto current = currentFilePath();
                                for (const auto& [path, text] : *sources)
                                    if (path != current)
                                        m_lsp->openBackgroundDocument(path, text);
                                if (!current.isEmpty())
                                    m_lsp->openDocument(current, m_edit->toPlainText());
                                m_lsp->requestDocumentSymbols();
                            },
                        .key = QStringLiteral("lsp")});
    });
    connect(m_lsp, &LspClient::stateChanged, this,
            [this](LspClient::State state, const QString& detail) {
                emit lspStateChanged(state, detail);
            });
    connect(m_lsp, &LspClient::progressChanged, this,
            [this](const QString& text) { emit lspProgressChanged(text); });
}

void ScriptEditor::wireLspSignatureHelp() {
    // Parameter hints: '(' or ',' (and Ctrl+Shift+Space) ask the server; the
    // tip floats above the call and follows the cursor within the line.
    m_signatureTip->setTextFormat(Qt::RichText);
    m_signatureTip->setAutoFillBackground(true);
    m_signatureTip->setBackgroundRole(QPalette::ToolTipBase);
    m_signatureTip->setForegroundRole(QPalette::ToolTipText);
    m_signatureTip->setFrameShape(QFrame::StyledPanel);
    m_signatureTip->setMargin(4);
    m_signatureTip->hide();
    constexpr std::chrono::milliseconds kSignatureRefresh{150};
    m_signatureRefresh->setSingleShot(true);
    m_signatureRefresh->setInterval(kSignatureRefresh);
    connect(m_edit, &CodeEdit::signatureTriggered, this, [this](int line, int ch) {
        m_lsp->requestSignatureHelp(line, ch);
    });
    connect(m_lsp, &LspClient::signatureHelpReceived, this,
            [this](const LspClient::SignatureHelp& help) {
                if (help.label.isEmpty())
                    hideSignatureTip();
                else
                    showSignatureTip(help);
            });
    connect(m_signatureRefresh, &QTimer::timeout, this, [this] {
        if (m_signatureTip->isVisible())
            m_lsp->requestSignatureHelp(m_edit->textCursor().blockNumber(),
                                        m_edit->textCursor().positionInBlock());
    });
    connect(m_edit, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (!m_signatureTip->isVisible())
            return;
        if (m_edit->textCursor().blockNumber() != m_signatureBlock)
            hideSignatureTip();
        else
            m_signatureRefresh->start();
    });
    connect(m_edit, &CodeEdit::escapePressed, this, [this] {
        hideSignatureTip();
        if (m_findBar->isVisible()) // Esc closes the bar, as it does everywhere
            m_findBar->dismiss();
    });
}

void ScriptEditor::wireLspRename() {
    // Semantic rename (Ctrl+Shift+R / context menu): ask for the new name,
    // let the server plan the WorkspaceEdit, apply it everywhere.
    connect(m_edit, &CodeEdit::renameSymbolRequested, this, [this](int line, int ch) {
        if (!m_lsp->ready()) {
            m_info->setText(tr("Rename needs the Lua language server."));
            return;
        }
        const QString symbol = m_edit->symbolUnderCursor().section(u'.', -1);
        bool ok = false;
        const QString newName = QInputDialog::getText(
            this, tr("Rename symbol"), tr("New name for “%1”:").arg(symbol),
            QLineEdit::Normal, symbol, &ok);
        if (!ok || newName.trimmed().isEmpty() || newName == symbol)
            return;
        m_lsp->requestRename(line, ch, newName.trimmed());
    });
    connect(m_lsp, &LspClient::renameReceived, this,
            [this](const LspClient::WorkspaceEdit& edit) {
                if (edit.isEmpty()) {
                    m_info->setText(tr("Rename: the server found nothing to change."));
                    return;
                }
                applyWorkspaceEdit(edit, [](const ApplyStats& stats) {
                    return tr("Rename: %n change(s)", nullptr, stats.edits) +
                           tr(" in %n file(s).", nullptr, stats.files);
                });
            });
}

void ScriptEditor::wireLspCodeActions() {
    // Quick fixes (Ctrl+.): the server's actions for the cursor's diagnostics
    // as a small menu at the cursor.
    connect(m_edit, &CodeEdit::codeActionRequested, this, [this](int line, int ch) {
        m_actionAsk = ActionAsk::Menu;
        askCodeActions(line, ch);
    });
    // Clicking the bulb is Ctrl+. on the line it sits on.
    connect(m_edit, &CodeEdit::codeActionMarkerClicked, this, [this](int line) {
        goToLine(line);
        m_actionAsk = ActionAsk::Menu;
        askCodeActions(line - 1, m_edit->textCursor().positionInBlock());
    });
    connect(m_lsp, &LspClient::codeActionsReceived, this,
            [this](const std::vector<LspClient::CodeAction>& actions) {
                if (std::exchange(m_actionAsk, ActionAsk::Menu) == ActionAsk::Bulb) {
                    // Nobody asked for a menu: the answer only decides whether
                    // the gutter lights up, and on which line.
                    m_edit->setActionMarker(actions.empty() ? 0 : m_bulbLine);
                    return;
                }
                if (actions.empty()) {
                    m_info->setText(tr("No quick fixes here."));
                    return;
                }
                if (m_actionMenuOpen)
                    return; // a menu from an earlier reply is still on screen
                m_actionMenuOpen = true;
                const auto closeMenu = qScopeGuard([this] { m_actionMenuOpen = false; });
                QMenu menu(m_edit);
                for (const LspClient::CodeAction& action : actions) {
                    QAction* item = menu.addAction(action.title);
                    if (action.preferred) {
                        QFont f = item->font();
                        f.setBold(true);
                        item->setFont(f);
                    }
                }
                const QAction* picked = menu.exec(m_edit->viewport()->mapToGlobal(
                    m_edit->cursorRect().bottomLeft() + QPoint(0, 2)));
                if (picked == nullptr)
                    return;
                const auto index = static_cast<std::size_t>(
                    menu.actions().indexOf(picked));
                // почему это безопасно: меню наполнено ровно по одному пункту
                // на элемент `actions` и ничем больше, а exec() возвращает либо
                // nullptr (отсечён выше), либо пункт этого меню — значит
                // indexOf ∈ [0, actions.size()), см. guideline-exceptions.md#13.
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                const LspClient::CodeAction& action = actions[index];
                if (!action.edit.isEmpty()) {
                    applyWorkspaceEdit(action.edit, [title =
                                                         action.title](const ApplyStats& stats) {
                        return tr("Applied “%1” — %n change(s).", nullptr, stats.edits).arg(title);
                    });
                } else if (!action.command.isEmpty()) {
                    m_lsp->executeCommand(action.command);
                }
            });
    // Edits the server pushes on its own (after executeCommand).
    connect(m_lsp, &LspClient::applyEditRequested, this,
            [this](const LspClient::WorkspaceEdit& edit, const LspClient::EditReply& reply) {
                applyWorkspaceEdit(
                    edit,
                    [](const ApplyStats& stats) {
                        return tr("Server edit applied — %n change(s).", nullptr, stats.edits);
                    },
                    reply);
            });
}

void ScriptEditor::wireLspFormatting() {
    // Formatting (button / Ctrl+Alt+F): the whole script, or the selected
    // line range when there is a selection.
    const auto requestFormat = [this] {
        if (!m_lsp->ready() || !m_edit->isEnabled())
            return;
        const QTextCursor tc = m_edit->textCursor();
        if (tc.hasSelection()) {
            const QTextBlock from =
                m_edit->document()->findBlock(tc.selectionStart());
            const QTextBlock to = m_edit->document()->findBlock(tc.selectionEnd());
            m_lsp->requestRangeFormatting(from.blockNumber(), 0, to.blockNumber(),
                                          std::max(0, to.length() - 1));
        } else {
            m_lsp->requestFormatting();
        }
    };
    connect(m_format, &QPushButton::clicked, this, requestFormat);
    connect(m_edit, &CodeEdit::formatRequested, this, requestFormat);
    connect(m_lsp, &LspClient::formattingReceived, this,
            [this](const LspClient::WorkspaceEdit& edit) {
                if (edit.isEmpty()) {
                    m_info->setText(tr("Formatting: nothing to change."));
                    return;
                }
                applyWorkspaceEdit(edit, [](const ApplyStats& stats) {
                    return tr("Formatted — %n edit(s).", nullptr, stats.edits);
                });
            });
    connect(m_lsp, &LspClient::serverReady, this,
            [this] { m_format->setEnabled(m_edit->isEnabled()); });
}

void ScriptEditor::wireLspSemanticHighlighting() {
    // Semantic tokens: parameters italic, globals accented, properties teal —
    // styles the lexical highlighter cannot know. Refreshed on the recheck
    // debounce alongside the other per-buffer requests.
    connect(m_lsp, &LspClient::semanticTokensReceived, this,
            [this](const std::vector<LspClient::SemanticToken>& tokens) {
                QHash<int, std::vector<std::tuple<int, int, LuaHighlighter::SemanticStyle>>>
                    ranges;
                for (const LspClient::SemanticToken& token : tokens) {
                    std::optional<LuaHighlighter::SemanticStyle> style;
                    if (token.type == QLatin1String("parameter"))
                        style = LuaHighlighter::SemanticStyle::Parameter;
                    else if (token.type == QLatin1String("property"))
                        style = LuaHighlighter::SemanticStyle::Property;
                    else if (token.type == QLatin1String("variable") &&
                             token.modifiers.contains(QLatin1String("global")))
                        style = LuaHighlighter::SemanticStyle::GlobalVariable;
                    if (style.has_value())
                        ranges[token.line].emplace_back(token.startCol, token.length,
                                                        *style);
                }
                m_highlighter->setSemanticRanges(std::move(ranges));
            });

    constexpr std::chrono::milliseconds kMruCommit{700}; // pause that ends a Ctrl+Tab walk
    m_mruCommit->setSingleShot(true);
    m_mruCommit->setInterval(kMruCommit);
    connect(m_mruCommit, &QTimer::timeout, this, [this] {
        m_mruWalking = false;
        if (m_currentIndex < 0)
            return;
        std::erase(m_mru, m_currentIndex);
        m_mru.insert(m_mru.begin(), m_currentIndex);
    });
    // Semantic occurrences: the local word scan shows instantly, then the
    // server's documentHighlight refines it (same-named locals in other
    // scopes drop out).
    connect(m_edit, &CodeEdit::occurrencesContext, this, [this](int line, int ch) {
        if (m_lsp->ready())
            m_lsp->requestDocumentHighlight(line, ch);
    });
}

void ScriptEditor::wireLspInlayHints() {
    // Inlay hints, shown aggregated at end of line (a QPlainTextEdit cannot
    // widen lines mid-text); Options ▸ General turns them off.
    connect(m_lsp, &LspClient::inlayHintsReceived, this,
            [this](const std::vector<LspClient::InlayHint>& hints) {
                QHash<int, QStringList> byLine;
                for (const LspClient::InlayHint& hint : hints)
                    byLine[hint.line] << hint.label;
                m_hintAnnotations.clear();
                for (auto it = byLine.cbegin(); it != byLine.cend(); ++it)
                    m_hintAnnotations.insert(
                        it.key(),
                        QStringLiteral("⟨%1⟩").arg(it.value().join(QStringLiteral("  "))));
                applyAnnotations();
            });
    connect(m_lsp, &LspClient::documentHighlightsReceived, this,
            [this](const std::vector<LspClient::Location>& ranges) {
                if (ranges.empty())
                    return; // trust the local scan when the server abstains
                std::vector<CodeEdit::OccurrenceSpan> spans;
                spans.reserve(ranges.size());
                for (const LspClient::Location& loc : ranges)
                    if (loc.line == loc.endLine)
                        spans.push_back({.line = loc.line,
                                         .startCol = loc.startCol,
                                         .endCol = loc.endCol});
                m_edit->applyExternalOccurrences(spans);
            });

    connect(m_edit, &CodeEdit::fontDeltaChanged, this, &ScriptEditor::rememberZoom);
}

void ScriptEditor::wireQuickFixBulb() {
    // The quick-fix bulb. The caret moving is what starts the question, and a
    // pause is what asks it: walking a file with the arrow keys must not send
    // one request per line. Any edit puts the bulb out at once -- the answer
    // was about the text as it was.
    constexpr std::chrono::milliseconds kActionProbe{300};
    m_actionProbe->setSingleShot(true);
    m_actionProbe->setInterval(kActionProbe);
    connect(m_actionProbe, &QTimer::timeout, this, &ScriptEditor::probeCodeActions);
    connect(m_edit, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        m_edit->setActionMarker(0);
        m_actionProbe->start();
    });
    connect(m_edit, &QPlainTextEdit::textChanged, this, [this] {
        m_edit->setActionMarker(0);
        if (m_loading)
            return;
        m_actionProbe->start();
        // Where a person was when they last changed something -- the one place
        // Ctrl+Shift+Backspace is meant to bring them back to.
        m_lastEditFile = currentFilePath();
        m_lastEditLine = m_edit->textCursor().blockNumber() + 1;
    });
    connect(m_lsp, &LspClient::serverReady, this, [this] { m_edit->setActionStripVisible(true); });
    connect(m_lsp, &LspClient::stateChanged, this, [this](LspClient::State state, const QString&) {
        if (state != LspClient::State::Ready)
            m_edit->setActionStripVisible(false);
    });
}

} // namespace aoui::app
