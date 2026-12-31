#include "app/CodeEdit.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <syntaxhighlighter.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QCompleter>
#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStringList>
#include <QTextBlock>
#include <QTimer>
#include <QWheelEvent>

#include "app/breakpoint_look.h"
#include "app/camel_case.h"
#include "app/script_check.h"
#include "app/snippets.h"
#include "base/contracts.h"
#include "highlightscrollbarcontroller.h"

namespace aoui::app {

namespace {

constexpr int kMinCompletionPrefix = 3;  // chars before the popup offers
constexpr std::chrono::milliseconds kOccurrenceDebounce{150};
constexpr int kMaxOccurrenceWord = 64;   // selections longer than this aren't a "word"
constexpr int kFoldStripWidth = 14;      // gutter zone for the fold markers
// Gutter zone for the debugger's breakpoint dots, on the far left where every
// editor puts them. Clicking inside it arms or disarms a breakpoint.
constexpr int kBreakStripWidth = 14;
// The quick-fix bulb's column, between the dots and the numbers. Present only
// while a language server can answer (setActionStripVisible).
constexpr int kActionStripWidth = 12;
// The change bars share the dot strip's inner edge -- the dots are drawn round
// its centre and leave these two columns free, so the gutter keeps its width.
constexpr int kChangeStripWidth = 2;

[[nodiscard]] QChar closingFor(QChar open) {
    switch (open.unicode()) {
    case u'(': return u')';
    case u'[': return u']';
    case u'{': return u'}';
    case u'"': return u'"';
    case u'\'': return u'\'';
    default: return {};
    }
}

[[nodiscard]] bool isOpener(QChar c) {
    return c == u'(' || c == u'[' || c == u'{';
}

[[nodiscard]] bool isCloser(QChar c) {
    return c == u')' || c == u']' || c == u'}';
}

[[nodiscard]] bool isQuote(QChar c) {
    return c == u'"' || c == u'\'';
}

} // namespace

// --- line number gutter ------------------------------------------------------

class CodeEdit::LineNumberArea : public QWidget {
public:
    explicit LineNumberArea(CodeEdit* edit) : QWidget(edit), m_edit(edit) {}
    [[nodiscard]] QSize sizeHint() const override { return {m_edit->lineAreaWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPainter p(this);
        p.fillRect(event->rect(), palette().window());
        const int numberRight = width() - kFoldStripWidth - 4;
        // Everything the numbers and the older marks draw is shifted right by
        // the breakpoint strip, which owns the far-left column -- and by the
        // bulb's column when a server is there to light it.
        const int numberLeft = kBreakStripWidth + m_edit->actionStripWidth();
        QTextBlock block = m_edit->firstVisibleBlock();
        qreal top =
            m_edit->blockBoundingGeometry(block).translated(m_edit->contentOffset()).top();
        while (block.isValid() && top <= event->rect().bottom()) {
            const qreal bottom = top + m_edit->blockBoundingRect(block).height();
            if (block.isVisible() && bottom >= event->rect().top()) {
                // A dot under the mouse is drawn where it is GOING while the
                // drag lasts, and its old line is left empty: the gutter shows
                // the move as it happens rather than after it is decided.
                const int number = block.blockNumber();
                const bool travelling = m_dragTo >= 0 && number == m_dragTo;
                const bool left = m_dragTo >= 0 && number == m_dragFrom;
                if ((m_edit->m_breakpoints.contains(number) && !left) || travelling) {
                    // Four looks, one dot each: filled = armed and plain; a
                    // hollow centre = conditional; a grey ring = switched
                    // off; a red ring with a bar = refused by the run.
                    const BreakpointLook look = m_edit->m_breakLooks.value(
                        travelling ? m_dragFrom : number, BreakpointLook::Plain);
                    const QColor red(200, 50, 50);
                    const QColor grey(150, 150, 150);
                    const int h = m_edit->fontMetrics().height();
                    const QPointF centre(kBreakStripWidth / 2.0, top + h / 2.0);
                    p.setRenderHint(QPainter::Antialiasing);
                    if (look == BreakpointLook::Plain || look == BreakpointLook::Conditional) {
                        p.setPen(Qt::NoPen);
                        p.setBrush(red);
                        p.drawEllipse(centre, 4.5, 4.5);
                        if (look == BreakpointLook::Conditional) {
                            p.setBrush(palette().window());
                            p.drawEllipse(centre, 2.0, 2.0);
                        }
                    } else {
                        p.setPen(QPen(look == BreakpointLook::Disabled ? grey : red, 1.5));
                        p.setBrush(Qt::NoBrush);
                        p.drawEllipse(centre, 4.0, 4.0);
                        if (look == BreakpointLook::Refused)
                            p.drawLine(centre + QPointF(-3.0, 3.0), centre + QPointF(3.0, -3.0));
                    }
                    p.setRenderHint(QPainter::Antialiasing, false);
                }
                // What this session did to the line, on the inner edge of the
                // dot strip: amber while the change is unsaved, green once it
                // has been written out. Both are measured against document
                // revisions, so an undo back to the loaded text clears them.
                if (m_edit->m_showChangedLines && block.revision() > m_edit->m_loadRevision) {
                    const QColor bar = block.revision() > m_edit->m_saveRevision
                                           ? QColor(230, 170, 40)
                                           : QColor(80, 170, 90);
                    p.fillRect(QRectF(kBreakStripWidth - kChangeStripWidth, top, kChangeStripWidth,
                                      bottom - top),
                               bar);
                }
                if (m_edit->m_actionLine == number + 1 && m_edit->m_actionStrip) {
                    // A bulb: a filled circle with a stubby base under it. Not
                    // a themed icon, because the gutter is 12 px wide and every
                    // theme's lightbulb is drawn for a toolbar.
                    const int h = m_edit->fontMetrics().height();
                    const QPointF centre(kBreakStripWidth + kActionStripWidth / 2.0,
                                         top + h / 2.0 - 1);
                    p.setRenderHint(QPainter::Antialiasing);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(240, 190, 60));
                    p.drawEllipse(centre, 3.5, 3.5);
                    p.setBrush(QColor(150, 120, 40));
                    p.drawRect(QRectF(centre.x() - 1.5, centre.y() + 3.0, 3.0, 2.0));
                    p.setRenderHint(QPainter::Antialiasing, false);
                }
                if (const auto mark = m_edit->m_gutterMarks.constFind(block.blockNumber());
                    mark != m_edit->m_gutterMarks.constEnd()) {
                    p.fillRect(QRectF(numberLeft, top, 3, bottom - top),
                               *mark == 1 ? QColor(220, 60, 60) : QColor(240, 175, 50));
                }
                if (m_edit->m_bookmarks.contains(block.blockNumber())) {
                    p.setRenderHint(QPainter::Antialiasing);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(80, 160, 255));
                    const int h = m_edit->fontMetrics().height();
                    p.drawEllipse(QPointF(numberLeft + 5, top + h / 2.0), 3.5, 3.5);
                    p.setRenderHint(QPainter::Antialiasing, false);
                }
                p.setPen(palette().color(QPalette::PlaceholderText));
                p.drawText(numberLeft, static_cast<int>(top), numberRight - numberLeft,
                           m_edit->fontMetrics().height(), Qt::AlignRight,
                           QString::number(block.blockNumber() + 1));
                if (m_edit->m_folding != nullptr &&
                    m_edit->m_folding->startsFoldingRegion(block)) {
                    // ▸ when the region is collapsed, ▾ when expanded.
                    const bool collapsed =
                        block.next().isValid() && !block.next().isVisible();
                    const int h = m_edit->fontMetrics().height();
                    const QRectF box(numberRight + 5, top + h / 2.0 - 4, 8, 8);
                    QPainterPath tri;
                    if (collapsed) {
                        tri.moveTo(box.left(), box.top());
                        tri.lineTo(box.right(), box.center().y());
                        tri.lineTo(box.left(), box.bottom());
                    } else {
                        tri.moveTo(box.left(), box.top());
                        tri.lineTo(box.right(), box.top());
                        tri.lineTo(box.center().x(), box.bottom());
                    }
                    tri.closeSubpath();
                    p.setPen(Qt::NoPen);
                    p.setBrush(palette().color(QPalette::Text));
                    p.setRenderHint(QPainter::Antialiasing);
                    p.drawPath(tri);
                    p.setRenderHint(QPainter::Antialiasing, false);
                }
            }
            block = block.next();
            top = bottom;
        }
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        // Right-click on the dot strip: where everybody reaches for "edit this
        // breakpoint". The menu itself is the window's -- this only says which
        // line was clicked.
        if (event->pos().x() >= kBreakStripWidth) {
            QWidget::contextMenuEvent(event);
            return;
        }
        if (const int number = blockAt(event->pos().y()); number >= 0)
            emit m_edit->breakpointMenuRequested(number + 1, event->globalPos());
    }

    void mousePressEvent(QMouseEvent* event) override {
        // The LEFT button only. A right-click on this strip is the breakpoint's
        // context menu (contextMenuEvent above), and Qt delivers the press as
        // well as the menu event -- measured: without this guard the menu opens
        // over a breakpoint its own click has just taken away.
        if (event->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(event);
            return;
        }
        // Two live zones, at the two ends of the gutter: breakpoints on the
        // left, folds on the right. Everything between them is the numbers,
        // which are not a button.
        const bool onBreakStrip = event->position().x() < kBreakStripWidth;
        const bool onFoldStrip = event->position().x() >= width() - kFoldStripWidth;
        const bool onActionStrip = m_edit->m_actionStrip && !onBreakStrip &&
                                   event->position().x() < kBreakStripWidth + kActionStripWidth;
        if (!onBreakStrip && !onFoldStrip && !onActionStrip) {
            QWidget::mousePressEvent(event);
            return;
        }
        const int number = blockAt(event->position().y());
        if (number < 0)
            return;
        if (onActionStrip) {
            if (m_edit->m_actionLine == number + 1)
                emit m_edit->codeActionMarkerClicked(number + 1);
            return;
        }
        if (onFoldStrip) {
            m_edit->toggleFold(m_edit->document()->findBlockByNumber(number));
            return;
        }
        // An armed line answers on RELEASE, because until the button comes up
        // "click it off" and "drag it elsewhere" are the same gesture. An empty
        // line has no dot to drag, so it toggles at once and keeps the instant
        // feel of putting a breakpoint down.
        if (!m_edit->m_breakpoints.contains(number)) {
            emit m_edit->breakpointToggled(number + 1);
            return;
        }
        m_dragFrom = number;
        m_dragTo = -1;
        m_dragLeftHome = false;
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (m_dragFrom < 0) {
            QWidget::mouseMoveEvent(event);
            return;
        }
        const int number = blockAt(event->position().y());
        if (number != m_dragFrom)
            m_dragLeftHome = true;
        // A line that already carries a dot is not a target: dropping one onto
        // another would have to merge two conditions into one, and there is no
        // reading of that a person asked for.
        const int to =
            number >= 0 && number != m_dragFrom && !m_edit->m_breakpoints.contains(number) ? number
                                                                                           : -1;
        if (to == m_dragTo)
            return;
        m_dragTo = to;
        setCursor(m_dragTo >= 0 ? Qt::DragMoveCursor : Qt::ForbiddenCursor);
        update();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (m_dragFrom < 0 || event->button() != Qt::LeftButton) {
            QWidget::mouseReleaseEvent(event);
            return;
        }
        const int from = std::exchange(m_dragFrom, -1);
        const int to = std::exchange(m_dragTo, -1);
        const bool travelled = std::exchange(m_dragLeftHome, false);
        unsetCursor();
        update();
        if (to >= 0)
            m_edit->moveBreakpointMark(from + 1, to + 1);
        else if (!travelled)
            emit m_edit->breakpointToggled(from + 1); // a click that stayed put
        // A drag that ended on a line it may not have (another dot, or off the
        // text altogether) changes nothing: the dot is where it was.
    }

private:
    // The block whose row covers this y, or -1. Mirrors the paint loop above;
    // written once because three handlers ask the same question of it.
    [[nodiscard]] int blockAt(qreal y) const {
        QTextBlock block = m_edit->firstVisibleBlock();
        qreal top = m_edit->blockBoundingGeometry(block).translated(m_edit->contentOffset()).top();
        while (block.isValid()) {
            const qreal bottom = top + m_edit->blockBoundingRect(block).height();
            if (block.isVisible() && y >= top && y < bottom)
                return block.blockNumber();
            block = block.next();
            top = bottom;
        }
        return -1;
    }

