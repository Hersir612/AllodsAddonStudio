// The script editor widget: Lua-context classification, auto-paired
// brackets/quotes (insert / step-over / backspace-pair / surround-selection,
// suppressed inside strings and comments) and occurrence highlighting.

#include <cstddef>

#include <QAbstractItemModel>
#include <QAction>
#include <QCompleter>
#include <QImage>
#include <QLabel>
#include <QPalette>
#include <QPointer>
#include <QSignalSpy>
#include <QToolButton>
#include <QtTest/QtTest>

#include "app/CodeEdit.h"
#include "app/camel_case.h"
#include "app/completion_rows.h"
#include "app/PinnedValue.h"
#include "app/LuaHighlighter.h"
#include "app/breakpoint_look.h"
#include "app/debug_annotations.h"
#include "app/hover_arbiter.h"
#include "app/script_check.h"
#include "app/snippets.h"
#include "emu/debugger.h"

using namespace aoui::app;
namespace emu = aoui::emu; // the frames and values the annotation cases build

namespace {

class TestCodeEdit : public QObject {
    Q_OBJECT

private slots:
    void theCompletionRowsAreTheModel();
    void luaContext();
    void pairInsert();
    void stepOver();
    void backspacePair();
    void surroundSelection();
    void noPairInStringOrComment();
    void occurrences();
    void luaLexicalHighlight();
    void foldingRegions();
    void bracketMatch();
    void snippetExpands();
    void snippetParse();
    void snippetMirrorsAndDefaults();
    void sharedDocumentViews();
    void trailingWhitespaceOnEditedLinesOnly();
    void bookmarksCycle();
    void enterAutoIndents();
    void multiCursorTyping();
    void aBreakpointRidesTheTextItWasPutOn();
    void aBreakpointDiesWithItsLine();
    void bookmarksRideTheTextToo();
    void loadingAnotherFileDropsTheMarksQuietly();
    void identifierAtFindsDottedNames();
    void annotationsForAFrameLandOnDeclarationLines();
    void theArbiterDropsALateLowerAnswer();
    void breakpointLooksArePaintedApart();
    void aDraggedDotReportsFromAndTo();
    void aPinnedValueKeepsWhatItLastHeard();
    void nextOccurrenceSelectsTheWordThenItsTwins();
    void typingReplacesEverySelection();
    void mergedCursorsCollapseToOne();
    void cursorsAtLineEnds();
    void moveLinesSwapsAndStopsAtTheEdge();
    void copyLinesDown();
    void joinLinesTrimsIndent();
    void deleteLinesAtTheLastLine();
    void sortLinesIsStable();
    void toggleCommentAddsRemovesAndAlignsToMinIndent();
    void toggleCommentWithTwoCursors();
    void camelCaseStopsAtHumpsDigitsAndUnderscores();
    void camelCaseWalksTheKeyboard();
    void changedLineMarksFollowSaveRevision();
    void zoomFollowsTheKeysAndReportsItself();
    void ctrlDBelongsToTheTextNotTheCanvas();
    void theQuickFixBulbHasItsOwnColumn();
};

// The completion popup's rows are plain structs and the model is a view of
// them: each role CodeEdit and the popup read comes straight off the row, a
// word of the editor's own vocabulary has nothing to resolve and no tooltip,
// and the completer still matches by prefix as it did over item objects.
void TestCodeEdit::theCompletionRowsAreTheModel() {
    QCompleter completer;
    completer.setModel(makeCompletionModel({{.icon = {},
                                             .label = QStringLiteral("GetChildChecked"),
                                             .insertText = QStringLiteral("GetChildChecked($1)"),
                                             .toolTip = QStringLiteral("from the server"),
                                             .resolveIndex = 0,
                                             .snippet = true},
                                            {.icon = {}, .label = QStringLiteral("GetName")}},
                                           &completer));
    const QPointer<QAbstractItemModel> model = completer.model();
    QCOMPARE(model->rowCount(), 2);
    const QModelIndex served = model->index(0, 0);
    QCOMPARE(served.data(Qt::DisplayRole).toString(), QStringLiteral("GetChildChecked"));
    QCOMPARE(served.data(Qt::EditRole).toString(), QStringLiteral("GetChildChecked"));
    QCOMPARE(served.data(CodeEdit::kInsertTextRole).toString(),
             QStringLiteral("GetChildChecked($1)"));
    QCOMPARE(served.data(CodeEdit::kSnippetRole).toBool(), true);
    QCOMPARE(served.data(CodeEdit::kResolveIndexRole).toInt(), 0);
    QCOMPARE(served.data(Qt::ToolTipRole).toString(), QStringLiteral("from the server"));
    const QModelIndex own = model->index(1, 0);
    QCOMPARE(own.data(CodeEdit::kResolveIndexRole).toInt(), -1);
    QCOMPARE(own.data(CodeEdit::kSnippetRole).toBool(), false);
    QVERIFY(own.data(CodeEdit::kInsertTextRole).toString().isEmpty());
    QVERIFY(!own.data(Qt::ToolTipRole).isValid());

    completer.setCompletionPrefix(QStringLiteral("GetN"));
    QCOMPARE(completer.completionCount(), 1);
    QCOMPARE(completer.currentCompletion(), QStringLiteral("GetName"));

    // A new reply replaces the model, and the old one does not pile up.
    completer.setModel(makeCompletionModel({}, &completer));
    QVERIFY(model.isNull());
    QCOMPARE(completer.model()->rowCount(), 0);
}

void TestCodeEdit::luaContext() {
    using script::LuaContext;
    const QString src = QStringLiteral("local a = 'str' -- comment\nlocal b = [[long]]\n");
    QCOMPARE(script::luaContextAt(src, 0), LuaContext::Code);
    QCOMPARE(script::luaContextAt(src, 12), LuaContext::String);  // inside 'str'
    QCOMPARE(script::luaContextAt(src, 15), LuaContext::Code);    // right after it
    QCOMPARE(script::luaContextAt(src, 20), LuaContext::Comment); // inside the comment
    QCOMPARE(script::luaContextAt(src, src.indexOf(QStringLiteral("long")) + 1),
             LuaContext::String); // inside the long bracket
    // Unterminated constructs extend to EOF.
    QCOMPARE(script::luaContextAt(QStringLiteral("x = 'abc"), 8), LuaContext::String);
    QCOMPARE(script::luaContextAt(QStringLiteral("--[[ note"), 7), LuaContext::Comment);
}

void TestCodeEdit::pairInsert() {
    CodeEdit edit;
    QTest::keyClicks(&edit, QStringLiteral("("));
    QCOMPARE(edit.toPlainText(), QStringLiteral("()"));
    QCOMPARE(edit.textCursor().position(), 1);

    QTest::keyClicks(&edit, QStringLiteral("'"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("('')"));
    QCOMPARE(edit.textCursor().position(), 2);
}

void TestCodeEdit::stepOver() {
    CodeEdit edit;
    QTest::keyClicks(&edit, QStringLiteral("(")); // auto-pairs
    QTest::keyClicks(&edit, QStringLiteral(")")); // steps over the existing one
    QCOMPARE(edit.toPlainText(), QStringLiteral("()"));
    QCOMPARE(edit.textCursor().position(), 2);

    QTest::keyClicks(&edit, QStringLiteral("'")); // pairs
    QTest::keyClicks(&edit, QStringLiteral("'")); // steps over
    QCOMPARE(edit.toPlainText(), QStringLiteral("()''"));
    QCOMPARE(edit.textCursor().position(), 4);
}

void TestCodeEdit::backspacePair() {
    CodeEdit edit;
    QTest::keyClicks(&edit, QStringLiteral("{"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("{}"));
    QTest::keyClick(&edit, Qt::Key_Backspace);
    QCOMPARE(edit.toPlainText(), QString());
}

void TestCodeEdit::surroundSelection() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("name"));
    QTextCursor tc = edit.textCursor();
    tc.setPosition(0);
    tc.setPosition(4, QTextCursor::KeepAnchor);
    edit.setTextCursor(tc);

    QTest::keyClicks(&edit, QStringLiteral("'"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("'name'"));
    QCOMPARE(edit.textCursor().selectedText(), QStringLiteral("name")); // still selected

    QTest::keyClicks(&edit, QStringLiteral("(")); // chained wrap of the kept selection
    QCOMPARE(edit.toPlainText(), QStringLiteral("'(name)'"));
}

void TestCodeEdit::noPairInStringOrComment() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("s = 'ab'"));
    QTextCursor tc = edit.textCursor();
    tc.setPosition(6); // between a and b, inside the string
    edit.setTextCursor(tc);
    QTest::keyClicks(&edit, QStringLiteral("("));
    QCOMPARE(edit.toPlainText(), QStringLiteral("s = 'a(b'")); // bare char, no pair

