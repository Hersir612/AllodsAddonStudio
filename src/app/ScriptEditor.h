#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "app/LspClient.h"  // CompletionItem lives in the member vectors
#include "app/breakpoint_look.h"
#include "app/hover_arbiter.h"
#include "app/issue.h"      // validate::Issue in the lspIssuesChanged signal
#include "app/references.h" // refs::Usage in the usagesFound signal
#include "base/contracts.h"
#include "emu/debugger.h" // StackFrame / Variable: what a stop shows in the text
#include "io/lua_text.h" // the .lua encoding/line-ending/BOM rules

QT_BEGIN_NAMESPACE
class QComboBox;
class QCompleter;
class QLabel;
class QMenu;
class QPushButton;
class QSplitter;
class QTimer;
QT_END_NAMESPACE

namespace aoui::model {
class XdbObject;
}

namespace aoui::app {

class LuaHighlighter;
class CodeEdit;
class FindBar;
class PinnedValue;

// The "Scripts" dock: an in-app Lua editor over the addon's .lua files, with
// syntax highlighting, Allods-API completion, F1 help, and live cross-checking
// of widget-name literals (GetChildChecked & co) against the widget tree —
// unknown names get a wave underline and a counter in the status line.
class ScriptEditor : public QWidget {
    Q_OBJECT

public:
    explicit ScriptEditor(QWidget* parent = nullptr);
    bool eventFilter(QObject* watched, QEvent* event) override;

    // Point at the freshly loaded addon graph; rebuilds the file list, the
    // valid-name set and the completion vocabulary. Null root clears the dock.
    struct Index {
        std::vector<std::filesystem::path> paths;
        QSet<QString> assigned;
    };
    [[nodiscard]] static Index indexFiles(const std::filesystem::path& root);
    struct BufferWrite {
        std::filesystem::path path;
        QByteArray bytes;
        int revision;
    };
    [[nodiscard]] std::optional<BufferWrite> prepareWrite();
    [[nodiscard]] bool matchesBuffer(const BufferWrite& pending) const;
    [[nodiscard]] bool finishWrite(const BufferWrite& pending);
    void setTemporary(bool temporary) { m_temporary = temporary; }
    void prepareIndex(Index index) { m_prepared = std::move(index); }
    void setAddon(model::XdbObject* root, const std::filesystem::path& addonRoot);

    // What to do with an edited buffer when another file is selected: put the
    // question to the user (what the file list does), or an answer given
    // beforehand.
    enum class EditedBuffer : std::uint8_t { Ask, Save, Discard, Cancel };
    // How a request to show a script ended. The two refusals differ for the
    // caller: a file the addon does not have may go to the system's editor; a
    // kept buffer must not -- the user is looking at an edit that could not
    // be saved, and its reason is on the info line.
    enum class OpenOutcome : std::uint8_t {
        Shown,      // the file is in the buffer (and the caret on the line)
        NotInAddon, // no such script in the list
        EditKept,   // the edited buffer's save was refused: it stays, with its edit
        Unreadable, // in the list, but not readable now: the buffer is empty, the info line says so
    };
    // Select a specific .lua of the addon (the Usages/Problems docks' jump);
    // a positive `line` (1-based) also moves the cursor there. An edited
    // buffer of another file is settled as `edited` says (see selectFile).
    [[nodiscard]] OpenOutcome openFile(const std::filesystem::path& file, int line = 0,
                                       EditedBuffer edited = EditedBuffer::Ask);

