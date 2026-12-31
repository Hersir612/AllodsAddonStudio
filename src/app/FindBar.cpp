#include "app/FindBar.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <ranges>
#include <vector>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QShortcut>
#include <QTextBlock>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/CodeEdit.h"
#include "base/contracts.h"
#include "io/text_search.h"

namespace aoui::app {

FindBar::FindBar(CodeEdit* editor, QWidget* parent)
    : QWidget(parent), m_editor(editor), m_pattern(new QLineEdit(this)),
      m_replacement(new QLineEdit(this)), m_replaceRow(new QWidget(this)),
      m_caseSensitive(new QCheckBox(tr("Case"), this)),
      m_wholeWords(new QCheckBox(tr("Whole words"), this)),
      m_regex(new QCheckBox(tr("Regex"), this)), m_status(new QLabel(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    m_pattern->setPlaceholderText(tr("Find in this script"));
    m_replacement->setPlaceholderText(tr("Replace with…"));

    auto* previous = new QToolButton(this);
    previous->setText(QStringLiteral("▲"));
    previous->setToolTip(tr("Previous match (Shift+F3)"));
    auto* next = new QToolButton(this);
    next->setText(QStringLiteral("▼"));
    next->setToolTip(tr("Next match (F3)"));
    auto* dismissButton = new QToolButton(this);
    dismissButton->setText(QStringLiteral("✕"));
    dismissButton->setToolTip(tr("Close (Esc)"));

    auto* findRow = new QHBoxLayout;
    findRow->setContentsMargins(0, 0, 0, 0);
    findRow->addWidget(m_pattern, 1);
    findRow->addWidget(previous);
    findRow->addWidget(next);
    findRow->addWidget(m_caseSensitive);
    findRow->addWidget(m_wholeWords);
    findRow->addWidget(m_regex);
    findRow->addWidget(m_status);
    findRow->addWidget(dismissButton);
    layout->addLayout(findRow);

    auto* replaceButton = new QToolButton(m_replaceRow);
    replaceButton->setText(tr("Replace"));
    auto* replaceAllButton = new QToolButton(m_replaceRow);
    replaceAllButton->setText(tr("Replace all"));
    auto* replaceRow = new QHBoxLayout(m_replaceRow);
    replaceRow->setContentsMargins(0, 0, 0, 0);
    replaceRow->addWidget(m_replacement, 1);
    replaceRow->addWidget(replaceButton);
    replaceRow->addWidget(replaceAllButton);
    m_replaceRow->hide();
    layout->addWidget(m_replaceRow);

    connect(m_pattern, &QLineEdit::textChanged, this, &FindBar::refresh);
    connect(m_pattern, &QLineEdit::returnPressed, this,
            [this] { step(Direction::Forward); });
    // A switch changes what the pattern means, so the hits are stale at once.
    connect(m_caseSensitive, &QCheckBox::toggled, this, &FindBar::refresh);
    connect(m_wholeWords, &QCheckBox::toggled, this, &FindBar::refresh);
    connect(m_regex, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            m_wholeWords->setChecked(false);
        m_wholeWords->setEnabled(!on);
        refresh();
    });
    connect(next, &QToolButton::clicked, this, [this] { step(Direction::Forward); });
    connect(previous, &QToolButton::clicked, this, [this] { step(Direction::Backward); });
    connect(dismissButton, &QToolButton::clicked, this, &FindBar::dismiss);
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &FindBar::dismiss);
    connect(replaceButton, &QToolButton::clicked, this, &FindBar::replaceCurrent);
    connect(replaceAllButton, &QToolButton::clicked, this, &FindBar::replaceAll);
    // The primary view observes all edits to the shared buffer and outlives
    // any split. Keep this connection there when the active view changes.
    connect(m_editor, &QPlainTextEdit::textChanged, this, [this] {
        if (isVisible())
            refresh();
    });
    hide();
}

void FindBar::setView(CodeEdit& editor) {
    AOUI_EXPECTS(m_editor->document() == editor.document());
    if (m_editor == &editor)
        return;
    m_editor->setSearchHighlights({});
    m_editor = &editor;
    if (!isHidden()) {
        highlight();
        updateLabel();
    }
}

io::search::Query FindBar::buildQuery() const {
    using io::search::CaseSensitivity;
    using io::search::MatchKind;
    const MatchKind kind = m_regex->isChecked()        ? MatchKind::Regex
                           : m_wholeWords->isChecked() ? MatchKind::WholeWords
                                                       : MatchKind::Substring;
    return {.pattern = m_pattern->text(),
            .kind = kind,
            .caseSensitivity = m_caseSensitive->isChecked() ? CaseSensitivity::Sensitive
                                                            : CaseSensitivity::Insensitive,
            .fileMask = {}}; // one buffer: there is nothing to mask
}

void FindBar::activate(const QString& seed, Mode mode) {
    if (!seed.isEmpty())
        m_pattern->setText(seed);
    m_replaceRow->setVisible(mode == Mode::Replace);
    show();
    refresh();
    m_pattern->setFocus();
    m_pattern->selectAll();
}

void FindBar::dismiss() {
    hide();
    m_matches.clear();
    m_editor->setSearchHighlights({});
    m_editor->setFocus();
}

void FindBar::refresh() {
    m_error.clear();
    m_matches.clear();
    const std::expected<std::vector<io::search::Match>, QString> hits =
        io::search::findInText(m_editor->toPlainText(), buildQuery());
    if (hits)
        m_matches = *hits;
    else
        m_error = hits.error(); // a broken pattern says so instead of finding nothing
    highlight();
    updateLabel();
}