    edit.setPlainText(QStringLiteral("-- note "));
    tc = edit.textCursor();
    tc.movePosition(QTextCursor::End);
    edit.setTextCursor(tc);
    QTest::keyClicks(&edit, QStringLiteral("'"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("-- note '"));
}

void TestCodeEdit::occurrences() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("foo bar foo\nfoo"));

    QTextCursor tc = edit.textCursor();
    tc.setPosition(0);
    tc.setPosition(3, QTextCursor::KeepAnchor); // select "foo"
    edit.setTextCursor(tc);
    QTRY_COMPARE(edit.extraSelections().size(), 3); // waits out the debounce

    tc.setPosition(4);
    tc.setPosition(7, QTextCursor::KeepAnchor); // "bar": a lone occurrence
    edit.setTextCursor(tc);
    QTRY_COMPARE(edit.extraSelections().size(), 0); // no wash for a unique word
}

void TestCodeEdit::luaLexicalHighlight() {
    // The bundled lua.xml loads from the qrc and produces lexical formats.
    CodeEdit edit;
    auto* hl = new LuaHighlighter(edit.document());
    edit.setPlainText(QStringLiteral("local s = 'text' -- note\n"));
    hl->rehighlight();
    const auto formats = edit.document()->firstBlock().layout()->formats();
    QVERIFY(!formats.isEmpty()); // keyword/string/comment ranges arrived
}

void TestCodeEdit::foldingRegions() {
    CodeEdit edit;
    auto* hl = new LuaHighlighter(edit.document());
    edit.setFoldingSource(hl);
    edit.setPlainText(
        QStringLiteral("function f()\n  local x = 1\n  return x\nend\nprint(1)\n"));
    hl->rehighlight();

    const QTextDocument* doc = edit.document();
    QVERIFY(hl->startsFoldingRegion(doc->firstBlock()));
    QCOMPARE(hl->findFoldingRegionEnd(doc->firstBlock()).blockNumber(), 3); // 'end'

    edit.toggleFold(doc->firstBlock()); // collapse: the body and 'end' hide
    QVERIFY(!doc->findBlockByNumber(1).isVisible());
    QVERIFY(!doc->findBlockByNumber(3).isVisible());
    QVERIFY(doc->findBlockByNumber(4).isVisible()); // code after the region stays

    edit.toggleFold(doc->firstBlock()); // expand back
    QVERIFY(doc->findBlockByNumber(1).isVisible());
    QVERIFY(doc->findBlockByNumber(3).isVisible());
}

void TestCodeEdit::bracketMatch() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("call(arg[2])"));
    QTextCursor tc = edit.textCursor();
    tc.setPosition(5); // just past '(' — the pair (4, 11) lights up
    edit.setTextCursor(tc);
    QCOMPARE(edit.extraSelections().size(), 2);
    QCOMPARE(edit.extraSelections().at(0).cursor.selectionStart(), 4);
    QCOMPARE(edit.extraSelections().at(1).cursor.selectionStart(), 11);

    edit.setPlainText(QStringLiteral("s = '(text'"));
    tc = edit.textCursor();
    tc.setPosition(6); // the '(' lives inside a string: no match attempt
    edit.setTextCursor(tc);
    QCOMPARE(edit.extraSelections().size(), 0);
}

void TestCodeEdit::snippetExpands() {
    CodeEdit edit;
    QTest::keyClicks(&edit, QStringLiteral("func"));
    QTest::keyClick(&edit, Qt::Key_Tab);
    QCOMPARE(edit.toPlainText(), QStringLiteral("function ()\n\t\nend"));
    QCOMPARE(edit.textCursor().position(), 9); // $1: the name spot
    QVERIFY(edit.inSnippetSession());

    QTest::keyClicks(&edit, QStringLiteral("Update"));
    QTest::keyClick(&edit, Qt::Key_Tab); // $2: inside the parens
    QCOMPARE(edit.textCursor().position(), 16);
    QTest::keyClick(&edit, Qt::Key_Tab); // $0: the body line
    QCOMPARE(edit.textCursor().blockNumber(), 1);
    QVERIFY(!edit.inSnippetSession());
    QCOMPARE(edit.toPlainText(), QStringLiteral("function Update()\n\t\nend"));

    // Tab on a non-keyword stays a plain tab.
    edit.setPlainText(QStringLiteral("foo"));
    QTextCursor tc = edit.textCursor();
    tc.movePosition(QTextCursor::End);
    edit.setTextCursor(tc);
    QTest::keyClick(&edit, Qt::Key_Tab);
    QCOMPARE(edit.toPlainText(), QStringLiteral("foo\t"));
}

