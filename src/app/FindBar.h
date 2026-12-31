#pragma once

// Find and replace inside the open script: the strip under the editor.
//
// The dock next door searches the whole addon; this one is about the file in
// front of you, and it is the thing an editor is expected to have (the script
// editor had no way to find a word in its own buffer at all). Both ask the same
// engine -- io/text_search.h -- so "whole words" and a regular expression mean
// exactly what they mean in the Search dock.

#include <cstdint>
#include <vector>

#include <QString>
#include <QWidget>

#include "io/text_search.h"

class QCheckBox;
class QLabel;
class QLineEdit;

namespace aoui::app {

class CodeEdit;

class FindBar : public QWidget {
    Q_OBJECT

public:
    // The bar edits `editor`'s document directly: it is a view onto that
    // buffer, not a dialog about it.
    explicit FindBar(CodeEdit* editor, QWidget* parent = nullptr);
    ~FindBar() override = default;

    // Both panes share the primary editor's document. Only the caret and
    // view-local highlights follow the pane that most recently had focus.
    void setView(CodeEdit& editor);

    // A QWidget with live child pointers: copying/moving is meaningless.
    FindBar(const FindBar&) = delete("widgets are not copyable");
    FindBar& operator=(const FindBar&) = delete("widgets are not copyable");
    FindBar(FindBar&&) = delete("widgets are not copyable");
    FindBar& operator=(FindBar&&) = delete("widgets are not copyable");

    // Show the bar with `seed` in its field (empty keeps the last pattern) and
    // the caret in the field. `Replace` also reveals the replacement row.
    enum class Mode : std::uint8_t { Find, Replace };
    void activate(const QString& seed, Mode mode);
    // Esc: hide the bar and drop the highlights. Not named close(): that is
    // QWidget's, and hiding a strip is not closing a window.
    void dismiss();

    enum class Direction : std::uint8_t { Forward, Backward };
    void step(Direction direction); // F3 / Shift+F3

    // Re-run the pattern over the buffer (the editor calls this when the
    // document or the file changes under the bar).
    void refresh();

    [[nodiscard]] int matchCount() const { return static_cast<int>(m_matches.size()); }
    // 1-based position of the hit the caret is on, 0 when it is on none --
    // the "3 of 17" the label shows, and what the test reads.
    [[nodiscard]] int currentMatch() const;

    // Replace the hit the caret sits on / every hit, in one undo step.
    void replaceCurrent();
    void replaceAll();

private:
    [[nodiscard]] io::search::Query buildQuery() const;
    void updateLabel();
    void highlight();
    // Document position of a match (line/column are 1- and 0-based).
    [[nodiscard]] int positionOf(const io::search::Match& match) const;

    CodeEdit* m_editor = nullptr;
    QLineEdit* m_pattern = nullptr;
    QLineEdit* m_replacement = nullptr;
    QWidget* m_replaceRow = nullptr;
    QCheckBox* m_caseSensitive = nullptr;
    QCheckBox* m_wholeWords = nullptr;
    QCheckBox* m_regex = nullptr;
    QLabel* m_status = nullptr;

    std::vector<io::search::Match> m_matches;
    QString m_error; // the regular expression's complaint, when it has one
};

} // namespace aoui::app
