#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QMenu;

namespace aoui::app {

// File ▸ Open Recent: the list of the addons opened lately (newest first,
// persisted in QSettings) and the menu that shows it.
//
// It knows nothing of the document or of the window: choosing an entry is
// announced, and opening it is the window's business.
class RecentFiles final : public QObject {
    Q_OBJECT

public:
    // `menu` is the (empty) submenu to fill; it must outlive this object.
    RecentFiles(QMenu& menu, QObject* parent);

    // The stored list, newest first. An entry may no longer be on disk.
    [[nodiscard]] static QStringList files();

    // Prepend + dedupe + cap the list, then rebuild.
    void remember(const QString& rootFile);

    // Rebuild the menu from QSettings.
    void rebuild();

signals:
    // The list as it is being shown, sent on every rebuild.
    void listed(const QStringList& files);
    // An entry of the menu was chosen.
    void openRequested(const QString& file);

private:
    QMenu* m_menu = nullptr;
};

} // namespace aoui::app