void TestCodeEdit::snippetParse() {
    using namespace snippets;
    const ParsedSnippet p =
        parseSnippetBody(QStringLiteral("local $1 = ${2:value} -- \\$cost$0"));
    QCOMPARE(p.text, QStringLiteral("local  = value -- $cost"));
    QCOMPARE(int(p.stops.size()), 3);
    QCOMPARE(p.stops.at(0).index, 1);
    QCOMPARE(p.stops.at(0).offset, 6);
    QCOMPARE(p.stops.at(1).index, 2);
    QCOMPARE(p.stops.at(1).offset, 9);
    QCOMPARE(p.stops.at(1).length, 5);
    QCOMPARE(p.stops.at(2).index, 0);
    QCOMPARE(p.stops.at(2).offset, 23);

    // Grouping: index order with the exit last; mirrors share a group.
    const ParsedSnippet m = parseSnippetBody(QStringLiteral("$2 $1 $0 $1"));
    const auto groups = groupSnippetStops(m);
    QCOMPARE(int(groups.size()), 3);
    QCOMPARE(groups.at(0).front().index, 1);
    QCOMPARE(int(groups.at(0).size()), 2);
    QCOMPARE(groups.at(1).front().index, 2);
    QCOMPARE(groups.at(2).front().index, 0);

    // Malformed markers stay literal.
    QCOMPARE(parseSnippetBody(QStringLiteral("cost $x ${y}")).text,
             QStringLiteral("cost $x ${y}"));
}

void TestCodeEdit::snippetMirrorsAndDefaults() {
    CodeEdit edit;
    // Mirrored $1: both occurrences type together via the multi-cursor.
    edit.insertSnippet(QStringLiteral("local $1 = require(\"$1\")$0"));
    QVERIFY(edit.inSnippetSession());
    QVERIFY(edit.hasExtraCursors());
    QTest::keyClicks(&edit, QStringLiteral("mod"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("local mod = require(\"mod\")"));
    QTest::keyClick(&edit, Qt::Key_Tab); // exit at $0 (the end)
    QVERIFY(!edit.inSnippetSession());
    QVERIFY(!edit.hasExtraCursors());
    QCOMPARE(edit.textCursor().position(), edit.toPlainText().size());

    // ${n:default}: the default is inserted and selected for type-over.
    edit.setPlainText(QString());
    edit.insertSnippet(QStringLiteral("for ${1:i} = 1, $2 do\nend"));
    QCOMPARE(edit.textCursor().selectedText(), QStringLiteral("i"));
    QTest::keyClicks(&edit, QStringLiteral("idx"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("for idx = 1,  do\nend"));

    // Esc keeps the text but ends the session.
    QTest::keyClick(&edit, Qt::Key_Escape);
    QVERIFY(!edit.inSnippetSession());
    QCOMPARE(edit.toPlainText(), QStringLiteral("for idx = 1,  do\nend"));
}

// The editor split: two CodeEdits over one document — edits appear in both,
// undo is document-level, cursors stay independent.
void TestCodeEdit::sharedDocumentViews() {
    CodeEdit primary;
    primary.setPlainText(QStringLiteral("line one\nline two"));
    CodeEdit secondary;
    secondary.setDocument(primary.document());

    primary.setTextCursor(QTextCursor(primary.document()->firstBlock()));
    QTextCursor tc(secondary.document()->findBlockByNumber(1));
    tc.movePosition(QTextCursor::EndOfBlock);
    secondary.setTextCursor(tc);
    QCOMPARE(primary.textCursor().blockNumber(), 0); // cursors independent
    QCOMPARE(secondary.textCursor().blockNumber(), 1);

    QTest::keyClicks(&secondary, QStringLiteral("!"));
    QCOMPARE(primary.toPlainText(), QStringLiteral("line one\nline two!"));

    primary.undo(); // undo is document-level, whichever view runs it
    QCOMPARE(secondary.toPlainText(), QStringLiteral("line one\nline two"));
}

void TestCodeEdit::trailingWhitespaceOnEditedLinesOnly() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("keep   \nedit"));
    const int baseline = edit.document()->revision();
    QTextCursor tc(edit.document()->findBlockByNumber(1));
    tc.movePosition(QTextCursor::EndOfBlock);
    edit.setTextCursor(tc);
    QTest::keyClicks(&edit, QStringLiteral("x   "));
    QCOMPARE(edit.textForSave(baseline), QStringLiteral("keep   \neditx"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("keep   \neditx   "));
    edit.stripTrailingWhitespace(baseline);
    // The untouched first line keeps its bytes; the edited one is stripped.
    QCOMPARE(edit.toPlainText(), QStringLiteral("keep   \neditx"));
}

void TestCodeEdit::bookmarksCycle() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("a\nb\nc\n"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(0)));
    edit.toggleBookmark();
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(2)));
    edit.toggleBookmark();
    QCOMPARE(edit.bookmarks(), (QList<int>{0, 2}));

    edit.gotoBookmark(+1); // from line 2: wraps around to 0
    QCOMPARE(edit.textCursor().blockNumber(), 0);
    edit.gotoBookmark(+1);
    QCOMPARE(edit.textCursor().blockNumber(), 2);
    edit.toggleBookmark(); // clears line 2
    QCOMPARE(edit.bookmarks(), (QList<int>{0}));
}

void TestCodeEdit::enterAutoIndents() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("\tif x then"));
    QTextCursor tc = edit.textCursor();
    tc.movePosition(QTextCursor::End);
    edit.setTextCursor(tc);
    QTest::keyClick(&edit, Qt::Key_Return);
    // One level deeper + the closer on its own line, cursor on the body line.
    QCOMPARE(edit.toPlainText(), QStringLiteral("\tif x then\n\t\t\n\tend"));
    QCOMPARE(edit.textCursor().blockNumber(), 1);

    // A block that already has a deeper body must not get a second closer.
    edit.setPlainText(QStringLiteral("if x then\n\tprint(1)\nend"));
    tc = edit.textCursor();
    tc.setPosition(edit.document()->findBlockByNumber(0).position() + 9); // line end
    edit.setTextCursor(tc);
    QTest::keyClick(&edit, Qt::Key_Return);
    QCOMPARE(edit.toPlainText(),
             QStringLiteral("if x then\n\t\n\tprint(1)\nend"));

    // Inside a string the opener spelling means nothing: plain indented newline.
    edit.setPlainText(QStringLiteral("\ts = 'x then"));
    tc = edit.textCursor();
    tc.movePosition(QTextCursor::End);
    edit.setTextCursor(tc);
    QTest::keyClick(&edit, Qt::Key_Return);
    QCOMPARE(edit.toPlainText(), QStringLiteral("\ts = 'x then\n\t"));
}

