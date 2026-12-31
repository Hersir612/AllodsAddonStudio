#include "app/ScriptEditor.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <expected>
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

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRect>
#include <QScopedValueRollback>
#include <QSettings>
#include <QSplitter>
#include <QTextBlock>
#include <QTimer>
#include <QVBoxLayout>

#include "app/CodeEdit.h"
#include "app/FindBar.h"
#include "app/LspClient.h"
#include "app/LuaHighlighter.h"
#include "app/PinnedValue.h"
#include "app/PluginService.h"
#include "app/addon_path.h"
#include "app/breakpoint_look.h"
#include "app/completion_icons.h"
#include "app/completion_rows.h"
#include "app/debug_annotations.h"
#include "app/file_batch.h"
#include "app/file_reveal.h"
#include "app/issue.h"
#include "app/script_check.h"
#include "app/tasks.h"
#include "app/todo_scan.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "emu/debugger.h"
#include "io/api_docs.h"
#include "io/lsp_stubs.h"
#include "io/lua_analysis.h"
#include "io/lua_text.h"
#include "io/plugin_stubs.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

// How far past the end of its line a pinned value sits: clear of the text, and
// close enough that it reads as belonging to it.
constexpr int kPinGap = 24;

} // namespace

// --- ScriptEditor ------------------------------------------------------------

ScriptEditor::ScriptEditor(QWidget* parent)
    : QWidget(parent), m_files(new QComboBox(this)), m_encoding(new QComboBox(this)),
      m_edit(new CodeEdit(this)), m_split(new QSplitter(Qt::Horizontal, this)),
      m_findBar(new FindBar(m_edit, this)), m_highlighter(new LuaHighlighter(m_edit->document())),
      m_completer(new QCompleter(this)), m_recheck(new QTimer(this)), m_lsp(new LspClient(this)),
      m_signatureTip(new QLabel(m_edit->viewport())), m_signatureRefresh(new QTimer(this)),
      m_mruCommit(new QTimer(this)), m_actionProbe(new QTimer(this)) {
    buildToolbarAndViews();
    wireSplitView();
    wireBufferAndFileList();
    wireLspDiagnosticsAndCompletion();
    wireLspNavigation();
    wireLspSession();
    wireLspSignatureHelp();
    wireLspRename();
    wireFileActions(m_edit);
    wireLspCodeActions();
    wireLspFormatting();
    wireLspSemanticHighlighting();
    wireLspInlayHints();
    wireQuickFixBulb();

    buildScriptMenu();
    applyEditorSettings();
}

void ScriptEditor::buildToolbarAndViews() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_encoding->addItem(QStringLiteral("UTF-8"), std::to_underlying(io::LuaEncoding::Utf8));
    m_encoding->addItem(QStringLiteral("Windows-1251"), std::to_underlying(io::LuaEncoding::Cp1251));
    m_encoding->setToolTip(tr("File text encoding — switch if Cyrillic shows as garbage"));
    m_encoding->setEnabled(false);
    m_save = new QPushButton(tr("Save"), this);
    m_save->setEnabled(false);
    m_format = new QPushButton(tr("Format"), this);
    m_format->setToolTip(tr("Reformat the script (or the selection) — Ctrl+Alt+F; "
                            "needs the Lua language server"));
    m_format->setEnabled(false);
    m_splitBtn = new QPushButton(tr("Split"), this);
    m_splitBtn->setObjectName(QStringLiteral("splitScript"));
    m_splitBtn->setCheckable(true);
    m_splitBtn->setToolTip(tr("Show the script in two side-by-side views"));
    auto* row = new QHBoxLayout;
    row->addWidget(m_files, 1);
    row->addWidget(m_encoding);
    row->addWidget(m_splitBtn);
    row->addWidget(m_format);
    row->addWidget(m_save);

    m_edit->setEnabled(false);
    m_edit->setFoldingSource(m_highlighter); // gutter fold markers + clicks
    rebuildCompletionModel(); // an empty model of the right kind until the first reply
    m_edit->setCompleter(m_completer);
    m_split->setChildrenCollapsible(false);
    m_split->addWidget(m_edit);
    m_info = new QLabel(tr("(open an addon with scripts)"), this);
    m_info->setWordWrap(true);

    layout->addLayout(row);
    layout->addWidget(m_split, 1);
    // Find/replace over this buffer, hidden until asked for -- the strip sits
    // between the text and the status line, where an editor's find bar lives.
    layout->addWidget(m_findBar);
    layout->addWidget(m_info);
}

void ScriptEditor::wireSplitView() {
    wireView(m_edit);
    // The split: a second view over the SAME document — independent scroll
    // and cursor, shared undo/save/LSP (they are document-level).
    connect(m_splitBtn, &QPushButton::toggled, this, [this](bool on) {
        if (on && m_edit2 == nullptr) {
            m_edit2 = new CodeEdit(m_split);
            m_edit2->setDocument(m_edit->document());
            m_edit2->setFoldingSource(m_highlighter);
            m_edit2->setEnabled(m_edit->isEnabled());
            m_edit2->setReadOnly(m_edit->isReadOnly());
            m_edit2->mirrorDebuggerMarks(*m_edit);
            wireView(m_edit2);
            wireFileActions(m_edit2);
            connect(m_edit2, &CodeEdit::formatRequested, m_format, &QPushButton::click);
            connect(m_edit2, &CodeEdit::fontDeltaChanged, this, &ScriptEditor::rememberZoom);
            m_split->addWidget(m_edit2);
            m_split->setSizes({m_split->width() / 2, m_split->width() / 2});
            applyEditorSettings(); // the new view starts where the old one is
        } else if (!on && m_edit2 != nullptr) {
            activateView(m_edit);
            // Gone now, not next turn (см. docs/guideline-exceptions.md#3).
            delete std::exchange(m_edit2, nullptr);
        }
    });
}

void ScriptEditor::wireBufferAndFileList() {
    constexpr std::chrono::milliseconds kRecheckDebounce{400}; // typing pause before re-checking names
    m_recheck->setSingleShot(true);
    m_recheck->setInterval(kRecheckDebounce);
    connect(m_recheck, &QTimer::timeout, this, &ScriptEditor::recheckNames);
    // The pins ride the viewport, so they follow every scroll and every reflow
    // of it -- updateRequest is what QPlainTextEdit says when either happens.
    connect(m_edit, &QPlainTextEdit::updateRequest, this, [this] { layoutPins(); });
    connect(m_edit, &QPlainTextEdit::textChanged, this, [this] {
        if (!m_loading)
            m_recheck->start();
    });
    connect(m_edit, &QPlainTextEdit::modificationChanged, this, [this](bool dirty) {
        m_save->setEnabled(dirty && m_files->currentIndex() >= 0);
        emit modificationChanged();
    });
    connect(m_files, &QComboBox::currentIndexChanged, this, &ScriptEditor::loadCurrent);
    connect(m_encoding, &QComboBox::activated, this, [this](int i) {
        // activated (not currentIndexChanged) fires only on user choice, never on
        // our own setCurrentIndex during load — so re-decoding is user-driven.
        applyEncoding(static_cast<io::LuaEncoding>(m_encoding->itemData(i).toInt()));
    });
    // A refused write has already said why on the info line, and the buffer
    // stays edited -- nothing else to do with the answer here.
    connect(m_save, &QPushButton::clicked, this, [this] { saveAsync(); });
}

void ScriptEditor::wireView(CodeEdit* view) {
    view->installEventFilter(this);
    connect(view, &CodeEdit::escapePressed, this, [this] {
        hideSignatureTip();
        if (m_findBar->isVisible())
            m_findBar->dismiss();
    });
    connect(view, &CodeEdit::helpKey, this, [this](const QString& symbol) {
        if (!symbol.isEmpty())
            emit helpRequested(symbol);
    });
    // The buffer is shared between every file in the combo, so a click in the
    // gutter is only half an address: the window is told which file it landed in.
    connect(view, &CodeEdit::breakpointToggled, this, [this](int line) {
        if (const QString path = currentFilePath(); !path.isEmpty())
            emit breakpointToggled(path, line);
    });
    connect(view, &CodeEdit::breakpointMenuRequested, this,
            [this](int line, const QPoint& globalPos) {
                if (const QString path = currentFilePath(); !path.isEmpty())
                    emit breakpointMenuRequested(path, line, globalPos);
            });
    // The same half-address, for the marks that moved by themselves.
    connect(view, &CodeEdit::breakpointsMoved, this,
            [this, view](const QList<int>& was, const QList<int>& now) {
                if (m_edit2 != nullptr)
                    (view == m_edit ? m_edit2 : m_edit)->mirrorDebuggerMarks(*view);
                if (const QString path = currentFilePath(); !path.isEmpty())
                    emit breakpointsMoved(path, was, now);
            });
}

