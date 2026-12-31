// The draft store (app/autosave.h) and the write-root it stands on
// (io::Project::snapshotTree). Builds a real addon on disk, edits the graph in
// memory, takes a draft, and asserts the four things the feature is:
//
//   * the draft holds what a save WOULD have written,
//   * taking it changed neither the addon on disk nor the graph in memory,
//   * restoring it puts the edit into the addon and can be undone,
//   * a saved document leaves no draft behind.
#include <filesystem>
#include <memory>
#include <system_error>

#include <QFile>
#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtSystemDetection>
#include <QtTest/QtTest>

#include "app/autosave.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "file_size_limit.h"
#include "io/project.h"
#include "io/save_result.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/widget_types.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

// The addon under test, written to disk: a descriptor, a form and one panel
// whose X position is the value the draft has to carry. The objects live only
// for the save -- everything afterwards works through a fresh Project load,
// which is what the window does too.
void buildAddon(const fs::path& root) {
    struct {
        std::unique_ptr<model::UIAddon> addon;
        std::unique_ptr<model::WidgetForm> form;
        std::unique_ptr<model::WidgetPanel> panel;
    } rig;
    rig.form = std::make_unique<model::WidgetForm>();
    rig.form->Name = "Form";
    rig.form->file = "Form.(WidgetForm).xdb";
    rig.form->directory = root / "Widgets";
    rig.panel = std::make_unique<model::WidgetPanel>();
    rig.panel->Name = "Panel";
    rig.panel->file = "Panel.(WidgetPanel).xdb";
    rig.panel->directory = root / "Widgets";
    rig.panel->Placement.X.Pos = 5.0F;
    rig.form->Children.push_back(model::Ref<model::Widget>{.target = rig.panel.get(), .href = {}});
    rig.addon = std::make_unique<model::UIAddon>();
    rig.addon->Name = "DraftAddon";
    rig.addon->file = "AddonDesc.(UIAddon).xdb";
    rig.addon->directory = root;
    rig.addon->Form.target = rig.form.get();
    io::Project project{root};
    QVERIFY(project.saveTree(*rig.addon).ok());
}

QString fileText(const fs::path& p) {
    QFile file(io::toQString(p));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

int countFiles(const fs::path& dir, const char* lowerExt) {
    int n = 0;
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
        return 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dir, ec))
        n += entry.is_regular_file(ec) && io::hasExtension(entry.path(), lowerExt) ? 1 : 0;
    return n;
}

class AutosaveTest : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_appData; // AppDataLocation, so drafts land in the sandbox

private slots:
    void initTestCase() {
        QVERIFY(m_appData.isValid());
        // The store writes under AppDataLocation; without this the suite would
        // scribble into the developer's real draft folder.
        QStandardPaths::setTestModeEnabled(true);
        qputenv("XDG_DATA_HOME", m_appData.path().toUtf8());
    }

    // A draft that could not be taken is not offered. The mirror is rebuilt on
    // every pass, so the manifest of the draft before it describes nothing by
    // then -- and it used to stay, and the window offered to restore the half
    // of the new draft that had made it to the disk.
    void aFailedDraftIsNotOfferedAsTheOneBeforeIt() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);

        io::Project project{root};
        model::XdbObject* loaded = project.load(root / "AddonDesc.(UIAddon).xdb");
        QVERIFY(loaded != nullptr);

        const app::DraftStore store{root};
        store.discard();
        QVERIFY(store.write(&project, loaded, {}, {}).ok);
        QVERIFY(store.peek().exists);

#ifdef Q_OS_LINUX
        app::DraftStore::Written failed;
        {
            // Not one byte of the mirror reaches the disk.
            const test::FileSizeLimit noRoom{0};
            QVERIFY(noRoom.set());
            failed = store.write(&project, loaded, {}, {});
        }
        QVERIFY(!failed.ok);
        QVERIFY(!store.peek().exists);
#else
        QSKIP("the write is made to fail with RLIMIT_FSIZE, which is POSIX");