void TestCodeEdit::multiCursorTyping() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("aa\nbb\ncc"));
    // Primary at the end of line 0, extra points at the ends of lines 1 & 2.
    QTextCursor tc(edit.document()->findBlockByNumber(0));
    tc.movePosition(QTextCursor::EndOfBlock);
    edit.setTextCursor(tc);
    for (const int line : {1, 2}) {
        QTextCursor extra(edit.document()->findBlockByNumber(line));
        extra.movePosition(QTextCursor::EndOfBlock);
        edit.addExtraCursor(extra);
    }
    QVERIFY(edit.hasExtraCursors());

    QTest::keyClicks(&edit, QStringLiteral("X"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("aaX\nbbX\nccX"));
    QTest::keyClick(&edit, Qt::Key_Backspace);
    QTest::keyClick(&edit, Qt::Key_Backspace);
    QCOMPARE(edit.toPlainText(), QStringLiteral("a\nb\nc"));

    // One undo block per multi-edit: a single undo reverts all points.
    edit.undo();
    QCOMPARE(edit.toPlainText(), QStringLiteral("aa\nbb\ncc"));

    QTest::keyClick(&edit, Qt::Key_Escape);
    QVERIFY(!edit.hasExtraCursors());
    QTest::keyClicks(&edit, QStringLiteral("Y")); // back to single-point typing
    QCOMPARE(edit.toPlainText(), QStringLiteral("aaY\nbb\ncc"));
}

// A breakpoint is put on CODE, not on a line number: inserting above it must
// carry it down, and the window has to hear about it, because the condition and
// the logpoint it carries belong to that breakpoint and not to line 5.
void TestCodeEdit::aBreakpointRidesTheTextItWasPutOn() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree\nfour\nfive\n"));
    edit.setBreakpointLines({4});
    QSignalSpy moved(&edit, &CodeEdit::breakpointsMoved);

    QTextCursor cursor(edit.document()->findBlockByNumber(0));
    cursor.insertText(QStringLiteral("zero\nminus\n")); // two lines above it

    QCOMPARE(moved.size(), 1);
    QCOMPARE(moved.front().at(0).value<QList<int>>(), (QList<int>{4}));
    QCOMPARE(moved.front().at(1).value<QList<int>>(), (QList<int>{6}));
    // And the line it now points at is still the line it was put on.
    QCOMPARE(edit.document()->findBlockByNumber(5).text(), QStringLiteral("four"));
}

void TestCodeEdit::aBreakpointDiesWithItsLine() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree\n"));
    edit.setBreakpointLines({1, 2});
    QSignalSpy moved(&edit, &CodeEdit::breakpointsMoved);

    // Both marks land on the same line once the text between them is gone; the
    // first keeps it and the second is reported as retired rather than silently
    // merged into it.
    QTextCursor cursor(edit.document()->findBlockByNumber(0));
    cursor.setPosition(edit.document()->findBlockByNumber(1).position() + 3,
                       QTextCursor::KeepAnchor);
    cursor.removeSelectedText();

    QCOMPARE(moved.size(), 1);
    QCOMPARE(moved.front().at(0).value<QList<int>>(), (QList<int>{2}));
    QCOMPARE(moved.front().at(1).value<QList<int>>(), (QList<int>{0})); // gone
}

void TestCodeEdit::bookmarksRideTheTextToo() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("a\nb\nc\n"));
    edit.setBookmarks({2}); // block numbers, as this API has always spoken

    QTextCursor cursor(edit.document()->findBlockByNumber(0));
    cursor.insertText(QStringLiteral("new\n"));
    // Quietly: nobody outside owns a bookmark, so there is no signal -- but it
    // must not be left behind on the line its text has left.
    QCOMPARE(edit.bookmarks(), (QList<int>{3}));
}

void TestCodeEdit::loadingAnotherFileDropsTheMarksQuietly() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree\n"));
    edit.setBreakpointLines({2});
    const QSignalSpy moved(&edit, &CodeEdit::breakpointsMoved);

    // The buffer is shared between files: replacing the whole text is a
    // different file, not an edit. Reporting "everything moved to line 1" here
    // would let opening a script rewrite the breakpoints of another one.
    edit.setPlainText(QStringLiteral("completely\nother\ntext\n"));
    QCOMPARE(moved.size(), 0);
}

void TestCodeEdit::identifierAtFindsDottedNames() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("local x = avatar.GetId()\n"));
    QCOMPARE(edit.identifierAt(0, 6), QStringLiteral("x"));
    QCOMPARE(edit.identifierAt(0, 14), QStringLiteral("avatar.GetId"));
    QCOMPARE(edit.identifierAt(0, 10), QStringLiteral("avatar.GetId")); // its first char
    QCOMPARE(edit.identifierAt(0, 8), QString());                       // on the '='
    QCOMPARE(edit.identifierAt(0, 200), QString());                     // past the end
    QCOMPARE(edit.identifierAt(5, 0), QString());                       // no such line
}

void TestCodeEdit::annotationsForAFrameLandOnDeclarationLines() {
    // A frame's locals are written where they were declared -- the parameter
    // on the function line, the `local` on its own, the loop variable on the
    // `for` -- and a local the text never declares lands on the stop line
    // rather than nowhere.
    emu::StackFrame frame;
    frame.definedLine = 1;
    frame.line = 4;
    const auto local = [](const char* name, const char* value) {
        emu::Variable out;
        out.name = name;
        out.type = "number";
        out.value = value;
        return out;
    };
    frame.locals = {local("n", "3"), local("total", "6"), local("i", "2"), local("(ghost)", "0")};
    const QStringList lines = {QStringLiteral("local function f(n)"),
                               QStringLiteral("  local total = 0"),
                               QStringLiteral("  for i = 1, n do"),
                               QStringLiteral("    total = total + i"), QStringLiteral("  end")};
    const QHash<int, QString> notes =
        debugValueAnnotations(frame, lines, [](const emu::Variable& value) {
            return QString::fromStdString(value.value);
        });
    QCOMPARE(notes.value(0), QStringLiteral("n = 3"));
    QCOMPARE(notes.value(1), QStringLiteral("total = 6"));
    QCOMPARE(notes.value(2), QStringLiteral("i = 2"));
    QCOMPARE(notes.value(3), QStringLiteral("(ghost) = 0"));
    QVERIFY(!notes.contains(4));
    // No line to stop on, no notes.
    const emu::StackFrame nowhere{};
    QVERIFY(debugValueAnnotations(nowhere, lines, [](const emu::Variable&) {
                return QString();
            }).isEmpty());
}