void ScriptEditor::wireFileActions(CodeEdit* view) {
    // The file itself, from the editor's context menu: its path for a bug
    // report, its path with the line for a teammate, its folder for whatever
    // this editor is not.
    connect(view, &CodeEdit::contextMenuBuilding, this,
            [this](QMenu* menu, int line, int character) {
                const QString path = currentFilePath();
                if (path.isEmpty())
                    return;
                menu->addSeparator();
                // A value worth watching while stepping: the same answer the hover
                // gives, kept on screen instead of taken away with the mouse. Offered
                // only when the run can actually answer for this name right now.
                if (const QString identifier = m_edit->identifierAt(line - 1, character);
                    m_debugHover && !identifier.isEmpty() &&
                    m_debugHover(path, line - 1, identifier).has_value())
                    menu->addAction(tr("Pin Value of %1").arg(identifier), this,
                                    [this, line, identifier] { pinValue(line - 1, identifier); });
                if (!m_pins.empty())
                    menu->addAction(tr("Unpin All Values"), this, &ScriptEditor::unpinAll);
                menu->addAction(tr("Copy Path"), this, [path] {
                    QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
                });
                menu->addAction(tr("Copy Path and Line"), this, [path, line] {
                    QApplication::clipboard()->setText(QDir::toNativeSeparators(path) +
                                                       QLatin1Char(':') + QString::number(line));
                });
                menu->addAction(tr("Show in File Manager"), this,
                                [path] { revealInFileManager(path); });
                emit contextMenuBuilding(menu, path, line);
            });
}

// One door for both askers, so the diagnostics of the line are gathered the
// same way whether a person pressed Ctrl+. or the timer went off.
void ScriptEditor::askCodeActions(int line, int character) {
    if (!m_lsp->ready() || !m_edit->isEnabled())
        return;
    std::vector<QJsonObject> context;
    for (const LspClient::Diagnostic& d : m_activeDiags)
        if (d.line == line)
            context.push_back(d.raw);
    m_lsp->requestCodeActions(line, character, context);
}

void ScriptEditor::probeCodeActions() {
    if (!m_lsp->ready() || !m_edit->isEnabled())
        return;
    if (m_recheck->isActive()) {
        // The buffer has not reached the server yet -- changeDocument rides the
        // name-check debounce -- so an answer now would be about the text as it
        // was. Ask again once it has.
        m_actionProbe->start();
        return;
    }
    m_bulbLine = m_edit->textCursor().blockNumber() + 1;
    m_actionAsk = ActionAsk::Bulb;
    askCodeActions(m_bulbLine - 1, m_edit->textCursor().positionInBlock());
}

void ScriptEditor::goToLastEdit() {
    if (m_lastEditLine <= 0 || m_lastEditFile.isEmpty())
        return;
    if (m_lastEditFile == currentFilePath()) {
        goToLine(m_lastEditLine);
        return;
    }
    static_cast<void>(openFile(io::toPath(m_lastEditFile), m_lastEditLine));
}

void ScriptEditor::rescanTodos() {
    const auto results = std::make_shared<std::vector<validate::Issue>>();
    const auto file = io::toPath(currentFilePath());
    schedule(this, {.title = tr("Scanning addon files…"),
                    .work =
                        [results, paths = m_paths, keywords = m_todoKeywords, file,
                         buffer = unsavedTextOf(file)](base::Job& job) {
                            auto& issues = *results;
                            int count = 0;
                            for (const fs::path& path : paths) {
                                if (job.canceled() || keywords.isEmpty())
                                    break;
                                job.report(io::toQString(path.filename()), ++count,
                                           static_cast<int>(paths.size()));
                                const QString text =
                                    file == path && buffer ? *buffer : io::readLuaText(path).text;
                                for (const todo::Finding& note : todo::scan(text, keywords))
                                    issues.push_back({.severity = validate::Issue::Severity::Info,
                                                      .category = QStringLiteral("TODO"),
                                                      .message = note.text.isEmpty()
                                                                     ? note.keyword
                                                                     : QStringLiteral("%1: %2").arg(
                                                                           note.keyword, note.text),
                                                      .target = io::toQString(path),
                                                      .line = note.line});
                            }
                        },
                    .ready = [this, results] { emit todosFound(*results); },
                    .key = QStringLiteral("todos")});
}

// The zoom is one number for the dock, not one per view: whichever pane the
// wheel was over, both end up at the same size, and it survives a restart.
void ScriptEditor::rememberZoom(int delta) {
    QSettings().setValue(QStringLiteral("editor/fontDelta"), delta);
    for (CodeEdit* view : {m_edit, m_edit2})
        if (view != nullptr)
            view->setFontDelta(delta); // a no-op on the one that just changed
}

void ScriptEditor::activateView(CodeEdit* view) {
    m_activeEdit = view;
    m_findBar->setView(*view);
}

bool ScriptEditor::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::FocusIn && (watched == m_edit || watched == m_edit2))
        activateView(watched == m_edit ? m_edit : m_edit2);
    return QWidget::eventFilter(watched, event);
}

// Edit ▸ Script. Every entry works on the view that has the keyboard, and only
// fires while this dock has it -- Delete, Ctrl+C and the rest belong to the
// canvas everywhere else. The zoom and Ctrl+D live in CodeEdit itself: the
// first because the wheel carries it too, the second because the canvas holds
// the same keys and two shortcuts on one sequence fire neither.
void ScriptEditor::buildScriptMenu() {
    m_scriptMenu = new QMenu(tr("Scri&pt"), this);
    const auto add = [this](const QString& text, const QKeySequence& keys,
                            const std::function<void(CodeEdit&)>& run) {
        QAction* action = m_scriptMenu->addAction(text);
        if (!keys.isEmpty())
            action->setShortcut(keys);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(action, &QAction::triggered, this, [this, run] { run(*m_activeEdit); });
        addAction(action); // the context above is measured against THIS widget
        return action;
    };
    add(tr("Add Next &Occurrence"), QKeySequence(Qt::CTRL | Qt::Key_D), [](CodeEdit& edit) {
        edit.addNextOccurrence();
    })->setToolTip(tr("Ctrl+D in the text; on the canvas the same keys duplicate a widget"));
    add(tr("Cursors at Line &Ends"), QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_I),
        [](CodeEdit& edit) { edit.cursorsAtLineEnds(); });
    m_scriptMenu->addSeparator();
    add(tr("Move Line &Up"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Up),
        [](CodeEdit& edit) { edit.moveLines(-1); });
    add(tr("Move Line &Down"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Down),
        [](CodeEdit& edit) { edit.moveLines(+1); });
    add(tr("Copy Line Up"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Up),
        [](CodeEdit& edit) { edit.copyLines(-1); });
    add(tr("Copy Line Down"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Down),
        [](CodeEdit& edit) { edit.copyLines(+1); });
    add(tr("D&uplicate Selection"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D),
        [](CodeEdit& edit) { edit.duplicateSelection(); });
    add(tr("&Join Lines"), QKeySequence(Qt::CTRL | Qt::Key_J),
        [](CodeEdit& edit) { edit.joinLines(); });
    add(tr("De&lete Lines"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K),
        [](CodeEdit& edit) { edit.deleteLines(); });
    add(tr("&Sort Lines"), QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_S),
        [](CodeEdit& edit) { edit.sortLines(); });
    m_scriptMenu->addSeparator();
    add(tr("Toggle &Comment"), QKeySequence(Qt::CTRL | Qt::Key_Slash),
        [](CodeEdit& edit) { edit.toggleComment(); });
    add(tr("UPPER CASE"), QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_U),
        [](CodeEdit& edit) { edit.changeCase(CodeEdit::TextCase::Upper); });
    add(tr("lower case"), QKeySequence(Qt::ALT | Qt::Key_U),
        [](CodeEdit& edit) { edit.changeCase(CodeEdit::TextCase::Lower); });
    m_scriptMenu->addSeparator();
    // The six that used to be bare QShortcuts: as actions they show up in the
    // menu and the Keyboard page can rebind them.
    const auto addOwn = [this](const QString& text, const QKeySequence& keys,
                               void (ScriptEditor::*slot)()) {
        QAction* action = m_scriptMenu->addAction(text);
        action->setShortcut(keys);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(action, &QAction::triggered, this, slot);
        addAction(action);
    };
    addOwn(tr("Find &Next"), QKeySequence(Qt::Key_F3), &ScriptEditor::findNextMatch);
    addOwn(tr("Find &Previous"), QKeySequence(Qt::SHIFT | Qt::Key_F3),
           &ScriptEditor::findPreviousMatch);
    addOwn(tr("&Replace…"), QKeySequence(Qt::CTRL | Qt::Key_H), &ScriptEditor::showReplaceBar);
    m_scriptMenu->addSeparator();
    addOwn(tr("Last &Edit"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Backspace),
           &ScriptEditor::goToLastEdit);
    addOwn(tr("&Back"), QKeySequence(Qt::ALT | Qt::Key_Left), &ScriptEditor::navigateBack);
    addOwn(tr("&Forward"), QKeySequence(Qt::ALT | Qt::Key_Right), &ScriptEditor::navigateForward);
    addOwn(tr("Last Used File"), QKeySequence(Qt::CTRL | Qt::Key_Tab),
           &ScriptEditor::switchToMruFile);
}

