// The Search dock (app/SearchPanel.h): the panel builds the query its switches
// describe, groups the results by file, and hands back exactly the rows that
// are checked -- which is what the window then rewrites on disk.
#include <cstddef>
#include <filesystem>
#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalSpy>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include "app/SearchPanel.h"
#include "io/text_search.h"
#include "support/widget_probe.h"

using namespace aoui;
using app::SearchPanel;
using testsupport::switchNamed;
using io::search::CaseSensitivity;
using io::search::Match;
using io::search::MatchKind;
using io::search::Query;

namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::vector<Match> twoFilesOfMatches() {
    return {{.file = fs::path("/addon/Scripts/A.lua"),
             .relative = QStringLiteral("Scripts/A.lua"),
             .line = 3,
             .column = 10,
             .length = 3,
             .context = QStringLiteral("local a = \"tag\"")},
            {.file = fs::path("/addon/Scripts/A.lua"),
             .relative = QStringLiteral("Scripts/A.lua"),
             .line = 7,
             .column = 4,
             .length = 3,
             .context = QStringLiteral("b(\"tag\")")},
            {.file = fs::path("/addon/Widgets/W.(Widget).xdb"),
             .relative = QStringLiteral("Widgets/W.(Widget).xdb"),
             .line = 1,
             .column = 8,
             .length = 3,
             .context = QStringLiteral("<Name>tag</Name>")}};
}

class TestSearchPanel : public QObject {
    Q_OBJECT

private slots:
    // The panel remembers its switches between sessions, so a case must not
    // inherit the previous one's habits -- nor the previous RUN's.
    void init() {
        QSettings settings;
        settings.remove(QStringLiteral("search"));
        settings.sync();
    }

    void resultsAreGroupedByFile() {
        SearchPanel panel;
        panel.showResults(twoFilesOfMatches(),
                          {.pattern = QStringLiteral("tag"),
                           .kind = MatchKind::Substring,
                           .caseSensitivity = CaseSensitivity::Insensitive,
                           .fileMask = {}});
        const auto* tree = panel.findChild<QTreeWidget*>();
        QVERIFY(tree != nullptr);
        QCOMPARE(tree->topLevelItemCount(), 2);      // two files
        QCOMPARE(tree->topLevelItem(0)->childCount(), 2); // two hits in the first
        QCOMPARE(tree->topLevelItem(1)->childCount(), 1);
        QCOMPARE(panel.matchCount(), 3);
        // The group row carries the count of what is under it, beside the name
        // (in the Line column it would read as a line number).
        QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Scripts/A.lua (2)"));
    }

    void unTickingAFileDropsAllOfItsLines() {
        SearchPanel panel;
        panel.showResults(twoFilesOfMatches(),
                          {.pattern = QStringLiteral("tag"),
                           .kind = MatchKind::Substring,
                           .caseSensitivity = CaseSensitivity::Insensitive,
                           .fileMask = {}});
        const auto* tree = panel.findChild<QTreeWidget*>();
        tree->topLevelItem(0)->setCheckState(0, Qt::Unchecked);
        const std::vector<Match> chosen = panel.checkedMatches();
        QCOMPARE(chosen.size(), std::size_t{1}); // only the other file's hit is left
        QCOMPARE(chosen.at(0).relative, QStringLiteral("Widgets/W.(Widget).xdb"));
    }

    void everyRowStartsCheckedAndUncheckingRemovesItFromTheReplace() {
        SearchPanel panel;
        panel.showResults(twoFilesOfMatches(),
                          {.pattern = QStringLiteral("tag"),
                           .kind = MatchKind::Substring,
                           .caseSensitivity = CaseSensitivity::Insensitive,
                           .fileMask = {}});
        QCOMPARE(panel.checkedMatches().size(), std::size_t{3});

        const auto* tree = panel.findChild<QTreeWidget*>();
        tree->topLevelItem(0)->child(1)->setCheckState(0, Qt::Unchecked);
        const std::vector<Match> chosen = panel.checkedMatches();
        QCOMPARE(chosen.size(), std::size_t{2});
        QCOMPARE(chosen.at(0).line, 3);
        QCOMPARE(chosen.at(1).relative, QStringLiteral("Widgets/W.(Widget).xdb"));
    }

    void theSwitchesDecideTheQuery() {
        SearchPanel panel;
        const QSignalSpy spy(&panel, &SearchPanel::searchRequested);

        switchNamed(panel, QStringLiteral("Case"))->setChecked(true);
        switchNamed(panel, QStringLiteral("Whole words"))->setChecked(true);
        panel.runQuery(QStringLiteral("HealthBar"));

        QCOMPARE(spy.count(), 1);
        const auto query = spy.at(0).at(0).value<Query>();
        QCOMPARE(query.pattern, QStringLiteral("HealthBar"));
        QCOMPARE(query.kind, MatchKind::WholeWords);
        QCOMPARE(query.caseSensitivity, CaseSensitivity::Sensitive);
    }