void TestCodeEdit::theArbiterDropsALateLowerAnswer() {
    HoverArbiter arbiter;
    const int first = arbiter.begin();
    QVERIFY(arbiter.accept(first, HoverPriority::Debugger));
    QVERIFY(!arbiter.accept(first, HoverPriority::Tooltip));  // outranked
    QVERIFY(!arbiter.accept(first, HoverPriority::Debugger)); // already shown
    const int second = arbiter.begin();
    QVERIFY(!arbiter.accept(first, HoverPriority::Tooltip)); // stale: an earlier hover
    QVERIFY(arbiter.accept(second, HoverPriority::Tooltip));
    QVERIFY(arbiter.accept(second, HoverPriority::Diagnostic)); // higher, later: replaces
    QVERIFY(!arbiter.accept(second, HoverPriority::Tooltip));
}

void TestCodeEdit::breakpointLooksArePaintedApart() {
    // Two dots in the gutter, one armed and one switched off, must not look the
    // same: the armed one is filled red at its centre, the disabled one is a
    // ring with the gutter's own background inside it.
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree\n"));
    edit.resize(400, 160);
    edit.show();
    edit.setBreakpointMarks({BreakpointMark{.line = 1, .look = BreakpointLook::Plain},
                             BreakpointMark{.line = 2, .look = BreakpointLook::Disabled}});
    const QImage image = edit.grab().toImage();
    QVERIFY(!image.isNull());
    const auto centreY = [&edit](int block) {
        const QRect rect = edit.cursorRect(QTextCursor(edit.document()->findBlockByNumber(block)));
        return edit.viewport()->mapTo(&edit, rect.center()).y();
    };
    const auto isRed = [](QColor c) { return c.red() > 150 && c.green() < 110 && c.blue() < 110; };
    // The dot sits in the strip left of the numbers; its centre is the reddest
    // column of the armed line.
    int dotX = -1;
    for (int x = 0; x < edit.lineAreaWidth() / 2 && dotX < 0; ++x)
        if (isRed(image.pixelColor(x, centreY(0))))
            dotX = x + 3; // a little inside the dot, off its edge
    QVERIFY2(dotX >= 0, "the armed breakpoint paints red somewhere in the strip");
    QVERIFY(isRed(image.pixelColor(dotX, centreY(0))));
    QVERIFY(
        !isRed(image.pixelColor(dotX, centreY(1)))); // hollow: the ring is grey, the middle bare
    QVERIFY(!isRed(image.pixelColor(dotX, centreY(2)))); // no breakpoint at all
}

// A breakpoint put on the wrong line used to mean two clicks and a retyped
// condition. Dragging its dot carries the whole breakpoint, and the widget
// reports the pair the way a moved line does -- so the window's one mover
// serves both. The gestures that are NOT a move stay what they were.
void TestCodeEdit::aDraggedDotReportsFromAndTo() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree\nfour\nfive\n"));
    edit.resize(400, 220);
    edit.show();
    edit.setBreakpointLines({2, 5});
    auto* const gutter = edit.findChild<QWidget*>(QStringLiteral("lineNumberArea"));
    QVERIFY(gutter != nullptr);
    // The gutter shares the viewport's rows, which is what its painter walks.
    const auto rowY = [&edit](int block) {
        return edit.cursorRect(QTextCursor(edit.document()->findBlockByNumber(block))).center().y();
    };
    constexpr int kOnTheDot = 4; // inside the dot strip, whatever the font

    const QSignalSpy moved(&edit, &CodeEdit::breakpointsMoved);
    const QSignalSpy toggled(&edit, &CodeEdit::breakpointToggled);
    const QPoint at2(kOnTheDot, rowY(1));
    const QPoint at4(kOnTheDot, rowY(3));
    QTest::mousePress(gutter, Qt::LeftButton, {}, at2);
    QTest::mouseMove(gutter, at4);
    QTest::mouseRelease(gutter, Qt::LeftButton, {}, at4);
    QCOMPARE(moved.count(), 1);
    QCOMPARE(moved.at(0).at(0).value<QList<int>>(), QList<int>{2});
    QCOMPARE(moved.at(0).at(1).value<QList<int>>(), QList<int>{4});
    QVERIFY2(toggled.isEmpty(), "a drag is not a click: it must not disarm what it moves");

    // The mark itself travelled, so the next drag starts where the dot is now.
    const QPoint at1(kOnTheDot, rowY(0));
    QTest::mousePress(gutter, Qt::LeftButton, {}, at4);
    QTest::mouseMove(gutter, at1);
    QTest::mouseRelease(gutter, Qt::LeftButton, {}, at1);
    QCOMPARE(moved.count(), 2);
    QCOMPARE(moved.at(1).at(0).value<QList<int>>(), QList<int>{4});
    QCOMPARE(moved.at(1).at(1).value<QList<int>>(), QList<int>{1});

    // Onto a line that already carries one: refused, because merging two
    // breakpoints would have to pick whose condition survives.
    const QPoint at5(kOnTheDot, rowY(4));
    QTest::mousePress(gutter, Qt::LeftButton, {}, at1);
    QTest::mouseMove(gutter, at5);
    QTest::mouseRelease(gutter, Qt::LeftButton, {}, at5);
    QCOMPARE(moved.count(), 2);
    QVERIFY(toggled.isEmpty());

    // The right button is the breakpoint's menu, and Qt hands the widget that
    // press too: without a guard the menu would open over a breakpoint its own
    // click had just removed.
    QTest::mousePress(gutter, Qt::RightButton, {}, at1);
    QTest::mouseRelease(gutter, Qt::RightButton, {}, at1);
    QVERIFY2(toggled.isEmpty(), "a right-click on the dot strip must not arm or disarm anything");

    // And a press that never travelled is still the click that turns a
    // breakpoint off -- the gesture people have been using all along.
    QTest::mousePress(gutter, Qt::LeftButton, {}, at1);
    QTest::mouseRelease(gutter, Qt::LeftButton, {}, at1);
    QCOMPARE(moved.count(), 2);
    QCOMPARE(toggled.count(), 1);
    QCOMPARE(toggled.at(0).at(0).toInt(), 1);
}