void ScriptEditor::applyEditorSettings() {
    const QSettings settings;
    const bool currentLine =
        settings.value(QStringLiteral("editor/highlightCurrentLine"), true).toBool();
    const bool whitespace = settings.value(QStringLiteral("editor/showWhitespace"), false).toBool();
    const bool changed = settings.value(QStringLiteral("editor/showChangedLines"), true).toBool();
    const bool camel = settings.value(QStringLiteral("editor/camelCase"), true).toBool();
    const int margin = settings.value(QStringLiteral("editor/rightMargin"), 0).toInt();
    const int zoom = settings.value(QStringLiteral("editor/fontDelta"), 0).toInt();
    const QStringList keywords =
        settings.value(QStringLiteral("editor/todoKeywords"), todo::defaultKeywords())
            .toStringList();
    if (keywords != m_todoKeywords) {
        m_todoKeywords = keywords;
        rescanTodos();
    }
    for (CodeEdit* view : {m_edit, m_edit2}) {
        if (view == nullptr)
            continue;
        view->setHighlightCurrentLine(currentLine);
        view->setShowWhitespace(whitespace);
        view->setShowChangedLines(changed);
        view->setCamelCaseNavigation(camel);
        view->setRightMargin(margin);
        view->setFontDelta(zoom);
        view->setChangeBaselines(m_loadRevision, m_saveRevision);
    }
}

void ScriptEditor::hideSignatureTip() {
    m_signatureTip->hide();
    m_signatureRefresh->stop();
    m_signatureBlock = -1;
}

void ScriptEditor::showSignatureTip(const LspClient::SignatureHelp& help) {
    QString html = help.label.toHtmlEscaped();
    if (help.activeParameter >= 0 &&
        std::cmp_less(help.activeParameter, help.parameters.size())) {
        // Bold the active parameter (escape the three pieces separately so
        // the offsets stay valid).
        // почему это безопасно: обе границы activeParameter проверены условием
        // самого `if` выше, см. docs/guideline-exceptions.md#13.
        const auto param = static_cast<std::size_t>(help.activeParameter);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        const auto [start, end] = help.parameters[param];
        html = help.label.left(start).toHtmlEscaped() + QStringLiteral("<b><u>") +
               help.label.mid(start, end - start).toHtmlEscaped() +
               QStringLiteral("</u></b>") + help.label.mid(end).toHtmlEscaped();
    }
    if (!help.documentation.isEmpty()) {
        const QString firstLine =
            help.documentation.section(u'\n', 0, 0).toHtmlEscaped();
        html += QStringLiteral("<br><span style=\"color:gray\">%1</span>").arg(firstLine);
    }
    m_signatureTip->setText(html);
    m_signatureTip->adjustSize();
    const QRect cr = m_edit->cursorRect();
    QPoint pos = cr.topLeft() - QPoint(0, m_signatureTip->height() + 4);
    if (pos.y() < 0)
        pos.setY(cr.bottom() + 4); // no room above: drop below the line
    pos.setX(std::clamp(pos.x(), 0,
                        std::max(0, m_edit->viewport()->width() -
                                        m_signatureTip->width())));
    m_signatureTip->move(pos);
    m_signatureTip->show();
    m_signatureBlock = m_edit->textCursor().blockNumber();
}

// LSP items first (icons by kind, insertText/snippet roles, resolve index),
// then the base vocabulary minus labels the server already offered.
void ScriptEditor::rebuildCompletionModel() {
    QList<CompletionRow> rows;
    QSet<QString> lspLabels;
    const auto game = io::lua::policyFor(io::toPath(currentFilePath())).game;
    const auto banned = [game](QStringView label) {
        const auto paren = label.indexOf(u'(');
        const auto name = (paren < 0 ? label : label.first(paren)).trimmed();
        return game && (name == u"pcall" || name == u"xpcall");
    };
    constexpr int kMaxLspItems = 500; // a runaway server must not flood the popup
    int row = 0;
    for (const LspClient::CompletionItem& item : m_lspItems) {
        if (row >= kMaxLspItems)
            break;
        if (banned(item.label) || banned(item.insertText)) {
            ++row; // resolveIndex indexes the unfiltered server response
            continue;
        }
        rows.push_back({.icon = completion_icons::completionKindIcon(item.kind),
                        .label = item.label,
                        .insertText = item.insertText,
                        .toolTip = item.detail,
                        .resolveIndex = row,
                        .snippet = item.snippet});
        lspLabels.insert(item.label);
        ++row;
    }
    for (const auto& [word, kind] : m_baseEntries) {
        if (banned(word) || lspLabels.contains(word))
            continue;
        rows.push_back({.icon = completion_icons::completionKindIcon(kind), .label = word});
    }
    // The rows ARE the model (QRangeModel, Qt 6.10): no item object per row,
    // rebuilt whole on every reply. The completer deletes the model it had,
    // because that one was parented to it as well.
    m_completer->setModel(makeCompletionModel(std::move(rows), m_completer));
}

