#include "app/LocaleMatrix.h"

#include <map>
#include <memory>
#include <ranges>
#include <vector>

#include <QBrush>
#include <QColor>
#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "app/file_batch.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/text_file.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"

namespace aoui::app {

namespace {
const QColor kMissing(120, 50, 50); // a locale is missing this key
}

LocaleMatrix::LocaleMatrix(QWidget* parent) : QWidget(parent), m_table(new QTableWidget) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_header = new QLabel(tr("No addon open."));
    m_header->setStyleSheet(QStringLiteral("padding: 2px; font-weight: bold;"));
    layout->addWidget(m_header);

    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->setAlternatingRowColors(true);
    layout->addWidget(m_table, 1);
    connect(m_table, &QTableWidget::itemChanged, this, &LocaleMatrix::onCellChanged);
}

void LocaleMatrix::setAddon(model::UIAddon* addon) {
    const auto generation = ++m_generation;
    m_populating = true;
    m_cells.clear();
    m_table->clear();
    m_table->setRowCount(0);
    m_table->setColumnCount(0);

    if (addon == nullptr) {
        m_header->setText(tr("No addon open."));
        m_populating = false;
        return;
    }

    // Columns: each textsGroups locale whose UIRelatedTexts resolved on load.
    struct Group {
        QString label;
        std::vector<model::UITextResource> items;
    };
    std::vector<Group> groups;
    for (const model::UIRelatedTextsGroup& g : addon->textsGroups) {
        const auto* t = dynamic_cast<const model::UIRelatedTexts*>(g.texts.target);
        if (t == nullptr)
            continue;
        QString label = QString::fromStdString(g.groupName);
        if (label.isEmpty())
            label = io::toQString(t->directory.filename()); // e.g. "rus" / "eng"
        groups.push_back({.label = label, .items = t->items});
    }

    const auto texts = std::make_shared<std::map<std::filesystem::path, io::TextContent>>();
    schedule(this,
             {.title = tr("Loading translations…"),
              .work =
                  [groups, texts](base::Job& job) {
                      for (const auto& group : groups)
                          for (const auto& item : group.items) {
                              if (job.canceled())
                                  return;
                              const auto& ref = item.resource;
                              if (!ref.isIngame && !ref.empty()) {
                                  job.report(io::toQString(ref.fullPath().filename()));
                                  texts->emplace(ref.fullPath(), io::readTextFile(ref.fullPath()));
                              }
                          }
                  },
              .ready =
                  [this, groups, texts, generation] {
                      if (generation != m_generation)
                          return;
                      // Rows: the union of every locale's string keys, first-seen order.
                      std::vector<QString> keys;
                      QHash<QString, int> seen;
                      for (const Group& g : groups)
                          for (const model::UITextResource& item : g.items) {
                              const QString k = QString::fromStdString(
                                  item.name.empty() ? item.resource.file : item.name);
                              if (!seen.contains(k)) {
                                  seen.insert(k, static_cast<int>(keys.size()));
                                  keys.push_back(k);
                              }
                          }

                      m_table->setColumnCount(static_cast<int>(groups.size()));
                      m_table->setRowCount(static_cast<int>(keys.size()));
                      QStringList hcols;
                      for (const Group& g : groups)
                          hcols << g.label;
                      m_table->setHorizontalHeaderLabels(hcols);
                      QStringList hrows;
                      for (const QString& k : keys)
                          hrows << k;
                      m_table->setVerticalHeaderLabels(hrows);

                      int missing = 0;
                      // Column and row are table coordinates, so they come out of the walks over
                      // the groups and the keys instead of indexing them back.
                      for (const auto& [colIndex, group] : std::views::enumerate(groups)) {
                          const auto col = static_cast<int>(colIndex);
                          QHash<QString, const model::UITextResource*> byName;
                          for (const model::UITextResource& item : group.items)
                              byName.insert(QString::fromStdString(
                                                item.name.empty() ? item.resource.file : item.name),
                                            &item);

                          for (const auto& [rowIndex, key] : std::views::enumerate(keys)) {
                              const auto row = static_cast<int>(rowIndex);
                              auto* cell = new QTableWidgetItem;
                              const auto found = byName.constFind(key);
                              if (found == byName.constEnd()) {
                                  cell->setText(QStringLiteral("—"));
                                  cell->setBackground(kMissing);
                                  cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
                                  ++missing;
                              } else if (const model::TextRef& ref = found.value()->resource;
                                         ref.isIngame || ref.empty()) {
                                  cell->setText(tr("(in-game)"));
                                  cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
                              } else if (const io::TextContent& tc = texts->at(ref.fullPath());
                                         !tc.ok) {
                                  cell->setText(tr("(file missing)"));
                                  cell->setBackground(kMissing);
                                  cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
                              } else {
                                  cell->setText(tc.text);
                                  // editable -> remembers its file
                                  m_cells.insert(cell,
                                                 {.path = ref.fullPath(), .encoding = tc.encoding});
                              }
                              m_table->setItem(row, col, cell);
                          }
                      }
                      m_table->resizeColumnsToContents();

                      m_header->setText(tr("%1 keys × %2 locale(s) — %3 missing")
                                            .arg(keys.size())
                                            .arg(groups.size())
                                            .arg(missing));
                      m_populating = false;
                  },
              .key = QStringLiteral("locale")});
}

void LocaleMatrix::onCellChanged(QTableWidgetItem* item) {
    if (m_populating)
        return;
    const auto it = m_cells.constFind(item);
    if (it == m_cells.constEnd())
        return; // a missing / in-game cell -- nothing to write
    emit edited();
    schedule(this, {.title = tr("Saving translation…"),
                    .work =
                        [cell = it.value(), text = item->text()](base::Job& job) {
                            FileBatch batch(job);
                            if (!io::writeTextFile(batch.stage(cell.path), text, cell.encoding)) {
                                job.error() =
                                    tr("Could not write %1").arg(io::toQString(cell.path));
                                return;
                            }
                            batch.commit();
                        },
                    .ready =
                        [this] {
                            emit edited();
                            emit fileSaved();
                        },
                    .access = Access::Document,
                    .aborted =
                        [this, item, generation = m_generation, path = it.value().path] {
                            if (generation != m_generation || !m_cells.contains(item))
                                return;
                            const QSignalBlocker block(m_table);
                            item->setBackground(QBrush(QColor(200, 60, 60)));
                            item->setToolTip(tr("Could not write %1").arg(io::toQString(path)));
                        }});
}

} // namespace aoui::app
