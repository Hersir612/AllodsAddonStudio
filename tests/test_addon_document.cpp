// GUI-mutation engine (app/AddonDocument + widget-graph ops): the model + I/O
// layer that every dialog mutation drives. It is UI-free, so a headless test can
// build an addon on disk, run the mutations, and assert they round-trip through
// a save + reload -- the coverage the dialog slots' "compile + load only" gap
// was missing.
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include <QByteArray>
#include <QFile>
#include <QIODevice>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <QUndoStack>
#include <QtSystemDetection>

#ifdef Q_OS_LINUX
#include <sys/resource.h>
#endif

#include "app/AddonDocument.h"
#include "app/graph_commands.h"
#include "app/widget_catalog.h"
#include "file_size_limit.h"
#include "io/project.h"
#include "io/project_snapshot.h"
#include "io/save_result.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

// A panel as a person would have written it by hand: a comment, a tag the
// model has no field for, spaces where the editor writes tabs. It loads; a
// save that rewrites it loses all three.
QByteArray handWritten() {
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                             "<WidgetPanel>\n"
                             "  <!-- hand-written -->\n"
                             "  <Author>someone</Author>\n"
                             "  <Name>PanelTwo</Name>\n"
                             "</WidgetPanel>\n");
}

QByteArray bytesOf(const fs::path& path) {
    QFile file{QString::fromStdString(path.string())};
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeBytes(const fs::path& path, const QByteArray& bytes) {
    QFile file{QString::fromStdString(path.string())};
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

#ifdef Q_OS_LINUX
constexpr rlim_t kFewBytes = 16;
#endif

// Build a minimal addon on disk (Form + two panels) and return its descriptor.
// `widgetsName` overrides the widget folder's case (Windows-authored addons).
fs::path buildAddon(const fs::path& root, const char* widgetsName = "Widgets") {
    const fs::path wdir = root / widgetsName;
    auto form = std::make_unique<model::WidgetForm>();
    form->Name = "Form";
    form->file = "Form.(WidgetForm).xdb";
    form->directory = wdir;
    auto p1 = std::make_unique<model::WidgetPanel>();
    p1->Name = "PanelOne";
    p1->file = "PanelOne.(WidgetPanel).xdb";
    p1->directory = wdir;
    p1->Placement.X.Pos = 5.0f;
    auto p2 = std::make_unique<model::WidgetPanel>();
    p2->Name = "PanelTwo";
    p2->file = "PanelTwo.(WidgetPanel).xdb";
    p2->directory = wdir;
    form->Children.push_back(model::Ref<model::Widget>{.target = p1.get(), .href = {}});
    form->Children.push_back(model::Ref<model::Widget>{.target = p2.get(), .href = {}});
    auto addon = std::make_unique<model::UIAddon>();
    addon->Name = "TestAddon";
    addon->file = "AddonDesc.(UIAddon).xdb";
    addon->directory = root;
    addon->Form.target = form.get();

    io::Project proj{root};
    if (!proj.saveTree(*addon).ok())
        return {}; // the caller fails on the path that is not there
    return root / "AddonDesc.(UIAddon).xdb";
}

model::WidgetForm* formOf(const app::AddonDocument& doc) {
    const auto* addon = dynamic_cast<model::UIAddon*>(doc.root());
    return addon != nullptr ? dynamic_cast<model::WidgetForm*>(addon->Form.target) : nullptr;
}

class TestAddonDocument : public QObject {
    Q_OBJECT

private slots:
    void detachedGraph() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        auto* form = formOf(doc);
        QVERIFY(form);
        auto* child = dynamic_cast<model::Widget*>(form->Children.at(0).target);
        QVERIFY(child);
        child->Children.push_back(model::Ref<model::Widget>{.target = form, .href = {}});
        const io::ProjectSnapshot snapshot(*doc.project(), *doc.root());
        const auto* addon = dynamic_cast<model::UIAddon*>(snapshot.root());
        QVERIFY(addon && addon != doc.root());
        auto* copy = dynamic_cast<model::WidgetForm*>(addon->Form.target);
        QVERIFY(copy && copy != form);
        auto* panel = dynamic_cast<model::Widget*>(copy->Children.at(0).target);
        QVERIFY(panel && panel != child);
        QCOMPARE(panel->Children.at(0).target, copy);
        panel->Name = "changed";
        QCOMPARE(child->Name, std::string("PanelOne"));
    }

    void archiveLifetimeTracksTheExtractionTree() {
        app::AddonDocument doc;
        auto extraction = std::make_unique<QTemporaryDir>();
        QVERIFY(extraction->isValid());
        const fs::path tmp = extraction->path().toStdString();
        const QTemporaryDir target;
        QVERIFY(target.isValid());
        const fs::path destination = target.path().toStdString();
        doc.adoptArchive(std::move(extraction));
        QVERIFY(doc.isTemporary());
        QVERIFY(doc.inExtractionDir(tmp));
        QVERIFY(doc.inExtractionDir(tmp / "Addon" / "Scripts"));
        QVERIFY(!doc.inExtractionDir(destination));
        doc.adoptProject(std::make_unique<io::Project>(tmp / "Addon"), nullptr);
        QVERIFY(doc.isTemporary());
        QVERIFY(fs::exists(tmp));
        doc.adoptProject(std::make_unique<io::Project>(destination), nullptr);
        QVERIFY(!doc.isTemporary());
        QVERIFY(!fs::exists(tmp));
        QVERIFY(fs::exists(destination));
    }

    void stagedSaveAsLeavesSourceAlone() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path base = tmp.path().toStdString();
        const auto source = base / "source";
        const auto copy = base / "copy";
        const auto file = buildAddon(source);
        const auto authored = fs::path("Widgets") / "PanelTwo.(WidgetPanel).xdb";
        QVERIFY(writeBytes(source / authored, handWritten()));
        const auto original = bytesOf(file);
        app::AddonDocument doc;
        doc.load(source, file);
        QVERIFY(formOf(doc));
        io::ProjectSnapshot snapshot(*doc.project(), *doc.root());
        auto* addon = dynamic_cast<model::UIAddon*>(snapshot.root());
        QVERIFY(addon);
        addon->Name = "SavedAs";
        QVERIFY(!snapshot.saveAs(source / "nested"));
        QVERIFY(snapshot.saveAs(copy));
        QCOMPARE(bytesOf(file), original);
        QCOMPARE(bytesOf(copy / authored), handWritten());
        QCOMPARE(doc.project()->location(), source);
        app::AddonDocument reopened;
        reopened.load(copy, copy / file.filename());
        QVERIFY(formOf(reopened));
        const auto* saved = dynamic_cast<model::UIAddon*>(reopened.root());
        QVERIFY(saved);
        QCOMPARE(saved->Name, std::string("SavedAs"));
    }

    void loadsGraph() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));

        QVERIFY(doc.isOpen());
        auto* form = formOf(doc);
        QVERIFY(form != nullptr);
        QCOMPARE(form->Children.size(), std::size_t{2});
        const auto* p1 = dynamic_cast<model::Widget*>(form->Children.at(0).target);
        QVERIFY(p1 != nullptr);
        QCOMPARE(QString::fromStdString(p1->Name), QStringLiteral("PanelOne"));
    }

    void clonesSubtree() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        auto* p1 = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);

        const model::Widget* clone = doc.cloneTree(*p1);
        QVERIFY(clone != nullptr);
        QCOMPARE_NE(clone, p1);
        QCOMPARE_NE(clone->file, p1->file); // a fresh "_copy" file, not the original
    }

    void clipboardRoundTrips() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        auto* p1 = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);

        doc.copyToClipboard(*p1);
        QVERIFY(doc.hasClipboard());
        const std::unique_ptr<model::XdbObject> mat = doc.materializeClipboard();
        QVERIFY(mat != nullptr);
        QVERIFY(dynamic_cast<model::Widget*>(mat.get()) != nullptr);
    }

    void copyPropertiesCaptures() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        const auto* p1 = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);

        doc.copyProperties(*p1);
        QVERIFY(doc.hasPropertyClipboard());
        QVERIFY(doc.propertyClipboard() != nullptr);
        QCOMPARE_LT(qAbs(doc.propertyClipboard()->Placement.X.Pos.value_or(0.0f) - 5.0f), 0.01f);
    }

    void saveAsIsSelfContained() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));

        const QTemporaryDir tmp2;
        const fs::path newRoot = fs::path(tmp2.path().toStdString()) / "copy";
        QVERIFY(doc.saveTreeAs(newRoot).has_value());

        app::AddonDocument reloaded;
        reloaded.load(newRoot, newRoot / "AddonDesc.(UIAddon).xdb");
        QVERIFY(reloaded.isOpen());
        const auto* addon = dynamic_cast<model::UIAddon*>(reloaded.root());
        QVERIFY(addon != nullptr);
        QCOMPARE(QString::fromStdString(addon->Name), QStringLiteral("TestAddon"));
    }

    // XML 1.0 has no spelling for a control character, and the stream writer
    // does not refuse one: it drops it and carries on. A save used to write the
    // shortened name and report success -- the file read back as a different
    // document. Now that file is not written, the save says why, and the rest
    // of the addon still saves.
    void aStringXmlCannotCarryIsNotSavedShortened() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        auto* one = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);
        auto* two = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(1).target);
        QVERIFY(one != nullptr && two != nullptr);

        const fs::path fileOne = one->fullPath();
        const fs::path fileTwo = two->fullPath();
        const QByteArray before = bytesOf(fileOne);
        QVERIFY(!before.isEmpty());

        one->Name = std::string("Panel") + '\x01' + "One";
        two->Name = "PanelTwoRenamed";
        QCOMPARE(doc.saveTree().errors, 1);
        QCOMPARE(bytesOf(fileOne), before); // untouched, not shortened
        QVERIFY(bytesOf(fileTwo).contains("PanelTwoRenamed")); // the control: others save
        bool said = false;
        for (const io::Project::Diagnostic& d : doc.project()->diagnostics())
            said = said || (d.kind == io::Project::Diagnostic::Kind::SaveError &&
                            QString::fromStdString(d.detail).contains(QStringLiteral("invalid XML")));
        QVERIFY2(said, "the refusal did not say why");

        // And with the character gone the same save goes through.
        one->Name = "PanelOne";
        QCOMPARE(doc.saveTree().errors, 0);
    }

    // A save writes the files whose objects changed and no others. It used to
    // write every file of the addon -- 351 of them after one sound was added
    // to BagList -- and each rewrite cost the author's formatting, comments
    // and every tag the model has no field for.
    void aSaveWritesOnlyWhatChanged() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        const fs::path fileTwo = root / "Widgets" / "PanelTwo.(WidgetPanel).xdb";
        QVERIFY(writeBytes(fileTwo, handWritten()));
        const QByteArray descBefore = bytesOf(desc);

        app::AddonDocument doc;
        doc.load(root, desc);
        QVERIFY(formOf(doc) != nullptr);
        auto* one = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);
        QVERIFY(one != nullptr);
        const fs::path fileOne = one->fullPath();

        one->Placement.X.Pos = 9.0f;
        const io::SaveResult first = doc.saveTree();
        QCOMPARE(first.errors, 0);
        QCOMPARE(first.written, 1);
        QCOMPARE(first.unchanged, 3); // descriptor, form, the hand-written panel
        QVERIFY(bytesOf(fileOne).contains("<Pos>9</Pos>"));
        QCOMPARE(bytesOf(fileTwo), handWritten());
        QCOMPARE(bytesOf(desc), descBefore);

        // Nothing changed since: nothing is written.
        const io::SaveResult second = doc.saveTree();
        QCOMPARE(second.written, 0);
        QCOMPARE(second.unchanged, 4);

        // An edit taken back is not a change -- whichever way it was taken back.
        one->Placement.X.Pos = 11.0f;
        one->Placement.X.Pos = 9.0f;
        QCOMPARE(doc.saveTree().written, 0);

        // The hand-written file IS written once its object changes -- and it
        // is still the hand-written file, with the one line changed in it.
        auto* two = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(1).target);
        QVERIFY(two != nullptr);
        two->Name = "PanelTwoRenamed";
        const io::SaveResult renamed = doc.saveTree();
        QCOMPARE(renamed.written, 1);
        QCOMPARE(renamed.patched, 1);
        QCOMPARE(renamed.rewritten, 0);
        QByteArray expected = handWritten();
        expected.replace("<Name>PanelTwo</Name>", "<Name>PanelTwoRenamed</Name>");
        QCOMPARE(bytesOf(fileTwo), expected);

        // Changed back and saved, it is the file its author wrote, to the byte.
        two->Name = "PanelTwo";
        QCOMPARE(doc.saveTree().written, 1);
        QCOMPARE(bytesOf(fileTwo), handWritten());
    }

    // A value the file never spelled out and a field cleared: the cleared one
    // leaves with its line, the new one comes in in the file's own indentation
    // and line breaks (last, here, where the file has no field of the model
    // left to put it next to), and nothing else moves.
    void aChangedFileKeepsWhatItsAuthorWrote() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        const fs::path fileTwo = root / "Widgets" / "PanelTwo.(WidgetPanel).xdb";
        QVERIFY(writeBytes(fileTwo, "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\r\n"
                                    "<!-- the second panel -->\r\n"
                                    "<WidgetPanel>\r\n"
                                    "    <Name>PanelTwo</Name>\r\n"
                                    "    <!--<Priority>7</Priority>-->\r\n"
                                    "    <Author>someone</Author>\r\n"
                                    "</WidgetPanel>\r\n"));

        app::AddonDocument doc;
        doc.load(root, desc);
        QVERIFY(formOf(doc) != nullptr);
        auto* two = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(1).target);
        QVERIFY(two != nullptr);
        two->Priority = 3;
        two->Name.clear();
        const io::SaveResult saved = doc.saveTree();
        QCOMPARE(saved.patched, 1);
        QCOMPARE(saved.rewritten, 0);
        QVERIFY(saved.respelled.empty());
        QCOMPARE(bytesOf(fileTwo), QByteArray{"<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\r\n"
                                              "<!-- the second panel -->\r\n"
                                              "<WidgetPanel>\r\n"
                                              "    <!--<Priority>7</Priority>-->\r\n"
                                              "    <Author>someone</Author>\r\n"
                                              "    <Priority>3</Priority>\r\n"
                                              "</WidgetPanel>\r\n"});
    }

    // The control for the two above: a file the changes cannot be made in is
    // written the way every changed file used to be -- whole, in the editor's
    // spelling -- and the result names it, with the reason.
    void aFileThatCannotBePatchedIsWrittenWholeAndNamed() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        const fs::path fileTwo = root / "Widgets" / "PanelTwo.(WidgetPanel).xdb";
        // A document type declaration: the loader reads past it, the patcher
        // does not take such a file apart.
        QVERIFY(writeBytes(fileTwo, "<!DOCTYPE WidgetPanel>\n<WidgetPanel>\n  <!-- mine -->\n"
                                    "  <Name>PanelTwo</Name>\n</WidgetPanel>\n"));
        app::AddonDocument doc;
        doc.load(root, desc);
        QVERIFY(formOf(doc) != nullptr);
        auto* two = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(1).target);
        QVERIFY(two != nullptr);
        two->Name = "Renamed";
        const io::SaveResult saved = doc.saveTree();
        QCOMPARE(saved.errors, 0);
        QCOMPARE(saved.written, 1);
        QCOMPARE(saved.patched, 0);
        QCOMPARE(saved.rewritten, 1);
        QCOMPARE(saved.respelled.size(), std::size_t{1});
        QVERIFY(saved.respelled.front().path.contains("PanelTwo.(WidgetPanel).xdb"));
        QCOMPARE(saved.respelled.front().why, io::WhyRespelled::Markup);
        QVERIFY(bytesOf(fileTwo).contains("<Name>Renamed</Name>"));
        QVERIFY(!bytesOf(fileTwo).contains("mine"));
        QVERIFY(bytesOf(fileTwo).startsWith("<?xml"));
    }

    // A copy of a widget is a copy of its file: the comments and the tags the
    // editor has no field for come along -- for Duplicate, and for a paste,
    // which carries the text the file had when it was copied.
    void aCopyOfAWidgetCopiesItsAuthorsText() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        const fs::path fileTwo = root / "Widgets" / "PanelTwo.(WidgetPanel).xdb";
        QVERIFY(writeBytes(fileTwo, handWritten()));

        app::AddonDocument doc;
        doc.load(root, desc);
        QVERIFY(formOf(doc) != nullptr);
        auto* two = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(1).target);
        QVERIFY(two != nullptr);
        model::Widget* const duplicate = doc.cloneTree(*two);
        QVERIFY(duplicate != nullptr);
        duplicate->Name = "PanelTwo_copy";
        formOf(doc)->Children.push_back(model::Ref<model::Widget>{.target = duplicate, .href = {}});
        doc.copyToClipboard(*two);
        const io::SaveResult saved = doc.saveTree();
        QCOMPARE(saved.errors, 0);
        QCOMPARE(saved.rewritten, 0);
        QByteArray expected = handWritten();
        expected.replace("<Name>PanelTwo</Name>", "<Name>PanelTwo_copy</Name>");
        QCOMPARE(bytesOf(duplicate->fullPath()), expected);
        QCOMPARE(bytesOf(fileTwo), handWritten());

        // The original is rewritten by someone else after the copy was taken,
        // and the addon is loaded again: the paste is what was copied.
        QVERIFY(writeBytes(fileTwo, "<WidgetPanel><Name>PanelTwo</Name></WidgetPanel>"));
        doc.load(root, desc);
        QVERIFY(formOf(doc) != nullptr);
        model::Widget* const pasted = doc.pasteClipboard();
        QVERIFY(pasted != nullptr);
        formOf(doc)->Children.push_back(model::Ref<model::Widget>{.target = pasted, .href = {}});
        QCOMPARE(doc.saveTree().errors, 0);
        const QByteArray pastedBytes = bytesOf(pasted->fullPath());
        QVERIFY2(pastedBytes.contains("<!-- hand-written -->"), pastedBytes.constData());
        QVERIFY(pastedBytes.contains("<Author>someone</Author>"));
        QVERIFY(pastedBytes.contains("\n  <Name>PanelTwo</Name>\n"));
        // Saved again with nothing changed, the copies are not touched.
        QCOMPARE(doc.saveTree().written, 0);
    }

    // A file whose markup had to be repaired to be read at all is not left as
    // it is: the first save writes the well-formed one, as every save did.
    void aFileReadOnlyAfterRepairIsWrittenWellFormed() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        const fs::path fileTwo = root / "Widgets" / "PanelTwo.(WidgetPanel).xdb";
        QVERIFY(writeBytes(fileTwo, QByteArrayLiteral("<WidgetPanel>\n\t<Name>PanelTwo</Text>\n"
                                                      "</WidgetPanel>\n")));
        app::AddonDocument doc;
        doc.load(root, desc);
        QVERIFY(formOf(doc) != nullptr);
        QCOMPARE(formOf(doc)->Children.size(), std::size_t{2});
        QVERIFY(formOf(doc)->Children.at(1).target != nullptr);

        const io::SaveResult saved = doc.saveTree();
        QCOMPARE(saved.errors, 0);
        QCOMPARE(saved.written, 1);
        QVERIFY(bytesOf(fileTwo).contains("<Name>PanelTwo</Name>"));
        QCOMPARE(doc.saveTree().written, 0); // and now it is the object
    }

    // "Unchanged" is about the object; the file has to be there too.
    void aFileGoneFromTheDiskIsWrittenAgain() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        const fs::path fileTwo = root / "Widgets" / "PanelTwo.(WidgetPanel).xdb";
        std::error_code ec;
        QVERIFY(fs::remove(fileTwo, ec));

        const io::SaveResult saved = doc.saveTree();
        QCOMPARE(saved.errors, 0);
        QCOMPARE(saved.written, 1);
        QVERIFY(bytesOf(fileTwo).contains("PanelTwo"));
    }

    // Save As copies the tree and rewrites what changed -- so an untouched
    // file arrives at the new place as its author wrote it.
    void saveAsKeepsUntouchedFilesAsTheyWere() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        QVERIFY(writeBytes(root / "Widgets" / "PanelTwo.(WidgetPanel).xdb", handWritten()));

        app::AddonDocument doc;
        doc.load(root, desc);
        QVERIFY(formOf(doc) != nullptr);
        auto* one = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);
        QVERIFY(one != nullptr);
        one->Placement.X.Pos = 9.0f;

        const QTemporaryDir tmp2;
        QVERIFY(tmp2.isValid());
        const fs::path newRoot = fs::path(tmp2.path().toStdString()) / "copy";
        const std::expected<io::SaveResult, io::SaveAsRefusal> saved = doc.saveTreeAs(newRoot);
        QVERIFY(saved.has_value());
        QCOMPARE(saved->errors, 0);
        QCOMPARE(saved->written, 1);
        QCOMPARE(bytesOf(newRoot / "Widgets" / "PanelTwo.(WidgetPanel).xdb"),
                 handWritten());
        QVERIFY(
            bytesOf(newRoot / "Widgets" / "PanelOne.(WidgetPanel).xdb").contains("<Pos>9</Pos>"));
        // The source keeps what it had: the edit went to the copy.
        QVERIFY(bytesOf(root / "Widgets" / "PanelOne.(WidgetPanel).xdb").contains("<Pos>5</Pos>"));
    }

    // A widget made in the editor and not yet written goes to the copy with
    // the rest. It used to keep its directory in the source: Save As wrote its
    // file THERE, and the copy referred to it by a path leading back out.
    void saveAsTakesWhatWasNeverSavedAlong() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        auto* form = formOf(doc);
        QVERIFY(form != nullptr);
        const auto added = doc.quickAddWidget("WidgetButton");
        QVERIFY(added.has_value());
        form->Children.push_back(model::Ref<model::Widget>{.target = *added, .href = {}});

        const QTemporaryDir tmp2;
        QVERIFY(tmp2.isValid());
        const fs::path newRoot = fs::path(tmp2.path().toStdString()) / "copy";
        QVERIFY(doc.saveTreeAs(newRoot).has_value());
        QVERIFY(fs::exists(newRoot / "Widgets" / "Button1.(WidgetButton).xdb"));
        QVERIFY(!fs::exists(root / "Widgets" / "Button1.(WidgetButton).xdb"));
        const QByteArray formXml = bytesOf(newRoot / "Widgets" / "Form.(WidgetForm).xdb");
        QVERIFY2(formXml.contains("href=\"Button1.(WidgetButton).xdb\""), formXml.constData());
    }

    // A Save As that could not write a changed file into the copy leaves the
    // editor on the SOURCE, with the change it had. It used to stay half-moved:
    // the project at the new folder, everything around it at the old one.
    void aSaveAsThatCannotWriteStaysOnTheSource() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        QVERIFY(formOf(doc) != nullptr);
        auto* one = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);
        auto* two = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(1).target);
        QVERIFY(one != nullptr && two != nullptr);
        const fs::path fileOne = one->fullPath();
        const fs::path fileTwo = two->fullPath();
        const QByteArray twoBefore = bytesOf(fileTwo);

        one->Name = std::string("Panel") + '\x01' + "One"; // XML cannot carry it: not written
        two->Name = "PanelTwoRenamed";                     // written to the copy, and only there
        const QTemporaryDir tmp2;
        QVERIFY(tmp2.isValid());
        const fs::path newRoot = fs::path(tmp2.path().toStdString()) / "copy";
        const std::expected<io::SaveResult, io::SaveAsRefusal> refused = doc.saveTreeAs(newRoot);
        QVERIFY(!refused.has_value());
        QCOMPARE(refused.error(), io::SaveAsRefusal::WriteFailed);

        QCOMPARE(doc.project()->location(), root);
        QCOMPARE(one->fullPath(), fileOne);
        QCOMPARE(two->fullPath(), fileTwo);
        QCOMPARE(bytesOf(fileTwo), twoBefore); // the source is as it was

        // And a save in place now writes BOTH changes to the source -- the one
        // the copy did receive included: what the source file is remembered as
        // is what it was, not what the copy got.
        one->Name = "PanelOneRenamed";
        const io::SaveResult saved = doc.saveTree();
        QCOMPARE(saved.errors, 0);
        QCOMPARE(saved.written, 2);
        QVERIFY(bytesOf(fileOne).contains("PanelOneRenamed"));
        QVERIFY(bytesOf(fileTwo).contains("PanelTwoRenamed"));
    }

    // A write that cannot finish leaves the file that was there. The save
    // used to open the file for writing first -- which empties it -- and a
    // full disk then left an empty XDB where the widget had been.
    void aSaveThatCannotFinishLeavesTheFileThatWasThere() {
#ifdef Q_OS_LINUX
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        QVERIFY(formOf(doc) != nullptr);
        auto* one = dynamic_cast<model::Widget*>(formOf(doc)->Children.at(0).target);
        QVERIFY(one != nullptr);
        const fs::path fileOne = one->fullPath();
        const QByteArray before = bytesOf(fileOne);
        QVERIFY(!before.isEmpty());

        one->Name = "PanelOneRenamed";
        io::SaveResult failed;
        bool limited = false;
        {
            // No file of this process may grow past a few bytes: the write of
            // the new document fails partway, the way it does on a full disk.
            // Nothing is verified in here -- a failure's own report is a file
            // write too, when the test logs to one.
            const aoui::test::FileSizeLimit noRoom{kFewBytes};
            limited = noRoom.set();
            failed = doc.saveTree();
        }
        QVERIFY(limited);
        QCOMPARE(failed.errors, 1);
        QVERIFY2(!failed.firstError.empty() && failed.firstError.contains("PanelOne"),
                 failed.firstError.c_str());
        QCOMPARE(failed.written, 0);
        // A file that was not written is not counted as patched either.
        QCOMPARE(failed.patched, 0);
        QCOMPARE(failed.rewritten, 0);
        QVERIFY(failed.respelled.empty());
        QCOMPARE(bytesOf(fileOne), before);
        // And nothing half-written is left lying next to it.
        int entries = 0;
        std::error_code ec;
        for (const fs::directory_entry& entry : fs::directory_iterator(fileOne.parent_path(), ec))
            entries += entry.is_regular_file(ec) ? 1 : 0;
        QCOMPARE(entries, 3); // the form and the two panels

        // The object is still changed, so the next save -- with room -- writes it.
        const io::SaveResult retried = doc.saveTree();
        QCOMPARE(retried.errors, 0);
        QCOMPARE(retried.written, 1);
        QCOMPARE(retried.patched, 1);
        QVERIFY(bytesOf(fileOne).contains("PanelOneRenamed"));
#else
        QSKIP("the write is made to fail with RLIMIT_FSIZE, which is POSIX");
#endif
    }

    // The quick-add path ("Add Widget"): the new widget and its placeholder
    // layer get real files in Widgets/, so the very next saveTree succeeds and
    // the parent's href on disk resolves after a reload (the old file-less
    // in-memory add produced SaveErrors and a broken href in the parent).
    void quickAddIsSavableAndReloads() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        app::AddonDocument doc;
        doc.load(root, desc);
        auto* form = formOf(doc);

        const auto added = doc.quickAddWidget("WidgetButton");
        QVERIFY(added.has_value());
        QCOMPARE(QString::fromStdString((*added)->Name), QStringLiteral("Button1"));
        form->Children.push_back(model::Ref<model::Widget>{.target = *added, .href = {}});
        QCOMPARE(doc.saveTree().errors, 0);
        QVERIFY(fs::exists(root / "Widgets" / "Button1.(WidgetButton).xdb"));
        QVERIFY(fs::exists(root / "Widgets" / "Button1Layer.(WidgetLayerSimpleTexture).xdb"));

        QFile formFile(QString::fromStdString((root / "Widgets" / "Form.(WidgetForm).xdb").string()));
        QVERIFY(formFile.open(QIODevice::ReadOnly));
        const QString xml = QString::fromUtf8(formFile.readAll());
        QVERIFY(xml.contains(QStringLiteral("Button1.(WidgetButton).xdb")));
        QVERIFY(!xml.contains(QStringLiteral("href=\"\"")));

        app::AddonDocument reloaded;
        reloaded.load(root, desc);
        QVERIFY(reloaded.isOpen());
        auto* form2 = formOf(reloaded);
        QVERIFY(form2 != nullptr);
        QCOMPARE(form2->Children.size(), std::size_t{3});
        auto* btn = dynamic_cast<model::WidgetButton*>(form2->Children.at(2).target);
        QVERIFY(btn != nullptr);
        QCOMPARE(QString::fromStdString(btn->Name), QStringLiteral("Button1"));
        QVERIFY(!btn->Variants.empty());
        QVERIFY(btn->Variants.at(0).StateNormal.LayerMain.target != nullptr);
    }

    // Writes are deferred to Ctrl+S, so the name probe must not depend on the
    // files existing: two adds in a row get distinct names via the claim set.
    void quickAddClaimsNamesWithoutSave() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));

        QVERIFY(doc.quickAddWidget("WidgetButton").has_value());
        const auto second = doc.quickAddWidget("WidgetButton");
        QVERIFY(second.has_value());
        QCOMPARE(QString::fromStdString((*second)->Name), QStringLiteral("Button2"));
        QCOMPARE(QString::fromStdString((*second)->file),
                 QStringLiteral("Button2.(WidgetButton).xdb"));
    }

    // The full quick-add lifecycle on the undo stack: undo before a save leaves
    // no trace on disk; redo + save materializes the files.
    void attachCommandDefersWrites() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        app::AddonDocument doc;
        doc.load(root, desc);
        auto* form = formOf(doc);

        const auto added = doc.quickAddWidget("WidgetButton");
        QVERIFY(added.has_value());
        QUndoStack stack;
        stack.push(new app::AttachWidgetCommand(*added, form, [](model::Widget*) {}));
        QCOMPARE(form->Children.size(), std::size_t{3});

        stack.undo(); // detached again -> unreachable -> not written
        QCOMPARE(doc.saveTree().errors, 0);
        QVERIFY(!fs::exists(root / "Widgets" / "Button1.(WidgetButton).xdb"));

        stack.redo();
        QCOMPARE(doc.saveTree().errors, 0);
        QVERIFY(fs::exists(root / "Widgets" / "Button1.(WidgetButton).xdb"));
        QVERIFY(fs::exists(root / "Widgets" / "Button1Layer.(WidgetLayerSimpleTexture).xdb"));

        app::AddonDocument reloaded;
        reloaded.load(root, desc);
        QCOMPARE(formOf(reloaded)->Children.size(), std::size_t{3});
    }

    void quickAddPanelGetsBackLayer() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        app::AddonDocument doc;
        doc.load(root, desc);

        const auto added = doc.quickAddWidget("WidgetPanel");
        QVERIFY(added.has_value());
        QVERIFY((*added)->BackLayer.target != nullptr);
        formOf(doc)->Children.push_back(model::Ref<model::Widget>{.target = *added, .href = {}});
        QCOMPARE(doc.saveTree().errors, 0);

        app::AddonDocument reloaded;
        reloaded.load(root, desc);
        const auto* panel = dynamic_cast<model::Widget*>(formOf(reloaded)->Children.at(2).target);
        QVERIFY(panel != nullptr);
        QVERIFY(panel->BackLayer.target != nullptr); // the layer file reloads too
    }

    // Windows-authored addons may ship a lower-case "widgets/" folder; on a
    // case-sensitive FS quick-add must reuse it, not spawn a parallel "Widgets/".
    void quickAddReusesLowercaseWidgetsDir() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root, "widgets");
        app::AddonDocument doc;
        doc.load(root, desc);

        const auto added = doc.quickAddWidget("WidgetButton");
        QVERIFY(added.has_value());
        formOf(doc)->Children.push_back(model::Ref<model::Widget>{.target = *added, .href = {}});
        QCOMPARE(doc.saveTree().errors, 0);
        QVERIFY(fs::exists(root / "widgets" / "Button1.(WidgetButton).xdb"));
        std::error_code ec;
        QVERIFY(!fs::exists(root / "Widgets" / "Button1.(WidgetButton).xdb", ec) ||
                !fs::exists(root / "Widgets", ec)); // no parallel folder appeared
    }

    // Every catalog type quick-adds with a visible placeholder layer.
    void quickAddSupportsAllCatalogTypes() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        app::AddonDocument doc;
        doc.load(root, desc);
        auto* form = formOf(doc);

        for (const std::string_view tag : app::kQuickAddWidgetTypes) {
            const auto added = doc.quickAddWidget(tag);
            QVERIFY2(added.has_value(), std::string(tag).c_str());
            form->Children.push_back(model::Ref<model::Widget>{.target = *added, .href = {}});
            const auto* button = dynamic_cast<const model::WidgetButton*>(*added);
            const bool hasLayer =
                button != nullptr
                    ? !button->Variants.empty() &&
                          button->Variants.at(0).StateNormal.LayerMain.target != nullptr
                    : (*added)->BackLayer.target != nullptr;
            QVERIFY2(hasLayer, std::string(tag).c_str());
        }
        QCOMPARE(doc.saveTree().errors, 0);
    }

    void quickAddRejectsNonWidgetTag() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        const auto* form = formOf(doc);

        const auto added = doc.quickAddWidget("UITexture");
        QVERIFY(!added.has_value());
        QCOMPARE(form->Children.size(), std::size_t{2}); // graph untouched
    }

    // Paste/duplicate: an attached clone undoes cleanly and persists on redo.
    void attachedCloneUndoRedoPersists() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        app::AddonDocument doc;
        doc.load(root, desc);
        auto* form = formOf(doc);
        auto* p1 = dynamic_cast<model::Widget*>(form->Children.at(0).target);

        model::Widget* clone = doc.cloneTree(*p1);
        QVERIFY(clone != nullptr);
        const fs::path cloneFile = root / "Widgets" / clone->file;
        QUndoStack stack;
        stack.push(new app::AttachWidgetCommand(clone, form, [](model::Widget*) {}));
        QCOMPARE(form->Children.size(), std::size_t{3});

        stack.undo();
        QCOMPARE(doc.saveTree().errors, 0);
        QVERIFY(!fs::exists(cloneFile)); // undone before the save: no trace

        stack.redo();
        QCOMPARE(doc.saveTree().errors, 0);
        QVERIFY(fs::exists(cloneFile));
        app::AddonDocument reloaded;
        reloaded.load(root, desc);
        QCOMPARE(formOf(reloaded)->Children.size(), std::size_t{3});
    }

    // Undoable delete (DetachWidgetCommand): the ref round-trips through
    // undo/redo with the exact Children order, and the restored graph saves.
    void detachCommandUndoRedoRoundTrips() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        app::AddonDocument doc;
        doc.load(root, desc);
        auto* form = formOf(doc);
        auto* p1 = dynamic_cast<model::Widget*>(form->Children.at(0).target);

        QUndoStack stack;
        int refreshes = 0;
        stack.push(new app::DetachWidgetCommand(p1, form,
                                                [&refreshes](model::Widget*) { ++refreshes; }));
        QCOMPARE(form->Children.size(), std::size_t{1}); // push ran redo
        stack.undo();
        QCOMPARE(form->Children.size(), std::size_t{2});
        QCOMPARE(form->Children.at(0).target, p1); // original order restored
        stack.redo();
        QCOMPARE(form->Children.size(), std::size_t{1});
        stack.undo();
        QCOMPARE(refreshes, 4);

        QCOMPARE(doc.saveTree().errors, 0);
        app::AddonDocument reloaded;
        reloaded.load(root, desc);
        auto* form2 = formOf(reloaded);
        QCOMPARE(form2->Children.size(), std::size_t{2});
        QCOMPARE(QString::fromStdString(
                     dynamic_cast<model::Widget*>(form2->Children.at(0).target)->Name),
                 QStringLiteral("PanelOne"));
    }

    void detachMiddleChildRestoresIndex() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        app::AddonDocument doc;
        doc.load(root, buildAddon(root));
        auto* form = formOf(doc);
        const auto third = doc.quickAddWidget("WidgetPanel");
        QVERIFY(third.has_value());
        form->Children.push_back(model::Ref<model::Widget>{.target = *third, .href = {}}); // third child
        auto* middle = dynamic_cast<model::Widget*>(form->Children.at(1).target);

        QUndoStack stack;
        stack.push(new app::DetachWidgetCommand(middle, form, [](model::Widget*) {}));
        QCOMPARE(form->Children.size(), std::size_t{2});
        stack.undo();
        QCOMPARE(form->Children.size(), std::size_t{3});
        QCOMPARE(form->Children.at(1).target, middle); // back at its old index
    }

    // The Extract-as-Prototype mutation (mark a widget a prototype, put an
    // instance in its place) survives a save + reload with the link intact.
    void extractPrototypeRoundTrips() {
        const QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        const fs::path desc = buildAddon(root);
        app::AddonDocument doc;
        doc.load(root, desc);
        auto* form = formOf(doc);
        auto* p1 = dynamic_cast<model::Widget*>(form->Children.at(0).target);

        p1->Header.isPrototype = true;
        auto instObj = std::make_unique<model::WidgetPanel>();
        instObj->file = "PanelOneInst.(WidgetPanel).xdb";
        instObj->directory = p1->directory;
        instObj->Name = p1->Name;
        instObj->Header.Prototype.target = p1;
        instObj->Header.Prototype.href = p1->file;
        form->Children.at(0) = model::Ref<model::Widget>{.target = instObj.get(), .href = {}};
        doc.own(std::move(instObj));
        QCOMPARE(doc.saveTree().errors, 0);

        app::AddonDocument reloaded;
        reloaded.load(root, desc);
        auto* form2 = formOf(reloaded);
        QVERIFY(form2 != nullptr);
        const auto* inst = dynamic_cast<model::Widget*>(form2->Children.at(0).target);
        QVERIFY(inst != nullptr);
        const auto* proto = dynamic_cast<model::Widget*>(inst->Header.Prototype.target);
        QVERIFY(proto != nullptr);                              // instance resolves to a prototype
        QVERIFY(proto->Header.isPrototype.value_or(false));     // which is flagged as one
    }
};

} // namespace

QTEST_MAIN(TestAddonDocument)
#include "test_addon_document.moc"