namespace {

// Edits sorted last-first apply without invalidating earlier positions.
void sortEditsDescending(std::vector<LspClient::TextEditOp>& edits) {
    std::ranges::sort(edits, [](const LspClient::TextEditOp& a,
                                const LspClient::TextEditOp& b) {
        return std::tie(b.startLine, b.startChar) < std::tie(a.startLine, a.startChar);
    });
}

// (line, character) → offset into `text` (UTF-16 units, 0-based lines).
[[nodiscard]] qsizetype offsetOf(const QString& text, int line, int character) {
    qsizetype pos = 0;
    for (int i = 0; i < line; ++i) {
        const qsizetype nl = text.indexOf(u'\n', pos);
        if (nl < 0)
            return text.size();
        pos = nl + 1;
    }
    return std::min<qsizetype>(pos + character, text.size());
}

// A file the server saw with LF line endings may be stored with CRLF.
[[nodiscard]] bool matchesShadow(QString shadow, QString disk) {
    return shadow.isNull() || shadow == disk ||
           shadow.replace(QStringLiteral("\r\n"), QStringLiteral("\n")) ==
               disk.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
}

struct WorkspaceFile {
    QString path;
    QString text;
    std::vector<LspClient::TextEditOp> ops;
};

void stageWorkspaceFiles(std::vector<WorkspaceFile>& files, const fs::path& root, base::Job& job) {
    FileBatch batch(job);
    int done = 0;
    for (auto& file : files) {
        if (job.canceled())
            return;
        const auto path = io::toPath(file.path);
        job.report(io::toQString(path.filename()), done++, static_cast<int>(files.size()));
        if (!withinAddon(path, root) || !io::hasExtension(path, ".lua")) {
            job.error() = ScriptEditor::tr("%1 — cannot write.").arg(file.path);
            return;
        }
        QFile input(file.path);
        if (!input.open(QIODevice::ReadOnly)) {
            job.error() = input.errorString();
            return;
        }
        const auto bytes = input.readAll();
        if (input.error() != QFileDevice::NoError) {
            job.error() = input.errorString();
            return;
        }
        const auto decoded = io::decodeLuaBytes(bytes);
        if (decoded.encoding != io::LuaEncoding::Utf8 || !matchesShadow(file.text, decoded.text)) {
            job.error() = ScriptEditor::tr("%1 — cannot write.").arg(file.path);
            return;
        }
        file.text = decoded.text;
        sortEditsDescending(file.ops);
        for (const auto& op : file.ops) {
            if (job.canceled())
                return;
            const auto start = offsetOf(file.text, op.startLine, op.startChar);
            const auto end = std::max(start, offsetOf(file.text, op.endLine, op.endChar));
            file.text.replace(start, end - start, op.newText);
        }
        auto output = file.text.toUtf8();
        if (bytes.startsWith(io::kUtf8Bom))
            output.prepend(io::kUtf8Bom);
        if (const auto result = batch.write(path, output); !result) {
            job.error() = result.error();
            return;
        }
    }
    batch.commit();
}

} // namespace

void ScriptEditor::applyWorkspaceEdit(LspClient::WorkspaceEdit edit,
                                      std::function<QString(const ApplyStats&)> summary,
                                      const LspClient::EditReply& reply) {
    const auto current = currentFilePath();
    const auto reject = [reply] {
        if (reply)
            reply(false);
    };
    if (edit.isEmpty() || Tasks::writing() || m_edit->isReadOnly()) {
        reject();
        return;
    }
    const auto revision = m_edit->document()->revision();
    auto local = edit.take(current);
    if (!local.empty() && !matchesShadow(m_lsp->shadowText(current), m_edit->toPlainText())) {
        reject();
        return;
    }
    if (m_temporary && !edit.isEmpty()) {
        m_info->setText(tr("Use Save As to keep changes outside the archive."));
        reject();
        return;
    }
    sortEditsDescending(local);
    for (const auto& op : local) {
        if (!m_edit->document()->findBlockByNumber(op.startLine).isValid() ||
            !m_edit->document()->findBlockByNumber(op.endLine).isValid()) {
            reject();
            return;
        }
    }
    const auto files = std::make_shared<std::vector<WorkspaceFile>>();
    ApplyStats stats{.files = local.empty() ? 0 : 1, .edits = static_cast<int>(local.size())};
    for (auto [path, ops] : edit.asKeyValueRange()) {
        ++stats.files;
        stats.edits += static_cast<int>(ops.size());
        files->push_back({.path = path, .text = m_lsp->shadowText(path), .ops = std::move(ops)});
    }
    const auto unlock = [this] {
        m_edit->setReadOnly(false);
        if (m_edit2 != nullptr)
            m_edit2->setReadOnly(false);
    };
    const auto apply = [this, current, revision, files, local = std::move(local), stats,
                        summary = std::move(summary), reply, unlock] {
        unlock();
        if (current != currentFilePath() || revision != m_edit->document()->revision()) {
            if (reply)
                reply(false);
            return;
        }
        if (!local.empty()) {
            QTextCursor tc(m_edit->document());
            tc.beginEditBlock();
            for (const auto& op : local) {
                const auto start = m_edit->document()->findBlockByNumber(op.startLine);
                const auto end = m_edit->document()->findBlockByNumber(op.endLine);
                tc.setPosition(start.position() + std::min(op.startChar, start.length() - 1));
                tc.setPosition(end.position() + std::min(op.endChar, end.length() - 1),
                               QTextCursor::KeepAnchor);
                tc.insertText(op.newText);
            }
            tc.endEditBlock();
        }
        for (const auto& file : *files)
            m_lsp->openBackgroundDocument(file.path, file.text);
        if (!files->empty())
            emit fileSaved();
        if (reply)
            reply(true);
        recheckNames();
        m_info->setText(summary(stats));
    };
    if (files->empty()) {
        apply();
        return;
    }
    m_edit->setReadOnly(true);
    if (m_edit2 != nullptr)
        m_edit2->setReadOnly(true);
    schedule(this, {.title = tr("Save"),
                    .work = [files, root = m_addonRoot](
                                base::Job& job) { stageWorkspaceFiles(*files, root, job); },
                    .ready = apply,
                    .access = Access::Document,
                    .aborted =
                        [unlock, reject] {
                            unlock();
                            reject();
                        }});
}

QString ScriptEditor::lineText(const QString& absPath, int line) const {
    if (absPath == currentFilePath()) {
        const QTextBlock block = m_edit->document()->findBlockByNumber(line);
        return block.isValid() ? block.text().trimmed() : QString();
    }
    const QString source = script::readLuaSource(io::toPath(absPath));
    const QStringList lines = source.split(u'\n');
    return line >= 0 && line < lines.size() ? lines.at(line).trimmed() : QString();
}

// Merge the EOL note sources: inlay hints < LSP diagnostics < the name
// cross-check < the profile's costs < the stopped frame's values (later
// inserts win on a shared line). The run's two layers stay off while the
// buffer is modified: they name lines of the text the run loaded, and an edit
// above them moves those lines.
void ScriptEditor::applyAnnotations() {
    QHash<int, QString> merged = m_hintAnnotations;
    for (auto it = m_lspAnnotations.cbegin(); it != m_lspAnnotations.cend(); ++it)
        merged.insert(it.key(), it.value());
    for (auto it = m_nameAnnotations.cbegin(); it != m_nameAnnotations.cend(); ++it)
        merged.insert(it.key(), it.value());
    if (!m_edit->document()->isModified()) {
        for (auto it = m_costAnnotations.cbegin(); it != m_costAnnotations.cend(); ++it)
            merged.insert(it.key(), it.value());
        for (auto it = m_valueAnnotations.cbegin(); it != m_valueAnnotations.cend(); ++it)
            merged.insert(it.key(), it.value());
    }
    m_edit->setLineAnnotations(std::move(merged));
}

void ScriptEditor::setRunAnnotations(RunNotes source, QHash<int, QString> notes) {
    (source == RunNotes::ProfileCost ? m_costAnnotations : m_valueAnnotations) = std::move(notes);
    applyAnnotations();
}

void ScriptEditor::showFrameValues(const emu::StackFrame& frame,
                                   std::function_ref<QString(const emu::Variable&)> render) {
    const QString chunk = QString::fromStdString(frame.chunk);
    const QString here = currentFilePath();
    if (chunk.isEmpty() || here.isEmpty() ||
        QDir::cleanPath(chunk).compare(QDir::cleanPath(here), Qt::CaseInsensitive) != 0) {
        setRunAnnotations(RunNotes::DebugValue, {});
        refreshPins();
        return;
    }
    const QStringList lines = m_edit->document()->toPlainText().split(u'\n');
    setRunAnnotations(RunNotes::DebugValue, debugValueAnnotations(frame, lines, render));
    // The pins ask the same source the hover does, and this is the moment it
    // has a new answer: one stop, one reading.
    refreshPins();
}

void ScriptEditor::pinValue(int line, const QString& identifier) {
    const QString path = currentFilePath();
    if (path.isEmpty() || identifier.isEmpty() || line < 0)
        return;
    // One pin per name per line: pinning the same thing twice makes two boxes
    // on one line, and the second is the first one nobody could find.
    for (const PinnedValue* const pinned : m_pins)
        if (pinned->line() == line && pinned->identifier() == identifier && pinned->path() == path)
            return;
    // Parented to the viewport, not to this dock: it scrolls with the text it
    // is about, and the viewport is the only widget whose coordinates say
    // where a line is.
    auto* const pin = new PinnedValue(path, line, identifier, m_edit->viewport());
    connect(pin, &PinnedValue::unpinned, this, [this, pin] {
        std::erase(m_pins, pin);
        pin->deleteLater();
    });
    m_pins.push_back(pin);
    if (m_debugHover) {
        if (const std::optional<QString> value = m_debugHover(path, line, identifier))
            pin->setValue(*value, PinnedValue::Freshness::Fresh);
    }
    pin->show();
    layoutPins();
}