// A tooltip answers "what is this now" and then leaves; stepping asks "what is
// this becoming". A pinned value stays, and when the run moves on it keeps the
// last answer dimmed rather than going blank -- an empty box would say less
// than the number that was true a moment ago.
void TestCodeEdit::aPinnedValueKeepsWhatItLastHeard() {
    PinnedValue pin(QStringLiteral("/addon/Main.lua"), 4, QStringLiteral("avatar"), nullptr);
    QCOMPARE(pin.line(), 4);
    QCOMPARE(pin.identifier(), QStringLiteral("avatar"));
    QCOMPARE(pin.text(), QStringLiteral("avatar")); // the name, until a stop answers
    QVERIFY(!pin.isStale());

    pin.setValue(QStringLiteral("avatar = 42  (number)"), PinnedValue::Freshness::Fresh);
    QCOMPARE(pin.text(), QStringLiteral("avatar = 42  (number)"));
    QVERIFY(!pin.isStale());
    const auto* const shown = pin.findChild<QLabel*>(QStringLiteral("pinnedValueText"));
    QVERIFY(shown != nullptr);
    QCOMPARE(shown->palette().color(QPalette::WindowText).alpha(), 255);

    // The run resumed: nothing new to say, and the old answer is marked as old.
    pin.setValue({}, PinnedValue::Freshness::Stale);
    QCOMPARE(pin.text(), QStringLiteral("avatar = 42  (number)"));
    QVERIFY(pin.isStale());
    QVERIFY2(shown->palette().color(QPalette::WindowText).alpha() < 255,
             "a value the run has moved past has to LOOK different from a live one");

    const QSignalSpy unpinned(&pin, &PinnedValue::unpinned);
    auto* const close = pin.findChild<QToolButton*>(QStringLiteral("pinnedValueClose"));
    QVERIFY(close != nullptr);
    close->click();
    QCOMPARE(unpinned.count(), 1);
}

// --- the second wave of editor keys: multi-cursor, line operations, camel
// case, and what the gutter and the zoom do with them.

void TestCodeEdit::nextOccurrenceSelectsTheWordThenItsTwins() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("local total = 0\ntotal = total + 1\nreturn totals\n"));
    QTextCursor tc(edit.document()->findBlockByNumber(0));
    tc.setPosition(edit.document()->findBlockByNumber(0).position() + 8); // inside "total"
    edit.setTextCursor(tc);

    edit.addNextOccurrence(); // the first press only selects the word
    QCOMPARE(edit.textCursor().selectedText(), QStringLiteral("total"));
    QVERIFY(!edit.hasExtraCursors());

    edit.addNextOccurrence();
    QCOMPARE(edit.allCursors().size(), std::size_t{2});
    edit.addNextOccurrence();
    QCOMPARE(edit.allCursors().size(), std::size_t{3});
    // "totals" is not an occurrence of "total": the first selection was a
    // whole word, so the search stays whole-word.
    for (const QTextCursor& c : edit.allCursors())
        QCOMPARE(c.selectedText(), QStringLiteral("total"));
    // Every one of the three is taken; a fourth press finds nothing new.
    edit.addNextOccurrence();
    QCOMPARE(edit.allCursors().size(), std::size_t{3});
}

void TestCodeEdit::typingReplacesEverySelection() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("total = 1\ntotal = 2\n"));
    QTextCursor tc(edit.document()->findBlockByNumber(0));
    tc.setPosition(2);
    edit.setTextCursor(tc);
    edit.addNextOccurrence(); // select "total"
    edit.addNextOccurrence(); // and the one on the next line
    QCOMPARE(edit.allCursors().size(), std::size_t{2});
    // One key replaces BOTH selections, and one undo takes both back -- the
    // whole multi-cursor edit is a single step, not one step per point.
    QTest::keyClick(&edit, Qt::Key_S);
    QCOMPARE(edit.toPlainText(), QStringLiteral("s = 1\ns = 2\n"));
    edit.undo();
    QCOMPARE(edit.toPlainText(), QStringLiteral("total = 1\ntotal = 2\n"));
}

void TestCodeEdit::mergedCursorsCollapseToOne() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("ab\n"));
    QTextCursor primary(edit.document());
    primary.setPosition(0);
    edit.setTextCursor(primary);
    QTextCursor second(edit.document());
    second.setPosition(1);
    edit.addExtraCursor(second);
    QCOMPARE(edit.allCursors().size(), std::size_t{2});
    // Both walk right; the one on 1 lands where the other already is.
    QTest::keyClick(&edit, Qt::Key_Right);
    QCOMPARE(edit.allCursors().size(), std::size_t{2});
    QTest::keyClick(&edit, Qt::Key_End);
    QCOMPARE(edit.allCursors().size(), std::size_t{1});
    QVERIFY(!edit.hasExtraCursors());
}

void TestCodeEdit::cursorsAtLineEnds() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree\nfour\n"));
    QTextCursor tc(edit.document());
    tc.setPosition(1);
    tc.setPosition(edit.document()->findBlockByNumber(2).position() + 2, QTextCursor::KeepAnchor);
    edit.setTextCursor(tc);
    edit.cursorsAtLineEnds();
    QCOMPARE(edit.allCursors().size(), std::size_t{3});
    QTest::keyClicks(&edit, QStringLiteral(";"));
    QCOMPARE(edit.toPlainText(), QStringLiteral("one;\ntwo;\nthree;\nfour\n"));
}

void TestCodeEdit::moveLinesSwapsAndStopsAtTheEdge() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree\n"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(1)));
    edit.moveLines(-1);
    QCOMPARE(edit.toPlainText(), QStringLiteral("two\none\nthree\n"));
    QCOMPARE(edit.textCursor().blockNumber(), 0); // the caret went with its line
    edit.moveLines(-1);
    QCOMPARE(edit.toPlainText(), QStringLiteral("two\none\nthree\n")); // the top is the top

    // Downwards, including into the last line, which carries no newline.
    edit.moveLines(+1);
    QCOMPARE(edit.toPlainText(), QStringLiteral("one\ntwo\nthree\n"));

    // A selection over two lines moves as one block and stays selected.
    QTextCursor two(edit.document()->findBlockByNumber(0));
    two.setPosition(edit.document()->findBlockByNumber(1).position() + 1, QTextCursor::KeepAnchor);
    edit.setTextCursor(two);
    edit.moveLines(+1);
    QCOMPARE(edit.toPlainText(), QStringLiteral("three\none\ntwo\n"));
    QVERIFY(edit.textCursor().hasSelection());
}

void TestCodeEdit::copyLinesDown() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("alpha\nbeta\n"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(0)));
    edit.copyLines(+1);
    QCOMPARE(edit.toPlainText(), QStringLiteral("alpha\nalpha\nbeta\n"));
    edit.copyLines(-1);
    QCOMPARE(edit.toPlainText(), QStringLiteral("alpha\nalpha\nalpha\nbeta\n"));
    // With nothing selected, "duplicate" means the line -- the same operation.
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(3)));
    edit.duplicateSelection();
    QCOMPARE(edit.toPlainText(), QStringLiteral("alpha\nalpha\nalpha\nbeta\nbeta\n"));
}

