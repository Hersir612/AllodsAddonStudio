#pragma once

#include <map>
#include <utility>
#include <vector>

#include <QSet>
#include <QString>
#include <QWidget>

#include "app/issue.h"

class QLineEdit;
class QToolButton;
class QTreeWidget;

namespace aoui::app {

// The "Problems" dock: the validator's findings as a filterable, navigable
// list — a warnings toggle, a per-category menu, a text filter (all persisted
// in QSettings), double-click / F6-cycling navigation to the offending widget
// or file via the issueActivated signal.
class IssuesPanel : public QWidget {
    Q_OBJECT

public:
    explicit IssuesPanel(QWidget* parent = nullptr);

    // Replace the validator findings (a fresh run). Emits countsChanged.
    void setIssues(std::vector<validate::Issue> issues);
    // Replace one external source's findings (e.g. the language server's
    // diagnostics, keyed per file); an empty vector drops the source. These
    // rows list/filter/navigate like validator rows but stay out of
    // issuesForFile — the script editor draws LSP marks through its own
    // channel already.
    void setSourceIssues(const QString& source, std::vector<validate::Issue> issues);
    void clearExternalSources(); // e.g. on addon switch; validator rows stay
    void clear();                // validator + every external source

    // Suppressions: findings this addon's author has looked at and does not
    // want to be told about again.
    //
    // Kept per addon under `key` (the window's md5-of-location convention, the
    // same one the guides, the tree flags, the breakpoints, the watches and the
    // session use) rather than in a file inside the addon: a suppression is a
    // judgement about a finding, not part of the addon, and a dotfile in the
    // folder would follow it into the exported zip. An empty key -- no addon
    // open -- suppresses nothing and remembers nothing.
    void setSuppressionKey(const QString& key);
    // Never show this finding again. The identity of a finding is its category,
    // its target and its message together: the same warning about another
    // widget is another warning.
    void suppress(const validate::Issue& issue);
    void clearSuppressions();
    [[nodiscard]] int suppressedCount() const { return m_suppressedShown; }
    // Show the suppressed rows anyway (greyed), for deciding whether to bring
    // one back. Off by default -- a suppression that keeps showing up is not one.
    void setShowSuppressed(bool show);

    [[nodiscard]] int errorCount() const { return m_errors; }
    [[nodiscard]] int warningCount() const { return m_warnings; }

    // Findings targeting this absolute file: (1-based line, severity 1=error,
    // 2=warning) — the script editor's gutter marks.
    [[nodiscard]] std::vector<std::pair<int, int>> issuesForFile(const QString& absPath) const;

    void activateNext();     // F6: select + navigate the next navigable row
    void activatePrevious(); // Shift+F6

signals:
    // A row with a navigation hint was double-clicked / cycled to. `target`
    // is an absolute file path or a bare widget name (see validate::Issue).
    void issueActivated(const QString& target, int line);
    void countsChanged(int errors, int warnings);

private:
    void refill(); // re-apply the filters to the tree
    void activateRelative(int step);
    void showContextMenu(const QPoint& pos);
    void saveFilterSettings() const;

    // Assemble m_issues from the validator's + the external sources' rows,
    // recount and refill (the tree indexes into the combined vector).
    void rebuildCombined();

    QTreeWidget* m_tree = nullptr;
    QLineEdit* m_filter = nullptr;
    QToolButton* m_warningsBtn = nullptr;
    QToolButton* m_categoriesBtn = nullptr;
    std::vector<validate::Issue> m_issues; // combined view, tree row indexes
    std::vector<validate::Issue> m_validatorIssues;
    std::map<QString, std::vector<validate::Issue>> m_externalIssues; // by source
    QSet<QString> m_hiddenCategories;
    QString m_suppressionKey;      // per-addon QSettings group; empty = no addon
    QSet<QString> m_suppressed;    // finding identities (see suppress())
    bool m_showSuppressed = false; // View them anyway, greyed
    int m_suppressedShown = 0;     // how many of the current findings are suppressed
    int m_errors = 0;
    int m_warnings = 0;
};

} // namespace aoui::app