    CodeEdit* m_edit;
    // The drag in progress: the dot's own block, the block it is over now (-1
    // when that line will not take it), and whether the mouse ever left the
    // line it started on -- which is what tells a refused drag from a click.
    int m_dragFrom = -1;
    int m_dragTo = -1;
    bool m_dragLeftHome = false;
};

// --- CodeEdit ----------------------------------------------------------------

CodeEdit::CodeEdit(QWidget* parent)
    : QPlainTextEdit(parent), m_lineArea(new LineNumberArea(this)),
      m_occurrenceTimer(new QTimer(this)) {
    QFont mono(QStringLiteral("monospace"));
    mono.setStyleHint(QFont::TypeWriter);
    setFont(mono);
    // What the zoom adds its delta to. QFont may answer -1 when the size came
    // in as pixels, and QFontInfo is the one that always has a number.
    m_basePointSize = font().pointSize() > 0 ? font().pointSize() : QFontInfo(font()).pointSize();
    setLineWrapMode(QPlainTextEdit::NoWrap);
    // Named so that a suite can reach the gutter and click it: a drag along the
    // dot strip is a gesture, and there is no other way to make one.
    m_lineArea->setObjectName(QStringLiteral("lineNumberArea"));
    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEdit::updateLineAreaWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEdit::updateLineArea);
    // Not blockCountChanged: a breakpoint moves when text is inserted ABOVE it,
    // whether or not the number of blocks changed by the time the signal fires.
    connect(document(), &QTextDocument::contentsChange, this, &CodeEdit::trackMarkDrift);
    updateLineAreaWidth();
    m_scrollMarks.setScrollArea(this);

    m_occurrenceTimer->setSingleShot(true);
    m_occurrenceTimer->setInterval(kOccurrenceDebounce);
    connect(m_occurrenceTimer, &QTimer::timeout, this, &CodeEdit::updateOccurrences);
    connect(this, &QPlainTextEdit::selectionChanged, this,
            [this] { m_occurrenceTimer->start(); });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this,
            &CodeEdit::updateBracketMatch);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEdit::updateCurrentLine);

    // Every clipboard change feeds the ring (newest first, capped).
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        constexpr int kRingSize = 10;
        const QString text = QApplication::clipboard()->text();
        if (text.isEmpty())
            return;
        m_clipRing.removeAll(text);
        m_clipRing.prepend(text);
        while (m_clipRing.size() > kRingSize)
            m_clipRing.removeLast();
    });
}

void CodeEdit::addExtraCursor(const QTextCursor& cursor) {
    // Toggle: clicking an existing point removes it.
    for (auto it = m_extraCursors.begin(); it != m_extraCursors.end(); ++it)
        if (it->position() == cursor.position()) {
            m_extraCursors.erase(it);
            refreshMultiSelections();
            return;
        }
    if (cursor.position() == textCursor().position())
        return; // the primary already sits here
    m_extraCursors.push_back(cursor);
    mergeCursors();
}

void CodeEdit::clearExtraCursors() {
    if (m_extraCursors.empty())
        return;
    m_extraCursors.clear();
    refreshMultiSelections();
}

std::vector<QTextCursor> CodeEdit::allCursors() const {
    std::vector<QTextCursor> all;
    all.reserve(m_extraCursors.size() + 1);
    all.push_back(textCursor());
    all.insert(all.end(), m_extraCursors.begin(), m_extraCursors.end());
    return all;
}

void CodeEdit::mergeCursors() {
    // Two points that have met are one point: after a move to the line's end,
    // or after a selection grew over its neighbour, keeping both would type
    // the same text twice into the same place.
    const auto overlaps = [](const QTextCursor& a, const QTextCursor& b) {
        const int as = a.selectionStart();
        const int ae = a.selectionEnd();
        const int bs = b.selectionStart();
        const int be = b.selectionEnd();
        if (as == ae && bs == be)
            return as == bs;
        return as < be && bs < ae;
    };
    std::ranges::sort(m_extraCursors, {}, [](const QTextCursor& c) { return c.selectionStart(); });
    const QTextCursor primary = textCursor();
    std::vector<QTextCursor> kept;
    kept.reserve(m_extraCursors.size());
    for (const QTextCursor& extra : m_extraCursors) {
        if (overlaps(extra, primary))
            continue;
        if (!kept.empty() && overlaps(extra, kept.back()))
            continue;
        kept.push_back(extra);
    }
    m_extraCursors = std::move(kept);
    refreshMultiSelections();
}

void CodeEdit::refreshMultiSelections() {
    // QPlainTextEdit paints the primary's selection and nothing else, so the
    // extra points' selections are a highlight layer of their own.
    m_multiSelections.clear();
    for (const QTextCursor& extra : m_extraCursors) {
        if (!extra.hasSelection())
            continue;
        QTextEdit::ExtraSelection selection;
        selection.cursor = extra;
        selection.format.setBackground(palette().color(QPalette::Highlight));
        selection.format.setForeground(palette().color(QPalette::HighlightedText));
        m_multiSelections.append(selection);
    }
    applyExtraSelections();
    viewport()->update();
}

void CodeEdit::applyAtEveryCursor(std::function_ref<void(QTextCursor&)> edit) {
    // One undo block covering the primary + every extra point. QTextCursor
    // positions self-adjust as earlier edits shift the text.
    QTextCursor primary = textCursor();
    primary.beginEditBlock();
    edit(primary);
    for (QTextCursor& extra : m_extraCursors)
        edit(extra);
    primary.endEditBlock();
    setTextCursor(primary);
    mergeCursors();
    viewport()->update();
}

QTextCursor CodeEdit::wordSelection(QTextCursor cursor) {
    const QString text = cursor.block().text();
    const int col = cursor.positionInBlock();
    int start = col;
    while (start > 0 && script::detail::identChar(text.at(start - 1)))
        --start;
    int end = col;
    while (end < text.size() && script::detail::identChar(text.at(end)))
        ++end;
    if (start == end)
        return cursor; // not on a word: nothing to select
    const int base = cursor.block().position();
    cursor.setPosition(base + start);
    cursor.setPosition(base + end, QTextCursor::KeepAnchor);
    return cursor;
}

void CodeEdit::addNextOccurrence() {
    const QTextCursor primary = textCursor();
    if (!primary.hasSelection()) {
        // The first press selects the word: from there on the selection IS
        // the needle, which is what makes the second press unambiguous.
        const QTextCursor word = wordSelection(primary);
        if (word.hasSelection())
            setTextCursor(word);
        return;
    }
    const QString needle = primary.selectedText();
    if (needle.contains(QChar::ParagraphSeparator))
        return; // a multi-line selection is not an occurrence of anything
    const QString text = toPlainText();
    const int from = primary.selectionStart();
    const int to = primary.selectionEnd();
    const auto identAt = [&text](int i) {
        return i >= 0 && i < text.size() && script::detail::identChar(text.at(i));
    };
    QTextDocument::FindFlags flags = QTextDocument::FindCaseSensitively;
    if (std::ranges::all_of(needle, script::detail::identChar) && !identAt(from - 1) &&
        !identAt(to))
        flags |= QTextDocument::FindWholeWords;
    int after = to;
    for (const QTextCursor& extra : m_extraCursors)
        after = std::max(after, extra.selectionEnd());
    QTextCursor found = document()->find(needle, after, flags);
    if (found.isNull())
        found = document()->find(needle, 0, flags); // wrap, the way editors do
    if (found.isNull())
        return;
    for (const QTextCursor& taken : allCursors())
        if (taken.selectionStart() == found.selectionStart() &&
            taken.selectionEnd() == found.selectionEnd())
            return; // every occurrence already carries a point
    m_extraCursors.push_back(found);
    mergeCursors();
}

void CodeEdit::cursorsAtLineEnds() {
    const QTextCursor primary = textCursor();
    if (!primary.hasSelection())
        return;
    const int first = document()->findBlock(primary.selectionStart()).blockNumber();
    const int last = document()->findBlock(primary.selectionEnd()).blockNumber();
    if (first == last)
        return;
    m_extraCursors.clear();
    for (int line = first; line <= last; ++line) {
        QTextCursor at(document()->findBlockByNumber(line));
        at.movePosition(QTextCursor::EndOfBlock);
        if (line == first)
            setTextCursor(at);
        else
            m_extraCursors.push_back(at);
    }
    mergeCursors();
}

