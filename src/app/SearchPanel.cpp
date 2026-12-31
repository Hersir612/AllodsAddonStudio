#include "app/SearchPanel.h"

#include <cstddef>
#include <utility>
#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "base/fs_util.h"
#include "io/text_search.h"

namespace aoui::app {

namespace {

constexpr int kIndexRole = Qt::UserRole;    // index into m_matches (leaf rows)
constexpr int kPathRole = Qt::UserRole + 1; // absolute file path
constexpr int kLineRole = Qt::UserRole + 2; // 1-based line

// How to search is remembered between sessions; what was searched for is not
// (a query is a moment, a set of switches is a habit).
constexpr auto kCaseKey = "search/caseSensitive";
constexpr auto kWordsKey = "search/wholeWords";
constexpr auto kRegexKey = "search/regex";
constexpr auto kMaskKey = "search/mask";
constexpr auto kColumnsKey = "search/columns";

} // namespace

SearchPanel::SearchPanel(QWidget* parent)
    : QWidget(parent), m_queryEdit(new QLineEdit(this)), m_replaceWith(new QLineEdit(this)),
      m_mask(new QLineEdit(this)), m_scope(new QComboBox(this)),
      m_caseSensitive(new QCheckBox(tr("Case"), this)),
      m_wholeWords(new QCheckBox(tr("Whole words"), this)),
      m_regex(new QCheckBox(tr("Regular expression"), this)),
      m_find(new QPushButton(tr("Find"), this)),
      m_replace(new QPushButton(tr("Replace checked"), this)), m_tree(new QTreeWidget(this)),
      m_status(new QLabel(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_queryEdit->setPlaceholderText(tr("Text to find in the addon's scripts, descriptors and texts"));
    m_replaceWith->setPlaceholderText(tr("Replace with… (\\1 inserts a regex group)"));
    m_mask->setPlaceholderText(tr("File mask, e.g. *.lua;Scripts/*"));
    m_mask->setToolTip(tr("Semicolon-separated wildcards. Empty searches every "
                          ".lua, .xdb and .txt of the addon."));
    m_scope->addItem(tr("Whole addon"), QVariant::fromValue(std::to_underlying(Scope::Addon)));
    m_scope->addItem(tr("Current script"),
                     QVariant::fromValue(std::to_underlying(Scope::CurrentFile)));
    m_regex->setToolTip(tr("Perl-style pattern. A pattern is matched within one line."));

    auto* queryRow = new QHBoxLayout;
    queryRow->addWidget(m_queryEdit, 1);
    queryRow->addWidget(m_find);
    layout->addLayout(queryRow);

    // Keep diagnostics beside the query, even when the dock is too short
    // for the result list. The query itself can contain markup.
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    m_status->setText(tr("Edit ▸ Find in Files (Ctrl+Shift+F) searches every .lua, "
                         ".xdb and .txt of the open addon."));
    layout->addWidget(m_status);

    auto* optionsRow = new QHBoxLayout;
    optionsRow->addWidget(m_caseSensitive);
    optionsRow->addWidget(m_wholeWords);
    optionsRow->addWidget(m_regex);
    optionsRow->addWidget(m_mask, 1);
    optionsRow->addWidget(m_scope);
    layout->addLayout(optionsRow);

    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("File"), tr("Line"), tr("Text")});
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(true);

    auto* replaceRow = new QHBoxLayout;
    replaceRow->addWidget(m_replaceWith, 1);
    replaceRow->addWidget(m_replace);
    layout->addLayout(replaceRow);

    // The results own the scrollbar. Do not push the replacement controls
    // off the bottom of the dock to accommodate an empty tree's size hint.
    m_tree->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    m_tree->setMinimumHeight(m_tree->header()->sizeHint().height() + fontMetrics().lineSpacing());
    layout->addWidget(m_tree, 1);
    setTabOrder(m_queryEdit, m_replaceWith);

    m_replace->setEnabled(false);
    restoreSettings();

