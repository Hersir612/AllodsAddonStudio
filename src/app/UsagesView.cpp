#include "app/UsagesView.h"

#include <algorithm>
#include <vector>
#include <utility>
#include <filesystem>

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <QSettings>

#include "app/references.h"
#include "base/fs_util.h"

namespace aoui::app {

namespace {
constexpr int kPathRole = Qt::UserRole;
constexpr int kLineRole = Qt::UserRole + 1;
} // namespace

UsagesView::UsagesView(QWidget* parent)
    : QWidget(parent), m_header(new QLabel), m_tree(new QTreeWidget) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);

    layout->addWidget(m_header);

    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("File"), tr("Line"), tr("Context")});
    m_tree->setRootIsDecorated(false);
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(true);
    layout->addWidget(m_tree, 1);

    // Column widths persist across sessions.
    if (const QByteArray state =
            QSettings().value(QStringLiteral("usages/columns")).toByteArray();
        !state.isEmpty())
        m_tree->header()->restoreState(state);
    connect(m_tree->header(), &QHeaderView::sectionResized, this, [this] {
        QSettings().setValue(QStringLiteral("usages/columns"), m_tree->header()->saveState());
    });

    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        emit usageActivated(item->data(0, kPathRole).toString(),
                            item->data(0, kLineRole).toInt());
    });

    // Partial replace over the checked .lua rows (string-literals-only, the
    // rename machinery's rules) — the dry-run preview grown interactive.
    auto* replaceRow = new QHBoxLayout;
    m_replaceWith = new QLineEdit(this);
    m_replaceWith->setPlaceholderText(tr("Replace checked with…"));
    m_replaceBtn = new QPushButton(tr("Replace"), this);
    m_replaceBtn->setEnabled(false);
    replaceRow->addWidget(m_replaceWith, 1);
    replaceRow->addWidget(m_replaceBtn);
    layout->addLayout(replaceRow);
    clearResults();
    connect(m_replaceWith, &QLineEdit::textChanged, this,
            &UsagesView::updateReplaceEnabled);
    connect(m_tree, &QTreeWidget::itemChanged, this, &UsagesView::updateReplaceEnabled);
    connect(m_replaceBtn, &QPushButton::clicked, this, [this] {
        std::vector<std::pair<std::filesystem::path, QSet<int>>> rows;
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            const QTreeWidgetItem* item = m_tree->topLevelItem(i);
            if (item->checkState(0) != Qt::Checked)
                continue;
            const std::filesystem::path file =
                io::toPath(item->data(0, kPathRole).toString());
            const int line = item->data(0, kLineRole).toInt();
            const auto it = std::ranges::find_if(
                rows, [&](const auto& r) { return r.first == file; });
            if (it == rows.end())
                rows.emplace_back(file, QSet<int>{line});
            else
                it->second.insert(line);
        }
        if (!rows.empty())
            emit replaceRequested(m_name, m_replaceWith->text().trimmed(), rows);
    });
}

int UsagesView::rowCount() const { return m_tree->topLevelItemCount(); }

void UsagesView::activateRelative(int direction) {
    const int count = m_tree->topLevelItemCount();
    if (count == 0)
        return;
    int row = m_tree->indexOfTopLevelItem(m_tree->currentItem());
    row = ((row + direction) % count + count) % count;
    QTreeWidgetItem* item = m_tree->topLevelItem(row);
    m_tree->setCurrentItem(item);
    m_tree->scrollToItem(item);
    emit usageActivated(item->data(0, kPathRole).toString(),
                        item->data(0, kLineRole).toInt());
}

void UsagesView::updateReplaceEnabled() {
    bool anyChecked = false;
    for (int i = 0; i < m_tree->topLevelItemCount() && !anyChecked; ++i)
        anyChecked = m_tree->topLevelItem(i)->checkState(0) == Qt::Checked;
    m_replaceBtn->setEnabled(anyChecked && !m_replaceWith->text().trimmed().isEmpty() &&
                             m_replaceWith->text().trimmed() != m_name);
}

void UsagesView::clearResults() {
    m_name.clear();
    m_tree->clear();
    m_replaceWith->clear();
    m_replaceBtn->setEnabled(false);
    m_header->setText(tr("Edit ▸ Find Usages lists every mention of the "
                         "selected object here."));
}

void UsagesView::showUsages(const QString& name, const std::vector<refs::Usage>& usages) {
    m_name = name;
    m_tree->clear();
    m_header->setText(usages.empty()
                          ? tr("“%1” — no usages found.").arg(name)
                          : tr("“%1” — %2 usage(s):").arg(name).arg(usages.size()));
    for (const refs::Usage& u : usages) {
        auto* item = new QTreeWidgetItem(
            m_tree, {u.relative, QString::number(u.line), u.context});
        item->setData(0, kPathRole, io::toQString(u.file));
        item->setData(0, kLineRole, u.line);
        item->setToolTip(2, u.context);
        // Only .lua rows are replaceable (string-literal rewriting) — other
        // file kinds stay navigation-only.
        if (u.relative.endsWith(QLatin1String(".lua"), Qt::CaseInsensitive)) {
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, Qt::Checked);
        }
    }
    m_tree->resizeColumnToContents(0);
    m_tree->resizeColumnToContents(1);
    updateReplaceEnabled();
}

} // namespace aoui::app