bool CodeEdit::handleMultiCursorKey(const QKeyEvent& e) {
    if (m_extraCursors.empty())
        return false;
    if (e.key() == Qt::Key_Escape) {
        clearExtraCursors();
        return true;
    }
    // Copy/cut take every selection, top to bottom, one per line -- and the
    // paste below reads that shape back.
    if (e.matches(QKeySequence::Copy) || e.matches(QKeySequence::Cut)) {
        std::vector<QTextCursor> all = allCursors();
        if (std::ranges::none_of(all, &QTextCursor::hasSelection))
            return false; // nothing selected anywhere: the base class knows
        std::ranges::sort(all, {}, [](const QTextCursor& c) { return c.selectionStart(); });
        QStringList parts;
        for (const QTextCursor& c : all)
            parts << QString(c.selectedText()).replace(QChar::ParagraphSeparator, u'\n');
        QApplication::clipboard()->setText(parts.join(u'\n'));
        if (e.matches(QKeySequence::Cut) && !isReadOnly())
            applyAtEveryCursor([](QTextCursor& c) { c.removeSelectedText(); });
        return true;
    }
    if (e.matches(QKeySequence::Paste) && !isReadOnly()) {
        const QString text = QApplication::clipboard()->text();
        const QStringList lines = text.split(u'\n');
        if (lines.size() == static_cast<qsizetype>(m_extraCursors.size()) + 1 && lines.size() > 1) {
            // As many lines as points: each point gets its own, in document
            // order -- the other half of the multi-cursor copy above.
            QTextCursor primary = textCursor();
            std::vector<QTextCursor*> order{&primary};
            for (QTextCursor& extra : m_extraCursors)
                order.push_back(&extra);
            std::ranges::sort(order, {}, [](const QTextCursor* c) { return c->selectionStart(); });
            primary.beginEditBlock();
            for (auto&& [cursor, line] : std::views::zip(order, lines))
                cursor->insertText(line);
            primary.endEditBlock();
            setTextCursor(primary);
            mergeCursors();
        } else {
            applyAtEveryCursor([&text](QTextCursor& c) { c.insertText(text); });
        }
        return true;
    }
    // Plain moves walk every point (Ctrl+arrows belong to camel-case, which
    // ran before this and has already had its say).
    if ((e.modifiers() & Qt::ControlModifier) == 0) {
        const auto operation = [key = e.key()]() -> std::optional<QTextCursor::MoveOperation> {
            switch (key) {
            case Qt::Key_Left:
                return QTextCursor::Left;
            case Qt::Key_Right:
                return QTextCursor::Right;
            case Qt::Key_Up:
                return QTextCursor::Up;
            case Qt::Key_Down:
                return QTextCursor::Down;
            case Qt::Key_Home:
                return QTextCursor::StartOfLine;
            case Qt::Key_End:
                return QTextCursor::EndOfLine;
            default:
                return std::nullopt;
            }
        }();
        if (operation.has_value()) {
            const QTextCursor::MoveMode mode = (e.modifiers() & Qt::ShiftModifier) != 0
                                                   ? QTextCursor::KeepAnchor
                                                   : QTextCursor::MoveAnchor;
            applyAtEveryCursor([op = *operation, mode](QTextCursor& c) {
                static_cast<void>(c.movePosition(op, mode)); // at the edge it just stays
            });
            return true;
        }
    }
    if (e.key() == Qt::Key_Backspace) {
        // With a selection at a point, Backspace eats the selection -- the
        // same rule the primary cursor follows on its own.
        applyAtEveryCursor([](QTextCursor& c) {
            if (c.hasSelection())
                c.removeSelectedText();
            else
                c.deletePreviousChar();
        });
        return true;
    }
    if (e.key() == Qt::Key_Delete) {
        applyAtEveryCursor([](QTextCursor& c) {
            if (c.hasSelection())
                c.removeSelectedText();
            else
                c.deleteChar();
        });
        return true;
    }
    QString text = e.text();
    if (e.key() == Qt::Key_Return || e.key() == Qt::Key_Enter)
        text = QStringLiteral("\n");
    const bool printable = !text.isEmpty() && !(e.modifiers() & Qt::ControlModifier) &&
                           (text.front().isPrint() || text == QStringLiteral("\n") ||
                            text == QStringLiteral("\t"));
    if (printable) {
        // insertText replaces the selection at every point that has one.
        applyAtEveryCursor([&text](QTextCursor& c) { c.insertText(text); });
        return true;
    }
    return false; // anything else moves the primary, the points stay
}

bool CodeEdit::handleCamelCaseKey(const QKeyEvent& e) {
    if (!m_camelCase || (e.modifiers() & Qt::ControlModifier) == 0)
        return false;
    const bool erase = e.key() == Qt::Key_Backspace || e.key() == Qt::Key_Delete;
    if (erase && isReadOnly())
        return false;
    const bool leftwards = e.key() == Qt::Key_Left || e.key() == Qt::Key_Backspace;
    if (!leftwards && e.key() != Qt::Key_Right && e.key() != Qt::Key_Delete)
        return false;
    const QTextCursor::MoveMode mode = (e.modifiers() & Qt::ShiftModifier) != 0
                                           ? QTextCursor::KeepAnchor
                                           : QTextCursor::MoveAnchor;
    applyAtEveryCursor([this, leftwards, erase, mode](QTextCursor& c) {
        if (erase && c.hasSelection()) {
            c.removeSelectedText();
            return;
        }
        // Fresh text per point: an earlier point's deletion has already moved
        // the letters this one is about to walk.
        const QString text = toPlainText();
        const int to =
            leftwards ? camel::prevHump(text, c.position()) : camel::nextHump(text, c.position());
        c.setPosition(to, erase ? QTextCursor::KeepAnchor : mode);
        if (erase)
            c.removeSelectedText();
    });
    return true;
}

// --- line operations ---------------------------------------------------------
//
// All of them work on LINE SPANS rather than on cursors: what a person means by
// "move this down" is the lines they are standing on, however many points are
// standing there. The spans are merged and walked in the order that keeps the
// numbers of the spans not yet reached valid.

std::vector<CodeEdit::LineSpan> CodeEdit::cursorLineSpans() const {
    std::vector<LineSpan> spans;
    for (const QTextCursor& cursor : allCursors()) {
        const QTextBlock first = document()->findBlock(cursor.selectionStart());
        const QTextBlock last = document()->findBlock(cursor.selectionEnd());
        int lastLine = last.blockNumber();
        // A selection that stops at column 0 has not reached that line: the
        // eye sees it end above, and so does every editor.
        if (lastLine > first.blockNumber() && last.position() == cursor.selectionEnd())
            --lastLine;
        spans.push_back({.first = first.blockNumber(), .last = lastLine});
    }
    std::ranges::sort(spans, {}, &LineSpan::first);
    std::vector<LineSpan> merged;
    for (const LineSpan& span : spans) {
        if (!merged.empty() && span.first <= merged.back().last + 1)
            merged.back().last = std::max(merged.back().last, span.last);
        else
            merged.push_back(span);
    }
    return merged;
}

void CodeEdit::moveLines(int delta) {
    if (delta == 0 || isReadOnly())
        return;
    std::vector<LineSpan> spans = cursorLineSpans();
    if (delta > 0)
        std::ranges::reverse(spans); // downwards, the bottom span moves first
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const LineSpan& span : spans) {
        // The NEIGHBOUR travels, not the span: that leaves the moved lines'
        // text (and the breakpoints riding it) untouched.
        if (delta < 0) {
            if (span.first == 0)
                continue;
            const QTextBlock above = document()->findBlockByNumber(span.first - 1);
            const QString text = above.text();
            edit.setPosition(above.position());
            edit.setPosition(above.position() + above.length(), QTextCursor::KeepAnchor);
            edit.removeSelectedText();
            const QTextBlock last = document()->findBlockByNumber(span.last - 1);
            if (last.next().isValid()) {
                edit.setPosition(last.next().position());
                edit.insertText(text + QStringLiteral("\n"));
            } else {
                edit.setPosition(last.position() + last.length() - 1);
                edit.insertText(QStringLiteral("\n") + text);
            }
        } else {
            if (span.last + 1 >= document()->blockCount())
                continue;
            const QTextBlock below = document()->findBlockByNumber(span.last + 1);
            const QString text = below.text();
            const bool tail = !below.next().isValid();
            edit.setPosition(tail ? below.position() - 1 : below.position());
            edit.setPosition(below.position() + below.length() - (tail ? 1 : 0),
                             QTextCursor::KeepAnchor);
            edit.removeSelectedText();
            edit.setPosition(document()->findBlockByNumber(span.first).position());
            edit.insertText(text + QStringLiteral("\n"));
        }
    }
    edit.endEditBlock();
}

void CodeEdit::copyLines(int delta) {
    if (delta == 0 || isReadOnly())
        return;
    std::vector<LineSpan> spans = cursorLineSpans();
    std::ranges::reverse(spans); // bottom up: the spans above keep their numbers
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const LineSpan& span : spans) {
        const QTextBlock first = document()->findBlockByNumber(span.first);
        const QTextBlock last = document()->findBlockByNumber(span.last);
        edit.setPosition(first.position());
        edit.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
        const QString text = QString(edit.selectedText()).replace(QChar::ParagraphSeparator, u'\n');
        if (delta < 0) {
            edit.setPosition(first.position());
            edit.insertText(text + QStringLiteral("\n"));
        } else {
            edit.setPosition(last.position() + last.length() - 1);
            edit.insertText(QStringLiteral("\n") + text);
        }
    }
    edit.endEditBlock();
}

void CodeEdit::duplicateSelection() {
    if (isReadOnly())
        return;
    if (!textCursor().hasSelection()) {
        copyLines(+1); // nothing selected: the line is what was meant
        return;
    }
    applyAtEveryCursor([](QTextCursor& c) {
        if (!c.hasSelection())
            return;
        const QString text = QString(c.selectedText()).replace(QChar::ParagraphSeparator, u'\n');
        c.setPosition(c.selectionEnd());
        c.insertText(text);
    });
}

void CodeEdit::joinLines() {
    if (isReadOnly())
        return;
    std::vector<LineSpan> spans = cursorLineSpans();
    std::ranges::reverse(spans);
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const LineSpan& span : spans) {
        // One line joins with the one below it; a selected range collapses
        // into its first line.
        const int joins = std::max(1, span.last - span.first);
        for (int n = 0; n < joins; ++n) {
            const QTextBlock block = document()->findBlockByNumber(span.first);
            const QTextBlock next = block.next();
            if (!next.isValid())
                break;
            const QString head = block.text();
            const QString tail = next.text();
            int keep = static_cast<int>(head.size());
            while (keep > 0 && (head.at(keep - 1) == u' ' || head.at(keep - 1) == u'\t'))
                --keep;
            int lead = 0;
            while (lead < tail.size() && (tail.at(lead) == u' ' || tail.at(lead) == u'\t'))
                ++lead;
            edit.setPosition(block.position() + keep);
            edit.setPosition(next.position() + lead, QTextCursor::KeepAnchor);
            // One space where two words meet, nothing where one side is empty.
            edit.insertText(keep > 0 && lead < tail.size() ? QStringLiteral(" ") : QString());
        }
    }
    edit.endEditBlock();
}