    connect(m_find, &QPushButton::clicked, this, &SearchPanel::emitSearch);
    connect(m_queryEdit, &QLineEdit::returnPressed, this, &SearchPanel::emitSearch);
    connect(m_mask, &QLineEdit::returnPressed, this, &SearchPanel::emitSearch);
    // Whole words and a regular expression are different languages for the
    // same field: a pattern is either one or the other.
    connect(m_regex, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            m_wholeWords->setChecked(false);
        m_wholeWords->setEnabled(!on);
        saveSettings();
    });
    connect(m_wholeWords, &QCheckBox::toggled, this, [this] { saveSettings(); });
    connect(m_caseSensitive, &QCheckBox::toggled, this, [this] { saveSettings(); });
    connect(m_mask, &QLineEdit::editingFinished, this, [this] { saveSettings(); });

    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        const QString path = item->data(0, kPathRole).toString();
        if (!path.isEmpty())
            emit matchActivated(path, item->data(0, kLineRole).toInt());
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item) {
        // A file row drives its lines; a line row lets Qt's auto-tristate walk
        // the state back up. The blocker keeps that from re-entering here.
        if (item->parent() == nullptr && item->checkState(0) != Qt::PartiallyChecked) {
            const QSignalBlocker block(m_tree);
            for (int i = 0; i < item->childCount(); ++i)
                item->child(i)->setCheckState(0, item->checkState(0));
        }
        updateReplaceEnabled();
    });
    connect(m_replace, &QPushButton::clicked, this, [this] {
        const std::vector<io::search::Match> chosen = checkedMatches();
        if (!chosen.empty())
            emit replaceRequested(chosen, m_replaceWith->text(), m_lastQuery);
    });
}

void SearchPanel::restoreSettings() {
    const QSettings settings;
    m_caseSensitive->setChecked(settings.value(QLatin1String(kCaseKey), false).toBool());
    m_wholeWords->setChecked(settings.value(QLatin1String(kWordsKey), false).toBool());
    m_regex->setChecked(settings.value(QLatin1String(kRegexKey), false).toBool());
    m_wholeWords->setEnabled(!m_regex->isChecked());
    m_mask->setText(settings.value(QLatin1String(kMaskKey)).toString());
    if (const QByteArray state = settings.value(QLatin1String(kColumnsKey)).toByteArray();
        !state.isEmpty())
        static_cast<void>(m_tree->header()->restoreState(state)); // a stale state just means defaults
    connect(m_tree->header(), &QHeaderView::sectionResized, this, [this] {
        QSettings().setValue(QLatin1String(kColumnsKey), m_tree->header()->saveState());
    });
}

void SearchPanel::saveSettings() const {
    QSettings settings;
    settings.setValue(QLatin1String(kCaseKey), m_caseSensitive->isChecked());
    settings.setValue(QLatin1String(kWordsKey), m_wholeWords->isChecked());
    settings.setValue(QLatin1String(kRegexKey), m_regex->isChecked());
    settings.setValue(QLatin1String(kMaskKey), m_mask->text());
}

io::search::Query SearchPanel::buildQuery() const {
    using io::search::CaseSensitivity;
    using io::search::MatchKind;
    const MatchKind kind = m_regex->isChecked()      ? MatchKind::Regex
                           : m_wholeWords->isChecked() ? MatchKind::WholeWords
                                                       : MatchKind::Substring;
    return {.pattern = m_queryEdit->text(),
            .kind = kind,
            .caseSensitivity = m_caseSensitive->isChecked() ? CaseSensitivity::Sensitive
                                                            : CaseSensitivity::Insensitive,
            .fileMask = m_mask->text()};
}

SearchPanel::Scope SearchPanel::currentScope() const {
    // No cast from the combo's int: the two values are named, and a stray one
    // means the whole addon rather than an enum out of thin air.
    return m_scope->currentData().toInt() == std::to_underlying(Scope::CurrentFile)
               ? Scope::CurrentFile
               : Scope::Addon;
}

void SearchPanel::emitSearch() {
    if (m_queryEdit->text().isEmpty()) {
        clearResults();
        m_status->setText(tr("Type what to look for."));
        return;
    }
    emit searchRequested(buildQuery(), currentScope());
}

void SearchPanel::rerunLastQuery() {
    if (m_lastQuery.pattern.isEmpty())
        return;
    emit searchRequested(m_lastQuery, m_lastScope);
}

