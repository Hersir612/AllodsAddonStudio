#pragma once

#include <utility>
#include <vector>

#include <QSet>
#include <QWidget>

#include "app/references.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace aoui::app {

// The Usages dock: results of Edit ▸ Find Usages as a flat file / line /
// context table. Double-clicking a row asks the window to reveal the usage
// (select the object for an .xdb, open the file otherwise).
class UsagesView : public QWidget {
    Q_OBJECT

public:
    explicit UsagesView(QWidget* parent = nullptr);

    void clearResults();
    // Replace the table with the matches for `name`.
    void showUsages(const QString& name, const std::vector<refs::Usage>& usages);

    [[nodiscard]] int rowCount() const;
    void activateRelative(int direction); // F6-style cycling with wraparound

signals:
    void usageActivated(const QString& filePath, int line);
    // "Replace checked": the checked .lua rows, grouped file → 1-based lines.
    void replaceRequested(const QString& oldName, const QString& newName,
                          const std::vector<std::pair<std::filesystem::path, QSet<int>>>& rows);

private:
    void updateReplaceEnabled();

    QLabel* m_header = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLineEdit* m_replaceWith = nullptr;
    QPushButton* m_replaceBtn = nullptr;
    QString m_name; // the searched-for name (the replace's oldName)
};

} // namespace aoui::app