    // The text of `file` as the user currently sees it: the buffer when that
    // file is the one loaded AND edited, nothing otherwise (the caller then
    // reads the disk). The global search asks this before every file so it
    // never reports lines that were already typed over.
    [[nodiscard]] std::optional<QString> unsavedTextOf(const std::filesystem::path& file) const;
    // Whether the loaded buffer has unsaved changes, and a way to write them
    // out -- the replace refuses to rewrite a file underneath an edited buffer.
    // A write can be refused (a character with no Windows-1251 byte, a disk
    // that would not take it): the answer then carries the reason, the info
    // line shows it, and the buffer stays edited. A caller about to drop the
    // buffer -- close the window, load another file -- must stop there.
    [[nodiscard]] bool hasUnsavedChanges() const;
    [[nodiscard]] std::expected<void, QString> saveCurrentFile();
    void saveAsync(std::function<void()> done = {});
    // Put a recovered draft (app/autosave.h) back where it was being typed:
    // select `file` and fill the buffer with `text` as an UNSAVED edit. The
    // file on disk is not touched -- a draft is handed back the way it was
    // lost, and the decision to keep it stays the user's. False when the file
    // is not one of the addon's.
    [[nodiscard]] bool restoreDraftText(const std::filesystem::path& file, const QString& text);
    // The editor's current selection, if it looks like something to search for
    // (a single line): Ctrl+Shift+F seeds the query with it.
    [[nodiscard]] QString selectedText() const;

    // The find bar over the current script (Ctrl+F / Ctrl+H, F3 / Shift+F3).
    // Seeded with the selection, like every editor does it.
    void showFindBar();
    void showReplaceBar();
    void findNextMatch();
    void findPreviousMatch();

    // Jump to a 1-based line of the CURRENT script (the locator's "l 42").
    void goToLine(int line);
    [[nodiscard]] int currentLineCount() const;
    [[nodiscard]] QString currentFilePath() const; // absolute, "" when none
    // The caret's 1-based line, or 0 with no file open. What "toggle a
    // breakpoint here" means.
    [[nodiscard]] int currentLine() const;
    // The debugger's marks for the file currently in the buffer: the armed
    // lines, and the one the run is stopped on (0 for none). The window owns
    // both -- they belong to the run, not to the text -- and pushes them here
    // whenever either changes or a different file is loaded.
    void setBreakpointLines(const QList<int>& lines);
    void setBreakpointMarks(const std::vector<BreakpointMark>& marks);
    void setExecutionLine(int line);

    // End-of-line notes from the RUN, two layers over the editor's own: what a
    // profiled function cost, on the line that defined it; what a stopped
    // frame's locals hold, on the lines that declared them. An empty hash
    // clears the layer. Both go quiet while the buffer is modified -- the
    // lines they name have moved.
    enum class RunNotes : std::uint8_t { ProfileCost, DebugValue };
    void setRunAnnotations(RunNotes source, QHash<int, QString> notes);
    // The DebugValue layer for `frame`, when the frame is in the file loaded
    // here (a frame elsewhere clears it). `render` is how a value becomes text.
    void showFrameValues(const emu::StackFrame& frame,
                         std::function_ref<QString(const emu::Variable&)> render);
    // Values pinned to lines of the current script (PinnedValue.h): a hover
    // answer kept on screen and re-read at every stop, which is the question a
    // person stepping actually has -- not "what is this now" but "what is this
    // becoming". `line` is 0-based, as the hover reports it.
    void pinValue(int line, const QString& identifier);
    // The run moved on: what the pins show is what the values WERE. The window
    // says so, because the run is the window's.
    void markPinsStale();
    void unpinAll();
    [[nodiscard]] std::size_t pinCount() const { return m_pins.size(); }

    // Who answers a hover with an identifier's value while a run is stopped:
    // (absolute path, 0-based line, identifier) → text, or nothing. Outranks
    // the server's hover and a diagnostic on the line (hover_arbiter.h).
    using DebugHoverSource =
        std::function<std::optional<QString>(const QString&, int, const QString&)>;
    void setDebugHoverSource(DebugHoverSource source);

    // The current script's LSP document symbols (refreshed on load and on
    // the typing debounce) — the locator's "@" scope reads this cache.
    [[nodiscard]] const std::vector<LspClient::SymbolInfo>& documentSymbols() const {
        return m_documentSymbols;
    }