void CodeEdit::deleteLines() {
    if (isReadOnly())
        return;
    std::vector<LineSpan> spans = cursorLineSpans();
    std::ranges::reverse(spans);
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const LineSpan& span : spans) {
        const QTextBlock first = document()->findBlockByNumber(span.first);
        const QTextBlock last = document()->findBlockByNumber(span.last);
        if (!first.isValid() || !last.isValid())
            continue;
        if (last.next().isValid()) {
            edit.setPosition(first.position());
            edit.setPosition(last.position() + last.length(), QTextCursor::KeepAnchor);
        } else {
            // The file's last line has no newline of its own: take the one
            // in front of it, or the document ends up with a stray blank.
            edit.setPosition(std::max(0, first.position() - 1));
            edit.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
        }
        edit.removeSelectedText();
    }
    edit.endEditBlock();
    clearExtraCursors();
}

void CodeEdit::sortLines() {
    if (isReadOnly())
        return;
    std::vector<LineSpan> spans = cursorLineSpans();
    std::ranges::reverse(spans);
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const LineSpan& span : spans) {
        if (span.first == span.last)
            continue; // one line is already sorted
        QStringList lines;
        for (int line = span.first; line <= span.last; ++line)
            lines << document()->findBlockByNumber(line).text();
        QStringList sorted = lines;
        std::ranges::stable_sort(sorted); // code-point order, ties keep their place
        if (sorted == lines)
            continue;
        const QTextBlock first = document()->findBlockByNumber(span.first);
        const QTextBlock last = document()->findBlockByNumber(span.last);
        edit.setPosition(first.position());
        edit.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
        edit.insertText(sorted.join(u'\n'));
    }
    edit.endEditBlock();
}

void CodeEdit::changeCase(TextCase to) {
    if (isReadOnly())
        return;
    applyAtEveryCursor([to](QTextCursor& c) {
        QTextCursor target = c.hasSelection() ? c : wordSelection(c);
        if (!target.hasSelection())
            return;
        const QString text = target.selectedText();
        const QString changed = to == TextCase::Upper ? text.toUpper() : text.toLower();
        if (changed == text)
            return;
        const int start = target.selectionStart();
        target.insertText(changed);
        target.setPosition(start); // the words stay selected, ready for the other case
        target.setPosition(start + static_cast<int>(changed.size()), QTextCursor::KeepAnchor);
        c = std::move(target);
    });
}

void CodeEdit::toggleComment() {
    if (isReadOnly())
        return;
    std::vector<LineSpan> spans = cursorLineSpans();
    std::ranges::reverse(spans);
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const LineSpan& span : spans) {
        std::vector<int> lines;
        int indentColumn = std::numeric_limits<int>::max();
        bool allCommented = true;
        for (int line = span.first; line <= span.last; ++line) {
            const QString text = document()->findBlockByNumber(line).text();
            const QString bare = text.trimmed();
            if (bare.isEmpty())
                continue; // a blank line neither votes nor gets a marker
            lines.push_back(line);
            int indent = 0;
            while (indent < text.size() && (text.at(indent) == u' ' || text.at(indent) == u'\t'))
                ++indent;
            indentColumn = std::min(indentColumn, indent);
            if (!bare.startsWith(QLatin1String("--")))
                allCommented = false;
        }
        if (lines.empty())
            continue;
        for (const int line : lines | std::views::reverse) {
            const QTextBlock block = document()->findBlockByNumber(line);
            const QString text = block.text();
            if (allCommented) {
                const int at = static_cast<int>(text.indexOf(QLatin1String("--")));
                int width = 2;
                if (at + width < text.size() && text.at(at + width) == u' ')
                    ++width; // the space this very function put there
                edit.setPosition(block.position() + at);
                edit.setPosition(block.position() + at + width, QTextCursor::KeepAnchor);
                edit.removeSelectedText();
            } else {
                edit.setPosition(block.position() + indentColumn);
                edit.insertText(QStringLiteral("-- "));
            }
        }
    }
    edit.endEditBlock();
}

// --- display -----------------------------------------------------------------

void CodeEdit::setHighlightCurrentLine(bool on) {
    if (m_highlightCurrentLine == on)
        return;
    m_highlightCurrentLine = on;
    updateCurrentLine();
}

void CodeEdit::updateCurrentLine() {
    m_currentLine.clear();
    if (m_highlightCurrentLine) {
        QTextEdit::ExtraSelection row;
        row.format.setBackground(palette().color(QPalette::AlternateBase));
        row.format.setProperty(QTextFormat::FullWidthSelection, true);
        row.cursor = textCursor();
        row.cursor.clearSelection();
        m_currentLine.append(row);
    }
    applyExtraSelections();
}

void CodeEdit::setShowWhitespace(bool on) {
    QTextOption option = document()->defaultTextOption();
    const QTextOption::Flags flags = on ? option.flags() | QTextOption::ShowTabsAndSpaces
                                        : option.flags() & ~QTextOption::ShowTabsAndSpaces;
    if (flags == option.flags())
        return;
    option.setFlags(flags);
    document()->setDefaultTextOption(option);
    viewport()->update();
}

void CodeEdit::setRightMargin(int column) {
    if (m_rightMargin == column)
        return;
    m_rightMargin = std::max(0, column);
    viewport()->update();
}

void CodeEdit::setShowChangedLines(bool on) {
    if (m_showChangedLines == on)
        return;
    m_showChangedLines = on;
    m_lineArea->update();
}

void CodeEdit::setChangeBaselines(int loadRevision, int saveRevision) {
    m_loadRevision = loadRevision;
    m_saveRevision = saveRevision;
    m_lineArea->update();
}

void CodeEdit::setFontDelta(int delta) {
    constexpr int kMinDelta = -6; // below this the gutter numbers stop being readable
    constexpr int kMaxDelta = 16;
    const int clamped = std::clamp(delta, kMinDelta, kMaxDelta);
    if (clamped == m_fontDelta)
        return;
    m_fontDelta = clamped;
    QFont zoomed = font();
    zoomed.setPointSize(std::max(1, m_basePointSize + m_fontDelta));
    setFont(zoomed);
    updateLineAreaWidth();
    viewport()->update();
    m_lineArea->update();
    emit fontDeltaChanged(m_fontDelta);
}

void CodeEdit::wheelEvent(QWheelEvent* e) {
    if ((e->modifiers() & Qt::ControlModifier) != 0) {
        constexpr int kWheelStep = 120; // one notch, in eighths of a degree × 15
        if (const int steps = e->angleDelta().y() / kWheelStep; steps != 0)
            setFontDelta(m_fontDelta + steps);
        e->accept();
        return;
    }
    QPlainTextEdit::wheelEvent(e);
}

void CodeEdit::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::AltModifier) != 0 &&
        !isReadOnly()) {
        addExtraCursor(cursorForPosition(e->position().toPoint()));
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ControlModifier) != 0) {
        // Ctrl+click: follow the symbol (the click also places the cursor).
        const QTextCursor at = cursorForPosition(e->position().toPoint());
        QPlainTextEdit::mousePressEvent(e);
        emit definitionRequested(at.blockNumber(), at.positionInBlock());
        return;
    }
    QPlainTextEdit::mousePressEvent(e);
}

void CodeEdit::pasteFromRing() {
    if (m_clipRing.isEmpty() || isReadOnly())
        return;
    QTextCursor tc = textCursor();
    const bool cycling = m_ringIndex >= 0 && !tc.hasSelection() &&
                         tc.position() == m_ringStart + m_ringLength;
    if (cycling) {
        m_ringIndex = static_cast<int>((m_ringIndex + 1) % m_clipRing.size());
        tc.setPosition(m_ringStart);
        tc.setPosition(m_ringStart + m_ringLength, QTextCursor::KeepAnchor);
    } else {
        m_ringIndex = 0;
        m_ringStart = tc.hasSelection() ? tc.selectionStart() : tc.position();
    }
    const QString text = m_clipRing.at(m_ringIndex);
    tc.insertText(text);
    m_ringLength = static_cast<int>(text.size());
    setTextCursor(tc);
}

void CodeEdit::setCompleter(QCompleter* completer) {
    m_completer = completer;
    m_completer->setWidget(this);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    m_completer->setCaseSensitivity(Qt::CaseSensitive);
    connect(m_completer, qOverload<const QModelIndex&>(&QCompleter::activated), this,
            &CodeEdit::insertCompletion);
}

void CodeEdit::popupCompletions() {
    if (m_completer == nullptr || !hasFocus())
        return;
    const QString prefix = lastSegmentPrefix();
    if (prefix != m_completer->completionPrefix())
        m_completer->setCompletionPrefix(prefix);
    if (m_completer->completionCount() == 0) {
        m_completer->popup()->hide();
        return;
    }
    m_completer->popup()->setCurrentIndex(m_completer->completionModel()->index(0, 0));
    QRect rect = cursorRect();
    rect.setWidth(m_completer->popup()->sizeHintForColumn(0) +
                  m_completer->popup()->verticalScrollBar()->sizeHint().width());
    m_completer->complete(rect);
}

void CodeEdit::setFoldingSource(KSyntaxHighlighting::SyntaxHighlighter* highlighter) {
    m_folding = highlighter;
}

void CodeEdit::toggleFold(const QTextBlock& startBlock) {
    if (m_folding == nullptr || !m_folding->startsFoldingRegion(startBlock))
        return;
    QTextBlock endBlock = m_folding->findFoldingRegionEnd(startBlock);
    if (!endBlock.isValid())
        endBlock = document()->lastBlock(); // unterminated region: fold to the end
    if (endBlock == startBlock)
        return;
    // Collapsed = the first body block is hidden; a click flips the region.
    const bool collapse = startBlock.next().isValid() && startBlock.next().isVisible();
    for (QTextBlock b = startBlock.next(); b.isValid(); b = b.next()) {
        b.setVisible(!collapse);
        if (b == endBlock)
            break;
    }
    document()->markContentsDirty(startBlock.position(),
                                  endBlock.position() + endBlock.length() -
                                      startBlock.position());
    viewport()->update();
    m_lineArea->update();
}

void CodeEdit::setGutterMarks(QHash<int, int> marks) {
    if (m_gutterMarks == marks)
        return;
    m_gutterMarks = std::move(marks);
    m_lineArea->update();
}

void CodeEdit::setLineAnnotations(QHash<int, QString> annotations) {
    if (m_annotations == annotations)
        return;
    m_annotations = std::move(annotations);
    viewport()->update();
}

void CodeEdit::toggleBookmark() {
    const int line = textCursor().blockNumber() + 1;
    const auto at = std::ranges::find(m_bookmarkMarks, line, &RidingMark::line);
    if (at != m_bookmarkMarks.end()) {
        m_bookmarkMarks.erase(at);
    } else {
        const std::vector<RidingMark> added = marksFor({line});
        m_bookmarkMarks.insert(m_bookmarkMarks.end(), added.begin(), added.end());
    }
    refreshRidingMarks();
}

