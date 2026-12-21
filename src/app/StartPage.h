#pragma once

#include <QStringList>
#include <QWidget>

class QLabel;
class QVBoxLayout;

namespace aoui::app {

// What the Editor tab shows while no addon is open.
//
// An empty canvas between empty panels says nothing about what the program is
// for or where to begin; the only hint used to be one line in the Output log.
// The page puts the three ways in -- create, open, reopen -- where the eye
// already is, and under them the order things are done in once an addon is on
// screen, because "what do I click" is a question about the second minute as
// much as the first.
//
// It owns no document and opens nothing itself: the buttons emit, the window
// (which owns the unsaved-changes question and the loader) acts.
class StartPage : public QWidget {
    Q_OBJECT

public:
    explicit StartPage(QWidget* parent = nullptr);

    // The recently opened addons, newest first -- the same list as File ▸ Open
    // Recent. An entry that is no longer on disk is shown but cannot be chosen.
    void setRecentFiles(const QStringList& files);

signals:
    void newAddonRequested();
    void openAddonRequested();
    void recentFileRequested(const QString& file);

private:
    QVBoxLayout* m_recentBox = nullptr; // the rows under "Recent"
    QLabel* m_recentHeader = nullptr;   // hidden with an empty list
};

} // namespace aoui::app