void ScriptEditor::refreshPins() {
    for (PinnedValue* const pin : m_pins) {
        const std::optional<QString> value =
            m_debugHover ? m_debugHover(pin->path(), pin->line(), pin->identifier()) : std::nullopt;
        // A stop that cannot answer for this name -- another file's frame, a
        // name not in scope there -- has not disproved the last answer, so the
        // pin keeps it and says it is old.
        pin->setValue(value.value_or(QString()),
                      value ? PinnedValue::Freshness::Fresh : PinnedValue::Freshness::Stale);
    }
    layoutPins();
}

void ScriptEditor::markPinsStale() {
    for (PinnedValue* const pin : m_pins)
        pin->setValue({}, PinnedValue::Freshness::Stale);
}

void ScriptEditor::unpinAll() {
    for (PinnedValue* const pin : m_pins)
        pin->deleteLater();
    m_pins.clear();
}

void ScriptEditor::layoutPins() {
    if (m_pins.empty())
        return;
    const QString here = currentFilePath();
    const QRect viewport = m_edit->viewport()->rect();
    for (PinnedValue* const pin : m_pins) {
        const QTextBlock block = m_edit->document()->findBlockByNumber(pin->line());
        if (pin->path() != here || !block.isValid() || !block.isVisible()) {
            pin->hide(); // another file, or a line folded away
            continue;
        }
        // Beside the line's own text, so the code stays readable: the caret
        // rectangle of the line's end is where the text stops.
        QTextCursor end(block);
        end.movePosition(QTextCursor::EndOfBlock);
        const QRect at = m_edit->cursorRect(end);
        if (at.bottom() < 0 || at.top() > viewport.height()) {
            pin->hide(); // scrolled out of the view
            continue;
        }
        pin->adjustSize();
        const int x =
            std::clamp(at.right() + kPinGap, 0, std::max(0, viewport.width() - pin->width()));
        pin->move(x, at.top());
        pin->show();
        pin->raise();
    }
}

void ScriptEditor::setBreakpointMarks(const std::vector<BreakpointMark>& marks) {
    m_edit->setBreakpointMarks(marks);
    if (m_edit2 != nullptr)
        m_edit2->mirrorDebuggerMarks(*m_edit);
}

void ScriptEditor::setDebugHoverSource(DebugHoverSource source) {
    m_debugHover = std::move(source);
}

void ScriptEditor::changeEvent(QEvent* event) {
    if (event->type() == QEvent::ApplicationPaletteChange ||
        event->type() == QEvent::PaletteChange)
        m_highlighter->updateTheme();
    QWidget::changeEvent(event);
}

ScriptEditor::Index ScriptEditor::indexFiles(const fs::path& root) {
    Index result;
    result.paths = script::luaFilesUnder(root);
    int done = 0;
    for (const auto& file : result.paths) {
        if (base::canceled())
            break;
        base::progress(io::toQString(file.filename()), ++done,
                       static_cast<int>(result.paths.size()));
        result.assigned |= script::scanAssignedNames(script::readLuaSource(file));
    }
    return result;
}

void ScriptEditor::setAddon(model::XdbObject* root, const fs::path& addonRoot) {
    // The marks of the file in the buffer are filed before the list is
    // replaced: they are kept by path, so they come back with the file --
    // after another addon, or after this one is read again.
    if (m_currentIndex >= 0)
        m_fileBookmarks[io::toQString(pathAt(static_cast<std::size_t>(m_currentIndex)))] =
            m_edit->bookmarks();
    m_root = root;
    m_addonRoot = addonRoot;
    auto index = m_prepared ? std::move(*m_prepared) : root ? indexFiles(addonRoot) : Index{};
    m_prepared.reset();
    m_paths = std::move(index.paths);
    m_diskAssignedNames = std::move(index.assigned);
    m_loading = true;
    m_files->clear();
    for (const fs::path& file : m_paths)
        m_files->addItem(
            QString::fromStdString(io::pathToUtf8(file.lexically_relative(addonRoot))));
    m_loading = false;
    m_currentIndex = -1; // the buffer no longer corresponds to any list entry
    m_navBack.clear();   // history/MRU indices belong to the previous addon
    m_navForward.clear();
    m_mru.clear();
    m_mruWalking = false;

    // Completion vocabulary: API calls (bare + qualified), events, and the
    // addon's own widget names, each with its popup icon kind.
    m_baseEntries.clear();
    {
        // LSP CompletionItemKind values for the popup icons.
        constexpr int kKindFunction = 3;
        constexpr int kKindVariable = 6;
        constexpr int kKindEnum = 13;
        constexpr int kKindEvent = 23;
        QSet<QString> seen;
        const auto add = [this, &seen](const QString& word, int kind) {
            if (word.isEmpty() || seen.contains(word))
                return;
            seen.insert(word);
            m_baseEntries.emplace_back(word, kind);
        };
        for (const io::ApiSymbolDoc& sym : io::ApiDocs::instance().symbols()) {
            if (sym.kind == io::ApiSymbolDoc::Kind::Type)
                continue;
            const int kind = sym.kind == io::ApiSymbolDoc::Kind::Event  ? kKindEvent
                             : sym.kind == io::ApiSymbolDoc::Kind::Enum ? kKindEnum
                                                                        : kKindFunction;
            add(sym.name, kind);
            if (sym.qual != sym.name)
                add(sym.qual, kind);
        }
        for (const QString& name : script::collectWidgetNames(root))
            add(name, kKindVariable);
        std::ranges::sort(m_baseEntries);
    }
    m_lspItems.clear();
    rebuildCompletionModel();

    // (Re)start the language server against the addon root. Allods scripts
    // are Lua 5.1; the embedded LuaCATS stub library teaches the server the
    // whole game API (typed completion/hover/checks), and the globals list
    // stays as the safety net for anything the stubs miss.
    if (root != nullptr) {
        QJsonArray globals;
        {
            QSet<QString> libs;
            for (const io::ApiSymbolDoc& sym : io::ApiDocs::instance().symbols()) {
                const qsizetype dot = sym.qual.indexOf(u'.');
                if (dot > 0)
                    libs.insert(sym.qual.left(dot));
            }
            libs.insert(QStringLiteral("mods"));
            for (const QString& lib : libs)
                globals.append(lib);
        }
        QJsonObject workspace{{QStringLiteral("checkThirdParty"), false}};
        // Which API the completions are about depends on WHAT is open. A folder
        // under the plugins root is a plugin, and a plugin's Lua is about the
        // editor, not about the game -- offering an addon's API there (or the
        // editor's API inside an addon) would be a list of names that do not
        // exist where the caret is.
        const QString pluginRoot =
            QSettings()
                .value(QStringLiteral("plugins/root"), PluginService::defaultRoot())
                .toString();
        const QString here = QFileInfo(io::toQString(addonRoot)).canonicalFilePath();
        const bool editingAPlugin =
            !pluginRoot.isEmpty() && !here.isEmpty() &&
            here.startsWith(QFileInfo(pluginRoot).canonicalFilePath() + u'/');
        const std::expected<QString, QString> stubs =
            editingAPlugin ? io::ensurePluginStubs() : io::ensureLspStubs();
        if (stubs)
            workspace.insert(QStringLiteral("library"), QJsonArray{*stubs});
        if (editingAPlugin)
            globals.append(QStringLiteral("aoui"));
        m_lsp->start(
            LspClient::findServer(), io::toQString(addonRoot),
            QJsonObject{
                {QStringLiteral("Lua"),
                 QJsonObject{
                     {QStringLiteral("runtime"),
                      QJsonObject{{QStringLiteral("version"), QStringLiteral("Lua 5.1")}}},
                     {QStringLiteral("diagnostics"),
                      QJsonObject{{QStringLiteral("globals"), globals}}},
                     {QStringLiteral("hint"), // inlay hints are off by default
                      QJsonObject{{QStringLiteral("enable"), true}}},
                     {QStringLiteral("telemetry"),
                      QJsonObject{{QStringLiteral("enable"), false}}},
                     {QStringLiteral("workspace"), workspace}}}});
        // The document set (all scripts in the background) is opened by the
        // serverReady handler, which also covers automatic relaunches.
    } else {
        m_lsp->stop();
    }

    if (m_paths.empty()) {
        m_edit->setPlainText(QString());
        m_edit->setEnabled(false);
        if (m_edit2 != nullptr)
            m_edit2->setEnabled(false);
        m_format->setEnabled(false);
        m_encoding->setEnabled(false);
        m_info->setText(root != nullptr ? tr("(the addon has no .lua scripts)")
                                        : tr("(open an addon with scripts)"));
        m_lastEditFile.clear();
        m_lastEditLine = 0;
        rescanTodos(); // an addon with no scripts has no notes either
        return;
    }
    m_lastEditFile.clear();
    m_lastEditLine = 0;
    m_files->setCurrentIndex(0);
    loadCurrent();
    rescanTodos();
}

