// The script editor's find bar (app/FindBar.h): what it finds in the buffer,
// how F3 walks the hits, and that a replace-all is ONE undo step -- the thing
// that separates a find bar from a batch of edits.

#include <QCheckBox>
#include <QLineEdit>
#include <QToolButton>
#include <QtTest/QtTest>

#include "app/CodeEdit.h"
#include "app/FindBar.h"
#include "support/widget_probe.h"

using namespace aoui;
using app::CodeEdit;
using app::FindBar;
using testsupport::switchNamed;

namespace {

constexpr auto kScript = "local tag = 1\n"
                         "local other = tag + 2\n"
                         "-- a tagline is not the same word\n";

class TestFindBar : public QObject {
    Q_OBJECT

private slots:
    void findsEveryOccurrenceInTheBuffer() {
        CodeEdit editor;
        editor.setPlainText(QString::fromUtf8(kScript));
        FindBar bar(&editor);
        bar.activate(QStringLiteral("tag"), FindBar::Mode::Find);
        QCOMPARE(bar.matchCount(), 3); // two words + the one inside "tagline"

        switchNamed(bar, QStringLiteral("Whole words"))->setChecked(true);
        QCOMPARE(bar.matchCount(), 2);
    }

    void everyHitIsHighlighted() {
        CodeEdit editor;
        editor.setPlainText(QString::fromUtf8(kScript));
        FindBar bar(&editor);
        bar.activate(QStringLiteral("tag"), FindBar::Mode::Find);
        QCOMPARE(editor.extraSelections().size(), 3);

        bar.dismiss(); // closing takes the wash away with it
        QCOMPARE(editor.extraSelections().size(), 0);
    }

    void f3WalksTheHitsAndWrapsAround() {
        CodeEdit editor;
        editor.setPlainText(QString::fromUtf8(kScript));
        FindBar bar(&editor);
        bar.activate(QStringLiteral("tag"), FindBar::Mode::Find);

        bar.step(FindBar::Direction::Forward);
        QCOMPARE(bar.currentMatch(), 1);
        bar.step(FindBar::Direction::Forward);
        QCOMPARE(bar.currentMatch(), 2);
        bar.step(FindBar::Direction::Forward);
        QCOMPARE(bar.currentMatch(), 3);
        bar.step(FindBar::Direction::Forward);
        QCOMPARE(bar.currentMatch(), 1); // wrapped
        bar.step(FindBar::Direction::Backward);
        QCOMPARE(bar.currentMatch(), 3); // and back the other way
    }

    void followsTheCaretAcrossTwoViewsOfOneDocument() {
        CodeEdit left;
        left.setPlainText(QString::fromUtf8(kScript));
        CodeEdit right;
        right.setDocument(left.document());
        FindBar bar(&left);
        bar.setView(right);
        bar.activate(QStringLiteral("tag"), FindBar::Mode::Find);
        bar.step(FindBar::Direction::Forward);
        QCOMPARE(right.textCursor().selectedText(), QStringLiteral("tag"));
        QVERIFY(!left.textCursor().hasSelection());
        QCOMPARE(right.extraSelections().size(), 3);

        bar.setView(left);
        QCOMPARE(right.extraSelections().size(), 0);
        QCOMPARE(left.extraSelections().size(), 3);
        bar.step(FindBar::Direction::Backward);
        QCOMPARE(bar.currentMatch(), 3);
        QCOMPARE(left.textCursor().blockNumber(), 2);
        QCOMPARE(right.textCursor().blockNumber(), 0);
    }

    void replaceAllIsOneUndoStep() {
        CodeEdit editor;
        const QString original = QString::fromUtf8(kScript);
        editor.setPlainText(original);
        editor.document()->setModified(false);

        FindBar bar(&editor);
        bar.activate(QStringLiteral("tag"), FindBar::Mode::Replace);
        for (QLineEdit* field : bar.findChildren<QLineEdit*>())
            if (field->placeholderText().startsWith(QStringLiteral("Replace")))
                field->setText(QStringLiteral("mark"));
        bar.replaceAll();

        QVERIFY(!editor.toPlainText().contains(QStringLiteral("tag")));
        QCOMPARE(editor.toPlainText().count(QStringLiteral("mark")), 3);

        editor.undo(); // one press, all three back
        QCOMPARE(editor.toPlainText(), original);
    }