void CodeEdit::gotoBookmark(int direction) {
    if (m_bookmarks.isEmpty())
        return;
    QList<int> lines(m_bookmarks.cbegin(), m_bookmarks.cend());
    std::ranges::sort(lines);
    const int current = textCursor().blockNumber();
    int target = -1;
    if (direction > 0) {
        for (const int line : lines)
            if (line > current) {
                target = line;
                break;
            }
        if (target < 0)
            target = lines.first(); // wrap
    } else {
        for (const int line : lines | std::views::reverse)
            if (line < current) {
                target = line;
                break;
            }
        if (target < 0)
            target = lines.last(); // wrap
    }
    const QTextBlock block = document()->findBlockByNumber(target);
    if (block.isValid()) {
        setTextCursor(QTextCursor(block));
        centerCursor();
    }
}

QList<int> CodeEdit::bookmarks() const {
    QList<int> lines(m_bookmarks.cbegin(), m_bookmarks.cend());
    std::ranges::sort(lines);
    return lines;
}

void CodeEdit::setBookmarks(const QList<int>& lines) {
    // The bookmark API speaks BLOCK numbers, the riding marks 1-based lines --
    // the conversion lives here rather than at the two call sites out there.
    QList<int> asLines;
    asLines.reserve(lines.size());
    for (const int block : lines)
        asLines.append(block + 1);
    m_syncingMarks = true;
    m_bookmarkMarks = marksFor(asLines);
    m_syncingMarks = false;
    refreshRidingMarks();
}

void CodeEdit::refreshBookmarkMarks() {
    const std::vector<int> lines(m_bookmarks.cbegin(), m_bookmarks.cend());
    setScrollMarks(QStringLiteral("bookmarks"), lines, QColor(80, 160, 255),
                   qtc::Highlight::LowPriority);
    m_lineArea->update();
}

namespace {
// Visit right to left so earlier positions stay valid for both the string
// snapshot and the live document. Retain the whitespace in untouched lines.
template <typename Remove>
void trimEditedLines(const QTextDocument* doc, int baselineRevision, Remove remove) {
    for (QTextBlock block = doc->lastBlock(); block.isValid(); block = block.previous()) {
        if (block.revision() <= baselineRevision)
            continue;
        const QString text = block.text();
        qsizetype keep = text.size();
        while (keep > 0 && (text.at(keep - 1) == u' ' || text.at(keep - 1) == u'\t'))
            --keep;
        if (keep < text.size())
            remove(block.position() + static_cast<int>(keep), static_cast<int>(text.size() - keep));
    }
}
} // namespace

QString CodeEdit::textForSave(int baselineRevision) const {
    QString text = toPlainText();
    trimEditedLines(document(), baselineRevision,
                    [&text](int start, int count) { text.remove(start, count); });
    return text;
}