void TestCodeEdit::joinLinesTrimsIndent() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("local a = 1   \n    local b = 2\nlocal c = 3\n"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(0)));
    edit.joinLines();
    QCOMPARE(edit.toPlainText(), QStringLiteral("local a = 1 local b = 2\nlocal c = 3\n"));
    // A selection over three lines collapses into one.
    QTextCursor all(edit.document()->findBlockByNumber(0));
    all.setPosition(edit.document()->findBlockByNumber(2).position(), QTextCursor::KeepAnchor);
    edit.setTextCursor(all);
    edit.joinLines();
    QCOMPARE(edit.toPlainText(), QStringLiteral("local a = 1 local b = 2 local c = 3\n"));
}

void TestCodeEdit::deleteLinesAtTheLastLine() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("one\ntwo\nthree"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(2)));
    edit.deleteLines();
    QCOMPARE(edit.toPlainText(), QStringLiteral("one\ntwo"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(0)));
    edit.deleteLines();
    QCOMPARE(edit.toPlainText(), QStringLiteral("two"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(0)));
    edit.deleteLines();
    QCOMPARE(edit.toPlainText(), QString());
}

void TestCodeEdit::sortLinesIsStable() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("pear\napple\npear\nfig\n"));
    QTextCursor tc(edit.document()->findBlockByNumber(0));
    tc.setPosition(edit.document()->findBlockByNumber(3).position() + 3, QTextCursor::KeepAnchor);
    edit.setTextCursor(tc);
    edit.sortLines();
    QCOMPARE(edit.toPlainText(), QStringLiteral("apple\nfig\npear\npear\n"));
    // One line is already sorted, and sorting it must not touch the text.
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(1)));
    edit.sortLines();
    QCOMPARE(edit.toPlainText(), QStringLiteral("apple\nfig\npear\npear\n"));
}

void TestCodeEdit::toggleCommentAddsRemovesAndAlignsToMinIndent() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("  local a = 1\n      local b = 2\n\n  local c = 3\n"));
    QTextCursor tc(edit.document()->findBlockByNumber(0));
    tc.setPosition(edit.document()->findBlockByNumber(3).position() + 3, QTextCursor::KeepAnchor);
    edit.setTextCursor(tc);
    edit.toggleComment();
    // Every marker sits at the shallowest indent of the group, and the blank
    // line is left alone.
    QCOMPARE(edit.toPlainText(),
             QStringLiteral("  -- local a = 1\n  --     local b = 2\n\n  -- local c = 3\n"));
    edit.toggleComment();
    QCOMPARE(edit.toPlainText(),
             QStringLiteral("  local a = 1\n      local b = 2\n\n  local c = 3\n"));
}

void TestCodeEdit::toggleCommentWithTwoCursors() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("first\nsecond\nthird\n"));
    edit.setTextCursor(QTextCursor(edit.document()->findBlockByNumber(0)));
    edit.addExtraCursor(QTextCursor(edit.document()->findBlockByNumber(2)));
    edit.toggleComment();
    QCOMPARE(edit.toPlainText(), QStringLiteral("-- first\nsecond\n-- third\n"));
    edit.toggleComment();
    QCOMPARE(edit.toPlainText(), QStringLiteral("first\nsecond\nthird\n"));
}

void TestCodeEdit::camelCaseStopsAtHumpsDigitsAndUnderscores() {
    using namespace aoui::app::camel;
    const QString ident = QStringLiteral("fooBarBaz");
    QCOMPARE(nextHump(ident, 0), 3);
    QCOMPARE(nextHump(ident, 3), 6);
    QCOMPARE(nextHump(ident, 6), 9);
    QCOMPARE(prevHump(ident, 9), 6);
    QCOMPARE(prevHump(ident, 6), 3);
    QCOMPARE(prevHump(ident, 3), 0);

    const QString snake = QStringLiteral("snake_case_x");
    QCOMPARE(nextHump(snake, 0), 6); // past the underscore, onto the word
    QCOMPARE(nextHump(snake, 6), 11);
    QCOMPARE(prevHump(snake, 12), 11);
    QCOMPARE(prevHump(snake, 11), 6);

    // A digit belongs to the word it follows: the hump is at the N.
    QCOMPARE(nextHump(QStringLiteral("v2Name"), 0), 2);
    // A run of capitals gives its last letter to the lower-case word.
    QCOMPARE(nextHump(QStringLiteral("HTMLParser"), 0), 4);
    QCOMPARE(prevHump(QStringLiteral("HTMLParser"), 10), 4);
    // Cyrillic is ordinary text here -- cp1251 files arrive decoded.
    const QString cyr = QStringLiteral("мойТекстТут");
    QCOMPARE(nextHump(cyr, 0), 3);
    QCOMPARE(nextHump(cyr, 3), 8);
    QCOMPARE(prevHump(cyr, 11), 8);
}