void ScriptEditor::recordNavSpot() {
    if (m_navigating || m_currentIndex < 0)
        return;
    constexpr std::size_t kMaxHistory = 50;
    const NavSpot spot{.fileIndex = m_currentIndex,
                       .line = m_activeEdit->textCursor().blockNumber()};
    if (!m_navBack.empty() && m_navBack.back().fileIndex == spot.fileIndex &&
        m_navBack.back().line == spot.line)
        return; // the caret has not really moved
    m_navBack.push_back(spot);
    if (m_navBack.size() > kMaxHistory)
        m_navBack.erase(m_navBack.begin());
    m_navForward.clear();
}

bool ScriptEditor::goToSpot(const NavSpot& spot) {
    if (spot.fileIndex < 0 || spot.fileIndex >= m_files->count())
        return false;
    m_navigating = true;
    if (selectFile(spot.fileIndex, EditedBuffer::Ask) != OpenOutcome::Shown) {
        m_navigating = false;
        return false;
    }
    const QTextBlock block = m_edit->document()->findBlockByNumber(spot.line);
    if (block.isValid()) {
        m_activeEdit->setTextCursor(QTextCursor(block));
        m_activeEdit->centerCursor();
    }
    m_activeEdit->setFocus();
    m_navigating = false;
    return true;
}

// Ctrl+Tab: step through the files in the order they were last looked at. The
// step only becomes the new "most recent" once the walking stops (m_mruCommit),
// which is what makes holding Ctrl and tapping Tab walk a list instead of
// flipping between two files.
void ScriptEditor::switchToMruFile() {
    if (m_mru.size() < 2)
        return;
    if (!m_mruWalking) {
        m_mruWalking = true;
        m_mruPos = 0;
    }
    m_mruPos = (m_mruPos + 1) % static_cast<int>(m_mru.size());
    m_mruCommit->start();
    // почему это безопасно: строкой выше m_mruPos переприсвоен как
    // `(m_mruPos + 1) % m_mru.size()` при непустом m_mru (проверка в начале
    // функции), см. docs/guideline-exceptions.md#13.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    const int target = m_mru[static_cast<std::size_t>(m_mruPos)];
    if (target >= 0 && target < m_files->count())
        m_files->setCurrentIndex(target);
}

// Both walks move the history only once the jump has happened: a jump that a
// refused save stopped leaves the caret, and so the history, where they were.
void ScriptEditor::navigateBack() {
    if (m_navBack.empty() || m_currentIndex < 0)
        return;
    const NavSpot here{.fileIndex = m_currentIndex,
                       .line = m_activeEdit->textCursor().blockNumber()};
    const NavSpot spot = m_navBack.back();
    if (!goToSpot(spot))
        return;
    m_navBack.pop_back();
    m_navForward.push_back(here);
}

void ScriptEditor::navigateForward() {
    if (m_navForward.empty() || m_currentIndex < 0)
        return;
    const NavSpot here{.fileIndex = m_currentIndex,
                       .line = m_activeEdit->textCursor().blockNumber()};
    const NavSpot spot = m_navForward.back();
    if (!goToSpot(spot))
        return;
    m_navForward.pop_back();
    m_navBack.push_back(here);
}

ScriptEditor::OpenOutcome ScriptEditor::openFile(const fs::path& file, int line,
                                                 EditedBuffer edited) {
    const fs::path norm = file.lexically_normal();
    for (std::size_t i = 0; i < m_paths.size(); ++i) {
        std::error_code ec;
        if (pathAt(i).lexically_normal() == norm || fs::equivalent(pathAt(i), file, ec)) {
            if (const OpenOutcome shown = selectFile(static_cast<int>(i), edited);
                shown != OpenOutcome::Shown)
                return shown;
            if (line > 0 && m_edit->isEnabled()) {
                const QTextBlock block =
                    m_edit->document()->findBlockByNumber(line - 1);
                if (block.isValid()) {
                    m_activeEdit->setTextCursor(QTextCursor(block));
                    m_activeEdit->centerCursor();
                }
            }
            return OpenOutcome::Shown;
        }
    }
    return OpenOutcome::NotInAddon;
}

void ScriptEditor::goToLine(int line) {
    if (!m_edit->isEnabled() || line < 1)
        return;
    const QTextBlock block = m_edit->document()->findBlockByNumber(line - 1);
    if (block.isValid()) {
        recordNavSpot(); // Alt+Left returns to where the jump started
        m_activeEdit->setTextCursor(QTextCursor(block));
        m_activeEdit->centerCursor();
        m_activeEdit->setFocus();
    }
}

int ScriptEditor::currentLineCount() const {
    return m_edit->isEnabled() ? m_edit->document()->blockCount() : 0;
}

const fs::path& ScriptEditor::pathAt(std::size_t i) const noexcept {
    // почему это безопасно: предусловие на объявлении (ScriptEditor.h) —
    // m_paths и комбо-бокс наполняются и очищаются вместе, а все вызывающие
    // отсекают индекс по m_paths.size(), см. docs/guideline-exceptions.md#13.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    return m_paths[i];
}

QString ScriptEditor::currentFilePath() const {
    if (m_currentIndex < 0 || std::cmp_greater_equal(m_currentIndex, m_paths.size()))
        return {};
    return io::toQString(pathAt(static_cast<std::size_t>(m_currentIndex)));
}

int ScriptEditor::currentLine() const {
    if (m_edit == nullptr || !m_edit->isEnabled())
        return 0;
    return m_activeEdit->textCursor().blockNumber() + 1;
}

void ScriptEditor::setBreakpointLines(const QList<int>& lines) {
    m_edit->setBreakpointLines(lines);
    if (m_edit2 != nullptr)
        m_edit2->mirrorDebuggerMarks(*m_edit);
}

void ScriptEditor::setExecutionLine(int line) {
    m_edit->setExecutionLine(line);
    if (m_edit2 != nullptr)
        m_edit2->setExecutionLine(line);
}

std::optional<QString> ScriptEditor::unsavedTextOf(const fs::path& file) const {
    if (m_currentIndex < 0 || std::cmp_greater_equal(m_currentIndex, m_paths.size()))
        return std::nullopt;
    if (!m_edit->document()->isModified())
        return std::nullopt; // the disk copy IS what the user sees
    std::error_code ec;
    const auto& current = pathAt(static_cast<std::size_t>(m_currentIndex));
    if (current != file && !fs::equivalent(current, file, ec))
        return std::nullopt;
    return m_edit->toPlainText();
}

bool ScriptEditor::hasUnsavedChanges() const {
    return m_currentIndex >= 0 && m_edit->document()->isModified();
}

std::expected<void, QString> ScriptEditor::saveCurrentFile() {
    return saveFile(m_currentIndex);
}

