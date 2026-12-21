#include "app/IssuesPanel.h"

#include <cstddef>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QSettings>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include "app/issue.h"

namespace aoui::app {

namespace {

constexpr auto kShowWarningsKey = "issues/showWarnings";
constexpr auto kHiddenCategoriesKey = "issues/hiddenCategories";
constexpr int kIssueRole = Qt::UserRole; // item -> index into m_issues

// The identity of a finding, for the suppression set. Category and target
// together, because the same warning about two widgets is two warnings, and the
// message because a category covers many of them. '\x1f' is the separator: it
// cannot occur in any of the three, so no pair of findings collides by spelling.
[[nodiscard]] QString suppressionId(const validate::Issue& issue) {
    return issue.category + QChar(u'\x1f') + issue.target + QChar(u'\x1f') + issue.message;
}

} // namespace

IssuesPanel::IssuesPanel(QWidget* parent)
    : QWidget(parent), m_tree(new QTreeWidget(this)), m_filter(new QLineEdit(this)),
      m_warningsBtn(new QToolButton(this)), m_categoriesBtn(new QToolButton(this)) {
    const QSettings settings;
    const QStringList hidden = settings.value(kHiddenCategoriesKey).toStringList();
    m_hiddenCategories = QSet<QString>(hidden.cbegin(), hidden.cend());

    m_filter->setPlaceholderText(tr("Filter problems…"));
    m_filter->setClearButtonEnabled(true);
    connect(m_filter, &QLineEdit::textChanged, this, [this] { refill(); });

    m_warningsBtn->setText(tr("Warnings"));
    m_warningsBtn->setCheckable(true);
    m_warningsBtn->setChecked(settings.value(kShowWarningsKey, true).toBool());
    m_warningsBtn->setToolTip(tr("Show warnings (errors always show)"));
    connect(m_warningsBtn, &QToolButton::toggled, this, [this] {
        saveFilterSettings();
        refill();
    });

    m_categoriesBtn->setText(tr("Categories"));
    m_categoriesBtn->setPopupMode(QToolButton::InstantPopup);
    auto* catMenu = new QMenu(m_categoriesBtn);
    m_categoriesBtn->setMenu(catMenu);
    // Rebuilt from the live findings every time it opens.
    connect(catMenu, &QMenu::aboutToShow, this, [this, catMenu] {
        catMenu->clear();
        QStringList categories;
        for (const validate::Issue& issue : m_issues)
            if (!categories.contains(issue.category))
                categories.append(issue.category);
        categories.sort();
        for (const QString& category : categories) {
            QAction* action = catMenu->addAction(category);
            action->setCheckable(true);
            action->setChecked(!m_hiddenCategories.contains(category));
            connect(action, &QAction::toggled, this, [this, category](bool on) {
                if (on)
                    m_hiddenCategories.remove(category);
                else
                    m_hiddenCategories.insert(category);
                saveFilterSettings();
                refill();
            });
        }
    });

    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("Category"), tr("Description")});
    m_tree->setRootIsDecorated(false);
    m_tree->setAllColumnsShowFocus(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    // Column widths persist across sessions.
    if (const QByteArray state =
            QSettings().value(QStringLiteral("issues/columns")).toByteArray();
        !state.isEmpty())
        m_tree->header()->restoreState(state);
    connect(m_tree->header(), &QHeaderView::sectionResized, this, [this] {
        QSettings().setValue(QStringLiteral("issues/columns"), m_tree->header()->saveState());
    });

    connect(m_tree, &QTreeWidget::customContextMenuRequested, this,
            &IssuesPanel::showContextMenu);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        const int index = item->data(0, kIssueRole).toInt();
        if (index >= 0 && std::cmp_less(index, m_issues.size())) {
            // The condition above is the bound.
            const validate::Issue& issue =
                std::span{m_issues}.subspan(static_cast<std::size_t>(index)).front();
            if (!issue.target.isEmpty())
                emit issueActivated(issue.target, issue.line);
        }
    });

    auto* toolbar = new QHBoxLayout;
    toolbar->addWidget(m_filter, 1);
    toolbar->addWidget(m_warningsBtn);
    toolbar->addWidget(m_categoriesBtn);

    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(4, 4, 4, 4);
    box->setSpacing(4);
    box->addLayout(toolbar);
    box->addWidget(m_tree, 1);
}

void IssuesPanel::setIssues(std::vector<validate::Issue> issues) {
    m_validatorIssues = std::move(issues);
    rebuildCombined();
}