void CodeEdit::stripTrailingWhitespace(int baselineRevision) {
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    trimEditedLines(document(), baselineRevision, [&cursor](int start, int count) {
        cursor.setPosition(start);
        cursor.setPosition(start + count, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    });
    cursor.endEditBlock();
}

void CodeEdit::setScrollMarks(const QString& category, std::span<const int> lines,
                              QColor color, qtc::Highlight::Priority priority) {
    m_scrollMarks.removeHighlights(category);
    for (const int line : lines)
        m_scrollMarks.addHighlight({category, line, 1, color.rgba(), priority});
}

int CodeEdit::lineAreaWidth() const {
    const int digits = static_cast<int>(QString::number(std::max(1, blockCount())).size());
    return 8 + fontMetrics().horizontalAdvance(u'9') * std::max(3, digits) + kFoldStripWidth +
           kBreakStripWidth + actionStripWidth();
}

int CodeEdit::actionStripWidth() const {
    return m_actionStrip ? kActionStripWidth : 0;
}

void CodeEdit::setActionStripVisible(bool on) {
    if (m_actionStrip == on)
        return;
    m_actionStrip = on;
    if (!on)
        m_actionLine = 0;
    updateLineAreaWidth();
    m_lineArea->update();
}

void CodeEdit::setActionMarker(int line) {
    if (m_actionLine == line)
        return;
    m_actionLine = line;
    m_lineArea->update();
}

// The marks `lines` names, as cursors on this document. A line past the end is
// dropped rather than clamped: a breakpoint on a line the file no longer has is
// not a breakpoint on its last line.
std::vector<CodeEdit::RidingMark> CodeEdit::marksFor(const QList<int>& lines) {
    std::vector<RidingMark> out;
    out.reserve(static_cast<std::size_t>(lines.size()));
    for (const int line : lines) {
        if (line <= 0)
            continue;
        const QTextBlock block = document()->findBlockByNumber(line - 1);
        if (!block.isValid())
            continue;
        out.push_back({.cursor = QTextCursor(block), .line = line});
    }
    return out;
}

void CodeEdit::setBreakpointLines(const QList<int>& lines) {
    // Refilling the marks edits nothing, but the guard covers the document
    // touches Qt makes on our behalf while we do it.
    m_syncingMarks = true;
    m_breakMarks = marksFor(lines);
    m_syncingMarks = false;
    refreshRidingMarks();
}

void CodeEdit::setBreakpointMarks(const std::vector<BreakpointMark>& marks) {
    QList<int> lines;
    lines.reserve(static_cast<qsizetype>(marks.size()));
    for (const BreakpointMark& mark : marks)
        lines.append(mark.line);
    m_syncingMarks = true;
    m_breakMarks = marksFor(lines);
    m_syncingMarks = false;
    // The look rides with its mark: marksFor keeps the order of `lines`, and a
    // line that named no block was dropped from both.
    std::size_t at = 0;
    for (RidingMark& riding : m_breakMarks) {
        while (at < marks.size() && marks.at(at).line != riding.line)
            ++at;
        if (at < marks.size())
            riding.look = marks.at(at).look;
    }
    refreshRidingMarks();
}

void CodeEdit::mirrorDebuggerMarks(const CodeEdit& other) {
    AOUI_EXPECTS(document() == other.document());
    m_breakMarks = other.m_breakMarks;
    refreshRidingMarks();
    setExecutionLine(other.m_executionBlock + 1);
}

void CodeEdit::moveBreakpointMark(int from, int to) {
    if (from <= 0 || to <= 0 || from == to)
        return;
    const auto mark = std::ranges::find_if(
        m_breakMarks, [from](const RidingMark& riding) { return riding.line == from; });
    if (mark == m_breakMarks.end())
        return;
    // Never onto another dot: two breakpoints on one line would have to become
    // one, and whose condition it kept would be an answer nobody gave. The same
    // rule the marks follow when the text carries two of them onto one line.
    if (std::ranges::any_of(m_breakMarks,
                            [to](const RidingMark& riding) { return riding.line == to; }))
        return;
    const QTextBlock block = document()->findBlockByNumber(to - 1);
    if (!block.isValid())
        return;
    // Refilling a mark edits nothing, but the guard covers the document touches
    // Qt makes on our behalf while we do it (setBreakpointLines does the same).
    m_syncingMarks = true;
    mark->cursor = QTextCursor(block);
    mark->line = to;
    m_syncingMarks = false;
    refreshRidingMarks();
    // The same half-address the riding marks use: the widget has already moved
    // the dot, and whoever owns the breakpoint moves the breakpoint.
    emit breakpointsMoved({from}, {to});
}

QString CodeEdit::identifierAt(int line, int character) const {
    const QTextBlock block = document()->findBlockByNumber(line);
    if (!block.isValid())
        return {};
    const QString text = block.text();
    const auto ident = [](QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u'.'; };
    int start = std::clamp(character, 0, static_cast<int>(text.size()));
    int end = start;
    if (start < text.size() && !ident(text.at(start)) && !(start > 0 && ident(text.at(start - 1))))
        return {}; // the mouse is over a space, a bracket, an operator
    while (start > 0 && ident(text.at(start - 1)))
        --start;
    while (end < text.size() && ident(text.at(end)))
        ++end;
    return text.mid(start, end - start);
}

void CodeEdit::trackMarkDrift(int position, int charsRemoved, int charsAdded) {
    if (m_syncingMarks || (m_breakMarks.empty() && m_bookmarkMarks.empty()))
        return; // the common case: nothing marked, nothing to move

    // A wholesale replacement -- setPlainText for another file, a re-decode,
    // closing the project -- is not an edit that MOVED anything; it is
    // different text. The marks go without a word, and whoever owns them arms
    // them again. Saying "everything moved to line 1" instead would let a swap
    // rewrite a person's breakpoints.
    const int length = document()->characterCount() - 1;   // the text as it is now
    const int before = length - charsAdded + charsRemoved; // and as it was
    if (position == 0 && charsRemoved > 0 && charsRemoved >= before && charsAdded >= length) {
        m_breakMarks.clear();
        m_bookmarkMarks.clear();
        refreshRidingMarks();
        return;
    }

    // Where each mark is NOW. Two marks can land on one line (the lines between
    // them were deleted); the first keeps the line and the rest are gone, which
    // is the only reading that does not silently merge two breakpoints' own
    // conditions into one.
    QList<int> was;
    QList<int> now;
    std::vector<RidingMark> kept;
    QSet<int> taken;
    kept.reserve(m_breakMarks.size());
    for (RidingMark& mark : m_breakMarks) {
        const int line = mark.cursor.isNull() ? 0 : mark.cursor.blockNumber() + 1;
        const bool gone = line <= 0 || taken.contains(line);
        if (line != mark.line || gone) {
            was.append(mark.line);
            now.append(gone ? 0 : line);
        }
        if (gone)
            continue;
        taken.insert(line);
        mark.line = line;
        kept.push_back(mark);
    }
    m_breakMarks = std::move(kept);

    // Bookmarks ride the same way and are nobody's business but this widget's,
    // so they move quietly.
    std::vector<RidingMark> keptBookmarks;
    QSet<int> takenBookmarks;
    keptBookmarks.reserve(m_bookmarkMarks.size());
    for (RidingMark& mark : m_bookmarkMarks) {
        const int line = mark.cursor.isNull() ? 0 : mark.cursor.blockNumber() + 1;
        if (line <= 0 || takenBookmarks.contains(line))
            continue;
        takenBookmarks.insert(line);
        mark.line = line;
        keptBookmarks.push_back(mark);
    }
    m_bookmarkMarks = std::move(keptBookmarks);

    refreshRidingMarks();
    if (!was.isEmpty())
        emit breakpointsMoved(was, now);
}

void CodeEdit::refreshRidingMarks() {
    QSet<int> breakBlocks;
    QHash<int, BreakpointLook> breakLooks;
    std::vector<int> breakLines;
    breakLines.reserve(m_breakMarks.size());
    for (const RidingMark& mark : m_breakMarks) {
        breakBlocks.insert(mark.line - 1);
        breakLooks.insert(mark.line - 1, mark.look);
        breakLines.push_back(mark.line - 1);
    }
    const bool looksChanged = m_breakLooks != breakLooks;
    m_breakLooks = std::move(breakLooks);
    QSet<int> bookmarkBlocks;
    for (const RidingMark& mark : m_bookmarkMarks)
        bookmarkBlocks.insert(mark.line - 1);

    // Both strips are rewritten only when their own set moved. Not an
    // optimisation: touching the scrollbar's overview installs its overlay, and
    // an overlay that comes and goes RESIZES the editor's viewport -- measured
    // as a documentation frame in which the whole text had shifted sideways.
    const bool breakpointsChanged = m_breakpoints != breakBlocks;
    const bool bookmarksChanged = m_bookmarks != bookmarkBlocks;
    m_breakpoints = std::move(breakBlocks);
    m_bookmarks = std::move(bookmarkBlocks);
    if (breakpointsChanged) {
        // A category of its own on the scrollbar, beside the validator's and the
        // bookmarks': the layers are independent so none evicts another.
        std::ranges::sort(breakLines);
        setScrollMarks(QStringLiteral("breakpoints"), breakLines, QColor(200, 50, 50),
                       qtc::Highlight::HighPriority);
    }
    if (bookmarksChanged)
        refreshBookmarkMarks();
    else if (breakpointsChanged || looksChanged)
        m_lineArea->update();
}

void CodeEdit::setExecutionLine(int line) {
    const int block = line > 0 ? line - 1 : -1;
    if (m_executionBlock == block)
        return;
    m_executionBlock = block;
    m_executionSelections.clear();
    if (m_executionBlock >= 0) {
        if (const QTextBlock at = document()->findBlockByNumber(m_executionBlock); at.isValid()) {
            QTextEdit::ExtraSelection wash;
            wash.cursor = QTextCursor(at);
            wash.format.setBackground(QColor(255, 226, 130));
            wash.format.setProperty(QTextFormat::FullWidthSelection, true);
            m_executionSelections.append(wash);
        }
    }
    applyExtraSelections();
}

void CodeEdit::resizeEvent(QResizeEvent* e) {
    QPlainTextEdit::resizeEvent(e);
    const QRect cr = contentsRect();
    m_lineArea->setGeometry(QRect(cr.left(), cr.top(), lineAreaWidth(), cr.height()));
    // The overlay math needs the on-screen share of the document in scrollbar
    // units (lines here).
    if (const int lineHeight = fontMetrics().lineSpacing(); lineHeight > 0)
        m_scrollMarks.setVisibleRange(viewport()->height() / static_cast<double>(lineHeight));
}

// Tab on a bare keyword expands its snippet (built-ins + the user's own from
// the Options page; see app/snippets.h for the placeholder syntax).
bool CodeEdit::handleSnippet(const QKeyEvent& e) {
    if (e.key() != Qt::Key_Tab || isReadOnly() || textCursor().hasSelection())
        return false;
    QTextCursor tc = textCursor();
    const QString line = tc.block().text();
    const int col = tc.positionInBlock();
    int start = col;
    while (start > 0 && script::detail::identChar(line.at(start - 1)))
        --start;
    const QString word = line.mid(start, col - start);
    if (word.isEmpty())
        return false;
    for (const snippets::SnippetDef& snip : snippets::effectiveSnippets()) {
        if (word != snip.keyword)
            continue;
        // Replace the keyword, then let insertSnippet do the expansion.
        tc.setPosition(tc.block().position() + start);
        tc.setPosition(tc.block().position() + col, QTextCursor::KeepAnchor);
        setTextCursor(tc);
        insertSnippet(snip.body);
        return true;
    }
    return false;
}

void CodeEdit::insertSnippet(const QString& body) {
    endSnippetSession(SnippetEnd::CaretStays);
    clearExtraCursors();
    QTextCursor tc = textCursor();

    // Newlines continue the insertion line's leading whitespace.
    QString indent;
    for (const QChar c : tc.block().text()) {
        if (c != u' ' && c != u'\t')
            break;
        indent += c;
    }
    QString indented = body;
    indented.replace(QStringLiteral("\n"), QStringLiteral("\n") + indent);

    const snippets::ParsedSnippet parsed = snippets::parseSnippetBody(indented);
    tc.beginEditBlock();
    if (tc.hasSelection())
        tc.removeSelectedText();
    const int base = tc.position();
    tc.insertText(parsed.text);
    tc.endEditBlock();

    // Materialize the stop groups as position-tracking cursors.
    for (const std::vector<snippets::SnippetStop>& group :
         snippets::groupSnippetStops(parsed)) {
        if (group.front().index == 0) {
            m_snippetExit = QTextCursor(document());
            m_snippetExit.setPosition(base + group.front().offset);
            continue;
        }
        std::vector<QTextCursor> cursors;
        cursors.reserve(group.size());
        for (const snippets::SnippetStop& stop : group) {
            QTextCursor c(document());
            c.setPosition(base + stop.offset);
            if (stop.length > 0)
                c.setPosition(base + stop.offset + stop.length, QTextCursor::KeepAnchor);
            cursors.push_back(c);
        }
        m_snippetGroups.push_back(std::move(cursors));
    }
    if (m_snippetExit.isNull()) { // no $0: exit right after the insertion
        m_snippetExit = QTextCursor(document());
        m_snippetExit.setPosition(base + static_cast<int>(parsed.text.size()));
    }

    if (m_snippetGroups.empty()) {
        const QTextCursor end = m_snippetExit;
        m_snippetExit = QTextCursor();
        setTextCursor(end);
        return;
    }
    activateSnippetGroup(0);
}

void CodeEdit::activateSnippetGroup(std::size_t index) {
    m_snippetActive = index;
    // почему это безопасно: предусловие на объявлении (CodeEdit.h) —
    // единственные вызывающие идут после `!m_snippetGroups.empty()` либо
    // сравнивают с size(), см. docs/guideline-exceptions.md#13.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    const std::vector<QTextCursor>& group = m_snippetGroups[index];
    clearExtraCursors();
    // The first occurrence is the primary (its default text selected for
    // type-over); the rest mirror ONLY for bare stops — per-point selections
    // are deliberately out of the multi-cursor's scope.
    const QTextCursor primary = group.front();
    setTextCursor(primary);
    if (!primary.hasSelection())
        for (const QTextCursor& mirror : group | std::views::drop(1))
            addExtraCursor(mirror);
}

void CodeEdit::endSnippetSession(SnippetEnd end) {
    if (!inSnippetSession())
        return;
    if (end == SnippetEnd::CaretToExit && !m_snippetExit.isNull()) {
        QTextCursor exit = m_snippetExit;
        exit.clearSelection();
        setTextCursor(exit);
    }
    m_snippetGroups.clear();
    m_snippetActive = 0;
    m_snippetExit = QTextCursor();
    clearExtraCursors();
}

bool CodeEdit::handleSnippetSessionKey(const QKeyEvent& e) {
    if (!inSnippetSession())
        return false;
    if (e.key() == Qt::Key_Escape) {
        endSnippetSession(SnippetEnd::CaretStays);
        return true;
    }
    if (e.key() != Qt::Key_Tab && e.key() != Qt::Key_Backtab)
        return false;
    if (e.key() == Qt::Key_Backtab) {
        if (m_snippetActive > 0)
            activateSnippetGroup(m_snippetActive - 1);
        return true;
    }
    if (m_snippetActive + 1 < m_snippetGroups.size()) {
        activateSnippetGroup(m_snippetActive + 1);
        return true;
    }
    endSnippetSession(SnippetEnd::CaretToExit);
    return true;
}

// Enter: keep the line's indent; after a Lua block opener (function/then/
// do/else/repeat, outside strings and comments) go one level deeper, and
// append the closer on its own line when the block isn't already closed by
// a deeper-indented body below.
bool CodeEdit::handleAutoIndent(const QKeyEvent& e) {
    if ((e.key() != Qt::Key_Return && e.key() != Qt::Key_Enter) || isReadOnly() ||
        textCursor().hasSelection())
        return false;
    QTextCursor tc = textCursor();
    const QString line = tc.block().text();
    const QString beforeCursor = line.left(tc.positionInBlock());
    QString indent;
    for (const QChar c : line) {
        if (c != u' ' && c != u'\t')
            break;
        indent += c;
    }

    // Only the code before the cursor counts, and only when it is real code.
    const QString trimmed = beforeCursor.trimmed();
    QString closer;
    const bool inCode =
        script::luaContextAt(toPlainText(), tc.position()) == script::LuaContext::Code;
    if (inCode && !trimmed.isEmpty()) {
        static const QRegularExpression opensFunction(
            QStringLiteral("\\bfunction\\b.*\\)\\s*$"));
        if (trimmed.endsWith(QLatin1String("then")) ||
            trimmed.endsWith(QLatin1String("do")) ||
            trimmed.endsWith(QLatin1String("else")) ||
            opensFunction.match(trimmed).hasMatch())
            closer = QStringLiteral("end");
        else if (trimmed.endsWith(QLatin1String("repeat")))
            closer = QStringLiteral("until ");
    }

    if (closer.isEmpty()) {
        if (indent.isEmpty())
            return false; // nothing to continue: the stock newline is fine
        tc.insertText(QStringLiteral("\n") + indent);
        setTextCursor(tc);
        return true;
    }

    // Already closed? A following non-blank line indented deeper means the
    // block has its body; don't stack another closer.
    bool hasDeeperBody = false;
    for (QTextBlock b = tc.block().next(); b.isValid(); b = b.next()) {
        const QString t = b.text();
        if (t.trimmed().isEmpty())
            continue;
        hasDeeperBody = t.startsWith(indent + u'\t') ||
                        t.startsWith(indent + QStringLiteral(" "));
        break;
    }

    tc.beginEditBlock();
    tc.insertText(QStringLiteral("\n") + indent + u'\t');
    const int cursorPos = tc.position();
    if (!hasDeeperBody)
        tc.insertText(QStringLiteral("\n") + indent + closer);
    tc.endEditBlock();
    tc.setPosition(cursorPos);
    setTextCursor(tc);
    return true;
}

bool CodeEdit::handleAutoPair(const QKeyEvent& e) {
    if (isReadOnly())
        return false;

    QTextCursor tc = textCursor();
    const auto charAt = [this](int pos) { return document()->characterAt(pos); };

    // Backspace between an empty pair removes both halves.
    if (e.key() == Qt::Key_Backspace && !tc.hasSelection()) {
        const QChar prev = charAt(tc.position() - 1);
        const QChar next = charAt(tc.position());
        if ((isOpener(prev) || isQuote(prev)) && next == closingFor(prev)) {
            tc.beginEditBlock();
            tc.deletePreviousChar();
            tc.deleteChar();
            tc.endEditBlock();
            setTextCursor(tc);
            return true;
        }
        return false;
    }

    const QString typed = e.text();
    if (typed.size() != 1)
        return false;
    const QChar ch = typed.front();

    // An opener or quote typed over a selection surrounds it.
    if (tc.hasSelection() && (isOpener(ch) || isQuote(ch))) {
        const int start = tc.selectionStart();
        const QString selected = tc.selectedText();
        tc.beginEditBlock();
        tc.insertText(ch + selected + closingFor(ch));
        tc.endEditBlock();
        // Keep the text selected (now inside the pair) for chained wrapping.
        tc.setPosition(start + 1);
        tc.setPosition(start + 1 + static_cast<int>(selected.size()), QTextCursor::KeepAnchor);
        setTextCursor(tc);
        return true;
    }

    // Typing a closing char that is already to the right just steps over it.
    if ((isCloser(ch) || isQuote(ch)) && charAt(tc.position()) == ch) {
        tc.movePosition(QTextCursor::Right);
        setTextCursor(tc);
        return true;
    }

    // Pair insert, only in plain code (strings/comments get the bare char) and
    // for quotes only when not glued to a word on the right.
    if (isOpener(ch) || isQuote(ch)) {
        if (isQuote(ch) && script::detail::identChar(charAt(tc.position())))
            return false;
        if (script::luaContextAt(toPlainText(), tc.position()) != script::LuaContext::Code)
            return false;
        tc.beginEditBlock();
        tc.insertText(QString(ch) + closingFor(ch));
        tc.endEditBlock();
        tc.movePosition(QTextCursor::Left);
        setTextCursor(tc);
        return true;
    }

    return false;
}

void CodeEdit::updateOccurrences() {
    QList<QTextEdit::ExtraSelection> selections;
    std::vector<int> markLines;

    const QString selected = textCursor().selectedText();
    const bool wordLike =
        selected.size() >= 2 && selected.size() <= kMaxOccurrenceWord &&
        std::ranges::all_of(selected, [](QChar c) { return script::detail::identChar(c); });
    if (wordLike) {
        QColor background = palette().color(QPalette::Highlight);
        background.setAlpha(70); // soft wash; the syntax colors stay readable
        const QColor mark = palette().color(QPalette::Highlight);

        QTextCursor it(document());
        while (true) {
            it = document()->find(selected, it,
                                  QTextDocument::FindCaseSensitively |
                                      QTextDocument::FindWholeWords);
            if (it.isNull())
                break;
            QTextEdit::ExtraSelection s;
            s.cursor = it;
            s.format.setBackground(background);
            selections.append(s);
            markLines.push_back(it.block().blockNumber());
        }
        // A word with no second occurrence needs no wash at all.
        if (selections.size() < 2) {
            selections.clear();
            markLines.clear();
        }
        setScrollMarks(QStringLiteral("occurrences"), markLines, mark,
                       qtc::Highlight::NormalPriority);
        // Let a semantic provider refine the textual scan (same-named locals
        // in other scopes drop out when the reply lands).
        const QTextCursor tc = textCursor();
        const QTextBlock block = document()->findBlock(tc.selectionStart());
        emit occurrencesContext(block.blockNumber(),
                                tc.selectionStart() - block.position());
    } else {
        setScrollMarks(QStringLiteral("occurrences"), {}, {}, qtc::Highlight::NormalPriority);
    }
    m_occurrenceSelections = std::move(selections);
    applyExtraSelections();
}

void CodeEdit::applyExternalOccurrences(const std::vector<OccurrenceSpan>& spans) {
    // No wash for a lone (or vanished) occurrence, mirroring the local scan.
    if (spans.size() < 2) {
        m_occurrenceSelections.clear();
        setScrollMarks(QStringLiteral("occurrences"), {}, {},
                       qtc::Highlight::NormalPriority);
        applyExtraSelections();
        return;
    }
    Wash wash = washFor(spans, palette().color(QPalette::Highlight), kOccurrenceAlpha);
    setScrollMarks(QStringLiteral("occurrences"), wash.lines,
                   palette().color(QPalette::Highlight), qtc::Highlight::NormalPriority);
    m_occurrenceSelections = std::move(wash.selections);
    applyExtraSelections();
}

void CodeEdit::updateBracketMatch() {
    m_bracketSelections.clear();
    const QString text = toPlainText();
    const int pos = textCursor().position();
    // The bracket the cursor touches: prefer the char just before it.
    int at = -1;
    if (pos > 0 && (isOpener(text.at(pos - 1)) || isCloser(text.at(pos - 1))))
        at = pos - 1;
    else if (pos < text.size() && (isOpener(text.at(pos)) || isCloser(text.at(pos))))
        at = pos;
    if (at >= 0) {
        const std::vector<bool> quiet = script::luaQuietMask(text);
        // почему это безопасно: маска строится ровно на text.size() элементов,
        // а `at` отобран условиями выше (0 <= at < text.size()),
        // см. docs/guideline-exceptions.md#13.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        if (!quiet[static_cast<std::size_t>(at)]) {
            const QChar open = text.at(at);
            const bool forward = isOpener(open);
            const QChar close = forward ? closingFor(open)
                                        : (open == u')'   ? u'('
                                           : open == u']' ? u'['
                                                          : u'{');
            int depth = 0;
            int match = -1;
            const auto scan = [&](qsizetype i) {
                // почему это безопасно: оба вызывающих цикла держат i внутри
                // [0, text.size()), а quiet построена по той же text,
                // см. docs/guideline-exceptions.md#13.
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                if (quiet[static_cast<std::size_t>(i)])
                    return false;
                if (text.at(i) == open)
                    ++depth;
                else if (text.at(i) == close && --depth == 0) {
                    match = static_cast<int>(i);
                    return true;
                }
                return false;
            };
            if (forward) {
                for (qsizetype i = at; i < text.size(); ++i)
                    if (scan(i))
                        break;
            } else {
                for (qsizetype i = at; i >= 0; --i)
                    if (scan(i))
                        break;
            }
            const auto mark = [&](int p) {
                QTextEdit::ExtraSelection sel;
                sel.cursor = textCursor();
                sel.cursor.setPosition(p);
                sel.cursor.setPosition(p + 1, QTextCursor::KeepAnchor);
                QColor bg = palette().color(QPalette::Highlight);
                bg.setAlpha(120);
                sel.format.setBackground(bg);
                sel.format.setFontWeight(QFont::Bold);
                m_bracketSelections.append(sel);
            };
            if (match >= 0) {
                mark(at);
                mark(match);
            }
        }
    }
    applyExtraSelections();
}