void SearchPanel::focusQuery(const QString& text) {
    if (!text.isEmpty())
        m_queryEdit->setText(text);
    m_queryEdit->setFocus();
    m_queryEdit->selectAll();
}

void SearchPanel::runQuery(const QString& text) {
    m_queryEdit->setText(text);
    emitSearch();
}

void SearchPanel::clearResults() {
    m_matches.clear();
    m_tree->clear();
    m_replace->setEnabled(false);
    m_status->clear();
    m_status->setToolTip({});
}

int SearchPanel::matchCount() const { return static_cast<int>(m_matches.size()); }

void SearchPanel::showError(const QString& message) {
    clearResults();
    m_status->setText(tr("The pattern could not be read: %1").arg(message));
}

void SearchPanel::showResults(const std::vector<io::search::Match>& matches,
                              const io::search::Query& query) {
    clearResults();
    m_matches = matches;
    m_lastQuery = query;
    m_lastScope = currentScope();

    const QSignalBlocker block(m_tree); // one updateReplaceEnabled at the end, not one per row
    QTreeWidgetItem* group = nullptr;
    QString groupPath;
    QString groupRelative;
    int inGroup = 0;
    // The count belongs next to the file name, not in the Line column -- there
    // it reads as a line number.
    const auto finishGroup = [&group, &groupRelative, &inGroup] {
        if (group != nullptr)
            group->setText(0, QStringLiteral("%1 (%2)").arg(groupRelative).arg(inGroup));
    };
    for (std::size_t i = 0; i < m_matches.size(); ++i) {
        const io::search::Match& match = m_matches.at(i);
        const QString absolute = io::toQString(match.file);
        if (group == nullptr || groupPath != absolute) {
            finishGroup();
            groupPath = absolute;
            groupRelative = match.relative;
            inGroup = 0;
            group = new QTreeWidgetItem(m_tree, {match.relative});
            group->setData(0, kPathRole, absolute);
            group->setData(0, kLineRole, 0); // the file itself, no line
            // One checkbox for the whole file: a replace is usually decided per
            // file, and ticking twenty lines by hand is not deciding.
            group->setFlags(group->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
            group->setCheckState(0, Qt::Checked);
            group->setExpanded(true);
        }
        ++inGroup;
        auto* row = new QTreeWidgetItem(
            group, {QString(), QString::number(match.line), match.context});
        row->setData(0, kIndexRole, static_cast<qulonglong>(i)); // no narrowing of a size
        row->setData(0, kPathRole, absolute);
        row->setData(0, kLineRole, match.line);
        row->setToolTip(2, match.context);
        row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
        row->setCheckState(0, Qt::Checked);
    }
    finishGroup();
    m_tree->resizeColumnToContents(0);
    m_tree->resizeColumnToContents(1);

    const int files = m_tree->topLevelItemCount();
    m_status->setText(tr("%1 match(es) in %2 file(s).").arg(m_matches.size()).arg(files));
    m_status->setToolTip(QStringLiteral("<qt>%1</qt>").arg(query.pattern.toHtmlEscaped()));
    updateReplaceEnabled();
}

std::vector<io::search::Match> SearchPanel::checkedMatches() const {
    std::vector<io::search::Match> chosen;
    for (int f = 0; f < m_tree->topLevelItemCount(); ++f) {
        const QTreeWidgetItem* group = m_tree->topLevelItem(f);
        for (int r = 0; r < group->childCount(); ++r) {
            const QTreeWidgetItem* row = group->child(r);
            if (row->checkState(0) != Qt::Checked)
                continue;
            const auto index = static_cast<std::size_t>(row->data(0, kIndexRole).toULongLong());
            if (index < m_matches.size())
                chosen.push_back(m_matches.at(index));
        }
    }
    return chosen;
}

void SearchPanel::updateReplaceEnabled() {
    bool anyChecked = false;
    for (int f = 0; f < m_tree->topLevelItemCount() && !anyChecked; ++f) {
        const QTreeWidgetItem* group = m_tree->topLevelItem(f);
        for (int r = 0; r < group->childCount() && !anyChecked; ++r)
            anyChecked = group->child(r)->checkState(0) == Qt::Checked;
    }
    m_replace->setEnabled(anyChecked);
}

} // namespace aoui::app
