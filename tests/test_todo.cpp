// The TODO scanner: what counts as a note (comments only), what a cp1251
// script yields, and how the notes sit in the Problems dock beside the
// validator's own findings without being counted as warnings.

#include <cstddef>
#include <optional>
#include <vector>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include "app/IssuesPanel.h"
#include "app/issue.h"
#include "app/todo_scan.h"
#include "base/fs_util.h"
#include "io/lua_text.h"

using namespace aoui::app;
namespace io = aoui::io;

namespace {

class TestTodo : public QObject {
    Q_OBJECT

private slots:
    void findsNotesInCommentsOnly();
    void keywordsAreWholeWordsAndConfigurable();
    void readsThemOutOfACp1251File();
    void theProblemsDockKeepsThemOutOfTheWarningCount();
    void aSuppressedFindingGoesAwayAndComesBack();
};

// Suppressions in the Problems dock: a finding somebody has looked at and does
// not want to be told about again. Identity is category + target + message, so
// the same warning about another widget is another warning.
void TestTodo::aSuppressedFindingGoesAwayAndComesBack() {
    IssuesPanel panel;
    const auto* tree = panel.findChild<QTreeWidget*>();
    QVERIFY(tree != nullptr);

    const validate::Issue about1{.severity = validate::Issue::Severity::Warning,
                                 .category = QStringLiteral("naming"),
                                 .message = QStringLiteral("non-ASCII name"),
                                 .target = QStringLiteral("PanelOne"),
                                 .line = 0};
    validate::Issue about2 = about1;
    about2.target = QStringLiteral("PanelTwo");
    panel.setIssues({about1, about2});
    QCOMPARE(tree->topLevelItemCount(), 2);

    // With no addon open there is nothing to key a suppression by, and asking
    // for one must change nothing rather than remember it somewhere unnamed.
    panel.suppress(about1);
    QCOMPARE(tree->topLevelItemCount(), 2);

    panel.setSuppressionKey(QStringLiteral("suppressions/test"));
    panel.suppress(about1);
    QCOMPARE(tree->topLevelItemCount(), 1); // the other widget's warning stays
    QCOMPARE(panel.suppressedCount(), 1);
    QCOMPARE(tree->topLevelItem(0)->text(1), QStringLiteral("non-ASCII name"));

    // A suppression is per addon: another key hides nothing.
    panel.setSuppressionKey(QStringLiteral("suppressions/other"));
    QCOMPARE(tree->topLevelItemCount(), 2);

    // ...and it survives coming back to the first one, because it is stored.
    panel.setSuppressionKey(QStringLiteral("suppressions/test"));
    QCOMPARE(tree->topLevelItemCount(), 1);

    // Shown-anyway puts it back on screen without un-suppressing it.
    panel.setShowSuppressed(true);
    QCOMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(panel.suppressedCount(), 1);

    panel.setShowSuppressed(false);
    panel.clearSuppressions();
    QCOMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(panel.suppressedCount(), 0);
}

void TestTodo::findsNotesInCommentsOnly() {
    const QString lua =
        QStringLiteral("-- TODO: split this function\n"
                       "local caption = \"TODO: not a note, the addon shows this\"\n"
                       "local todoCount = 0 -- FIXME the counter never resets\n"
                       "--[[ HACK: long comment\n"
                       "     still the same comment ]]\n"
                       "function TODOSomething() end\n");
    const std::vector<todo::Finding> found = todo::scan(lua, todo::defaultKeywords());
    QCOMPARE(found.size(), std::size_t{3});
    QCOMPARE(found.at(0).line, 1);
    QCOMPARE(found.at(0).keyword, QStringLiteral("TODO"));
    QCOMPARE(found.at(0).text, QStringLiteral("split this function"));
    // Line 2 is a string the addon displays, not a note to the author.
    QCOMPARE(found.at(1).line, 3);
    QCOMPARE(found.at(1).keyword, QStringLiteral("FIXME"));
    QCOMPARE(found.at(1).text, QStringLiteral("the counter never resets"));
    QCOMPARE(found.at(2).line, 4);
    QCOMPARE(found.at(2).keyword, QStringLiteral("HACK"));
    // `TODOSomething` is an identifier, and `todoCount` is not even the word.
}

void TestTodo::keywordsAreWholeWordsAndConfigurable() {
    const QString lua = QStringLiteral("-- NOTE: keep\n-- REVIEW: mine\n");
    QCOMPARE(todo::scan(lua, todo::defaultKeywords()).size(), std::size_t{1});
    const std::vector<todo::Finding> mine = todo::scan(lua, {QStringLiteral("REVIEW")});
    QCOMPARE(mine.size(), std::size_t{1});
    QCOMPARE(mine.at(0).keyword, QStringLiteral("REVIEW"));
    // An empty keyword list is how the page switches the scan off.
    QVERIFY(todo::scan(lua, {}).empty());
}

void TestTodo::readsThemOutOfACp1251File() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("Init.lua"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    // cp1251 bytes, the encoding the game's own scripts come in.
    const QString note = QStringLiteral("-- TODO: починить прицел\n");
    const std::optional<QByteArray> bytes = io::encodeLuaText(
        note, io::LuaEncoding::Cp1251, io::EndingConversion::Verbatim, io::ByteOrderMark::Absent);
    QVERIFY(bytes.has_value());
    file.write(*bytes);
    file.close();

    const io::LuaText read = io::readLuaText(io::toPath(path));
    QVERIFY(read.ok);
    QCOMPARE(read.encoding, io::LuaEncoding::Cp1251);
    const std::vector<todo::Finding> found = todo::scan(read.text, todo::defaultKeywords());
    QCOMPARE(found.size(), std::size_t{1});
    QCOMPARE(found.at(0).text, QStringLiteral("починить прицел"));
}

void TestTodo::theProblemsDockKeepsThemOutOfTheWarningCount() {
    IssuesPanel panel;
    panel.setIssues({{.severity = validate::Issue::Severity::Warning,
                      .category = QStringLiteral("Unknown name"),
                      .message = QStringLiteral("GetChildChecked(\"nope\")"),
                      .target = QStringLiteral("/addon/Init.lua"),
                      .line = 7}});
    QCOMPARE(panel.errorCount(), 0);
    QCOMPARE(panel.warningCount(), 1);

    panel.setSourceIssues(QStringLiteral("todo"),
                          {{.severity = validate::Issue::Severity::Info,
                            .category = QStringLiteral("TODO"),
                            .message = QStringLiteral("TODO: split this function"),
                            .target = QStringLiteral("/addon/Init.lua"),
                            .line = 1}});
    // The note is listed, and the badge is unmoved: a note is neither an error
    // nor a warning, and counting it as one would make the badge useless.
    QCOMPARE(panel.errorCount(), 0);
    QCOMPARE(panel.warningCount(), 1);
    auto* const tree = panel.findChild<QTreeWidget*>();
    QVERIFY(tree != nullptr);
    QCOMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("TODO"));

    // …and the notes navigate like any other row.
    const QSignalSpy activated(&panel, &IssuesPanel::issueActivated);
    tree->setCurrentItem(tree->topLevelItem(0));
    panel.activateNext();
    QCOMPARE(activated.count(), 1);
    QCOMPARE(activated.at(0).at(0).toString(), QStringLiteral("/addon/Init.lua"));
    QCOMPARE(activated.at(0).at(1).toInt(), 1);

    panel.setSourceIssues(QStringLiteral("todo"), {});
    QCOMPARE(tree->topLevelItemCount(), 1);
}

} // namespace

QTEST_MAIN(TestTodo)
#include "test_todo.moc"
