#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <QColor>
#include <QHash>
#include <QList>
#include <QPlainTextEdit>
#include <QSet>
#include <QString>
#include <QTextEdit>

#include <highlightscrollbarcontroller.h>

#include "app/breakpoint_look.h"
#include "base/contracts.h"

class QCompleter;
class QMenu;
class QTimer;

namespace KSyntaxHighlighting {
class SyntaxHighlighter;
}

namespace aoui::app {

// The Scripts dock's editor widget: QPlainTextEdit + line numbers, API/widget
// completion, F1 help, auto-paired brackets/quotes (Lua-aware — never inside
// strings or comments), all-occurrences highlighting of the selected word,
// and a scrollbar overview strip (the vendored Qt Creator controller).
class CodeEdit : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit CodeEdit(QWidget* parent = nullptr);

    // Roles the completion model may carry per item (the popup shows
    // DisplayRole; insertion prefers these when present).
    static constexpr int kInsertTextRole = Qt::UserRole + 1;
    static constexpr int kSnippetRole = Qt::UserRole + 2;    // bool: LSP snippet body
    static constexpr int kResolveIndexRole = Qt::UserRole + 3; // int: LSP item index

    void setCompleter(QCompleter* completer);

    // Open the popup for the segment after the last '.'/':' — the LSP items
    // just merged into the model are scoped to that context.
    void popupCompletions();

    // The folding provider: the document's KSyntaxHighlighting highlighter.
    // The gutter then paints fold markers; clicking one collapses/expands
    // the region (its blocks toggle visibility).
    void setFoldingSource(KSyntaxHighlighting::SyntaxHighlighter* highlighter);
    void toggleFold(const QTextBlock& startBlock);

    // Replace one category of scrollbar overview marks (positions are block
    // numbers — the vertical scrollbar of a non-wrapping QPlainTextEdit works
    // in those units). Categories are independent layers: diagnostics stay
    // put while occurrence marks come and go.
    void setScrollMarks(const QString& category, std::span<const int> lines, QColor color,
                        qtc::Highlight::Priority priority);

    // Grey inline notes painted after the line's text (block number → note);
    // the script editor feeds it its diagnostics.
    void setLineAnnotations(QHash<int, QString> annotations);

    // Session bookmarks (Ctrl+M toggles, F4/Shift+F4 cycle): dots in the
    // gutter + scrollbar marks. Line numbers are not tracked across edits.
    void toggleBookmark();
    void gotoBookmark(int direction);
    [[nodiscard]] QList<int> bookmarks() const;
    void setBookmarks(const QList<int>& lines);

    // Strip trailing whitespace, but only from blocks edited since
    // `baselineRevision` (QTextBlock::revision) — saves stay diff-clean.
    [[nodiscard]] QString textForSave(int baselineRevision) const;
    void stripTrailingWhitespace(int baselineRevision);

    // Ctrl+Alt+V: paste from the clipboard ring; repeated presses cycle the
    // last pasted text through the history (10 entries, fed by any copy).
    void pasteFromRing();

    // Multi-cursor: extra cursors beside the primary one (Alt+click toggles
    // one; Ctrl+D grows the set by occurrence; snippets add them for mirrored
    // placeholders). Each point carries its own selection, so typing replaces
    // at every one of them; typed text, Backspace, Delete, the arrow/Home/End
    // moves (with Shift) and copy/paste apply at every point in one undo
    // block, and points that meet are merged. Esc collapses back to the
    // primary. Deliberately NOT implemented: block (column) selection.
    void addExtraCursor(const QTextCursor& cursor);
    void clearExtraCursors();
    [[nodiscard]] bool hasExtraCursors() const { return !m_extraCursors.empty(); }
    // Every cursor, primary first, in document order after that.
    [[nodiscard]] std::vector<QTextCursor> allCursors() const;

    // Ctrl+D: with no selection, select the word under the cursor; with one,
    // add the next occurrence of it as another cursor (wrapping at the end).
    // Whole-word only when the FIRST selection was a whole word -- growing a
    // selection of `Get` must not skip `GetChild`.
    void addNextOccurrence();
    // Alt+Shift+I: one cursor at the end of every line the selection touches.
    void cursorsAtLineEnds();