bool ScriptEditor::restoreDraftText(const fs::path& file, const QString& text) {
    if (openFile(file) != OpenOutcome::Shown)
        return false;
    // setPlainText marks the document modified by itself, which is exactly the
    // state the draft was lost in -- an unsaved edit, with the star and the
    // Save button live. Nothing is written here on purpose.
    m_edit->setPlainText(text);
    m_edit->document()->setModified(true);
    return true;
}

QString ScriptEditor::selectedText() const {
    // QTextCursor reports a paragraph break as U+2029; a multi-line selection
    // is not a search term, so it seeds nothing.
    constexpr char16_t kParagraphSeparator = 0x2029;
    const QString selected = m_activeEdit->textCursor().selectedText();
    return selected.contains(QChar(kParagraphSeparator)) ? QString() : selected;
}

void ScriptEditor::showFindBar() { m_findBar->activate(selectedText(), FindBar::Mode::Find); }

void ScriptEditor::showReplaceBar() {
    m_findBar->activate(selectedText(), FindBar::Mode::Replace);
}

void ScriptEditor::findNextMatch() {
    if (!m_findBar->isVisible()) { // F3 with no bar up starts one on the selection
        showFindBar();
        return;
    }
    m_findBar->step(FindBar::Direction::Forward);
}

void ScriptEditor::findPreviousMatch() {
    if (!m_findBar->isVisible()) {
        showFindBar();
        return;
    }
    m_findBar->step(FindBar::Direction::Backward);
}

void ScriptEditor::setIssueMarks(const std::vector<std::pair<int, int>>& marks) {
    QHash<int, int> gutter;
    std::vector<int> lines;
    for (const auto& [line, severity] : marks) {
        gutter.insert(line - 1, severity);
        lines.push_back(line - 1);
    }
    m_edit->setGutterMarks(std::move(gutter));
    m_edit->setScrollMarks(QStringLiteral("validator"), lines, QColor(220, 60, 60),
                           qtc::Highlight::HighestPriority);
}

void ScriptEditor::loadCurrent() {
    if (m_loading)
        return;
    // A refusal has already said why on the info line, and put the list back.
    static_cast<void>(selectFile(m_files->currentIndex(), EditedBuffer::Ask));
}

ScriptEditor::OpenOutcome ScriptEditor::selectFile(int index, EditedBuffer edited) {
    if (index < 0 || std::cmp_greater_equal(index, m_paths.size()))
        return OpenOutcome::NotInAddon;
    // Already in the buffer: nothing to settle and nothing to load. Reading it
    // again would replace the edit with the disk copy (a jump from Problems to
    // a line of the file being typed into lands here).
    if (index == m_currentIndex) {
        showInList(index);
        return OpenOutcome::Shown;
    }
    if (m_edit->isReadOnly() && Tasks::writing()) {
        showInList(m_currentIndex);
        return OpenOutcome::EditKept;
    }
    const bool leaving = m_currentIndex >= 0;
    // Switching away from an edited buffer settles it first. The list may
    // already show the new file (it is what moved); the buffer still holds
    // m_currentIndex's. A save that was asked for and refused is the end of
    // the switch: loading over the buffer would throw the edit away -- the
    // very thing the question was asked to prevent.
    if (leaving && m_edit->document()->isModified()) {
        if (edited == EditedBuffer::Ask)
            edited = askAboutEditedBuffer();
        if (edited == EditedBuffer::Cancel) {
            showInList(m_currentIndex);
            return OpenOutcome::EditKept;
        }
        if (edited == EditedBuffer::Save && (Tasks::current() || m_temporary)) {
            showInList(m_currentIndex);
            saveAsync([this, index] { static_cast<void>(selectFile(index, EditedBuffer::Ask)); });
            return OpenOutcome::EditKept;
        }
        if (edited == EditedBuffer::Save && !saveFile(m_currentIndex)) {
            showInList(m_currentIndex);
            return OpenOutcome::EditKept;
        }
    }
    if (leaving)
        recordNavSpot(); // the buffer still shows the file being left
    showInList(index);
    return loadFile(index) ? OpenOutcome::Shown : OpenOutcome::Unreadable;
}

ScriptEditor::EditedBuffer ScriptEditor::askAboutEditedBuffer() {
    const auto answer = QMessageBox::question(
        this, tr("Unsaved script changes"),
        tr("%1 has unsaved changes. Save them before switching?")
            .arg(m_files->itemText(m_currentIndex)),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel)
        return EditedBuffer::Cancel;
    return answer == QMessageBox::Save ? EditedBuffer::Save : EditedBuffer::Discard;
}

void ScriptEditor::showInList(int index) {
    if (m_files->currentIndex() == index)
        return;
    const QScopedValueRollback quiet(m_loading, true);
    m_files->setCurrentIndex(index);
}

bool ScriptEditor::loadFile(int i) {
    const fs::path& path = pathAt(static_cast<std::size_t>(i));
    const io::LuaText file = io::readLuaText(path);
    if (!file.ok) {
        // The buffer is emptied below, so it holds no file any more. Left
        // pointing at the file it held, a later return to that file would
        // count as "already in the buffer" and show the empty editor.
        if (m_currentIndex >= 0)
            m_fileBookmarks[io::toQString(pathAt(static_cast<std::size_t>(m_currentIndex)))] =
                m_edit->bookmarks();
        m_currentIndex = -1;
        m_info->setText(tr("%1 — cannot open.").arg(io::toQString(path)));
        m_edit->setPlainText(QString());
        m_edit->setEnabled(false);
        if (m_edit2 != nullptr)
            m_edit2->setEnabled(false);
        m_format->setEnabled(false);
        return false;
    }
    // What the editor normalizes away (BOM, CRLF) and the detected encoding all
    // come from io::readLuaText — the same rules the global search replaces under.
    m_bom = file.bom;
    m_endings = file.endings;
    m_rawBytes = file.raw;
    m_enc = file.encoding;
    const QString& text = file.text;
    {
        const QSignalBlocker block(m_encoding); // reflect detection without re-decoding
        m_encoding->setCurrentIndex(m_enc == io::LuaEncoding::Utf8 ? 0 : 1);
    }
    m_encoding->setEnabled(true);

    if (m_currentIndex >= 0)
        m_fileBookmarks[io::toQString(pathAt(static_cast<std::size_t>(m_currentIndex)))] =
            m_edit->bookmarks();
    m_loading = true;
    // The marks of the file being LEFT must not ride the file arriving: the
    // buffer is shared, and cursors that survived the swap would report drift
    // on somebody else's text. The window re-arms them right after
    // currentFileChanged below.
    setBreakpointLines({});
    m_edit->setPlainText(text);
    m_loading = false;
    m_currentIndex = i;
    m_lspItems.clear();
    rebuildCompletionModel();
    if (!m_mruWalking) { // a Ctrl+Tab walk commits its pick on the pause
        std::erase(m_mru, i);
        m_mru.insert(m_mru.begin(), i);
    }
    m_edit->setEnabled(true);
    if (m_edit2 != nullptr)
        m_edit2->setEnabled(true);
    m_format->setEnabled(m_lsp->ready());
    m_edit->document()->setModified(false);
    m_loadRevision = m_edit->document()->revision(); // trailing-ws strip baseline
    m_saveRevision = m_loadRevision;                 // nothing changed yet: no bars in the gutter
    for (CodeEdit* view : {m_edit, m_edit2})
        if (view != nullptr)
            view->setChangeBaselines(m_loadRevision, m_saveRevision);
    m_edit->setBookmarks(m_fileBookmarks.value(io::toQString(path)));
    m_highlighter->setLspRanges({});
    m_highlighter->setSemanticRanges({});
    m_lspAnnotations.clear();
    m_hintAnnotations.clear();
    // The run's layers name lines of the file that was here; the window
    // pushes the new file's costs, and a stop shows its values, afresh.
    m_costAnnotations.clear();
    m_valueAnnotations.clear();
    m_documentSymbols.clear(); // refilled by the recheck's symbol request
    hideSignatureTip();
    // The pins of the file that was here go out of sight, and this file's own
    // come back: they belong to the scripts, not to the buffer showing one.
    layoutPins();
    m_lsp->openDocument(io::toQString(path), text);
    emit currentFileChanged(io::toQString(path));
    m_save->setEnabled(false);
    recheckNames();
    return true;
}