#endif

        // The next pass that works is offered again.
        QVERIFY(store.write(&project, loaded, {}, {}).ok);
        QVERIFY(store.peek().exists);
        store.discard();
    }

    void aDraftHoldsWhatASaveWouldHaveWritten() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);

        io::Project project{root};
        model::XdbObject* loaded = project.load(root / "AddonDesc.(UIAddon).xdb");
        QVERIFY(loaded != nullptr);

        const app::DraftStore store{root};
        store.discard();
        const app::DraftStore::Written written = store.write(&project, loaded, {}, {});
        QVERIFY(written.ok);
        QCOMPARE_GE(written.xdbFiles, 3); // descriptor + form + panel

        const app::Draft draft = store.peek();
        QVERIFY(draft.exists);
        QCOMPARE(draft.xdbFiles, written.xdbFiles);
        QCOMPARE(draft.addonLocation, io::toQString(root));
        QVERIFY(draft.written.isValid());

        // The manifest is a file in the user's data folder: its timestamp is
        // whatever is written there. 1e300 has no qint64 to become, and the
        // peek must answer anyway -- with the draft it found, whatever its date.
        QFile manifest{io::toQString(store.dir() / "draft.json")};
        QVERIFY(manifest.open(QIODevice::ReadOnly));
        QJsonObject edited = QJsonDocument::fromJson(manifest.readAll()).object();
        manifest.close();
        edited.insert(QStringLiteral("writtenAt"), 1e300);
        QVERIFY(manifest.open(QIODevice::WriteOnly | QIODevice::Truncate));
        manifest.write(QJsonDocument{edited}.toJson());
        manifest.close();
        const app::Draft odd = store.peek();
        QVERIFY(odd.exists);
        QCOMPARE(odd.xdbFiles, written.xdbFiles);
        store.discard();
    }

    void takingADraftTouchesNeitherTheAddonNorTheGraph() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);

        io::Project project{root};
        auto* loaded =
            dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY(loaded != nullptr);
        auto* form = dynamic_cast<model::Widget*>(loaded->Form.target);
        QVERIFY(form != nullptr);
        auto* panel = dynamic_cast<model::Widget*>(form->Children.at(0).target);
        QVERIFY(panel != nullptr);
        const fs::path panelDirBefore = panel->directory;
        const fs::path locationBefore = project.location();
        const QString diskBefore = fileText(root / "Widgets" / "Panel.(WidgetPanel).xdb");

        panel->Placement.X.Pos = 77.0F;
        const app::DraftStore store{root};
        store.discard();
        const app::DraftStore::Written written = store.write(&project, loaded, {}, {});
        QVERIFY(written.ok);

        // This is the whole point of snapshotTree over Save As: Save As rebases
        // the graph and moves the project. A draft must do neither.
        QCOMPARE(project.location(), locationBefore);
        QCOMPARE(panel->directory, panelDirBefore);
        QCOMPARE(fileText(root / "Widgets" / "Panel.(WidgetPanel).xdb"), diskBefore);
        // ...and the draft itself holds the edit.
        QCOMPARE(countFiles(store.dir(), ".xdb"), written.xdbFiles);
        QVERIFY(fileText(store.dir() / "graph" / "Widgets" / "Panel.(WidgetPanel).xdb")
                    .contains(QStringLiteral("77")));
        store.discard();
    }

    void restoringPutsTheDraftInAndUndoTakesItBack() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);
        const fs::path panelFile = root / "Widgets" / "Panel.(WidgetPanel).xdb";
        const QString diskBefore = fileText(panelFile);

        io::Project project{root};
        auto* loaded =
            dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY(loaded != nullptr);
        auto* form = dynamic_cast<model::Widget*>(loaded->Form.target);
        QVERIFY(form != nullptr);
        auto* panel = dynamic_cast<model::Widget*>(form->Children.at(0).target);
        QVERIFY(panel != nullptr);
        panel->Placement.X.Pos = 77.0F;

        const app::DraftStore store{root};
        store.discard();
        QVERIFY(store.write(&project, loaded, {}, {}).ok);
        QVERIFY(!store.peek().hasBackup);

        const app::DraftStore::Restored restored = store.restoreGraph();
        QVERIFY(restored.ok);
        // The one file that differs is put in place; the descriptor and the
        // form are in the mirror as they are on disk, and are left alone.
        QCOMPARE(restored.files, 1);
        QCOMPARE_GE(restored.same, 2);
        QVERIFY(fileText(panelFile).contains(QStringLiteral("77")));
        QVERIFY(store.peek().hasBackup); // the undo is available and says so

        const app::DraftStore::Restored undone = store.undoRestore();
        QVERIFY(undone.ok);
        QCOMPARE(fileText(panelFile), diskBefore);
        store.discard();
    }

    // A draft is what a save would leave, not the editor's spelling of the
    // whole addon: a changed file keeps its author's comments in the mirror,
    // an untouched one is in it byte for byte -- and a restore therefore
    // changes the one file that was being edited and no other.
    void aDraftKeepsTheAuthorsTextAndARestoreTouchesOnlyWhatChanged() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);
        const fs::path panelFile = root / "Widgets" / "Panel.(WidgetPanel).xdb";
        const fs::path formFile = root / "Widgets" / "Form.(WidgetForm).xdb";
        const auto withComment = [](const fs::path& file, const char* rootTag) {
            QString text = fileText(file);
            text.replace(
                QStringLiteral("<%1>\n").arg(QLatin1StringView{rootTag}),
                QStringLiteral("<%1>\n  <!-- by hand -->\n").arg(QLatin1StringView{rootTag}));
            QFile out{io::toQString(file)};
            return out.open(QIODevice::WriteOnly) && out.write(text.toUtf8()) > 0;
        };
        QVERIFY(withComment(panelFile, "WidgetPanel"));
        QVERIFY(withComment(formFile, "WidgetForm"));
        const QString formBefore = fileText(formFile);
        QVERIFY(formBefore.contains(QStringLiteral("by hand")));

        io::Project project{root, io::LoadedDocuments::Remember};
        auto* loaded =
            dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY(loaded != nullptr);
        auto* form = dynamic_cast<model::Widget*>(loaded->Form.target);
        QVERIFY(form != nullptr);
        auto* panel = dynamic_cast<model::Widget*>(form->Children.at(0).target);
        QVERIFY(panel != nullptr);
        panel->Placement.X.Pos = 77.0F;

        const app::DraftStore store{root};
        store.discard();
        QVERIFY(store.write(&project, loaded, {}, {}).ok);
        const QString mirrored =
            fileText(store.dir() / "graph" / "Widgets" / "Panel.(WidgetPanel).xdb");
        QVERIFY(mirrored.contains(QStringLiteral("<!-- by hand -->")));
        QVERIFY(mirrored.contains(QStringLiteral("77")));
        QCOMPARE(fileText(store.dir() / "graph" / "Widgets" / "Form.(WidgetForm).xdb"), formBefore);

        std::error_code ec;
        const fs::file_time_type formWritten = fs::last_write_time(formFile, ec);
        const auto diskBefore = fileText(panelFile);
        {
            base::Job job;
            const QScopedValueRollback scope(base::currentJob(), &job);
            const auto failed = store.restoreGraph([&] {
                QCOMPARE(fileText(panelFile), mirrored);
                job.cancel();
            });
            QVERIFY(!failed.ok);
            QCOMPARE(fileText(panelFile), diskBefore);
            QVERIFY(!store.peek().hasBackup);
        }
        const app::DraftStore::Restored restored = store.restoreGraph();
        QVERIFY(restored.ok);
        QCOMPARE(restored.files, 1);
        QCOMPARE(restored.same, 2);
        QCOMPARE(fs::last_write_time(formFile, ec), formWritten);
        QCOMPARE(fileText(formFile), formBefore);
        QVERIFY(fileText(panelFile).contains(QStringLiteral("<!-- by hand -->")));
        QVERIFY(fileText(panelFile).contains(QStringLiteral("77")));
        // Restored a second time there is nothing to put in place -- and the
        // backup of the first restore is still the way back.
        const app::DraftStore::Restored again = store.restoreGraph();
        QVERIFY(again.ok);
        QCOMPARE(again.files, 0);
        QCOMPARE(again.same, 3);
        {
            base::Job job;
            const QScopedValueRollback scope(base::currentJob(), &job);
            const auto failed = store.undoRestore([&] {
                QCOMPARE(fileText(panelFile), diskBefore);
                job.error() = QStringLiteral("Invalid descriptor");
            });
            QVERIFY(!failed.ok);
            QCOMPARE(fileText(panelFile), mirrored);
            QVERIFY(store.peek().hasBackup);
        }
        QVERIFY(store.undoRestore().ok);
        QVERIFY(!fileText(panelFile).contains(QStringLiteral("77")));
        store.discard();
    }

    void undoRemovesNewFilesTogetherWithRestoringReplacedOnes() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);
        const auto formFile = root / "Widgets" / "Form.(WidgetForm).xdb";
        const auto panelFile = root / "Widgets" / "Panel.(WidgetPanel).xdb";
        const auto original = fileText(formFile);

        io::Project project{root};
        auto* loaded =
            dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY(loaded);
        auto* form = dynamic_cast<model::Widget*>(loaded->Form.target);
        QVERIFY(form);
        form->Name = "Restored";
        const app::DraftStore store{root};
        QVERIFY(store.write(&project, loaded, {}, {}).ok);
        QVERIFY(fs::remove(panelFile));
        const auto restored = store.restoreGraph();
        QVERIFY(restored.ok);
        QCOMPARE(restored.files, 2);
        const QString replaced = fileText(formFile);
        const QString created = fileText(panelFile);
        QVERIFY(replaced != original && !created.isEmpty());

        // A subsequent script draft drops the graph mirror, but keeps undo.
        {
            base::Job job;
            const QScopedValueRollback scope(base::currentJob(), &job);
            QVERIFY(store
                        .write(nullptr, nullptr, io::toQString(root / "Main.lua"),
                               QStringLiteral("-- another draft"))
                        .ok);
        }
        QVERIFY(!fs::exists(store.dir() / "graph"));
        {
            base::Job job;
            const QScopedValueRollback scope(base::currentJob(), &job);
            const auto failed = store.undoRestore([&] {
                QCOMPARE(fileText(formFile), original);
                QVERIFY(!fs::exists(panelFile));
                job.cancel();
            });
            QVERIFY(!failed.ok);
        }
        QCOMPARE(fileText(formFile), replaced);
        QCOMPARE(fileText(panelFile), created);

        // An external edit to either file must prevent the whole undo.
        QString error;
        for (const auto& file : {formFile, panelFile}) {
            const auto edited = fileText(file) + QStringLiteral("<!-- by hand -->");
            QVERIFY(io::writeText(io::toQString(file), edited, error));
            QVERIFY(!store.undoRestore().ok);
            QCOMPARE(fileText(formFile), file == formFile ? edited : replaced);
            QCOMPARE(fileText(panelFile), file == panelFile ? edited : created);
            QVERIFY(
                io::writeText(io::toQString(file), file == formFile ? replaced : created, error));
        }
        const auto undone = store.undoRestore();
        QVERIFY(undone.ok);
        QCOMPARE(undone.files, 2);
        QCOMPARE(fileText(formFile), original);
        QVERIFY(!fs::exists(panelFile));
        store.discard();
    }

    void aScriptDraftIsTextAndComesBackAsText() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);
        const QString script = io::toQString(root / "Scripts" / "Main.lua");

        const app::DraftStore store{root};
        store.discard();
        QVERIFY(
            store.write(nullptr, nullptr, script, QStringLiteral("-- typed, never saved\n")).ok);
        const app::Draft draft = store.peek();
        QVERIFY(draft.exists);
        QCOMPARE(draft.scriptPath, script);
        QCOMPARE(draft.xdbFiles, 0);
        QCOMPARE(store.scriptText().value_or(QString()), QStringLiteral("-- typed, never saved\n"));
        // The file itself was never touched: a script draft is handed back
        // through the editor's buffer, not written over the user's file.
        QVERIFY(!QFile::exists(script));
        store.discard();
    }

    void aDraftOfNothingIsNoDraft() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);

        io::Project project{root};
        auto* loaded = project.load(root / "AddonDesc.(UIAddon).xdb");
        QVERIFY(loaded != nullptr);
        const app::DraftStore store{root};
        QVERIFY(store.write(&project, loaded, {}, {}).ok);
        QVERIFY(store.peek().exists);

        // Nothing dirty: the draft goes away, so the next open has nothing to
        // offer and the offer means what it says.
        QVERIFY(store.write(nullptr, nullptr, {}, {}).ok);
        QVERIFY(!store.peek().exists);
    }

    void theAddonsOwnClockIsWhatADraftIsComparedAgainst() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "Addon";
        buildAddon(root);
        const QDateTime newest = app::addonNewestWrite(root);
        QVERIFY(newest.isValid());
        // An empty folder has no clock at all -- and the caller must treat an
        // invalid answer as "cannot tell", not as "very old".
        QVERIFY(!app::addonNewestWrite(io::toPath(tmp.path()) / "nothing-here").isValid());
    }
};

} // namespace

QTEST_MAIN(AutosaveTest)
#include "test_autosave.moc"
