#pragma once

#include <memory>
#include <vector>

#include <QFrame>
#include <QList>
#include <QPointer>

#include "app/locator.h"

class QLineEdit;
class QListView;

namespace aoui::app {

// The Ctrl+K quick-open popup: a query line over a ranked result list,
// centered over the main window. The window registers LocatorFilters
// (widgets / files / menu commands / API symbols); matching and ranking live
// in locator.h. Enter accepts, Tab completes, Esc restores the previous
// focus; an empty query lists the available filter prefixes.
class LocatorPopup : public QFrame {
    Q_OBJECT

public:
    explicit LocatorPopup(QWidget* parent);

    void addFilter(std::unique_ptr<LocatorFilter> filter);
    void open(); // (re)position over the parent, clear and focus the input

    // Model roles the row delegate paints from.
    static constexpr int kRoleExtra = Qt::UserRole + 1;
    static constexpr int kRoleRuns = Qt::UserRole + 2; // QList<MatchRun>

    // Test/inspection surface: drive the query directly and read the results.
    void setQuery(const QString& text);
    [[nodiscard]] const QList<LocatorEntry>& entries() const { return m_entries; }
    [[nodiscard]] QLineEdit* input() const { return m_input; }
    void acceptCurrent();
    void refresh();

public:
    // QObject declares eventFilter() public; the override keeps that visibility.
    bool eventFilter(QObject* watched, QEvent* event) override;

protected:
    void hideEvent(QHideEvent* event) override;

signals:
    void opened();

private:
    void completeCurrent(); // Tab: replace the input with the row's full text
    void moveSelection(int delta);
    void positionOverParent();

    QLineEdit* m_input = nullptr;
    QListView* m_list = nullptr;
    std::vector<std::unique_ptr<LocatorFilter>> m_filters;
    // The rows. The list's model is a QRangeModel looking straight at this
    // list (see refresh()), so there is one copy of the results, not two.
    QList<LocatorEntry> m_entries;
    QPointer<QWidget> m_previousFocus; // restored when the popup closes
};

} // namespace aoui::app