void ScriptEditor::applyEncoding(io::LuaEncoding enc) {
    if (enc == m_enc || m_currentIndex < 0)
        return;
    // Re-interpreting the bytes replaces the buffer, so an edited buffer must be
    // resolved first (the switch is meant for a freshly opened file that shows
    // garbage). Reverting the combo on cancel keeps it in step with m_enc.
    if (m_edit->document()->isModified()) {
        const auto answer = QMessageBox::question(
            this, tr("Change encoding"),
            tr("Re-decoding discards unsaved changes in %1. Continue?")
                .arg(m_files->itemText(m_currentIndex)),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Discard) {
            const QSignalBlocker block(m_encoding);
            m_encoding->setCurrentIndex(m_enc == io::LuaEncoding::Utf8 ? 0 : 1);
            return;
        }
    }
    m_enc = enc;
    const QString text = io::decodeLuaBytesAs(m_rawBytes, enc);
    m_loading = true;
    m_edit->setPlainText(text);
    m_loading = false;
    m_edit->document()->setModified(false);
    m_save->setEnabled(false);
    recheckNames();
}

QString ScriptEditor::encodingLabel() const {
    return m_enc == io::LuaEncoding::Utf8 ? QStringLiteral("UTF-8") : QStringLiteral("Windows-1251");
}

std::optional<ScriptEditor::BufferWrite> ScriptEditor::prepareWrite() {
    if (m_currentIndex < 0 || std::cmp_greater_equal(m_currentIndex, m_paths.size()))
        return std::nullopt;
    // Keep the tab button, Ctrl+S and the close dialog on the same codec and
    // whitespace rules. Only lines edited this session are trimmed.
    // Do not change the live buffer until the write has succeeded.
    const auto path = io::toPath(currentFilePath());
    auto bytes =
        io::encodeLuaText(m_edit->textForSave(m_loadRevision), m_enc,
                          m_endings == io::LineEndings::Crlf ? io::EndingConversion::ToCrlf
                                                             : io::EndingConversion::Verbatim,
                          m_bom);
    if (!bytes) {
        m_info->setText(
            tr("%1 — has characters with no Windows-1251 byte; not saved. Switch to UTF-8.")
                .arg(io::toQString(path)));
        return std::nullopt;
    }
    return BufferWrite{
        .path = path, .bytes = std::move(*bytes), .revision = m_edit->document()->revision()};
}

bool ScriptEditor::matchesBuffer(const BufferWrite& pending) const {
    return io::toPath(currentFilePath()) == pending.path &&
           m_edit->document()->revision() == pending.revision;
}

bool ScriptEditor::finishWrite(const BufferWrite& pending) {
    if (!matchesBuffer(pending))
        return false;
    m_edit->stripTrailingWhitespace(m_loadRevision);
    m_rawBytes = pending.bytes;
    markSaved(pending.path);
    return true;
}

std::expected<void, QString> ScriptEditor::saveFile(int index) {
    if (index < 0 || std::cmp_greater_equal(index, m_paths.size()))
        return {};
    if (m_temporary)
        return std::unexpected(tr("Use Save As to keep changes outside the archive."));
    const auto pending = prepareWrite();
    if (!pending)
        return std::unexpected(m_info->text());
    if (!io::writeLuaBytes(pending->path, pending->bytes)) {
        const QString why = tr("%1 — cannot write.").arg(io::toQString(pending->path));
        m_info->setText(why);
        return std::unexpected(why);
    }
    if (!finishWrite(*pending))
        return std::unexpected(tr("The script changed during the save."));
    return {};
}

void ScriptEditor::saveAsync(std::function<void()> done) {
    if (m_temporary) {
        // The new copy has its own file index. Do not resume a callback
        // capturing paths, row numbers or widget pointers from the archive.
        emit permanentCopyRequested();
        return;
    }
    if (!Tasks::current()) {
        if (saveCurrentFile() && done)
            done();
        return;
    }
    if (m_currentIndex < 0 || Tasks::writing())
        return;
    const auto pending = prepareWrite();
    if (!pending)
        return;
    schedule(this, {.title = tr("Save"),
                    .work =
                        [pending](base::Job& job) {
                            FileBatch batch(job);
                            if (auto result = batch.write(pending->path, pending->bytes); !result) {
                                job.error() = result.error();
                                return;
                            }
                            batch.commit();
                        },
                    .ready =
                        [this, pending, done = std::move(done)] {
                            if (finishWrite(*pending) && done)
                                done();
                        },
                    .access = Access::Document});
}

void ScriptEditor::markSaved(const fs::path& path) {
    m_edit->document()->setModified(false);
    m_save->setEnabled(false);
    // Everything edited up to here is now on disk: its gutter bars turn green.
    m_saveRevision = m_edit->document()->revision();
    for (CodeEdit* view : {m_edit, m_edit2})
        if (view != nullptr)
            view->setChangeBaselines(m_loadRevision, m_saveRevision);
    m_info->setText(tr("%1 — saved.").arg(io::toQString(path)));
    rescanTodos(); // a note typed and saved shows up without reopening anything
    emit fileSaved();
}

void ScriptEditor::recheckNames() {
    if (!m_edit->isEnabled()) {
        m_edit->setScrollMarks(QStringLiteral("diagnostics"), {}, {},
                               qtc::Highlight::HighPriority);
        return;
    }
    const QString text = m_edit->toPlainText();
    QSet<QString> valid = script::collectWidgetNames(m_root, script::WidgetNames::WithAliases);
    valid |= m_diskAssignedNames;
    valid |= script::scanAssignedNames(text);

    QHash<int, std::vector<std::pair<int, int>>> ranges;
    QHash<int, QString> annotations; // grey EOL note: the first unknown per line
    std::vector<int> markLines;
    int unknown = 0;
    for (const script::NameUse& use : script::unknownWidgetNameUses(text, valid)) {
        ++unknown;
        const QTextBlock block = m_edit->document()->findBlock(use.offset);
        if (block.isValid()) {
            ranges[block.blockNumber()].emplace_back(use.offset - block.position(), use.length);
            markLines.push_back(block.blockNumber());
            if (!annotations.contains(block.blockNumber()))
                annotations.insert(block.blockNumber(),
                                   tr("← no widget named \"%1\"").arg(use.name));
        }
    }
    const auto policy = io::lua::policyFor(io::toPath(currentFilePath()), text);
    const auto violations = io::lua::violations(text, policy);
    for (const auto& use : violations) {
        const auto block = m_edit->document()->findBlock(use.offset);
        if (!block.isValid())
            continue;
        ranges[block.blockNumber()].emplace_back(use.offset - block.position(), use.text.size());
        annotations.insert(block.blockNumber(), io::lua::explanation(use.text));
        markLines.push_back(block.blockNumber());
    }
    m_highlighter->setUnknownRanges(std::move(ranges));
    m_nameAnnotations = std::move(annotations);
    applyAnnotations();
    m_lsp->changeDocument(text); // ride the same debounce as the name check
    m_lsp->requestDocumentSymbols(); // the locator "@" cache follows the buffer
    m_lsp->requestSemanticTokens();
    if (QSettings().value(QStringLiteral("lsp/inlayHints"), true).toBool()) {
        m_lsp->requestInlayHints(m_edit->document()->blockCount());
    } else if (!m_hintAnnotations.isEmpty()) {
        m_hintAnnotations.clear();
        applyAnnotations();
    }
    // Mirror the wave underlines on the scrollbar (same red as the underline).
    m_edit->setScrollMarks(QStringLiteral("diagnostics"), markLines, QColor(255, 80, 80),
                           qtc::Highlight::HighPriority);
    const QString enc = encodingLabel();
    if (!violations.empty()) {
        m_info->setText(io::lua::explanation(violations.front().text));
        return;
    }
    m_info->setText(unknown == 0
                        ? tr("%1 — widget names OK. F1 — API help.").arg(enc)
                        : tr("%1 — %n unknown widget name(s) underlined.", nullptr, unknown)
                              .arg(enc));
}

} // namespace aoui::app