void IssuesPanel::setSourceIssues(const QString& source,
                                  std::vector<validate::Issue> issues) {
    if (issues.empty())
        m_externalIssues.erase(source);
    else
        m_externalIssues[source] = std::move(issues);
    rebuildCombined();
}

void IssuesPanel::clearExternalSources() {
    if (m_externalIssues.empty())
        return;
    m_externalIssues.clear();
    rebuildCombined();
}

void IssuesPanel::clear() {
    m_validatorIssues.clear();
    m_externalIssues.clear();
    rebuildCombined();
}

void IssuesPanel::rebuildCombined() {
    m_issues = m_validatorIssues;
    for (const auto& [source, issues] : m_externalIssues)
        m_issues.insert(m_issues.end(), issues.begin(), issues.end());
    m_errors = 0;
    m_warnings = 0;
    for (const validate::Issue& issue : m_issues) {
        if (issue.severity == validate::Issue::Severity::Error)
            ++m_errors;
        else if (issue.severity == validate::Issue::Severity::Warning)
            ++m_warnings;
    }
    refill();
    emit countsChanged(m_errors, m_warnings);
}

std::vector<std::pair<int, int>> IssuesPanel::issuesForFile(const QString& absPath) const {
    std::vector<std::pair<int, int>> out;
    if (absPath.isEmpty())
        return out;
    // Validator rows only: the editor's LSP marks come through their own
    // channel, and doubling them in the gutter helps nobody.
    for (const validate::Issue& issue : m_validatorIssues)
        if (issue.line > 0 && issue.target.compare(absPath, Qt::CaseInsensitive) == 0)
            out.emplace_back(issue.line,
                             issue.severity == validate::Issue::Severity::Error ? 1 : 2);
    return out;
}

void IssuesPanel::refill() {
    m_tree->clear();
    const QString needle = m_filter->text().trimmed();
    const bool showWarnings = m_warningsBtn->isChecked();
    const QIcon errorIcon = style()->standardIcon(QStyle::SP_MessageBoxCritical);
    const QIcon warningIcon = style()->standardIcon(QStyle::SP_MessageBoxWarning);
    const QIcon infoIcon = style()->standardIcon(QStyle::SP_MessageBoxInformation);

    m_suppressedShown = 0;
    // The issue's position is what the row carries in kIssueRole, so it comes
    // out of the walk rather than being counted alongside it.
    for (const auto& [i, issue] : std::views::enumerate(m_issues)) {
        const bool isError = issue.severity == validate::Issue::Severity::Error;
        const bool isInfo = issue.severity == validate::Issue::Severity::Info;
        // The warnings toggle is about warnings. A note the author left in the
        // code is neither, and hiding it behind that switch would surprise.
        if (!isError && !isInfo && !showWarnings)
            continue;
        if (!issue.mandatory && m_hiddenCategories.contains(issue.category))
            continue;
        const bool suppressed = !issue.mandatory && m_suppressed.contains(suppressionId(issue));
        m_suppressedShown += suppressed ? 1 : 0;
        if (suppressed && !m_showSuppressed)
            continue;
        if (!needle.isEmpty() && !issue.message.contains(needle, Qt::CaseInsensitive) &&
            !issue.category.contains(needle, Qt::CaseInsensitive))
            continue;
        auto* item = new QTreeWidgetItem(m_tree, {issue.category, issue.message});
        item->setIcon(0, isError ? errorIcon : (isInfo ? infoIcon : warningIcon));
        item->setToolTip(1, suppressed ? tr("%1\n(suppressed)").arg(issue.message) : issue.message);
        if (suppressed)
            for (int column = 0; column < m_tree->columnCount(); ++column)
                item->setForeground(column,
                                    palette().color(QPalette::Disabled, QPalette::WindowText));
        item->setData(0, kIssueRole, static_cast<int>(i));
    }
}

void IssuesPanel::activateNext() { activateRelative(+1); }

void IssuesPanel::activatePrevious() { activateRelative(-1); }

void IssuesPanel::activateRelative(int step) {
    const int count = m_tree->topLevelItemCount();
    if (count == 0)
        return;
    int row = m_tree->indexOfTopLevelItem(m_tree->currentItem());
    // Cycle with wraparound, stopping at the first navigable row.
    for (int hops = 0; hops < count; ++hops) {
        row = ((row + step) % count + count) % count;
        QTreeWidgetItem* item = m_tree->topLevelItem(row);
        const int index = item->data(0, kIssueRole).toInt();
        if (index < 0 || std::cmp_greater_equal(index, m_issues.size()))
            continue;
        // The range check above is the bound; the issue is then read once.
        const validate::Issue& issue =
            std::span{m_issues}.subspan(static_cast<std::size_t>(index)).front();
        if (issue.target.isEmpty())
            continue;
        m_tree->setCurrentItem(item);
        m_tree->scrollToItem(item);
        emit issueActivated(issue.target, issue.line);
        return;
    }
}

