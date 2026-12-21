#pragma once

#include <cstdint>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QWidget>

class QComboBox;
class QLabel;
class QProcess;
class QTimer;
class QToolBar;
class QTreeWidget;
class QTreeWidgetItem;

namespace aoui::app {

// The "Corpus" dock: thirty-two published addons, run from inside the editor.
//
// The corpus has been the project's best oracle since the emulator existed, and
// it was reachable only from a terminal (`--emulate --corpus`) or from ctest.
// That is the gap this closes: the same runs, from the window, with a row per
// addon that says what happened and a way to walk from a failure straight into
// the debugger.
//
// EACH ADDON RUNS IN ITS OWN PROCESS -- the editor's own binary, with the same
// flags the ctest gate uses. Not because a subprocess is elegant, but because
// the emulator runs in the GUI thread and parks a stop in a nested event loop:
// thirty-two in-process runs would freeze the window for minutes and take it
// down with the first addon that manages to crash. A process per addon also
// means what the panel measures is exactly what the gate measures, down to the
// binary.
class CorpusPanel : public QWidget {
    Q_OBJECT

public:
    // What a run said about one addon.
    enum class Outcome : std::uint8_t {
        NotRun, // never started, or the list was just rescanned
        Passed, // the run finished and raised nothing
        Failed, // the run finished and the addon raised
        Broken, // the run itself did not finish (could not load, crashed, timed out)
    };

    // Which addons a Run button means.
    enum class Which : std::uint8_t { All, Checked, Failed };
    // Which rows the list shows.
    enum class Filter : std::uint8_t { All, Passed, Failed, NotRun };
    // Which world a pass runs the addons in -- exactly the two the ctest gates
    // run: the plain one, and the raid with the boss fight played over 2400
    // ticks. The raid gate could not be reproduced from the window before.
    enum class World : std::uint8_t { Ordinary, RaidBoss };

    explicit CorpusPanel(QWidget* parent = nullptr);
    ~CorpusPanel() override; // out-of-line: QProcess is incomplete here

    // A QWidget with live child pointers and a running process: copying is meaningless.
    CorpusPanel(const CorpusPanel&) = delete ("widgets are not copyable");
    CorpusPanel& operator=(const CorpusPanel&) = delete ("widgets are not copyable");
    CorpusPanel(CorpusPanel&&) = delete ("widgets are not copyable");
    CorpusPanel& operator=(CorpusPanel&&) = delete ("widgets are not copyable");

    // Point at a folder of addon folders and rebuild the list. Ticks the boxes
    // that were ticked for the names it still finds (Qt Creator's
    // itemdatacache: a rescan must not undo a selection somebody made).
    void setCorpusDir(const QString& dir);
    [[nodiscard]] QString corpusDir() const { return m_dir; }

    [[nodiscard]] int rowCount() const;
    [[nodiscard]] QStringList checkedNames() const;
    void setCheckedNames(const QStringList& names);
    [[nodiscard]] Outcome outcomeOf(const QString& name) const;

    // What a finished run says about one addon. Public because a suite must be
    // able to hand the panel an answer without standing up a process -- the
    // rows, the counters and the filter are the panel's own logic and deserve
    // to be tested without one.
    void applyReport(const QString& name, const QJsonObject& report, qint64 ms);
    void applyFailure(const QString& name, const QString& why);

    void run(Which which);
    void runOne(const QString& name);
    // A named set, in the given order. For the documentation shot, which needs
    // rows that say something and cannot click three of them.
    void runNamed(const QStringList& names);
    void stop();
    [[nodiscard]] bool running() const;

    void setFilter(Filter filter);
    void setWorld(World world);
    [[nodiscard]] World world() const { return m_world; }
    // The command line one addon's subprocess gets. Public so a suite can hold
    // it to the gates' own without starting a process.
    [[nodiscard]] QStringList argumentsFor(const QString& addonDir) const;
    [[nodiscard]] QString summary() const;
    // Every report collected since the last run started, in the order the
    // addons were run -- what a baseline comparison is made of.
    [[nodiscard]] QJsonArray reports() const;
    // Hold the collected reports to a recorded baseline (emu/corpus_baseline.h)
    // and say what moved. Returns the number of fields that differ; -1 when the
    // file could not be read.
    [[nodiscard]] int compareToBaseline(const QString& baselineFile);

signals:
    // A failing addon somebody wants to look at: the window opens it and arms a
    // breakpoint on the error. The panel does not own a document and so cannot
    // do either.
    void debugRequested(const QString& addonDir);
    // Anything worth a line in the Output dock. The panel has no logger of its
    // own for the same reason every other dock does not.
    void message(const QString& text);
    void runFinished();

private:
    struct Row {
        QString name;
        QString dir; // absolute path of the addon folder
        Outcome outcome = Outcome::NotRun;
        int loadErrors = 0;
        int handlerErrors = 0;
        qint64 ms = 0;
        QString note; // why a Broken row is broken
        QJsonObject report;
    };

    void rescan();
    void rebuildTree();
    void startNext();
    void onProcessFinished(int exitCode);
    void showContextMenu(const QPoint& where);
    void updateSummary();
    [[nodiscard]] Row* rowByName(const QString& name);
    [[nodiscard]] const Row* rowByName(const QString& name) const;

    QString m_dir;
    std::vector<Row> m_rows;
    QStringList m_queue; // names still to run, in order
    QStringList m_ran;   // names run since the current pass started, in order
    QProcess* m_process = nullptr;
    QTimer* m_watchdog = nullptr;
    QString m_current; // the name the running process is about
    qint64 m_startedAt = 0;
    Filter m_filter = Filter::All;
    World m_world = World::Ordinary;

    QTreeWidget* m_tree = nullptr;
    QToolBar* m_bar = nullptr;
    QComboBox* m_filterBox = nullptr;
    QComboBox* m_worldBox = nullptr;
    QLabel* m_summary = nullptr;
};

} // namespace aoui::app