int FindBar::positionOf(const io::search::Match& match) const {
    // Lines are 1-based throughout io::search — our own invariant, not input.
    AOUI_EXPECTS(match.line >= 1);
    const QTextBlock block = m_editor->document()->findBlockByNumber(match.line - 1);
    if (!block.isValid())
        return -1;
    return block.position() + std::min(match.column, std::max(0, block.length() - 1));
}

void FindBar::highlight() {
    std::vector<CodeEdit::OccurrenceSpan> spans;
    spans.reserve(m_matches.size());
    for (const io::search::Match& match : m_matches)
        spans.push_back({.line = match.line - 1,
                         .startCol = match.column,
                         .endCol = match.column + match.length});
    m_editor->setSearchHighlights(spans);
}

int FindBar::currentMatch() const {
    const int caret = m_editor->textCursor().selectionStart();
    const auto onCaret = [this, caret](const io::search::Match& match) {
        return positionOf(match) == caret;
    };
    const auto hit = std::ranges::find_if(m_matches, onCaret);
    return hit == m_matches.end() ? 0 : static_cast<int>(hit - m_matches.begin()) + 1;
}

void FindBar::updateLabel() {
    if (!m_error.isEmpty()) {
        m_status->setText(tr("bad pattern"));
        m_status->setToolTip(m_error);
        return;
    }
    m_status->setToolTip(QString());
    if (m_pattern->text().isEmpty()) {
        m_status->setText(QString());
        return;
    }
    if (m_matches.empty()) {
        m_status->setText(tr("no matches"));
        return;
    }
    const int current = currentMatch();
    m_status->setText(current > 0 ? tr("%1 of %2").arg(current).arg(m_matches.size())
                                  : tr("%1 match(es)").arg(m_matches.size()));
}

void FindBar::step(Direction direction) {
    if (m_matches.empty())
        return;
    const int caret = m_editor->textCursor().selectionStart();
    std::size_t target = 0;
    if (direction == Direction::Forward) {
        // The first hit that starts after the caret, wrapping to the top.
        const auto it = std::ranges::find_if(m_matches, [this, caret](const auto& match) {
            return positionOf(match) > caret;
        });
        target = it == m_matches.end() ? 0 : static_cast<std::size_t>(it - m_matches.begin());
    } else {
        const auto it = std::ranges::find_if(m_matches.rbegin(), m_matches.rend(),
                                             [this, caret](const auto& match) {
                                                 return positionOf(match) < caret;
                                             });
        target = it == m_matches.rend() ? m_matches.size() - 1
                                        : static_cast<std::size_t>(
                                              m_matches.rend() - it) - 1;
    }
    const io::search::Match& match = m_matches.at(target);
    const int start = positionOf(match);
    if (start < 0)
        return;
    QTextCursor cursor = m_editor->textCursor();
    cursor.setPosition(start);
    cursor.setPosition(start + match.length, QTextCursor::KeepAnchor);
    m_editor->setTextCursor(cursor);
    m_editor->ensureCursorVisible();
    updateLabel();
}

void FindBar::replaceCurrent() {
    const int current = currentMatch();
    if (current == 0) { // nothing selected yet: land on a hit first
        step(Direction::Forward);
        return;
    }
    const io::search::Match match = m_matches.at(static_cast<std::size_t>(current) - 1);
    const int start = positionOf(match);
    if (start < 0)
        return;
    // Worked out BEFORE the edit, and by the same engine the Find in Files dock
    // uses: with Regex on, \1..\9 stand for this hit's own capture groups.
    const std::expected<std::vector<QString>, QString> expanded = io::search::replacementsFor(
        m_editor->toPlainText(), {&match, 1}, m_replacement->text(), buildQuery());
    if (!expanded)
        return; // a pattern that no longer compiles has nothing to replace
    QTextCursor cursor = m_editor->textCursor();
    cursor.beginEditBlock();
    cursor.setPosition(start);
    cursor.setPosition(start + match.length, QTextCursor::KeepAnchor);
    cursor.insertText(expanded->front());
    cursor.endEditBlock();
    refresh(); // the buffer moved; so did every hit after this one
    step(Direction::Forward);
}

void FindBar::replaceAll() {
    if (m_matches.empty())
        return;
    // Over a COPY: the loop edits the document, and this bar rebuilds
    // m_matches whenever the document changes. Qt happens to hold that signal
    // back until endEditBlock (measured: three edits inside one block emit
    // textChanged once), but correctness here should not rest on when a
    // library decides to notify.
    const std::vector<io::search::Match> sweep = m_matches;
    // Every expansion is worked out against the UNTOUCHED buffer, before the
    // first edit: once the sweep starts, the text each later hit was found in
    // is gone. Offsets stay valid for the same reason the sweep runs backwards.
    const std::expected<std::vector<QString>, QString> expanded = io::search::replacementsFor(
        m_editor->toPlainText(), sweep, m_replacement->text(), buildQuery());
    if (!expanded)
        return;
    // Back to front: an earlier replacement would move every later offset.
    QTextCursor cursor = m_editor->textCursor();
    cursor.beginEditBlock();
    for (const auto& [index, match] : std::views::enumerate(sweep) | std::views::reverse) {
        const int start = positionOf(match);
        if (start < 0)
            continue;
        cursor.setPosition(start);
        cursor.setPosition(start + match.length, QTextCursor::KeepAnchor);
        cursor.insertText(expanded->at(static_cast<std::size_t>(index)));
    }
    cursor.endEditBlock(); // one undo step for the whole sweep
    refresh();
}

} // namespace aoui::app