    // Line operations. Each acts on the lines every cursor touches, merged,
    // in one undo block; at the document's edge the range that cannot move is
    // simply left alone.
    void moveLines(int delta); // Ctrl+Shift+Up/Down
    void copyLines(int delta); // Ctrl+Alt+Up/Down
    void duplicateSelection(); // Ctrl+Alt+D: the selection, or the line
    void joinLines();          // Ctrl+J: pull the next line up, one space
    void deleteLines();        // Ctrl+Shift+K
    void sortLines();          // Alt+Shift+S: stable, case-sensitive
    enum class TextCase : std::uint8_t { Upper, Lower };
    void changeCase(TextCase to); // Alt+Shift+U / Alt+U
    // Ctrl+/: comment the touched lines with `--` at the shallowest indent
    // among them, or uncomment when every non-empty one already is.
    void toggleComment();

    // Display settings (the Options ▸ Editor page). Off by default is the
    // state the widget starts in; the editor pushes the stored values in.
    void setHighlightCurrentLine(bool on);
    void setShowWhitespace(bool on);
    // A hairline down the given column, 0 for none.
    void setRightMargin(int column);
    // Amber/green bars in the gutter for lines edited since the file was
    // loaded, `on` off leaves the strip empty.
    void setShowChangedLines(bool on);
    // The two document revisions the bars are measured against: at load, and
    // at the last save (a line changed after the save is amber, one changed
    // before it green).
    void setChangeBaselines(int loadRevision, int saveRevision);
    // Ctrl+= / Ctrl+- / Ctrl+0 / Ctrl+wheel: points added to the base font.
    void setFontDelta(int delta);
    [[nodiscard]] int fontDelta() const { return m_fontDelta; }
    // Ctrl+Left/Right stop inside identifiers (camel_case.h) when on.
    void setCamelCaseNavigation(bool on) { m_camelCase = on; }

    // The quick-fix bulb. Its own column in the gutter, and the column only
    // exists while something can answer: without a language server there are
    // no quick fixes, and an empty strip would be 12 px of nothing.
    void setActionStripVisible(bool on);
    // Light the bulb on this 1-based line (0 puts it out). Any edit puts it
    // out too: the answer was about the text as it was.
    void setActionMarker(int line);
    [[nodiscard]] int actionMarker() const { return m_actionLine; }

    // The dotted identifier AROUND the cursor (F1 help, references label).
    [[nodiscard]] QString symbolUnderCursor() const;

    // Insert a snippet body at the cursor and start its tab-stop session:
    // $1..$9 stops (equal indices mirror via multi-cursor when the stop has
    // no default), ${n:default} pre-filled and selected, $0 the Tab exit.
    // Newlines continue the insertion line's indent. See app/snippets.h.
    void insertSnippet(const QString& body);
    [[nodiscard]] bool inSnippetSession() const { return !m_snippetGroups.empty(); }

    // Validator findings as colored bars on the gutter's left edge
    // (block number → severity 1=error, 2=warning).
    void setGutterMarks(QHash<int, int> marks);

    // Replace the occurrence wash with semantic ranges (an LSP
    // documentHighlight reply): (line, startCol, endCol) triples. The local
    // word scan stays the instant fallback; this refines it when it lands.
    struct OccurrenceSpan {
        int line = 0;
        int startCol = 0;
        int endCol = 0;
    };
    void applyExternalOccurrences(const std::vector<OccurrenceSpan>& spans);

    // Every hit of the find bar's pattern, as a third highlight layer beside
    // the occurrence wash and the bracket pair (an empty span list clears it).
    // Independent on purpose: a search must not evict the wash it happens to
    // overlap, nor be evicted by it.
    void setSearchHighlights(const std::vector<OccurrenceSpan>& spans);