    // The validator's findings for the current file: (1-based line,
    // severity 1=error, 2=warning) → gutter bars + scrollbar marks.
    void setIssueMarks(const std::vector<std::pair<int, int>>& marks);

    // The status-bar widget's "restart the language server" action.
    void restartLspServer() {
        if (m_root != nullptr)
            m_lsp->restart(LspClient::findServer());
    }

    // Navigation history: every jump (file switch, go-to-line, definition)
    // records the spot it left; Alt+Left/Right walk back and forward.
    void navigateBack();
    void navigateForward();

    // Everything the editor does to text, as one menu the window hangs under
    // Edit. Actions rather than bare shortcuts so they are visible, and so the
    // Keyboard page can rebind them; their context is this widget, so they
    // stay out of the canvas's way.
    [[nodiscard]] QMenu* scriptMenu() const { return m_scriptMenu; }

    // Re-read the Options ▸ Editor page (current line, whitespace, right
    // margin, change bars, camel-case, zoom, TODO keywords) into both views.
    void applyEditorSettings();

    // Ctrl+Shift+Backspace: back to the spot the last edit happened, whatever
    // has been read since. Nothing to go to before the first edit.
    void goToLastEdit();

    // Walk every .lua of the addon for TODO/FIXME/… notes and report them
    // (todosFound). Runs on load, on save and when the keyword list changes;
    // the file in the buffer is read from the buffer, not from the disk.
    void rescanTodos();

signals:
    void helpRequested(const QString& symbol); // F1 on an API identifier
    void modificationChanged();
    void permanentCopyRequested();
    void fileSaved();                          // the window suppresses its file watch
    void currentFileChanged(const QString& absPath); // a different script loaded
    // The gutter's breakpoint strip was clicked. Carries the file as well as
    // the line, because the window keeps breakpoints per file and the buffer
    // is shared between all of them.
    void breakpointToggled(const QString& absPath, int line);
    // The armed breakpoints of `absPath` rode an edit: read `was` and `now` as
    // pairs, and a 0 in `now` means the line is gone (see CodeEdit).
    void breakpointsMoved(const QString& absPath, const QList<int>& was, const QList<int>& now);
    // Right-click on the gutter's dot strip, with the file it landed in.
    void breakpointMenuRequested(const QString& absPath, int line, const QPoint& globalPos);
    // The text's context menu is about to open on this 1-based line of this
    // file: the window appends what it knows and the editor does not ("run to
    // this line" belongs to whoever owns the run).
    void contextMenuBuilding(QMenu* menu, const QString& absPath, int line);
    // Go-to-definition landed outside the loaded scripts (or the window
    // should route it): absolute path + 1-based line.
    void openFileRequested(const QString& absPath, int line);
    // Shift+F12 results, ready for the Usages dock.
    void usagesFound(const QString& name, const std::vector<refs::Usage>& usages);
    // The server's diagnostics for `absPath`, converted for the Problems
    // dock (empty vector = the file is clean now).
    void lspIssuesChanged(const QString& absPath,
                          const std::vector<validate::Issue>& issues);
    // The notes the scripts leave their author, for the Problems dock.
    void todosFound(const std::vector<validate::Issue>& issues);
    // Server lifecycle/progress for the window's status-bar widget.
    void lspStateChanged(LspClient::State state, const QString& detail);
    void lspProgressChanged(const QString& text); // "" = done

protected:
    // The View ▸ Dark theme toggle swaps the application palette at runtime;
    // the syntax theme follows it.
    void changeEvent(QEvent* event) override;

private:
    void wireView(CodeEdit* view);
    void activateView(CodeEdit* view);
    // The constructor's steps, in the order it takes them: the widgets first,
    // then the wiring between them, then the language server's features with
    // the file's context actions among them (wireFileActions, between rename
    // and code actions, where the constructor had them). The wireLsp* steps and
    // the bulb live in ScriptEditor_lsp.cpp. Each runs once, from the
    // constructor.
    // The toolbar row (files, encoding, split, format, save), the views and the layout.
    void buildToolbarAndViews();
    // The Split button: a second view over the same document.
    void wireSplitView();
    // The buffer, the file list and the encoding switch, wired to each other:
    // the name re-check timer, the pins and Save.
    void wireBufferAndFileList();
    // lua-language-server: diagnostics, completion (and its lazy documentation)
    // and hover.
    void wireLspDiagnosticsAndCompletion();
    // Go to definition and find references (F12 / Shift+F12).
    void wireLspNavigation();
    // The server's session: the locator's "@" symbol cache, the addon's
    // documents opened on every (re)start, and its state and progress passed on.
    void wireLspSession();
    // Parameter hints over the call being typed; Esc puts them (and the find
    // bar) away.
    void wireLspSignatureHelp();
    // Semantic rename across the addon.
    void wireLspRename();
    // The file itself, from the editor's context menu (its path, reveal),
    // and Pin / Unpin Value.
    void wireFileActions(CodeEdit* view);
    // Quick fixes (Ctrl+.) and the edits the server pushes after a command.
    void wireLspCodeActions();
    // Formatting: the whole script or the selected lines.
    void wireLspFormatting();
    // Semantic tokens, and the request for semantic occurrences (the answer
    // is taken in wireLspInlayHints); also the Ctrl+Tab walk's commit timer.
    void wireLspSemanticHighlighting();
    // The semantic-occurrence answer and inlay hints, aggregated at the end of
    // the line; also the main view's zoom memory.
    void wireLspInlayHints();
    // The quick-fix bulb: a pause on a line asks whether it has a fix. Its edit
    // hook also remembers where the last edit was (Ctrl+Shift+Backspace).
    void wireQuickFixBulb();
    // Build the Script menu (line operations, occurrences, navigation, find).
    void buildScriptMenu();
    // Ctrl+Tab: walk the files in most-recently-looked-at order.
    void switchToMruFile();
    // A view was zoomed: store the delta and put the other view at it too.
    void rememberZoom(int delta);
    // Ask the server whether the caret's line has a quick fix, without opening
    // anything: the answer only lights the bulb in the gutter.
    void probeCodeActions();
    // Send the request itself, with the line's diagnostics as context.
    void askCodeActions(int line, int character);
    // The file list moved (a click, Ctrl+Tab): selectFile, asking the user.
    void loadCurrent();
    // Show file `index` of the list, settling an edited buffer as `edited`
    // says. EditKept when the save the answer asked for was refused -- the
    // info line says why, and the buffer keeps the file it held and the edit
    // it carried; NotInAddon for an index that names no file.
    [[nodiscard]] OpenOutcome selectFile(int index, EditedBuffer edited);
    // Fill the buffer with file `index` (already selected and settled). False
    // when it cannot be read: the buffer is then empty and holds no file.
    [[nodiscard]] bool loadFile(int index);
    // Point the list at `index` without the list asking to load it again.
    void showInList(int index);
    // The question an edited buffer gets when another file is selected.
    [[nodiscard]] EditedBuffer askAboutEditedBuffer();
    // Write the buffer back to m_paths[index]; the refusal says why.
    void markSaved(const std::filesystem::path& path);
    [[nodiscard]] std::expected<void, QString> saveFile(int index);
    void recheckNames(); // re-run the widget-name cross-check on the buffer
    // Re-decode the current file's raw bytes under `enc` into the editor (the
    // toolbar switch); no-op without a loaded file.
    void applyEncoding(io::LuaEncoding enc);
    [[nodiscard]] QString encodingLabel() const; // e.g. "UTF-8" / "Windows-1251"
    // The path a file-combo index names. m_paths and the combo are filled and
    // cleared together, and every caller filters the index against
    // m_paths.size() first — so the bound is this widget's own invariant.
    [[nodiscard]] const std::filesystem::path& pathAt(std::size_t i) const noexcept
        AOUI_PRE(i < m_paths.size());

