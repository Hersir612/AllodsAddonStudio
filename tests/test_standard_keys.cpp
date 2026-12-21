// The File menu's standard keys, on every platform: the sequence the user
// guide promises is there, once, after whatever the platform binds itself.
//
// The case that matters is the Windows keyboard scheme, where Qt binds
// QKeySequence::Quit to nothing (measured under Wine against the Windows
// build; the offscreen platform uses the same scheme, so ctest sees it too).
// The log line names what the platform's own table holds.

#include <QKeySequence>
#include <QList>
#include <QtTest/QtTest>

#include "app/standard_keys.h"

using aoui::app::standardKeyOr;

namespace {

class TestStandardKeys : public QObject {
    Q_OBJECT

private slots:
    void theDocumentedKeyIsAlwaysThere_data();
    void theDocumentedKeyIsAlwaysThere();
};

void TestStandardKeys::theDocumentedKeyIsAlwaysThere_data() {
    QTest::addColumn<int>("key");
    QTest::addColumn<QKeySequence>("documented");
    QTest::newRow("Save As") << int{QKeySequence::SaveAs}
                             << QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S);
    QTest::newRow("Exit") << int{QKeySequence::Quit} << QKeySequence(Qt::CTRL | Qt::Key_Q);
}

void TestStandardKeys::theDocumentedKeyIsAlwaysThere() {
    QFETCH(const int, key);
    QFETCH(const QKeySequence, documented);
    const auto standard = static_cast<QKeySequence::StandardKey>(key);
    const QList<QKeySequence> own = QKeySequence::keyBindings(standard);
    qInfo("the platform binds %d sequence(s) of its own: %s", static_cast<int>(own.size()),
          qPrintable(QKeySequence::listToString(own)));

    const QList<QKeySequence> keys = standardKeyOr(standard, documented);
    QCOMPARE(keys.count(documented), 1);
    QCOMPARE(keys.mid(0, own.size()), own); // the platform's own stay first
    QCOMPARE(keys.size(), own.contains(documented) ? own.size() : own.size() + 1);
}

} // namespace

QTEST_MAIN(TestStandardKeys)
#include "test_standard_keys.moc"
