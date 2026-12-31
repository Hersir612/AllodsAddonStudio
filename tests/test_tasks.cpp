#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <thread>

#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QToolButton>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUndoView>
#include <QtTest/QtTest>

#include "app/ProgressToast.h"
#include "app/addon_path.h"
#include "app/file_batch.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {
QByteArray readFile(const fs::path& path) {
    QFile f(io::toQString(path));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

class TestTasks : public QObject {
    Q_OBJECT
private slots:
    void standaloneFailure() {
        QVERIFY(!app::Tasks::current());
        bool aborted = false;
        bool called = false;
        bool receivedJob = false;
        QTest::ignoreMessage(QtWarningMsg, "bad file");
        app::schedule(this, {.title = {},
                             .work =
                                 [&receivedJob, value = std::make_unique<int>(42)](base::Job& job) {
                                     receivedJob = base::currentJob() == &job && *value == 42;
                                     throw std::runtime_error("bad file");
                                 },
                             .ready = [&called] { called = true; },
                             .aborted = [&aborted] { aborted = true; }});
        QVERIFY(receivedJob && aborted && !called);
        QVERIFY(!base::currentJob());
    }

    void rejectStalePreview() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path());
        const auto first = root / "a.lua";
        const auto second = root / "b.lua";
        base::Job setup;
        app::FileBatch initial(setup);
        QVERIFY(initial.write(first, "old"));
        QVERIFY(initial.write(second, "external"));
        initial.commit();
        base::Job job;
        app::FileBatch batch(job);
        QVERIFY(batch.replace(first, "old", "new"));
        const auto staged = batch.folder(root) / "second.lua";
        QVERIFY(QFile::copy(io::toQString(first), io::toQString(staged)));
        batch.include(staged, second, QByteArray("old"));
        batch.commit();
        QVERIFY(!job.error().isEmpty());
        QCOMPARE(readFile(first), QByteArray("old"));
        QCOMPARE(readFile(second), QByteArray("external"));
        QVERIFY(app::withinAddon(first, root));
        QVERIFY(!app::withinAddon(root / "other" / ".." / "a.lua", root / "other"));
        QVERIFY(!app::withinAddon(first, root / "other"));
    }

    void progressWithoutReentrancy() {
        QWidget host;
        app::ProgressToast toast(&host);
        app::Tasks::install(&host, &toast);
        host.show();
        bool finished = false;
        bool canceled = false;
        std::atomic<bool> worker{};
        app::schedule(&host, {.title = QStringLiteral("Work"),
                              .work =
                                  [&worker](base::Job& job) {
                                      worker = !QThread::isMainThread();
                                      job.report(QStringLiteral("file.xdb"), 4, 8);
                                      while (!job.canceled())
                                          std::this_thread::sleep_for(std::chrono::milliseconds(2));
                                  },
                              .ready = [&] { finished = true; },
                              .access = app::Access::Document,
                              .aborted = [&] { canceled = QThread::isMainThread(); }});
        QVERIFY(app::Tasks::writing());
        QUndoStack stack;
        stack.push(new QUndoCommand(QStringLiteral("changed")));
        QUndoView history(&stack, &host);
        QTest::keyClick(&history, Qt::Key_Up);
        QCOMPARE(stack.index(), 1);
        struct PasteProbe final : QPlainTextEdit {
            using QPlainTextEdit::QPlainTextEdit;
            int releases = 0;
            void middleClick() { QTest::mouseClick(viewport(), Qt::MiddleButton); }

        protected:
            void mouseReleaseEvent(QMouseEvent*) override { ++releases; }
        } script(&host);
        script.middleClick();
        QCOMPARE(script.releases, 0);
        QPushButton edit(&host);
        QPushButton navigate(&host);
        navigate.setProperty("aouiNavigation", true);
        const QSignalSpy edits(&edit, &QPushButton::clicked);
        const QSignalSpy moves(&navigate, &QPushButton::clicked);
        QTest::mouseClick(&edit, Qt::LeftButton);
        QTest::mouseClick(&navigate, Qt::LeftButton);
        QCOMPARE(edits.size(), 0);
        QCOMPARE(moves.size(), 1);
        bool conflict = false;
        app::schedule(&host, {.title = {},
                              .work = [](base::Job&) {},
                              .ready = [] {},
                              .access = app::Access::Document,
                              .aborted = [&] { conflict = true; }});
        QVERIFY(conflict);
        QTRY_VERIFY(toast.isVisible());
        QVERIFY(worker.load());
        QCOMPARE(toast.windowModality(), Qt::NonModal);
        const auto* bar = toast.findChild<QProgressBar*>();
        QVERIFY(bar);
        QTRY_COMPARE(bar->value(), 4);
        QCOMPARE(bar->maximum(), 8);
        auto* cancel = toast.findChild<QToolButton*>();
        QVERIFY(cancel);
        QTest::mouseClick(cancel, Qt::LeftButton);
        QTRY_VERIFY(canceled);
        QVERIFY(!finished);
        QVERIFY(!app::Tasks::writing());
        QTest::mouseClick(&edit, Qt::LeftButton);
        QCOMPARE(edits.size(), 1);
        script.middleClick();
        QCOMPARE(script.releases, 1);
    }

    void dismissFailureAndRetry() {
        QWidget host;
        app::ProgressToast toast(&host);
        app::Tasks::install(&host, &toast);
        host.show();
        toast.fail(QStringLiteral("Old failure"));
        const int shortHeight = toast.height();
        const QString path = QStringLiteral("Save As refused: /Test/") + QString(160, u'x') +
                             QStringLiteral("/Nested lies inside the original directory.");
        toast.fail(path);
        QVERIFY(toast.width() <= 300);
        QVERIFY(toast.height() > shortHeight);
        const auto* title = toast.findChild<QLabel*>();
        QVERIFY(title);
        QCOMPARE(title->toolTip(), path);
        QVERIFY(title->text().contains(QChar(0x2026)));
        QVERIFY(title->text().endsWith(QStringLiteral("original directory.")));
        QVERIFY(title->height() >= title->heightForWidth(title->width()));
        auto* const dismiss = toast.findChild<QToolButton*>();
        QVERIFY(dismiss && dismiss->isVisible());
        const QSignalSpy canceled(&toast, &app::ProgressToast::cancelRequested);
        dismiss->click();
        QVERIFY(!toast.isVisible());
        QCOMPARE(canceled.size(), 0);
        toast.fail(QStringLiteral("Refused"));
        QVERIFY(toast.isVisible());
        bool retried = false;
        app::schedule(&host, {.title = QStringLiteral("Retry"),
                              .work = [](base::Job&) {},
                              .ready = [&retried] { retried = true; },
                              .access = app::Access::Document});
        QTRY_VERIFY(retried);
        QTRY_VERIFY(!toast.isVisible());
    }

    void latestRequestWins() {
        QWidget host;
        app::ProgressToast toast(&host);
        app::Tasks::install(&host, &toast);
        int delivered = 0;
        bool aborted = false;
        app::schedule(&host, {.title = {},
                              .work = [](base::Job&) {},
                              .ready = [&] { ++delivered; },
                              .aborted = [&] { aborted = true; },
                              .key = QStringLiteral("preview")});
        app::schedule(&host, {.title = {},
                              .work = [](base::Job&) {},
                              .ready = [&] { delivered += 2; },
                              .key = QStringLiteral("preview")});
        QTRY_VERIFY(aborted && delivered == 2);
    }

    void rollbackAfterFirstReplacement() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path());
        const auto first = root / "a.txt";
        const auto second = root / "b.txt";
        base::Job initial;
        app::FileBatch original(initial);
        QVERIFY(original.write(first, "old"));
        original.commit();
        base::Job job;
        app::FileBatch batch(job);
        QVERIFY(batch.write(first, "new"));
        QVERIFY(batch.write(second, "also new"));
        batch.include(root / "absent", root / "z.txt");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, batch.commit());
        QCOMPARE(readFile(first), QByteArray("old"));
        QVERIFY(!fs::exists(second));
    }

    void verifyBatch_data() {
        QTest::addColumn<bool>("cancel");
        QTest::newRow("cancel") << true;
        QTest::newRow("reload failed") << false;
    }

    void verifyBatch() {
        QFETCH(bool, cancel);
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path());
        const auto original = root / "old.txt";
        const auto addition = root / "nested" / "new.bin";
        base::Job setup;
        app::FileBatch initial(setup);
        QVERIFY(initial.write(original, "original"));
        initial.commit();
        base::Job job;
        app::FileBatch files(job);
        QVERIFY(files.write(original, "changed"));
        QVERIFY(files.write(addition, "added"));
        files.commit([&] {
            QCOMPARE(readFile(original), QByteArray("changed"));
            QCOMPARE(readFile(addition), QByteArray("added"));
            if (cancel)
                job.cancel();
            else
                job.error() = QStringLiteral("Invalid descriptor");
        });
        QCOMPARE(job.canceled(), cancel);
        QCOMPARE(job.error().isEmpty(), cancel);
        QCOMPARE(readFile(original), QByteArray("original"));
        QVERIFY(!fs::exists(addition.parent_path()));
    }

    void cancellationAndCommit() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto target = io::toPath(tmp.path()) / "sub" / "new.bin";
        base::Job job;
        app::FileBatch batch(job);
        QVERIFY(batch.write(target, "new"));
        job.cancel();
        batch.commit();
        QVERIFY(!fs::exists(target));
        base::Job committed;
        app::FileBatch next(committed);
        QVERIFY(next.write(target, "complete"));
        next.commit();
        committed.cancel();
        QVERIFY(!committed.canceled());
        QCOMPARE(readFile(target), QByteArray("complete"));
    }
};

} // namespace

QTEST_MAIN(TestTasks)
#include "test_tasks.moc"