    // Debugger breakpoints on this file's lines (1-based), painted as red dots
    // in a strip of their own left of the numbers, and mirrored to the
    // scrollbar. Held by the window rather than here: they belong to the run,
    // outlive the file being closed, and this widget only draws them.
    void setBreakpointLines(const QList<int>& lines);
    // The same, with a look per line (breakpoint_look.h).
    void setBreakpointMarks(const std::vector<BreakpointMark>& marks);
    // Mirror marks between views of the same document without reporting
    // an edit or a second movement to the debugger.
    void mirrorDebuggerMarks(const CodeEdit& other);
    // Carry one dot from one 1-based line to another -- what a drag along the
    // gutter's strip does. Refused, quietly, when the line it starts on has no
    // breakpoint or the line it ends on already has one; otherwise the mark
    // moves and breakpointsMoved() reports the pair.
    void moveBreakpointMark(int from, int to);
    // The dotted identifier around a (0-based line, character) position, or
    // an empty string -- what a hover asks about.
    [[nodiscard]] QString identifierAt(int line, int character) const;
    // Where the run is stopped in THIS file, or 0. A fourth independent
    // highlight layer beside the occurrence wash, the bracket pair and the
    // search hits -- independent for the same reason they are: none of them
    // may evict another it happens to overlap.
    void setExecutionLine(int line);