void IssuesPanel::showContextMenu(const QPoint& pos) {
    const QTreeWidgetItem* item = m_tree->itemAt(pos);
    QMenu menu(this);
    if (item != nullptr) {
        menu.addAction(tr("&Copy"), this, [item] {
            QApplication::clipboard()->setText(
                QStringLiteral("[%1] %2").arg(item->text(0), item->text(1)));
        });
        const QString category = item->text(0);
        const int row = item->data(0, kIssueRole).toInt();
        const bool mandatory = row >= 0 && std::cmp_less(row, m_issues.size()) &&
                               m_issues.at(static_cast<std::size_t>(row)).mandatory;
        if (!mandatory)
            menu.addAction(tr("&Hide category '%1'").arg(category), this, [this, category] {
                m_hiddenCategories.insert(category);
                saveFilterSettings();
                refill();
            });
        // Suppressing is about THIS finding, not its category: "I looked at
        // this one and it is fine here". Only offered with an addon open,
        // because that is what a suppression is stored against.
        if (const int index = item->data(0, kIssueRole).toInt();
            !mandatory && !m_suppressionKey.isEmpty() && index >= 0 &&
            std::cmp_less(index, m_issues.size())) {
            // The condition above is the bound.
            const validate::Issue& issue =
                std::span{m_issues}.subspan(static_cast<std::size_t>(index)).front();
            const bool already = m_suppressed.contains(suppressionId(issue));
            menu.addAction(
                already ? tr("Stop &suppressing this finding") : tr("&Suppress this finding"), this,
                [this, issue, already] {
                    if (already) {
                        m_suppressed.remove(suppressionId(issue));
                        QSettings().setValue(m_suppressionKey, QStringList(m_suppressed.cbegin(),
                                                                           m_suppressed.cend()));
                        refill();
                        return;
                    }
                    suppress(issue);
                });
        }
    }
    if (m_suppressedShown > 0 || m_showSuppressed) {
        menu.addSeparator();
        QAction* show = menu.addAction(tr("Show suppressed (%1)").arg(m_suppressedShown));
        show->setCheckable(true);
        show->setChecked(m_showSuppressed);
        connect(show, &QAction::toggled, this, &IssuesPanel::setShowSuppressed);
        menu.addAction(tr("Clear all suppressions"), this, &IssuesPanel::clearSuppressions);
    }
    menu.addAction(tr("Copy &all shown"), this, [this] {
        QStringList lines;
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            const QTreeWidgetItem* row = m_tree->topLevelItem(i);
            lines << QStringLiteral("[%1] %2").arg(row->text(0), row->text(1));
        }
        QApplication::clipboard()->setText(lines.join(u'\n'));
    });
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void IssuesPanel::setSuppressionKey(const QString& key) {
    m_suppressionKey = key;
    m_suppressed.clear();
    if (!key.isEmpty()) {
        const QStringList stored = QSettings().value(key).toStringList();
        m_suppressed = QSet<QString>(stored.cbegin(), stored.cend());
    }
    refill();
}

void IssuesPanel::suppress(const validate::Issue& issue) {
    if (issue.mandatory || m_suppressionKey.isEmpty())
        return; // nothing to key it by; a suppression that outlives no session is none
    m_suppressed.insert(suppressionId(issue));
    QSettings().setValue(m_suppressionKey, QStringList(m_suppressed.cbegin(), m_suppressed.cend()));
    refill();
}

void IssuesPanel::clearSuppressions() {
    m_suppressed.clear();
    if (!m_suppressionKey.isEmpty())
        QSettings().remove(m_suppressionKey);
    refill();
}

void IssuesPanel::setShowSuppressed(bool show) {
    m_showSuppressed = show;
    refill();
}

void IssuesPanel::saveFilterSettings() const {
    QSettings settings;
    settings.setValue(kShowWarningsKey, m_warningsBtn->isChecked());
    settings.setValue(kHiddenCategoriesKey,
                      QStringList(m_hiddenCategories.cbegin(), m_hiddenCategories.cend()));
}

} // namespace aoui::app