void TestCodeEdit::camelCaseWalksTheKeyboard() {
    CodeEdit edit;
    edit.setCamelCaseNavigation(true);
    edit.setPlainText(QStringLiteral("GetChildChecked\n"));
    QTextCursor tc(edit.document());
    tc.setPosition(0);
    edit.setTextCursor(tc);
    QTest::keyClick(&edit, Qt::Key_Right, Qt::ControlModifier);
    QCOMPARE(edit.textCursor().position(), 3);
    QTest::keyClick(&edit, Qt::Key_Right, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(edit.textCursor().selectedText(), QStringLiteral("Child"));
    QTest::keyClick(&edit, Qt::Key_Left, Qt::ControlModifier);
    QCOMPARE(edit.textCursor().position(), 3);
    // Ctrl+Backspace eats one hump, not the whole word.
    QTest::keyClick(&edit, Qt::Key_Delete, Qt::ControlModifier);
    QCOMPARE(edit.document()->findBlockByNumber(0).text(), QStringLiteral("GetChecked"));

    // Switched off, Qt's own word step takes over and eats the lot.
    edit.setCamelCaseNavigation(false);
    tc.setPosition(0);
    edit.setTextCursor(tc);
    QTest::keyClick(&edit, Qt::Key_Right, Qt::ControlModifier);
    QCOMPARE(edit.textCursor().position(), 10);
}

void TestCodeEdit::changedLineMarksFollowSaveRevision() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("alpha\nbeta\ngamma\n"));
    edit.resize(400, 160);
    edit.show();
    edit.setShowChangedLines(true);
    const int loaded = edit.document()->revision();
    edit.setChangeBaselines(loaded, loaded);
    const auto rowY = [&edit](int block) {
        const QRect rect = edit.cursorRect(QTextCursor(edit.document()->findBlockByNumber(block)));
        return edit.viewport()->mapTo(&edit, rect.center()).y();
    };
    // The bar is the only COLOUR in the dot strip -- everything else there is
    // grey -- so the test looks for colour rather than for a column number.
    const QColor bare(Qt::transparent);
    const auto barAt = [&](int block) {
        const QImage image = edit.grab().toImage();
        for (int x = 0; x < edit.lineAreaWidth() / 2; ++x) {
            const QColor at = image.pixelColor(x, rowY(block));
            if (at.red() != at.green() || at.green() != at.blue())
                return at;
        }
        return bare;
    };
    QCOMPARE(barAt(0), bare); // nothing edited yet: no bars anywhere
    QCOMPARE(barAt(1), bare);

    QTextCursor tc(edit.document()->findBlockByNumber(1));
    tc.movePosition(QTextCursor::EndOfBlock);
    edit.setTextCursor(tc);
    QTest::keyClicks(&edit, QStringLiteral("!"));
    const QColor unsaved = barAt(1);
    QVERIFY2(unsaved != bare, "an edited line has to be marked in the gutter");
    QVERIFY(unsaved.red() > unsaved.blue() && unsaved.green() > unsaved.blue()); // amber
    QCOMPARE(barAt(0), bare);

    // Written out: the same line keeps a bar, in the other colour.
    edit.setChangeBaselines(loaded, edit.document()->revision());
    const QColor saved = barAt(1);
    QVERIFY2(saved != bare, "a line changed this session stays marked after the save");
    QVERIFY2(saved != unsaved, "saved and unsaved changes must not look the same");
    QCOMPARE_GT(saved.green(), saved.red()); // green

    edit.setShowChangedLines(false);
    QCOMPARE(barAt(1), bare);
}

void TestCodeEdit::zoomFollowsTheKeysAndReportsItself() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("local a = 1\n"));
    const int base = edit.font().pointSize();
    const QSignalSpy zoomed(&edit, &CodeEdit::fontDeltaChanged);
    QTest::keyClick(&edit, Qt::Key_Equal, Qt::ControlModifier);
    QTest::keyClick(&edit, Qt::Key_Equal, Qt::ControlModifier);
    QCOMPARE(edit.fontDelta(), 2);
    QCOMPARE(edit.font().pointSize(), base + 2);
    QTest::keyClick(&edit, Qt::Key_Minus, Qt::ControlModifier);
    QCOMPARE(edit.fontDelta(), 1);
    QTest::keyClick(&edit, Qt::Key_0, Qt::ControlModifier);
    QCOMPARE(edit.fontDelta(), 0);
    QCOMPARE(edit.font().pointSize(), base);
    // Four changes, four reports: the owner mirrors them onto the other view.
    QCOMPARE(zoomed.count(), 4);
    QCOMPARE(zoomed.at(3).at(0).toInt(), 0);
}

void TestCodeEdit::ctrlDBelongsToTheTextNotTheCanvas() {
    // The window's "Duplicate Widget" carries Ctrl+D too, and Qt fires NEITHER
    // of two shortcuts that match at once -- so the editor has to take the key
    // before the shortcut map sees it.
    QWidget host;
    auto* duplicate = new QAction(&host);
    duplicate->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    duplicate->setShortcutContext(Qt::WindowShortcut);
    host.addAction(duplicate);
    auto* edit = new CodeEdit(&host);
    edit->setPlainText(QStringLiteral("total = total + 1\n"));
    host.resize(400, 200);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    edit->setFocus();
    QTextCursor tc(edit->document());
    tc.setPosition(2);
    edit->setTextCursor(tc);

    const QSignalSpy duplicated(duplicate, &QAction::triggered);
    QTest::keyClick(host.windowHandle(), Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(edit->textCursor().selectedText(), QStringLiteral("total"));
    QTest::keyClick(host.windowHandle(), Qt::Key_D, Qt::ControlModifier);
    QVERIFY(edit->hasExtraCursors());
    QVERIFY2(duplicated.isEmpty(), "Ctrl+D in the text must not reach the canvas action");
}

void TestCodeEdit::theQuickFixBulbHasItsOwnColumn() {
    CodeEdit edit;
    edit.setPlainText(QStringLiteral("local unused = 1\nreturn 2\n"));
    edit.resize(400, 160);
    edit.show();
    const int bareGutter = edit.lineAreaWidth();

    // Without a language server there is nothing to light, and the column does
    // not take room it would never use.
    edit.setActionMarker(2);
    QCOMPARE(edit.actionMarker(), 2);
    QCOMPARE(edit.lineAreaWidth(), bareGutter);

    edit.setActionStripVisible(true);
    QVERIFY2(edit.lineAreaWidth() > bareGutter, "the bulb needs a column of its own");
    const auto rowY = [&edit](int block) {
        const QRect rect = edit.cursorRect(QTextCursor(edit.document()->findBlockByNumber(block)));
        return edit.viewport()->mapTo(&edit, rect.center()).y();
    };
    const auto bulbOn = [&](int block) {
        const QImage image = edit.grab().toImage();
        for (int x = 0; x < edit.lineAreaWidth(); ++x) {
            const QColor at = image.pixelColor(x, rowY(block));
            if (at.red() > 200 && at.green() > 150 && at.blue() < 130)
                return true; // amber, and nothing else in the gutter is
        }
        return false;
    };
    QVERIFY(bulbOn(1));
    QVERIFY(!bulbOn(0));

    // Clicking it is Ctrl+. on that line; clicking an unlit line says nothing.
    auto* const gutter = edit.findChild<QWidget*>(QStringLiteral("lineNumberArea"));
    QVERIFY(gutter != nullptr);
    const QSignalSpy clicked(&edit, &CodeEdit::codeActionMarkerClicked);
    const int bulbX = 14 + 6; // inside the bulb column, past the dot strip
    QTest::mouseClick(gutter, Qt::LeftButton, {}, QPoint(bulbX, rowY(0)));
    QVERIFY(clicked.isEmpty());
    QTest::mouseClick(gutter, Qt::LeftButton, {}, QPoint(bulbX, rowY(1)));
    QCOMPARE(clicked.count(), 1);
    QCOMPARE(clicked.at(0).at(0).toInt(), 2);

    // The strip going away takes the bulb with it: no server, no answer.
    edit.setActionStripVisible(false);
    QCOMPARE(edit.actionMarker(), 0);
    QCOMPARE(edit.lineAreaWidth(), bareGutter);
}

} // namespace

QTEST_MAIN(TestCodeEdit)
#include "test_codeedit.moc"