    [[nodiscard]] int lineAreaWidth() const;
    // How much of it the bulb's column takes (0 when there is none).
    [[nodiscard]] int actionStripWidth() const;

signals:
    // The gutter's breakpoint strip was clicked on this 1-based line.
    void breakpointToggled(int line);
    // The quick-fix bulb in the gutter was clicked, on this 1-based line.
    void codeActionMarkerClicked(int line);
    // Right-click on the gutter's breakpoint strip, at this 1-based line: the
    // menu belongs to whoever owns the breakpoints, not to the widget drawing
    // their dots.
    void breakpointMenuRequested(int line, const QPoint& globalPos);
    // The text under armed breakpoints moved, so the breakpoints moved with it:
    // `was` and `now` are the same length and read as pairs, and a 0 in `now`
    // means that line is gone. PAIRS rather than a new list, because a
    // breakpoint carries a condition and a logpoint, and a list would hand them
    // to whichever breakpoint happened to sort into that slot.
    void breakpointsMoved(const QList<int>& was, const QList<int>& now);
    void helpKey(const QString& symbol); // F1 with the identifier under the cursor
    // The completion popup is being shown at this position — an LSP client
    // may fetch context-aware items and merge them into the model.
    void completionContext(int line, int character);
    // A member-access trigger character ('.' or ':') was just typed: an LSP
    // client may fetch the member list and call popupCompletions().
    void completionTriggered(int line, int character, const QString& triggerChar);
    // F12 / Ctrl+click: jump to the symbol's definition at this position.
    void definitionRequested(int line, int character);
    // Shift+F12: list the symbol's references.
    void referencesRequested(int line, int character);
    // '(' or ',' typed in code, or Ctrl+Shift+Space: parameter hints wanted.
    void signatureTriggered(int line, int character);
    // Ctrl+Shift+R / context menu: rename the symbol at this position.
    void renameSymbolRequested(int line, int character);
    // Ctrl+. — quick fixes at the cursor.
    void codeActionRequested(int line, int character);
    // Ctrl+Alt+F — reformat the document (or the selection).
    void formatRequested();
    // Esc pressed with no snippet session / extra cursors to consume it.
    void escapePressed();
    // The zoom changed from here (Ctrl+wheel or Ctrl+=/-/0): the owner mirrors
    // it onto the other view of the same document and persists it.
    void fontDeltaChanged(int delta);
    // Mouse rests over the text (tooltip event): line/character + screen pos.
    void hoverRequested(int line, int character, const QPoint& globalPos);
    // A word-like selection was just occurrence-scanned locally; an LSP
    // client may refine via applyExternalOccurrences().
    void occurrencesContext(int line, int character);
    // The context menu is about to open at this 1-based line and 0-based
    // character: the owner may append what it knows and the widget does not
    // (the file's own actions, and what the identifier under the mouse holds).
    void contextMenuBuilding(QMenu* menu, int line, int character);

protected:
    void resizeEvent(QResizeEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void paintEvent(QPaintEvent* e) override; // + line annotations + extra carets
    void mousePressEvent(QMouseEvent* e) override; // Alt+click: extra cursor
    void wheelEvent(QWheelEvent* e) override;      // Ctrl+wheel: zoom, shared
    void contextMenuEvent(QContextMenuEvent* e) override; // + navigation actions
    bool event(QEvent* e) override;           // tooltip → hoverRequested

private:
    class LineNumberArea;

    // A gutter mark that rides the text. A QTextCursor moves itself when lines
    // are inserted or removed above it; a block number cannot, and a breakpoint
    // left behind by the code it was put on is worse than no breakpoint at all.
    // The block-number sets further down are DERIVED from these -- the painter
    // wants a set, and rebuilding it is cheaper than teaching it cursors.
    struct RidingMark {
        QTextCursor cursor;
        int line = 0; // 1-based, as last reported to the owner
        BreakpointLook look = BreakpointLook::Plain; // breakpoints only
    };

    [[nodiscard]] QString completionPrefix() const;
    // The part of completionPrefix() after the last '.' — what popup entries
    // are matched against (LSP items name bare members).
    [[nodiscard]] QString lastSegmentPrefix() const;
    void insertCompletion(const QModelIndex& index);
    void updateLineAreaWidth();
    void updateLineArea(const QRect& rect, int dy);
    // The marks the given 1-based lines name, as cursors on this document.
    [[nodiscard]] std::vector<RidingMark> marksFor(const QList<int>& lines);
    // The text changed: every riding mark reports where it is now, and the
    // breakpoints say so out loud. Cheap when nothing is marked, which is the
    // common case -- it leaves before touching the document.
    void trackMarkDrift(int position, int charsRemoved, int charsAdded);
    // Rebuild the derived sets (and the scrollbar strips) from the marks.
    void refreshRidingMarks();
    // Bracket/quote pairing for one key press; true when fully handled.
    [[nodiscard]] bool handleAutoPair(const QKeyEvent& e);
    // Tab on a snippet keyword expands its template; true when handled.
    [[nodiscard]] bool handleSnippet(const QKeyEvent& e);
    // Tab/Backtab/Esc while a snippet session is live; true when handled.
    [[nodiscard]] bool handleSnippetSessionKey(const QKeyEvent& e);
    void activateSnippetGroup(std::size_t index) AOUI_PRE(index < m_snippetGroups.size());
    // Where the caret is left when a snippet session ends: where it is, or at
    // the snippet's exit point ($0).
    enum class SnippetEnd : std::uint8_t { CaretStays, CaretToExit };
    void endSnippetSession(SnippetEnd end);
    // Typing/deleting/moving with extra cursors active; true when handled.
    [[nodiscard]] bool handleMultiCursorKey(const QKeyEvent& e);
    // Ctrl+Left/Right (with Shift, and the Ctrl+Backspace/Delete pair) walking
    // humps instead of words; true when handled.
    [[nodiscard]] bool handleCamelCaseKey(const QKeyEvent& e);
    // Run `edit` on the primary and on every extra point, in one undo block,
    // then merge the points that met.
    void applyAtEveryCursor(std::function_ref<void(QTextCursor&)> edit);
    // Sort the extra points, drop the ones that coincide with (or are swallowed
    // by) another, and repaint their selections.
    void mergeCursors();
    // The selections of the extra points, as their own highlight layer --
    // QPlainTextEdit paints only the primary's.
    void refreshMultiSelections();
    // The line ranges the cursors cover (0-based, inclusive), merged and in
    // document order: what a line operation actually works on.
    struct LineSpan {
        int first = 0;
        int last = 0;
    };
    [[nodiscard]] std::vector<LineSpan> cursorLineSpans() const;
    // The word around `cursor`, as a selection; unchanged when it sits on
    // something that is not a word.
    [[nodiscard]] static QTextCursor wordSelection(QTextCursor cursor);
    // Enter continues the current indent; after a block opener it indents
    // one level deeper and closes the block when nothing below does.
    [[nodiscard]] bool handleAutoIndent(const QKeyEvent& e);
    // Rebuild the caret's row as its own (lowest) highlight layer.
    void updateCurrentLine();
    // Re-highlight every occurrence of the selected word (debounced).
    void updateOccurrences();
    // Highlight the bracket pair at the cursor (on every cursor move).
    void updateBracketMatch();
    void applyExtraSelections(); // occurrences + bracket pair + search combined
    // The two highlight washes are one loop with two colours; `alpha` is how
    // much of the text's own background survives under it.
    static constexpr int kOccurrenceAlpha = 70;
    static constexpr int kSearchAlpha = 90;
    struct Wash {
        QList<QTextEdit::ExtraSelection> selections;
        std::vector<int> lines; // block numbers, for the scrollbar strip
    };
    [[nodiscard]] Wash washFor(const std::vector<OccurrenceSpan>& spans, QColor colour,
                               int alpha) const;
    void refreshBookmarkMarks();

    QCompleter* m_completer = nullptr;
    LineNumberArea* m_lineArea = nullptr;
    QTimer* m_occurrenceTimer = nullptr; // selection changes are frequent while dragging
    KSyntaxHighlighting::SyntaxHighlighter* m_folding = nullptr; // fold-region provider
    qtc::HighlightScrollBarController m_scrollMarks; // scrollbar overview strip
    QList<QTextEdit::ExtraSelection> m_occurrenceSelections;
    QList<QTextEdit::ExtraSelection> m_bracketSelections;
    QList<QTextEdit::ExtraSelection> m_searchSelections;
    QList<QTextEdit::ExtraSelection> m_executionSelections;
    QHash<int, QString> m_annotations; // block number → grey EOL note
    QHash<int, int> m_gutterMarks;     // block number → severity (validator)
    std::vector<RidingMark> m_breakMarks;
    std::vector<RidingMark> m_bookmarkMarks;
    bool m_syncingMarks = false;       // guard: our own refill is not drift
    QSet<int> m_bookmarks;             // block numbers
    QSet<int> m_breakpoints;           // block numbers, as the window armed them
    QHash<int, BreakpointLook> m_breakLooks; // block number → how its dot is drawn
    int m_executionBlock = -1;         // block the run is stopped on, or -1
    std::vector<QTextCursor> m_extraCursors; // QTextCursor self-adjusts on edits
    // Live snippet session: Tab-ordered stop groups (each cursor selects its
    // default text; equal-index bare stops mirror) + the $0 exit cursor.
    std::vector<std::vector<QTextCursor>> m_snippetGroups;
    std::size_t m_snippetActive = 0;
    QTextCursor m_snippetExit;
    QList<QTextEdit::ExtraSelection> m_multiSelections; // the extra points' own
    QList<QTextEdit::ExtraSelection> m_currentLine;     // the caret's row, tinted
    bool m_highlightCurrentLine = false;
    bool m_showChangedLines = false;
    bool m_camelCase = false;
    bool m_actionStrip = false;        // is the bulb's column in the gutter?
    int m_actionLine = 0;              // 1-based line the bulb is on, 0 = none
    int m_rightMargin = 0;             // column of the hairline, 0 = none
    int m_fontDelta = 0;               // points added to the base font by zoom
    int m_basePointSize = 0;           // the font size the widget started with
    int m_loadRevision = 0;            // change bars: the file as it was loaded…
    int m_saveRevision = 0;            // …and as it was last written out
    QStringList m_clipRing;            // most recent clipboard texts, newest first
    int m_ringIndex = -1;              // entry currently pasted by the ring
    int m_ringStart = -1;              // where the ring paste landed…
    int m_ringLength = 0;              // …and how long it is (for cycling)

    friend class LineNumberArea; // paints bookmarks/folds off the private state
};

} // namespace aoui::app