    QComboBox* m_files = nullptr;
    QComboBox* m_encoding = nullptr; // UTF-8 / Windows-1251 selector
    QPushButton* m_save = nullptr;
    QPushButton* m_format = nullptr; // LSP formatting; enabled with the server
    QPushButton* m_splitBtn = nullptr; // toggle the side-by-side second view
    QLabel* m_info = nullptr;
    CodeEdit* m_edit = nullptr;
    // The split's second view over the SAME document (independent scroll and
    // cursor; undo, saving and the LSP sync are document-level and shared).
    // The in-editor LSP marks stay on the primary view.
    CodeEdit* m_edit2 = nullptr;
    // A menu or the find bar temporarily takes focus away from both panes.
    CodeEdit* m_activeEdit = m_edit;
    QSplitter* m_split = nullptr;
    FindBar* m_findBar = nullptr; // find/replace inside the loaded script
    LuaHighlighter* m_highlighter = nullptr;
    QCompleter* m_completer = nullptr;
    QTimer* m_recheck = nullptr; // debounces the cross-check while typing

    model::XdbObject* m_root = nullptr;
    std::filesystem::path m_addonRoot;
    std::vector<std::filesystem::path> m_paths;
    std::optional<Index> m_prepared;
    QSet<QString> m_diskAssignedNames; // SetName literals across all scripts on disk
    bool m_loading = false;
    bool m_temporary = false;
    int m_currentIndex = -1; // file the buffer holds (combo may already point elsewhere)
    // How the buffer is decoded and encoded back -- the rules themselves live in
    // io/lua_text.h, shared with the global search's replace so the two cannot
    // disagree about what a file is. The raw bytes are kept so the toolbar
    // switch can re-decode without re-reading; the endings and the BOM are what
    // a save puts back.
    io::LuaEncoding m_enc = io::LuaEncoding::Utf8;
    QByteArray m_rawBytes; // file bytes as read (BOM stripped), for re-decode
    io::LineEndings m_endings = io::LineEndings::Lf;
    io::ByteOrderMark m_bom = io::ByteOrderMark::Absent;
    int m_loadRevision = 0; // document revision right after load — the
                            // trailing-whitespace strip only touches lines
                            // edited past this point
    int m_saveRevision = 0; // …and right after the last write: between the two
                            // is a change already on disk (a green gutter bar)
    QMenu* m_scriptMenu = nullptr;          // Edit ▸ Script — every text action
    QStringList m_todoKeywords{};           // Options ▸ Editor; empty = scan off
    // Where the last edit happened, so Ctrl+Shift+Backspace can go back to it
    // after any amount of reading elsewhere.
    QString m_lastEditFile{};
    int m_lastEditLine = 0;                 // 1-based, 0 = nothing edited yet this session
    // Session bookmarks of the files not in the buffer, by path. Not by list
    // index: the list is rebuilt for every addon (and every reload), and an
    // index would hand one file's marks to whichever file took its place.
    QHash<QString, QList<int>> m_fileBookmarks;

