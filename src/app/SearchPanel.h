#pragma once

// The "Search" dock: find (and replace) any text across the open addon.
//
// Find Usages answers one question -- where is this widget mentioned -- and
// answers it about the selected object only. This panel is the general case:
// an arbitrary string, in the file kinds the addon is made of, with the match
// modes an editor is expected to have and a result list that can be walked,
// checked and replaced. The searching and the rewriting are io/text_search.h's;
// what lives here is the panel, its state and its checkboxes.

#include <cstdint>
#include <filesystem>
#include <vector>

#include <QString>
#include <QWidget>

#include "io/text_search.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace aoui::app {

class SearchPanel : public QWidget {
    Q_OBJECT

public:
    explicit SearchPanel(QWidget* parent = nullptr);
    ~SearchPanel() override = default;

    // A QWidget with live child pointers: copying/moving is meaningless.
    SearchPanel(const SearchPanel&) = delete("widgets are not copyable");
    SearchPanel& operator=(const SearchPanel&) = delete("widgets are not copyable");
    SearchPanel(SearchPanel&&) = delete("widgets are not copyable");
    SearchPanel& operator=(SearchPanel&&) = delete("widgets are not copyable");

    // Where a search looks. The current file is the script the editor shows;
    // the window resolves what that is.
    enum class Scope : std::uint8_t { Addon, CurrentFile };

    // Put `text` in the query field and focus it (Ctrl+Shift+F, seeded with
    // the editor's selection when there is one). Empty text keeps the last
    // query, which is what a repeat press should do.
    void focusQuery(const QString& text);

    // Fill the result tree. `matches` are grouped by file, every row checked;
    // `query` is remembered so a replace uses the same rules the search did.
    void showResults(const std::vector<io::search::Match>& matches,
                     const io::search::Query& query);
    // A query that could not run at all (a broken regular expression). Not the
    // same state as "nothing found", and must not read like it.
    void showError(const QString& message);
    // The addon closed, or a fresh addon opened: results about files that may
    // no longer exist have to go.
    void clearResults();

    [[nodiscard]] int matchCount() const;
    [[nodiscard]] const io::search::Query& lastQuery() const { return m_lastQuery; }
    // The rows a replace would touch, in result order (the test's window into
    // the checkboxes).
    [[nodiscard]] std::vector<io::search::Match> checkedMatches() const;

    // Drive the panel from outside (the AOUI_SEARCH screenshot hook and the
    // dock's own test): fill the query and press Find.
    void runQuery(const QString& text);
    // Ask for the last query again, in the scope it ran in -- what a replace
    // does to show what is left. Silent when nothing has been searched yet.
    void rerunLastQuery();

signals:
    // Run this query and hand the results back through showResults(): the
    // window owns the addon root, the unsaved buffers and the progress card.
    void searchRequested(const io::search::Query& query, Scope scope);
    // A result row was activated: reveal it (an .xdb selects its object, a
    // .lua opens in the script editor at that line).
    void matchActivated(const QString& filePath, int line);
    // "Replace checked": these matches, with this text, under the query they
    // were found with. The window confirms, applies and re-runs the search.
    void replaceRequested(const std::vector<io::search::Match>& matches,
                          const QString& replacement, const io::search::Query& query);

private:
    [[nodiscard]] io::search::Query buildQuery() const;
    [[nodiscard]] Scope currentScope() const;
    void updateReplaceEnabled();
    void saveSettings() const;
    void restoreSettings();
    void emitSearch();

    QLineEdit* m_queryEdit = nullptr;
    QLineEdit* m_replaceWith = nullptr;
    QLineEdit* m_mask = nullptr;
    QComboBox* m_scope = nullptr;
    QCheckBox* m_caseSensitive = nullptr;
    QCheckBox* m_wholeWords = nullptr;
    QCheckBox* m_regex = nullptr;
    QPushButton* m_find = nullptr;
    QPushButton* m_replace = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_status = nullptr;

    // The results as found, and the query they were found with -- a replace
    // re-runs that query per line, so the two must travel together.
    std::vector<io::search::Match> m_matches;
    io::search::Query m_lastQuery;
    Scope m_lastScope = Scope::Addon; // the scope those matches came from
};

} // namespace aoui::app

// The dock's signals carry these across a queued connection's worth of Qt
// machinery (and QSignalSpy reads them in the dock's test), so both are
// metatypes.
Q_DECLARE_METATYPE(aoui::io::search::Query)
Q_DECLARE_METATYPE(std::vector<aoui::io::search::Match>)
