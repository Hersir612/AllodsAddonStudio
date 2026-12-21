// The Corpus dock's own logic (app/CorpusPanel.h):
// what it finds in a folder, what an answer does to a row, what the filter
// hides, what the summary counts, and that a tick survives a rescan.
//
// The runs themselves are a subprocess and are proved by the gui_corpus
// self-test, which drives the real binary over the real corpus. Here the
// answers are handed in, except for the close-during-run regression.
#include <filesystem>
#include <memory>

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/CorpusPanel.h"
#include "base/fs_util.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

// A folder the panel will accept as an addon: it only needs the descriptor to
// be findable, not loadable -- scanning is not running.
void makeAddon(const fs::path& root, const char* name) {
    const fs::path dir = root / name;
    fs::create_directories(dir);
    QFile file(io::toQString(dir / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("<UIAddon><Name>x</Name></UIAddon>");
}

// A report shaped like the one `--emulate --json` prints, with as many errors
// as asked for.
[[nodiscard]] QJsonObject reportWith(int loadErrors, int handlerErrors) {
    const auto errors = [](int count) {
        QJsonArray out;
        for (int i = 0; i < count; ++i)
            out.append(QJsonObject{{QStringLiteral("message"), QStringLiteral("boom")}});
        return out;
    };
    return QJsonObject{
        {QStringLiteral("addon"), QStringLiteral("A")},
        {QStringLiteral("loadErrors"), errors(loadErrors)},
        {QStringLiteral("handlerErrors"), errors(handlerErrors)},
        {QStringLiteral("exitCode"), loadErrors + handlerErrors == 0 ? 0 : 1},
    };
}

class CorpusPanelTest : public QObject {
    Q_OBJECT

private slots:
    void closingDuringRunDoesNotAdvanceTheQueue() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        makeAddon(io::toPath(tmp.path()), "Alpha");
        makeAddon(io::toPath(tmp.path()), "Beta");
        auto panel = std::make_unique<app::CorpusPanel>();
        panel->setCorpusDir(tmp.path());
        const QSignalSpy done(panel.get(), &app::CorpusPanel::runFinished);
        panel->runNamed({QStringLiteral("Alpha"), QStringLiteral("Beta")});
        QVERIFY(panel->running());
        panel.reset();
        QCOMPARE(done.count(), 0);
    }

    void findsAddonFoldersAndNothingElse() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());
        makeAddon(root, "Alpha");
        makeAddon(root, "Beta");
        fs::create_directories(root / "NotAnAddon"); // no descriptor: not a row
        QFile stray(io::toQString(root / "readme.txt"));
        QVERIFY(stray.open(QIODevice::WriteOnly));
        stray.close();

        app::CorpusPanel panel;
        panel.setCorpusDir(tmp.path());
        QCOMPARE(panel.rowCount(), 2);
        QCOMPARE(panel.outcomeOf(QStringLiteral("Alpha")), app::CorpusPanel::Outcome::NotRun);
        // A name that is not there answers NotRun rather than inventing a row.
        QCOMPARE(panel.outcomeOf(QStringLiteral("Nope")), app::CorpusPanel::Outcome::NotRun);
    }

    void anAnswerDecidesTheRowByTheReportsOwnExitCode() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        makeAddon(io::toPath(tmp.path()), "Alpha");
        makeAddon(io::toPath(tmp.path()), "Beta");
        app::CorpusPanel panel;
        panel.setCorpusDir(tmp.path());

        panel.applyReport(QStringLiteral("Alpha"), reportWith(0, 0), 12);
        panel.applyReport(QStringLiteral("Beta"), reportWith(1, 2), 34);
        QCOMPARE(panel.outcomeOf(QStringLiteral("Alpha")), app::CorpusPanel::Outcome::Passed);
        QCOMPARE(panel.outcomeOf(QStringLiteral("Beta")), app::CorpusPanel::Outcome::Failed);
        // A run that produced no report at all is neither: it is Broken, and
        // the summary must not count it as an answer.
        panel.applyFailure(QStringLiteral("Alpha"), QStringLiteral("exit 2"));
        QCOMPARE(panel.outcomeOf(QStringLiteral("Alpha")), app::CorpusPanel::Outcome::Broken);
    }

    void theSummaryCountsEveryRow() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        for (const char* name : {"A", "B", "C"})
            makeAddon(io::toPath(tmp.path()), name);
        app::CorpusPanel panel;
        panel.setCorpusDir(tmp.path());
        QVERIFY(panel.summary().contains(QStringLiteral("3"))); // three not tried

        panel.applyReport(QStringLiteral("A"), reportWith(0, 0), 1);
        panel.applyReport(QStringLiteral("B"), reportWith(0, 1), 1);
        const QString summary = panel.summary();
        QVERIFY(summary.contains(QStringLiteral("1 passed")));
        QVERIFY(summary.contains(QStringLiteral("1 raised")));
    }

    void aTickSurvivesARescan() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        makeAddon(io::toPath(tmp.path()), "Alpha");
        makeAddon(io::toPath(tmp.path()), "Beta");
        app::CorpusPanel panel;
        panel.setCorpusDir(tmp.path());
        panel.setCheckedNames({QStringLiteral("Beta")});
        QCOMPARE(panel.checkedNames(), QStringList{QStringLiteral("Beta")});

        // A third addon turns up and the folder is rescanned: the tick is about
        // Beta, and Beta is still there (Qt Creator's itemdatacache).
        makeAddon(io::toPath(tmp.path()), "Gamma");
        panel.setCorpusDir(tmp.path());
        QCOMPARE(panel.rowCount(), 3);
        QCOMPARE(panel.checkedNames(), QStringList{QStringLiteral("Beta")});
    }

    void theFilterHidesRowsWithoutForgettingThem() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        makeAddon(io::toPath(tmp.path()), "Alpha");
        makeAddon(io::toPath(tmp.path()), "Beta");
        app::CorpusPanel panel;
        panel.setCorpusDir(tmp.path());
        panel.applyReport(QStringLiteral("Alpha"), reportWith(0, 0), 1);
        panel.applyReport(QStringLiteral("Beta"), reportWith(0, 1), 1);

        panel.setFilter(app::CorpusPanel::Filter::Failed);
        // Hiding is not forgetting: the rows and the summary are unchanged.
        QCOMPARE(panel.rowCount(), 2);
        QCOMPARE(panel.outcomeOf(QStringLiteral("Alpha")), app::CorpusPanel::Outcome::Passed);
        QVERIFY(panel.summary().contains(QStringLiteral("1 passed")));
    }

    void onlyTheAddonsActuallyRunAreCompared() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        makeAddon(io::toPath(tmp.path()), "Alpha");
        app::CorpusPanel panel;
        panel.setCorpusDir(tmp.path());
        // applyReport alone does not make a run: the collected set is what the
        // panel RAN, so a hand-fed answer contributes nothing to a comparison.
        panel.applyReport(QStringLiteral("Alpha"), reportWith(0, 0), 1);
        QVERIFY(panel.reports().isEmpty());
    }

    // The window runs the same two worlds the gates do. The raid pass could not
    // be asked for at all before: the subprocess got neither the raid world nor
    // the fight, so the raid baseline had nothing in the window to compare with.
    void theRaidPassRunsWhatTheRaidGateRuns() {
        app::CorpusPanel panel;
        const QString dir = QStringLiteral("/somewhere/Alpha");
        const QStringList ordinary = panel.argumentsFor(dir);
        QVERIFY(ordinary.contains(QStringLiteral("--exercise")));
        QVERIFY(!ordinary.contains(QStringLiteral("--fixture")));
        QVERIFY(!ordinary.contains(QStringLiteral("--scenario")));

        panel.setWorld(app::CorpusPanel::World::RaidBoss);
        QCOMPARE(panel.world(), app::CorpusPanel::World::RaidBoss);
        const QStringList raid = panel.argumentsFor(dir);
        const auto valueOf = [&raid](const char* flag) {
            const qsizetype at = raid.indexOf(QLatin1StringView(flag));
            return at >= 0 && at + 1 < raid.size() ? raid.at(at + 1) : QString();
        };
        QCOMPARE(raid.at(1), dir);
        QCOMPARE(valueOf("--ticks"), QStringLiteral("2400"));
        QCOMPARE(valueOf("--fixture"), QStringLiteral(":/emu/world_raid.json"));
        QCOMPARE(valueOf("--scenario"), QStringLiteral(":/emu/scenario_raidboss.json"));
        QVERIFY(raid.contains(QStringLiteral("--exercise")));
    }
};

} // namespace

QTEST_MAIN(CorpusPanelTest)
#include "test_corpus_panel.moc"