    void replaceOneLeavesTheOthers() {
        CodeEdit editor;
        editor.setPlainText(QString::fromUtf8(kScript));
        FindBar bar(&editor);
        bar.activate(QStringLiteral("tag"), FindBar::Mode::Replace);
        for (QLineEdit* field : bar.findChildren<QLineEdit*>())
            if (field->placeholderText().startsWith(QStringLiteral("Replace")))
                field->setText(QStringLiteral("mark"));

        bar.step(FindBar::Direction::Forward); // land on the first hit
        bar.replaceCurrent();
        QCOMPARE(editor.toPlainText().count(QStringLiteral("mark")), 1);
        QCOMPARE(editor.toPlainText().count(QStringLiteral("tag")), 2);
    }

    void aBrokenPatternFindsNothingAndChangesNothing() {
        CodeEdit editor;
        const QString original = QString::fromUtf8(kScript);
        editor.setPlainText(original);
        FindBar bar(&editor);
        switchNamed(bar, QStringLiteral("Regex"))->setChecked(true);
        bar.activate(QStringLiteral("tag("), FindBar::Mode::Replace);

        QCOMPARE(bar.matchCount(), 0);
        bar.replaceAll();
        QCOMPARE(editor.toPlainText(), original);
    }

    void regexTurnsWholeWordsOff() {
        CodeEdit editor;
        editor.setPlainText(QString::fromUtf8(kScript));
        FindBar bar(&editor);
        QCheckBox* words = switchNamed(bar, QStringLiteral("Whole words"));
        words->setChecked(true);
        switchNamed(bar, QStringLiteral("Regex"))->setChecked(true);
        QVERIFY(!words->isChecked());
        QVERIFY(!words->isEnabled());

        bar.activate(QStringLiteral("tag[a-z]*"), FindBar::Mode::Find);
        QCOMPARE(bar.matchCount(), 3); // tag, tag, tagline
    }

    // The bar used to insert the replacement verbatim while the Find in Files
    // dock expanded the groups: one regex query, two different results.
    void aRegexReplacementExpandsItsGroupsHereToo() {
        CodeEdit editor;
        editor.setPlainText(QStringLiteral("local tag = 1\nlocal tagline = 2\n"));
        FindBar bar(&editor);
        switchNamed(bar, QStringLiteral("Regex"))->setChecked(true);
        bar.activate(QStringLiteral("(tag)([a-z]*)"), FindBar::Mode::Replace);
        setReplacement(bar, QStringLiteral("[\\1|\\2|\\7]\\\\"));
        bar.replaceAll();

        // \1 = "tag" both times, \2 = "" then "line", \7 never participated and
        // expands to nothing, "\\" stays one literal backslash.
        QCOMPARE(editor.toPlainText(),
                 QStringLiteral("local [tag||]\\ = 1\nlocal [tag|line|]\\ = 2\n"));
    }

    // The control: without Regex a backslash-digit is text, and the fix must
    // not start eating it.
    void aSubstringReplacementStaysLiteral() {
        CodeEdit editor;
        editor.setPlainText(QString::fromUtf8(kScript));
        FindBar bar(&editor);
        bar.activate(QStringLiteral("tag"), FindBar::Mode::Replace);
        setReplacement(bar, QStringLiteral("\\1"));
        bar.replaceAll();
        QCOMPARE(editor.toPlainText().count(QStringLiteral("\\1")), 3);
    }

private:
    static void setReplacement(FindBar& bar, const QString& text) {
        for (QLineEdit* field : bar.findChildren<QLineEdit*>())
            if (field->placeholderText().startsWith(QStringLiteral("Replace")))
                field->setText(text);
    }
};

} // namespace

QTEST_MAIN(TestFindBar)
#include "test_find_bar.moc"