    // Optional lua-language-server integration: real diagnostics, completion
    // and hover when the server is installed (Options ▸ General overrides the
    // binary; absence = the built-in features carry on alone).
    LspClient* m_lsp = nullptr;
    // Completion vocabulary: (word, LSP CompletionItemKind) of the API cards
    // and the addon's widget names; LSP items merge in front on each reply.
    std::vector<std::pair<QString, int>> m_baseEntries;
    std::vector<LspClient::CompletionItem> m_lspItems; // last reply (raw kept
                                                       // for resolve)
    bool m_popupAfterLsp = false; // a '.'/':' trigger awaits the item list
    std::vector<LspClient::SymbolInfo> m_documentSymbols; // locator "@" cache
    // Parameter hints: a floating label above the call being typed. Lives
    // until Esc, a null server reply, or the cursor leaving the line;
    // cursor moves inside the line re-query the active parameter.
    QLabel* m_signatureTip = nullptr;
    QTimer* m_signatureRefresh = nullptr;
    int m_signatureBlock = -1;
    void hideSignatureTip();
    void showSignatureTip(const LspClient::SignatureHelp& help);
    // The active document's last diagnostics — the code-action context.
    std::vector<LspClient::Diagnostic> m_activeDiags;

    // Navigation history (Alt+Left/Right): spots the caret jumped away
    // from, as (file index, block number). Recording is suppressed while a
    // back/forward move is itself running.
    struct NavSpot {
        int fileIndex = -1;
        int line = 0; // 0-based block number
    };
    std::vector<NavSpot> m_navBack;
    std::vector<NavSpot> m_navForward;
    bool m_navigating = false;
    void recordNavSpot();
    // False when the edited buffer could not be saved on the way (selectFile).
    [[nodiscard]] bool goToSpot(const NavSpot& spot);