void CodeEdit::applyExtraSelections() {
    // The caret's row goes FIRST so every other layer paints over it, and the
    // execution wash LAST so it wins where it overlaps: a person looking at a
    // stopped run is looking for that line, not for a search hit that happens
    // to be on it. The multi-cursor's own selections sit just under it.
    setExtraSelections(m_currentLine + m_occurrenceSelections + m_bracketSelections +
                       m_searchSelections + m_multiSelections + m_executionSelections);
}

void CodeEdit::setSearchHighlights(const std::vector<OccurrenceSpan>& spans) {
    Wash wash = washFor(spans, palette().color(QPalette::LinkVisited), kSearchAlpha);
    setScrollMarks(QStringLiteral("search"), wash.lines,
                   palette().color(QPalette::LinkVisited), qtc::Highlight::HighPriority);
    m_searchSelections = std::move(wash.selections);
    applyExtraSelections();
}

// Spans -> tinted selections + the lines they sit on. Both washes (the
// occurrence one and the search one) are the same loop; they differ only in
// colour, in which member they land in and in which scrollbar layer they name.
CodeEdit::Wash CodeEdit::washFor(const std::vector<OccurrenceSpan>& spans, QColor colour,
                                 int alpha) const {
    colour.setAlpha(alpha); // a wash, not a block: the text must stay readable
    Wash wash;
    for (const OccurrenceSpan& span : spans) {
        const QTextBlock block = document()->findBlockByNumber(span.line);
        if (!block.isValid())
            continue;
        const int lastInBlock = block.position() + std::max(0, block.length() - 1);
        QTextEdit::ExtraSelection selection;
        selection.cursor = QTextCursor(document());
        selection.cursor.setPosition(std::min(block.position() + span.startCol, lastInBlock));
        selection.cursor.setPosition(std::min(block.position() + span.endCol, lastInBlock),
                                     QTextCursor::KeepAnchor);
        selection.format.setBackground(colour);
        wash.selections.append(selection);
        wash.lines.push_back(span.line);
    }
    return wash;
}

void CodeEdit::paintEvent(QPaintEvent* e) {
    QPlainTextEdit::paintEvent(e);
    if (m_rightMargin > 0) {
        // A hairline where the column ends, under everything the text draws.
        QPainter margin(viewport());
        margin.setPen(palette().color(QPalette::Mid));
        const int x = static_cast<int>(contentOffset().x()) +
                      fontMetrics().horizontalAdvance(u'9') * m_rightMargin;
        margin.drawLine(x, 0, x, viewport()->height());
    }
    if (!m_extraCursors.empty()) {
        QPainter carets(viewport());
        carets.setPen(QPen(palette().color(QPalette::Text), 2));
        for (const QTextCursor& extra : m_extraCursors) {
            const QRect r = cursorRect(extra);
            carets.drawLine(r.topLeft(), r.bottomLeft());
        }
    }
    if (m_annotations.isEmpty())
        return;
    QPainter p(viewport());
    QFont italic = font();
    italic.setItalic(true);
    p.setFont(italic);
    p.setPen(palette().color(QPalette::PlaceholderText));
    const int gap = fontMetrics().horizontalAdvance(QStringLiteral("    "));
    QTextBlock block = firstVisibleBlock();
    qreal top = blockBoundingGeometry(block).translated(contentOffset()).top();
    while (block.isValid() && top <= e->rect().bottom()) {
        const qreal bottom = top + blockBoundingRect(block).height();
        if (block.isVisible() && bottom >= e->rect().top()) {
            const auto it = m_annotations.constFind(block.blockNumber());
            if (it != m_annotations.constEnd()) {
                const qreal textWidth = block.layout()->boundingRect().width();
                p.drawText(QPointF(contentOffset().x() + textWidth + gap,
                                   top + fontMetrics().ascent()),
                           *it);
            }
        }
        block = block.next();
        top = bottom;
    }
}