    void aRegexQueryTurnsWholeWordsOff() {
        // The two are different languages for the same field; letting both be
        // on would make the query mean something no user asked for.
        SearchPanel panel;
        QCheckBox* words = switchNamed(panel, QStringLiteral("Whole words"));
        QCheckBox* regex = switchNamed(panel, QStringLiteral("Regular expression"));
        words->setChecked(true);
        regex->setChecked(true);
        QVERIFY(!words->isChecked());
        QVERIFY(!words->isEnabled());

        const QSignalSpy spy(&panel, &SearchPanel::searchRequested);
        panel.runQuery(QStringLiteral("Health(.*)"));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).value<Query>().kind, MatchKind::Regex);
    }

    void aRerunRepeatsTheQueryAndItsScope() {
        // What a replace does to show what is left: the scope has to come back
        // with it, or a search of one script would answer about the addon.
        SearchPanel panel;
        for (QComboBox* box : panel.findChildren<QComboBox*>())
            box->setCurrentIndex(1); // "Current script"
        panel.runQuery(QStringLiteral("tag"));
        // The window answers a request with the query it was handed.
        panel.showResults(twoFilesOfMatches(),
                          {.pattern = QStringLiteral("tag"),
                           .kind = MatchKind::Substring,
                           .caseSensitivity = CaseSensitivity::Insensitive,
                           .fileMask = {}});

        const QSignalSpy spy(&panel, &SearchPanel::searchRequested);
        panel.rerunLastQuery();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(1).value<SearchPanel::Scope>(),
                 SearchPanel::Scope::CurrentFile);
    }

    void aRerunBeforeAnySearchIsSilent() {
        SearchPanel panel;
        const QSignalSpy spy(&panel, &SearchPanel::searchRequested);
        panel.rerunLastQuery();
        QCOMPARE(spy.count(), 0);
    }

    void anEmptyQueryAsksForNothing() {
        SearchPanel panel;
        const QSignalSpy spy(&panel, &SearchPanel::searchRequested);
        panel.runQuery(QString());
        QCOMPARE(spy.count(), 0);
    }

    void anErrorIsNotAnEmptyResultList() {
        SearchPanel panel;
        panel.showResults(twoFilesOfMatches(),
                          {.pattern = QStringLiteral("tag"),
                           .kind = MatchKind::Substring,
                           .caseSensitivity = CaseSensitivity::Insensitive,
                           .fileMask = {}});
        QCOMPARE(panel.matchCount(), 3);

        panel.showError(QStringLiteral("missing )"));
        QCOMPARE(panel.matchCount(), 0);
        QVERIFY(panel.checkedMatches().empty());
    }

    void aShortDockShowsTheReasonAndReplacementBeforeResults() {
        QScrollArea dock;
        auto* panel = new SearchPanel(&dock);
        dock.setWidgetResizable(true);
        dock.setWidget(panel);
        dock.resize(800, 190);
        dock.show();
        panel->focusQuery(QStringLiteral("["));
        panel->showError(QStringLiteral("missing ]"));

        const auto* status = panel->findChild<QLabel*>();
        const auto* tree = panel->findChild<QTreeWidget*>();
        QVERIFY(status != nullptr && tree != nullptr);
        QTRY_VERIFY(!status->visibleRegion().isEmpty());
        QVERIFY(status->text().contains(QStringLiteral("missing ]")));
        QVERIFY(status->geometry().bottom() < tree->geometry().top());
        auto* query = panel->focusWidget();
        QVERIFY(qobject_cast<QLineEdit*>(query) != nullptr);
        QTest::keyClick(query, Qt::Key_Tab);
        const auto* replacement = qobject_cast<QLineEdit*>(panel->focusWidget());
        QVERIFY(replacement != nullptr);
        QVERIFY(replacement->placeholderText().startsWith(QStringLiteral("Replace")));
        QVERIFY(replacement->geometry().bottom() < tree->geometry().top());
        QVERIFY(!replacement->visibleRegion().isEmpty());

        panel->showResults({}, {.pattern = QStringLiteral("absent"), .fileMask = {}});
        QVERIFY(status->text().startsWith(QStringLiteral("0 ")));
        QVERIFY(!status->text().contains(QStringLiteral("missing ]")));
    }

    void activatingARowNamesItsFileAndLine() {
        SearchPanel panel;
        panel.showResults(twoFilesOfMatches(),
                          {.pattern = QStringLiteral("tag"),
                           .kind = MatchKind::Substring,
                           .caseSensitivity = CaseSensitivity::Insensitive,
                           .fileMask = {}});
        const QSignalSpy spy(&panel, &SearchPanel::matchActivated);
        auto* tree = panel.findChild<QTreeWidget*>();
        emit tree->itemActivated(tree->topLevelItem(0)->child(1), 0);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(1).toInt(), 7);
    }

    void replaceHandsOverTheCheckedRowsAndTheQueryTheyCameFrom() {
        SearchPanel panel;
        const Query query{.pattern = QStringLiteral("tag"),
                          .kind = MatchKind::WholeWords,
                          .caseSensitivity = CaseSensitivity::Sensitive,
                          .fileMask = QStringLiteral("*.lua")};
        panel.showResults(twoFilesOfMatches(), query);

        const auto* tree = panel.findChild<QTreeWidget*>();
        tree->topLevelItem(1)->child(0)->setCheckState(0, Qt::Unchecked); // leave the .xdb out

        const QSignalSpy spy(&panel, &SearchPanel::replaceRequested);
        for (QPushButton* button : panel.findChildren<QPushButton*>())
            if (button->text() == QStringLiteral("Replace checked"))
                button->click();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).value<std::vector<Match>>().size(), std::size_t{2});
        QCOMPARE(spy.at(0).at(2).value<Query>().fileMask, QStringLiteral("*.lua"));
    }
};

} // namespace

QTEST_MAIN(TestSearchPanel)
#include "test_search_panel.moc"