    // Ctrl+Tab: most-recently-used file order; quick repeated presses walk
    // deeper into the list, the pause commits the chosen file to the front.
    std::vector<int> m_mru; // file indices, most recent first
    int m_mruPos = 0;       // position while walking
    bool m_mruWalking = false;
    QTimer* m_mruCommit = nullptr;
    // The quick-fix bulb: a timer so a walk through the file does not ask the
    // server about every line it passes, and a flag telling the reply whether
    // a person asked for the menu or the timer asked for the bulb.
    QTimer* m_actionProbe = nullptr;
    enum class ActionAsk : std::uint8_t { Menu, Bulb };
    ActionAsk m_actionAsk = ActionAsk::Menu;
    int m_bulbLine = 0;                    // 1-based line the bulb is on, 0 = none
    // A quick-fix menu is on screen. exec() is modal, and the reply to a probe
    // that crossed a Ctrl+. must not nest a second menu inside the first.
    bool m_actionMenuOpen = false;
    QHash<int, QString> m_nameAnnotations; // name-check EOL notes
    QHash<int, QString> m_lspAnnotations;  // LSP EOL notes (merged with above)
    QHash<int, QString> m_hintAnnotations; // inlay hints, aggregated per line
    QHash<int, QString> m_costAnnotations; // the run's profile, per defining line
    QHash<int, QString> m_valueAnnotations; // the stopped frame's locals
    QPoint m_hoverGlobalPos;               // where to show the LSP hover tooltip
    HoverArbiter m_hover;                  // which hover answer is shown
    int m_hoverSerial = 0;                 // the hover the server was asked about
    DebugHoverSource m_debugHover;
    // The pinned values of every script, parented to the editor's viewport.
    // Kept for all files rather than the open one: stepping walks between
    // files, and a pin that a step away deleted would have to be put back by
    // hand on the way home.
    std::vector<PinnedValue*> m_pins;
    // Ask the hover source again -- one reading per stop -- and put each pin
    // beside its line, hiding the ones whose line is another file's, folded or
    // scrolled away.
    void refreshPins();
    void layoutPins();
    void applyAnnotations();
    // Refill the completer model: LSP items first (icons, insertText,
    // snippet flag), then the base vocabulary minus duplicates.
    void rebuildCompletionModel();
    // A script's 0-based line, trimmed — the buffer for the current file,
    // the disk for the rest (the Usages context column).
    [[nodiscard]] QString lineText(const QString& absPath, int line) const;
    // Stage server changes to UTF-8 files as a batch, then apply one undoable
    // edit block to the current buffer on successful commit.
    struct ApplyStats {
        int files = 0;
        int edits = 0;
    };
    void applyWorkspaceEdit(LspClient::WorkspaceEdit edit,
                            std::function<QString(const ApplyStats&)> summary,
                            const LspClient::EditReply& reply = {});
};

} // namespace aoui::app