void CodeEdit::keyPressEvent(QKeyEvent* e) {
    if (m_completer != nullptr && m_completer->popup()->isVisible()) {
        switch (e->key()) { // the popup owns these keys
            case Qt::Key_Enter:
            case Qt::Key_Return:
            case Qt::Key_Escape:
            case Qt::Key_Tab:
            case Qt::Key_Backtab:
                e->ignore();
                return;
            default:
                break;
        }
    }
    if (e->key() == Qt::Key_F1) {
        emit helpKey(symbolUnderCursor());
        return;
    }
    if (e->key() == Qt::Key_F12) {
        if ((e->modifiers() & Qt::ShiftModifier) != 0)
            emit referencesRequested(textCursor().blockNumber(),
                                     textCursor().positionInBlock());
        else
            emit definitionRequested(textCursor().blockNumber(),
                                     textCursor().positionInBlock());
        return;
    }
    if (e->key() == Qt::Key_R &&
        e->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)) {
        emit renameSymbolRequested(textCursor().blockNumber(),
                                   textCursor().positionInBlock());
        return;
    }
    if (e->key() == Qt::Key_Period && e->modifiers() == Qt::ControlModifier) {
        emit codeActionRequested(textCursor().blockNumber(),
                                 textCursor().positionInBlock());
        return;
    }
    if (e->key() == Qt::Key_F &&
        e->modifiers() == (Qt::ControlModifier | Qt::AltModifier)) {
        emit formatRequested();
        return;
    }
    if (e->key() == Qt::Key_Space &&
        e->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)) {
        emit signatureTriggered(textCursor().blockNumber(),
                                textCursor().positionInBlock());
        return;
    }
    if (e->key() == Qt::Key_D && e->modifiers() == Qt::ControlModifier) {
        // Ctrl+D is "add the next occurrence" in text and "duplicate the
        // widget" on the canvas. Both are muscle memory; the editor wins while
        // it holds the keyboard, which is what event() below arranges.
        addNextOccurrence();
        return;
    }
    if ((e->modifiers() & Qt::ControlModifier) != 0) {
        // Zoom, on the keys every editor puts it on. The owner mirrors it to
        // the other view of the same document and remembers it.
        if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal) {
            setFontDelta(m_fontDelta + 1);
            return;
        }
        if (e->key() == Qt::Key_Minus) {
            setFontDelta(m_fontDelta - 1);
            return;
        }
        if (e->key() == Qt::Key_0) {
            setFontDelta(0);
            return;
        }
    }
    if (handleCamelCaseKey(*e)) // Ctrl+arrows stop inside identifiers
        return;
    if (handleSnippetSessionKey(*e)) // Tab/Backtab walk the stops, Esc ends
        return;
    if (handleMultiCursorKey(*e)) // extra points swallow typing/deletion/Esc
        return;
    if (e->key() == Qt::Key_Escape)
        emit escapePressed(); // signature tip etc.; the base class also runs
    if (e->key() == Qt::Key_M && (e->modifiers() & Qt::ControlModifier) != 0) {
        toggleBookmark();
        return;
    }
    if (e->key() == Qt::Key_F4) {
        gotoBookmark((e->modifiers() & Qt::ShiftModifier) != 0 ? -1 : +1);
        return;
    }
    if (e->key() == Qt::Key_V &&
        e->modifiers() == (Qt::ControlModifier | Qt::AltModifier)) {
        pasteFromRing();
        return;
    }
    if (handleSnippet(*e))
        return;
    if (handleAutoIndent(*e))
        return;
    if (handleAutoPair(*e)) {
        // The pair swallowed the key; '(' still means "show parameter hints"
        // (the cursor now sits between the parens).
        if (e->text() == QStringLiteral("(") &&
            script::luaContextAt(toPlainText(), textCursor().position()) ==
                script::LuaContext::Code)
            emit signatureTriggered(textCursor().blockNumber(),
                                    textCursor().positionInBlock());
        return;
    }
    QPlainTextEdit::keyPressEvent(e);
    if (m_completer == nullptr)
        return;
    const QChar typed = e->text().isEmpty() ? QChar() : e->text().back();
    if ((typed == u'(' || typed == u',') &&
        script::luaContextAt(toPlainText(), textCursor().position()) ==
            script::LuaContext::Code)
        emit signatureTriggered(textCursor().blockNumber(),
                                textCursor().positionInBlock());
    if ((typed == u'.' || typed == u':') &&
        script::luaContextAt(toPlainText(), textCursor().position()) ==
            script::LuaContext::Code) {
        // Member access: an LSP client fetches the members and reopens the
        // popup via popupCompletions() once they land in the model.
        m_completer->popup()->hide();
        emit completionTriggered(textCursor().blockNumber(),
                                 textCursor().positionInBlock(), QString(typed));
        return;
    }
    const QString prefix = lastSegmentPrefix();
    const bool typedIdent =
        !typed.isNull() && (typed.isLetterOrNumber() || typed == u'_');
    if (prefix.size() < kMinCompletionPrefix || !typedIdent) {
        m_completer->popup()->hide();
        return;
    }
    if (prefix != m_completer->completionPrefix()) {
        m_completer->setCompletionPrefix(prefix);
        m_completer->popup()->setCurrentIndex(m_completer->completionModel()->index(0, 0));
    }
    QRect rect = cursorRect();
    rect.setWidth(m_completer->popup()->sizeHintForColumn(0) +
                  m_completer->popup()->verticalScrollBar()->sizeHint().width());
    m_completer->complete(rect);
    emit completionContext(textCursor().blockNumber(), textCursor().positionInBlock());
}

void CodeEdit::contextMenuEvent(QContextMenuEvent* e) {
    // The caller owns the standard menu (Qt's documentation); freed as soon as
    // exec() returns rather than piling up under the editor, and held for the
    // whole of contextMenuBuilding, which hands it to plugin code first.
    const std::unique_ptr<QMenu> menu{createStandardContextMenu(e->pos())};
    const QTextCursor at = cursorForPosition(e->pos());
    menu->addSeparator();
    QAction* def = menu->addAction(tr("Go to Definition"),
                                   QKeySequence(Qt::Key_F12), this, [this, at] {
        emit definitionRequested(at.blockNumber(), at.positionInBlock());
    });
    QAction* refs = menu->addAction(
        tr("Find References"), QKeySequence(Qt::ShiftModifier | Qt::Key_F12), this,
        [this, at] { emit referencesRequested(at.blockNumber(), at.positionInBlock()); });
    QAction* rename = menu->addAction(
        tr("Rename Symbol…"),
        QKeySequence(Qt::ControlModifier | Qt::ShiftModifier | Qt::Key_R), this,
        [this, at] { emit renameSymbolRequested(at.blockNumber(), at.positionInBlock()); });
    const bool onSymbol = script::detail::identChar(
        document()->characterAt(at.position()));
    def->setEnabled(onSymbol);
    refs->setEnabled(onSymbol);
    rename->setEnabled(onSymbol && !isReadOnly());
    emit contextMenuBuilding(menu.get(), at.blockNumber() + 1, at.positionInBlock());
    menu->exec(e->globalPos());
}

bool CodeEdit::event(QEvent* e) {
    // Claim Ctrl+D before the shortcut map sees it: the window's "Duplicate
    // Widget" carries the same keys, and Qt fires NEITHER of two shortcuts
    // that match at once. Accepting the override skips that dispatch
    // altogether, so the key arrives here as an ordinary press.
    if (const auto* key = dynamic_cast<const QKeyEvent*>(e);
        key != nullptr && e->type() == QEvent::ShortcutOverride && key->key() == Qt::Key_D &&
        key->modifiers() == Qt::ControlModifier && !isReadOnly()) {
        e->accept();
        return true;
    }
    // QEvent is a closed tagged union: type() has already picked the concrete
    // class, and dynamic_cast states that instead of asserting it.
    if (const auto* help = dynamic_cast<const QHelpEvent*>(e);
        help != nullptr && e->type() == QEvent::ToolTip) {
        const QTextCursor cursor = cursorForPosition(help->pos());
        emit hoverRequested(cursor.blockNumber(), cursor.positionInBlock(),
                            help->globalPos());
        e->accept();
        return true;
    }
    return QPlainTextEdit::event(e);
}

// The dotted identifier ending at the cursor ("avatar.GetI", "GetChildCh").
QString CodeEdit::completionPrefix() const {
    const QString block = textCursor().block().text();
    const int col = textCursor().positionInBlock();
    int start = col;
    while (start > 0) {
        const QChar c = block.at(start - 1);
        if (!c.isLetterOrNumber() && c != u'_' && c != u'.')
            break;
        --start;
    }
    return block.mid(start, col - start);
}

QString CodeEdit::lastSegmentPrefix() const {
    const QString prefix = completionPrefix();
    const qsizetype dot = prefix.lastIndexOf(u'.');
    return dot < 0 ? prefix : prefix.mid(dot + 1);
}

// The dotted identifier AROUND the cursor, for F1.
QString CodeEdit::symbolUnderCursor() const {
    const QString block = textCursor().block().text();
    int start = textCursor().positionInBlock();
    int end = start;
    const auto ident = [&](QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u'.'; };
    while (start > 0 && ident(block.at(start - 1)))
        --start;
    while (end < block.size() && ident(block.at(end)))
        ++end;
    return block.mid(start, end - start);
}

// Replace the typed segment with the chosen item: plain items insert their
// text (insertText when the model carries one), snippet-format items expand
// through the snippet session (placeholders, mirrors, $0).
void CodeEdit::insertCompletion(const QModelIndex& index) {
    const QString display = index.data(Qt::DisplayRole).toString();
    const QString insert = index.data(kInsertTextRole).toString();
    const QString body = insert.isEmpty() ? display : insert;
    const bool snippet = index.data(kSnippetRole).toBool();

    QTextCursor tc = textCursor();
    const QString segment = m_completer->completionPrefix();
    tc.setPosition(tc.position() - static_cast<int>(segment.size()),
                   QTextCursor::KeepAnchor);
    if (snippet) {
        setTextCursor(tc); // insertSnippet replaces the selection
        insertSnippet(body);
        return;
    }
    tc.insertText(body);
    setTextCursor(tc);
}

void CodeEdit::updateLineAreaWidth() { setViewportMargins(lineAreaWidth(), 0, 0, 0); }

void CodeEdit::updateLineArea(const QRect& rect, int dy) {
    if (dy != 0)
        m_lineArea->scroll(0, dy);
    else
        m_lineArea->update(0, rect.y(), m_lineArea->width(), rect.height());
    if (rect.contains(viewport()->rect()))
        updateLineAreaWidth();
}

} // namespace aoui::app
