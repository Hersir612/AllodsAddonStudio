// The line differ (io/text_diff.h): what the unsaved-changes dialog, the reload
// bar and autosave recovery all ask. Asserts the edit script itself (which
// lines are added/removed and which numbers they carry), the hunk grouping and
// the two behaviours a caller must not get wrong -- CRLF is not a change, and
// two texts too far apart say so instead of guessing.
#include <cstddef>

#include <QtTest/QtTest>

#include "io/text_diff.h"

using namespace aoui;

namespace {

QStringList lines(const char* text) {
    return QString::fromLatin1(text).split(QChar(u'\n'));
}

int countKind(const io::TextDiff& diff, io::DiffLine::Kind kind) {
    int n = 0;
    for (const io::DiffHunk& hunk : diff.hunks)
        for (const io::DiffLine& line : hunk.lines)
            n += line.kind == kind ? 1 : 0;
    return n;
}

class TextDiffTest : public QObject {
    Q_OBJECT

private slots:
    void identicalTextsHaveNoHunks() {
        const io::TextDiff diff = io::diffLines(lines("a\nb\nc"), lines("a\nb\nc"));
        QVERIFY(diff.identical());
        QVERIFY(diff.hunks.empty());
        QVERIFY(!diff.stats.any());
        QCOMPARE(diff.quality, io::DiffQuality::Exact);
    }

    void oneChangedLineIsOneRemovalAndOneAddition() {
        const io::TextDiff diff = io::diffLines(lines("a\nb\nc"), lines("a\nB\nc"));
        QCOMPARE(diff.stats.removed, 1);
        QCOMPARE(diff.stats.added, 1);
        QCOMPARE(diff.hunks.size(), std::size_t{1});
        // The hunk carries the context around the change, and every line knows
        // which side's number it has.
        const io::DiffHunk& hunk = diff.hunks.front();
        QCOMPARE(hunk.leftStart, 1);
        QCOMPARE(hunk.leftCount, 3);
        QCOMPARE(hunk.rightStart, 1);
        QCOMPARE(hunk.rightCount, 3);
        for (const io::DiffLine& line : hunk.lines) {
            if (line.kind == io::DiffLine::Kind::Removed) {
                QCOMPARE(line.text, QStringLiteral("b"));
                QCOMPARE(line.leftLine, 2);
                QCOMPARE(line.rightLine, 0);
            }
            if (line.kind == io::DiffLine::Kind::Added) {
                QCOMPARE(line.text, QStringLiteral("B"));
                QCOMPARE(line.leftLine, 0);
                QCOMPARE(line.rightLine, 2);
            }
        }
    }

    void anInsertionAtTheEndKnowsWhereItGoes() {
        const io::TextDiff diff = io::diffLines(lines("a\nb"), lines("a\nb\nc"));
        QCOMPARE(diff.stats.added, 1);
        QCOMPARE(diff.stats.removed, 0);
        QCOMPARE(countKind(diff, io::DiffLine::Kind::Added), 1);
        QCOMPARE(diff.hunks.front().lines.back().text, QStringLiteral("c"));
        QCOMPARE(diff.hunks.front().lines.back().rightLine, 3);
    }

    void everythingRemovedIsAllRemovals() {
        const io::TextDiff diff = io::diffLines(lines("a\nb\nc"), {});
        QCOMPARE(diff.stats.removed, 3);
        QCOMPARE(diff.stats.added, 0);
    }

    void distantChangesBecomeTwoHunks() {
        QStringList before;
        for (int i = 0; i < 40; ++i)
            before << QStringLiteral("line %1").arg(i);
        QStringList after = before;
        after.replace(2, QStringLiteral("changed early"));
        after.replace(36, QStringLiteral("changed late"));
        const io::TextDiff diff = io::diffLines(before, after, 3);
        QCOMPARE(diff.hunks.size(), std::size_t{2});
        // ...and changes closer together than twice the margin stay one hunk,
        // because printing the context between them twice is how a diff stops
        // being readable.
        QStringList near = before;
        near.replace(10, QStringLiteral("first"));
        near.replace(13, QStringLiteral("second"));
        QCOMPARE(io::diffLines(before, near, 3).hunks.size(), std::size_t{1});
    }

    void crlfAgainstLfIsNotAChange() {
        const io::TextDiff diff =
            io::diffText(QStringLiteral("a\r\nb\r\nc\r\n"), QStringLiteral("a\nb\nc\n"));
        QVERIFY(diff.identical());
        // And a trailing newline is not a phantom last line either.
        QVERIFY(io::diffText(QStringLiteral("a\nb"), QStringLiteral("a\nb\n")).identical());
    }

    void twoTextsTooFarApartSaySo() {
        // Nothing in common and far past the edit cap: the answer is "this file
        // is not that file", and the differ has to say so rather than spend
        // O(D^2) memory pretending otherwise.
        QStringList before;
        QStringList after;
        for (int i = 0; i < 3000; ++i) {
            before << QStringLiteral("left %1").arg(i);
            after << QStringLiteral("right %1").arg(i);
        }
        const io::TextDiff diff = io::diffLines(before, after);
        QCOMPARE(diff.quality, io::DiffQuality::TooDifferent);
        QCOMPARE(diff.stats.removed, 3000);
        QCOMPARE(diff.stats.added, 3000);
    }

    void unifiedTextIsAPastableDiff() {
        const io::TextDiff diff = io::diffLines(lines("a\nb\nc"), lines("a\nB\nc"));
        const QString text = io::toUnifiedText(diff, QStringLiteral("old"), QStringLiteral("new"));
        QVERIFY(text.startsWith(QStringLiteral("--- a/old\n+++ b/new\n@@ -1,3 +1,3 @@\n")));
        QVERIFY(text.contains(QStringLiteral("\n-b\n")));
        QVERIFY(text.contains(QStringLiteral("\n+B\n")));
        // Nothing to show is the empty string, not a header over no hunks.
        QVERIFY(io::toUnifiedText(io::diffLines(lines("a"), lines("a")), QStringLiteral("x"),
                                  QStringLiteral("y"))
                    .isEmpty());
    }
};

} // namespace

QTEST_MAIN(TextDiffTest)
#include "test_text_diff.moc"
