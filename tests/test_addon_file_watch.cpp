// The watch over the open addon's files: which removals it reports.
//
// The notice names the files that vanished, and the window offers to drop them
// from the addon. A name in that list that the user did not remove is a
// question about nothing at best and a dropped reference at worst -- so the
// cases here are the removals that must NOT be named: the editor's own, made
// inside the echo window of its own write, and those of an addon that is no
// longer the open one.

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>

#include <QFile>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QWindow>
#include <QtTest/QtTest>

#include "app/AddonFileWatch.h"
#include "base/fs_util.h"

using namespace aoui;
using app::AddonFileWatch;

namespace {

// Longer than the watch's own-write echo window (1.5 s), so that a change made
// after it is an outside one.
constexpr std::chrono::milliseconds kPastTheEcho{1800};
// Long enough for the burst to settle (0.3 s) and the notice to arrive.
constexpr std::chrono::milliseconds kNotice{3000};

class TestAddonFileWatch : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void anOutsideRemovalIsNamed();
    void theEditorsOwnRemovalIsNotNamedLater();
    void aRewatchForgetsTheLastAddonsRemovals();

private:
    // A file under `dir`, written now.
    static std::filesystem::path write(const QTemporaryDir& dir, const char* name);
    // Change `file` from outside the editor.
    static void touch(const std::filesystem::path& file);
    // The `removed` list of the one notice that arrives within kNotice.
    [[nodiscard]] static std::optional<QStringList> nextNotice(QSignalSpy& spy);

    // The watch says nothing while the application is in the background, and
    // an offscreen run is only active while one of its windows is.
    std::unique_ptr<QWindow> m_window;
    std::unique_ptr<AddonFileWatch> m_watch;
};

void TestAddonFileWatch::initTestCase() {
    m_window = std::make_unique<QWindow>();
    m_window->show();
    m_window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
    QCOMPARE(QGuiApplication::applicationState(), Qt::ApplicationActive);
}

void TestAddonFileWatch::init() {
    m_watch = std::make_unique<AddonFileWatch>([] { return true; }, nullptr);
    m_watch->setEnabled(true);
}

std::filesystem::path TestAddonFileWatch::write(const QTemporaryDir& dir, const char* name) {
    const std::filesystem::path file = io::toPath(dir.path()) / name;
    QFile out(io::toQString(file));
    if (out.open(QIODevice::WriteOnly))
        static_cast<void>(out.write("local x = 1\n")); // a failed write fails a check below
    return file;
}

void TestAddonFileWatch::touch(const std::filesystem::path& file) {
    QFile out(io::toQString(file));
    if (out.open(QIODevice::Append))
        static_cast<void>(out.write("local y = 2\n")); // the notice that follows is the check
}

std::optional<QStringList> TestAddonFileWatch::nextNotice(QSignalSpy& spy) {
    if (spy.isEmpty() && !spy.wait(kNotice))
        return std::nullopt;
    return spy.takeFirst().at(0).toStringList();
}

// The positive control: a file removed from outside is named.
void TestAddonFileWatch::anOutsideRemovalIsNamed() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path gone = write(dir, "Gone.lua");
    write(dir, "Kept.lua");
    m_watch->rewatch(io::toPath(dir.path()));
    QSignalSpy spy(m_watch.get(), &AddonFileWatch::changedOnDisk);

    QVERIFY(QFile::remove(io::toQString(gone)));
    const std::optional<QStringList> removed = nextNotice(spy);
    QVERIFY(removed.has_value());
    QCOMPARE(*removed, QStringList{QStringLiteral("Gone.lua")});
}

// A file the editor removes itself (inside the echo window of its own write)
// is not news, and it must not turn up in the next outside notice either.
void TestAddonFileWatch::theEditorsOwnRemovalIsNotNamedLater() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path ours = write(dir, "Ours.lua");
    const std::filesystem::path kept = write(dir, "Kept.lua");
    m_watch->rewatch(io::toPath(dir.path()));
    QSignalSpy spy(m_watch.get(), &AddonFileWatch::changedOnDisk);

    m_watch->suppress();
    QVERIFY(QFile::remove(io::toQString(ours)));
    QTest::qWait(kPastTheEcho);
    QVERIFY(spy.isEmpty()); // the echo itself says nothing

    touch(kept);
    const std::optional<QStringList> removed = nextNotice(spy);
    QVERIFY(removed.has_value());
    QVERIFY2(removed->isEmpty(), qPrintable(removed->join(u',')));
}

// Removals that happened while the watch was off, under the addon that was
// open then, belong to nobody once another addon is watched.
void TestAddonFileWatch::aRewatchForgetsTheLastAddonsRemovals() {
    const QTemporaryDir first;
    const QTemporaryDir second;
    QVERIFY(first.isValid() && second.isValid());
    const std::filesystem::path old = write(first, "Old.lua");
    const std::filesystem::path now = write(second, "Now.lua");
    m_watch->rewatch(io::toPath(first.path()));
    QSignalSpy spy(m_watch.get(), &AddonFileWatch::changedOnDisk);

    m_watch->setEnabled(false);
    QVERIFY(QFile::remove(io::toQString(old)));
    QTest::qWait(kPastTheEcho);
    m_watch->setEnabled(true);
    m_watch->rewatch(io::toPath(second.path()));

    touch(now);
    const std::optional<QStringList> removed = nextNotice(spy);
    QVERIFY(removed.has_value());
    QVERIFY2(removed->isEmpty(), qPrintable(removed->join(u',')));
}

} // namespace

QTEST_MAIN(TestAddonFileWatch)
#include "test_addon_file_watch.moc"
