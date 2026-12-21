// The text editor that opens over a canvas widget: what it writes, when, and
// what it says about it.
//
// The parts worth being wrong about are the ones nobody sees fail: a write
// announced AFTER it happened (the file watch then asks to reload our own
// save), a file written back in another encoding, and Esc that saves.

#include <filesystem>
#include <memory>

#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/InlineTextOverlay.h"
#include "app/output_filter.h"
#include "base/fs_util.h"
#include "io/text_file.h"

using namespace aoui;
using app::InlineTextOverlay;
using app::output::Level;

namespace {

// Where on the canvas the editor opens; the suite does not care.
constexpr QRect kOverWidget(0, 0, 200, 50);

class TestInlineTextOverlay : public QObject {
    Q_OBJECT

private slots:
    void init();
    void enterSavesInTheFilesOwnEncoding();
    void theWriteIsAnnouncedBeforeItHappens();
    void shiftEnterIsANewlineAndEscSavesNothing();
    void losingTheFocusSaves();
    void aSecondOpenReplacesTheFirstEditor();
    void aFileThatCannotBeReadOpensNothing();

private:
    [[nodiscard]] QPlainTextEdit* editor() const {
        return m_canvas->findChild<QPlainTextEdit*>(QStringLiteral("inlineTextEdit"));
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<QWidget> m_canvas;
    std::unique_ptr<InlineTextOverlay> m_overlay;
    std::filesystem::path m_file;
};

void TestInlineTextOverlay::init() {
    m_overlay.reset();
    m_canvas = std::make_unique<QWidget>();
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_file = io::toPath(m_dir->filePath(QStringLiteral("name.txt")));
    QVERIFY(io::writeTextFile(m_file, QStringLiteral("старое"), io::TextEncoding::Utf16LE));
    m_overlay = std::make_unique<InlineTextOverlay>(*m_canvas, nullptr);
    m_canvas->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_canvas.get()));
}

void TestInlineTextOverlay::enterSavesInTheFilesOwnEncoding() {
    const QSignalSpy said(m_overlay.get(), &InlineTextOverlay::said);
    m_overlay->open(QStringLiteral("name"), m_file, kOverWidget);
    QVERIFY(editor() != nullptr);
    QCOMPARE(editor()->toPlainText(), QStringLiteral("старое"));
    editor()->setPlainText(QStringLiteral("новое"));
    QTest::keyClick(editor(), Qt::Key_Return);

    const io::TextContent after = io::readTextFile(m_file);
    QVERIFY(after.ok);
    QCOMPARE(after.text, QStringLiteral("новое"));
    QCOMPARE(after.encoding, io::TextEncoding::Utf16LE);
    QCOMPARE(said.size(), 1);
    QCOMPARE(said.front().at(1).value<Level>(), Level::Info);
    QVERIFY(said.front().at(0).toString().contains(QStringLiteral("name.txt")));
}

void TestInlineTextOverlay::theWriteIsAnnouncedBeforeItHappens() {
    QString onDiskWhenAnnounced;
    QMetaObject::Connection announced =
        connect(m_overlay.get(), &InlineTextOverlay::aboutToWrite, this,
                [&] { onDiskWhenAnnounced = io::readTextFile(m_file).text; });
    m_overlay->open(QStringLiteral("name"), m_file, kOverWidget);
    QVERIFY(editor() != nullptr);
    editor()->setPlainText(QStringLiteral("новое"));
    m_overlay->commit();
    QObject::disconnect(announced); // the lambda holds a local of this function
    QCOMPARE(onDiskWhenAnnounced, QStringLiteral("старое"));
    QCOMPARE(io::readTextFile(m_file).text, QStringLiteral("новое"));
}

void TestInlineTextOverlay::shiftEnterIsANewlineAndEscSavesNothing() {
    const QSignalSpy writes(m_overlay.get(), &InlineTextOverlay::aboutToWrite);
    m_overlay->open(QStringLiteral("name"), m_file, kOverWidget);
    QVERIFY(editor() != nullptr);
    editor()->setPlainText(QStringLiteral("a"));
    editor()->moveCursor(QTextCursor::End);
    QTest::keyClick(editor(), Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(editor()->toPlainText(), QStringLiteral("a\n"));
    QTest::keyClick(editor(), Qt::Key_Escape);

    QCOMPARE(writes.size(), 0);
    QCOMPARE(io::readTextFile(m_file).text, QStringLiteral("старое"));
    // Committing after the editor is gone is nothing, not a second write.
    m_overlay->commit();
    QCOMPARE(writes.size(), 0);
}

void TestInlineTextOverlay::losingTheFocusSaves() {
    m_overlay->open(QStringLiteral("name"), m_file, kOverWidget);
    QVERIFY(editor() != nullptr);
    editor()->setPlainText(QStringLiteral("новое"));
    QFocusEvent out(QEvent::FocusOut);
    QCoreApplication::sendEvent(editor(), &out);
    QCOMPARE(io::readTextFile(m_file).text, QStringLiteral("новое"));
}

void TestInlineTextOverlay::aSecondOpenReplacesTheFirstEditor() {
    const QSignalSpy writes(m_overlay.get(), &InlineTextOverlay::aboutToWrite);
    m_overlay->open(QStringLiteral("name"), m_file, kOverWidget);
    QVERIFY(editor() != nullptr);
    editor()->setPlainText(QStringLiteral("брошено"));
    m_overlay->open(QStringLiteral("name"), m_file, kOverWidget);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    // One editor on the canvas, and it is the one that answers to Enter.
    QCOMPARE(m_canvas->findChildren<QPlainTextEdit*>(QStringLiteral("inlineTextEdit")).size(), 1);
    QCOMPARE(writes.size(), 0);
    QCOMPARE(editor()->toPlainText(), QStringLiteral("старое"));
    editor()->setPlainText(QStringLiteral("новое"));
    QTest::keyClick(editor(), Qt::Key_Return);
    QCOMPARE(io::readTextFile(m_file).text, QStringLiteral("новое"));
}

void TestInlineTextOverlay::aFileThatCannotBeReadOpensNothing() {
    const QSignalSpy said(m_overlay.get(), &InlineTextOverlay::said);
    m_overlay->open(QStringLiteral("name"), io::toPath(m_dir->filePath(QStringLiteral("absent.txt"))),
                    kOverWidget);
    QVERIFY(editor() == nullptr);
    QCOMPARE(said.size(), 1);
    QCOMPARE(said.front().at(1).value<Level>(), Level::Error);
}

} // namespace

QTEST_MAIN(TestInlineTextOverlay)
#include "test_inline_text_overlay.moc"
