// End-to-end proof of the "Create widget file → template" flow. Mirrors exactly
// what MainWindow::createWidgetFile does for a template variant -- install the
// template into a real on-disk addon, stamp an href-only Header.Prototype, save
// the graph -- then reloads the addon from disk and asserts the prototype
// resolves and its layers/children are inherited. This exercises the full
// serialize -> reload -> prototype-inherit chain that the GUI relies on.
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QIODevice>
#include <QInputDialog>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QUndoStack>
#include <QtTest/QtTest>

#include "app/AddonDocument.h"
#include "app/addon_tools.h"
#include "base/fs_util.h"
#include "io/project.h"
#include "io/prototypes.h"
#include "model/ref.h"
#include "model/registry.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "render/button_state.h"
#include "render/inherit.h"
#include "render/text.h"
#include "support/addon_rig.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

const io::PrototypeVariant& variant(const QString& type, const QString& name) {
    const auto* vs = io::PrototypeCatalog::instance().variantsFor(type);
    Q_ASSERT(vs != nullptr);
    for (const io::PrototypeVariant& v : *vs)
        if (v.name == name)
            return v;
    qFatal("variant %s/%s not found", qPrintable(type), qPrintable(name));
}

} // namespace

namespace {

class TestTemplateCreate : public QObject {
    Q_OBJECT

private:
    // Build a minimal addon (AddonDesc + a Form) on disk and return its root.
    static std::unique_ptr<model::UIAddon> buildAddon(const fs::path& root,
                                                      std::unique_ptr<model::WidgetForm>& formOut) {
        auto form = std::make_unique<model::WidgetForm>();
        form->file = "MainForm.(WidgetForm).xdb";
        form->directory = root / "Widgets";
        form->Name = "Form";
        auto addon = std::make_unique<model::UIAddon>();
        addon->file = "AddonDesc.(UIAddon).xdb";
        addon->directory = root;
        addon->Name = "T";
        addon->Form.target = form.get();
        formOut = std::move(form);
        return addon;
    }

private slots:
    void componentRefusalPreservesFiles() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path());
        std::unique_ptr<model::WidgetForm> form;
        auto initial = buildAddon(root, form);
        QVERIFY(io::Project(root).saveTree(*initial).ok());

        app::AddonDocument doc;
        doc.load(root, initial->fullPath());
        const auto* addon = dynamic_cast<model::UIAddon*>(doc.root());
        QVERIFY(addon);
        auto* parent = dynamic_cast<model::Widget*>(addon->Form.target);
        QVERIFY(parent);
        QUndoStack undo;
        // A local edit and a late child-name collision must both survive.
        const auto dir = root / "Widgets" / "EditorCommon" / "ContentFrame";
        fs::create_directories(dir);
        QFile style(io::toQString(dir / "ContentFrame.Prototype.(WidgetPanel).xdb"));
        const QByteArray custom("<WidgetPanel><!--custom--></WidgetPanel>");
        QVERIFY(style.open(QIODevice::WriteOnly));
        QCOMPARE(style.write(custom), custom.size());
        style.close();
        QFile child(tmp.filePath(QStringLiteral("Widgets/GridRow1Col1.(WidgetButton).xdb")));
        QVERIFY(child.open(QIODevice::WriteOnly));
        child.close();

        QString warning;
        QTimer driver;
        connect(&driver, &QTimer::timeout, &driver, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (const auto* message = qobject_cast<QMessageBox*>(dialog))
                warning = message->text();
            if (auto* input = qobject_cast<QInputDialog*>(dialog)) {
                if (auto* combo = input->findChild<QComboBox*>())
                    combo->setCurrentIndex(3); // table
                else if (input->inputMode() == QInputDialog::TextInput)
                    input->setTextValue(QStringLiteral("Grid"));
            }
            dialog->accept();
        });
        driver.start(10);
        const auto generate = [&] {
            warning.clear();
            app::generateComponent(nullptr, doc, *parent, undo, [](model::Widget*) {});
        };
        generate();
        QVERIFY(warning.contains(QStringLiteral("GridRow1Col1")));
        QVERIFY(child.remove());
        generate();
        QVERIFY(warning.contains(QStringLiteral("ContentFrame.Prototype")));
        QVERIFY(parent->Children.empty());
        QCOMPARE(undo.count(), 0);
        QVERIFY(style.open(QIODevice::ReadOnly));
        QCOMPARE(style.readAll(), custom);
        style.close();
        QVERIFY(!fs::exists(dir / "ContentFrame.(UITexture).bin"));

        // Fail during installation after a successful preflight. A regular
        // file occupies the button folder, so no frame file may be left behind.
        QVERIFY(style.remove());
        QFile blocker(tmp.filePath(QStringLiteral("Widgets/EditorCommon/ButtonRegular2")));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        generate();
        QVERIFY(!warning.isEmpty());
        QVERIFY(!style.exists());
        QVERIFY(!fs::exists(dir / "ContentFrame.(UITexture).bin"));
        QVERIFY(blocker.exists());
        QCOMPARE(undo.count(), 0);
        QVERIFY(parent->Children.empty());
    }

    void componentAndIconsRoundTrip() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path());
        std::unique_ptr<model::WidgetForm> form;
        auto initial = buildAddon(root, form);
        QVERIFY(io::Project(root).saveTree(*initial).ok());

        app::AddonDocument doc;
        doc.load(root, initial->fullPath());
        auto* addon = dynamic_cast<model::UIAddon*>(doc.root());
        QVERIFY(addon);
        auto* parent = dynamic_cast<model::Widget*>(addon->Form.target);
        QVERIFY(parent);
        QUndoStack undo;
        const std::vector<std::size_t> counts{2, 2, 2, 18, 5, 6, 3, 15};
        int choice = 0;
        QFile icon(tmp.filePath(QStringLiteral("Star.(UISingleTexture).xdb")));
        QVERIFY(icon.open(QIODevice::WriteOnly));
        icon.write("<UISingleTexture/>");
        icon.close();
        QStringList scaffolds;
        bool picked = false;
        // Drive the real modal dialogs, accepting the default texture group.
        QTimer driver;
        connect(&driver, &QTimer::timeout, &driver, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto* warning = qobject_cast<QMessageBox*>(dialog)) {
                const auto message = warning->text();
                warning->reject();
                QFAIL(qPrintable(message));
            }
            if (auto* picker = qobject_cast<QFileDialog*>(dialog)) {
                // On a fresh Qt profile the filename field has focus. Qt preserves
                // the text being edited there when selectFile() is called.
                if (auto* focused = picker->focusWidget())
                    focused->clearFocus();
                picker->selectFile(icon.fileName());
                dialog->accept();
                return;
            }
            if (auto* input = qobject_cast<QInputDialog*>(dialog)) {
                if (auto* combo = input->findChild<QComboBox*>(); combo && combo->count() == 8)
                    combo->setCurrentIndex(choice);
                else if (input->inputMode() == QInputDialog::TextInput)
                    input->setTextValue(choice < 8 ? QStringLiteral("Demo%1").arg(choice)
                                        : picked   ? QStringLiteral("Star")
                                                   : QStringLiteral("Icons"));
            } else if (const auto* code = dialog->findChild<QPlainTextEdit*>()) {
                scaffolds.append(QStringLiteral("do\n") + code->toPlainText() +
                                 QStringLiteral("\nend\n"));
            } else if (dialog->findChild<QListWidget*>() && !picked) {
                for (const auto* button : dialog->findChildren<QPushButton*>()) {
                    if (button->text().startsWith(u"Add icon")) {
                        picked = true;
                        QTimer::singleShot(0, button, &QPushButton::click);
                        return;
                    }
                }
            }
            dialog->accept();
        });
        driver.start(10);
        for (; choice < 8; ++choice) {
            app::generateComponent(nullptr, doc, *parent, undo, [](model::Widget*) {});
            QCOMPARE(parent->Children.size(), static_cast<std::size_t>(choice + 1));
            const auto* panel = dynamic_cast<model::Widget*>(parent->Children.back().target);
            QVERIFY(panel && panel->Header.Prototype.target);
            QCOMPARE(panel->Children.size(), counts.at(static_cast<std::size_t>(choice)));
            undo.undo();
            QCOMPARE(parent->Children.size(), static_cast<std::size_t>(choice));
            undo.redo();
        }
        app::manageIcons(nullptr, doc, undo, [](model::Widget*) {});
        driver.stop();
        QCOMPARE(addon->texturesGroups.size(), std::size_t(1));
        undo.undo();
        QVERIFY(addon->texturesGroups.empty());
        undo.redo();
        QVERIFY(doc.saveTree().ok());
        undo.clear();
        doc.load(root, initial->fullPath());
        addon = dynamic_cast<model::UIAddon*>(doc.root());
        QVERIFY(addon && addon->texturesGroups.size() == 1);
        const auto* table =
            dynamic_cast<model::UIRelatedTextures*>(addon->texturesGroups.front().textures.target);
        QVERIFY(table && table->Items.size() == 1);
        QCOMPARE(table->Items.front().name, std::string("Star"));
        QVERIFY(table->Items.front().textureItem.target);
        parent = dynamic_cast<model::Widget*>(addon->Form.target);
        QVERIFY(parent && parent->Children.size() == counts.size());
        QCOMPARE(scaffolds.size(), 5);
        // Execute the code offered by the actual generator on the reloaded
        // graph. Each menu/tab button owns a Reaction but inherits its format.
        QString error;
        const auto run = testsupport::startAddon(*addon, {}, scaffolds.join(QString{}), error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(run->sandboxForm());
        render::TextContext context;
        context.runtimeValue = run->textHook();
        int captions = 0;
        for (const auto& ref : run->sandboxForm()->Children) {
            const auto* panel = dynamic_cast<model::Widget*>(ref.target);
            QVERIFY(panel);
            if (panel->Name != "Demo5" && panel->Name != "Demo6")
                continue;
            const auto prefix = QString::fromStdString(panel->Name);
            for (const auto& child : panel->Children) {
                const auto* button = dynamic_cast<const model::WidgetButton*>(child.target);
                QVERIFY(button);
                const auto name = QString::fromStdString(button->Name);
                QVERIFY(name.startsWith(prefix));
                const auto label = name.sliced(prefix.size());
                for (const auto state :
                     {render::ButtonStateSel::Normal, render::ButtonStateSel::Disabled})
                    QCOMPARE(render::resolveButtonText(*button, context, state).text, label);
                ++captions;
            }
        }
        QCOMPARE(captions, 9);
        std::size_t index = 0;
        for (const auto& ref : parent->Children) {
            const auto* panel = dynamic_cast<model::Widget*>(ref.target);
            QVERIFY(panel && panel->Header.Prototype.target);
            QCOMPARE(panel->Children.size(), counts.at(index++));
            for (const auto& child : panel->Children)
                QVERIFY(child.target && child.target->Header.Prototype.target);
        }
    }

    // A template widget, after save+reload, has a resolved prototype whose
    // children are surfaced through inheritance (the Window template has several).
    void windowTemplateInheritsChildren() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();

        std::unique_ptr<model::WidgetForm> form;
        auto addon = buildAddon(root, form);
        io::Project proj{root};
        QVERIFY(proj.saveTree(*addon).ok());

        // Create "MyWindow" from the WidgetPanel "Window" template.
        auto obj = model::createByTag("WidgetPanel");
        obj->file = "MyWindow.(WidgetPanel).xdb";
        obj->directory = root / "Widgets";
        auto* w = dynamic_cast<model::Widget*>(obj.get());
        w->Name = "MyWindow";
        const io::TemplateInstall inst =
            io::installTemplate(variant(QStringLiteral("WidgetPanel"), QStringLiteral("Window")),
                                root, obj->directory);
        QVERIFY2(inst.ok, inst.error.toUtf8().constData());
        obj->Header.Prototype.href = inst.prototypeHref;
        fs::create_directories(obj->directory);
        QVERIFY(io::Project{obj->directory}.saveTree(*obj).ok());
        form->Children.push_back(model::Ref<model::Widget>{.target = w, .href = {}});
        QVERIFY(proj.saveTree(*addon).ok());

        // The new widget file exists and carries the prototype href on disk.
        const fs::path widgetFile = root / "Widgets" / "MyWindow.(WidgetPanel).xdb";
        QVERIFY(fs::exists(widgetFile));
        QVERIFY(fs::exists(root / "Widgets" / "EditorCommon" / "Window" /
                           "Window.Prototype.(WidgetPanel).xdb")); // template copied

        // Reload the addon from scratch (fresh graph, resolves hrefs off disk).
        io::Project reload{root};
        const auto* addon2 =
            dynamic_cast<model::UIAddon*>(reload.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY(addon2 != nullptr);
        QCOMPARE(reload.errorCount(), 0); // no missing/unknown-type diagnostics
        const auto* form2 = dynamic_cast<model::Widget*>(addon2->Form.target);
        QVERIFY(form2 != nullptr);

        // Find the reloaded MyWindow among the form's children.
        const model::Widget* win = nullptr;
        for (const auto& ref : form2->Children)
            if (auto* c = dynamic_cast<const model::Widget*>(ref.target); c && c->Name == "MyWindow")
                win = c;
        QVERIFY(win != nullptr);

        // The prototype href resolved to the copied template object...
        QVERIFY(win->Header.Prototype.target != nullptr);
        QVERIFY(render::prototypeOf(*win) != nullptr);
        // ...and its children are inherited (Window template ships header/panel/corner/...).
        const auto kids = render::effectiveChildren(*win);
        QVERIFY2(!kids.empty(), "template children were not inherited");
        bool anyFromPrototype = false;
        for (const auto& k : kids)
            anyFromPrototype |= k.prototypeChild;
        QVERIFY(anyFromPrototype);
    }

    // The editor's insert path resolves the prototype target immediately (no
    // reload): installTemplate + Project::load(resolveFull(href)) must give a
    // working inheritance chain on the live graph.
    void prototypeTargetResolvesWithoutReload() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        std::unique_ptr<model::WidgetForm> form;
        auto addon = buildAddon(root, form);
        io::Project proj{root};
        QVERIFY(proj.saveTree(*addon).ok());

        auto obj = model::createByTag("WidgetPanel");
        obj->file = "MyWindow.(WidgetPanel).xdb";
        obj->directory = root / "Widgets";
        auto* w = dynamic_cast<model::Widget*>(obj.get());
        w->Name = "MyWindow";
        const io::TemplateInstall inst =
            io::installTemplate(variant(QStringLiteral("WidgetPanel"), QStringLiteral("Window")),
                                root, obj->directory);
        QVERIFY2(inst.ok, inst.error.toUtf8().constData());
        obj->Header.Prototype.href = inst.prototypeHref;
        obj->Header.Prototype.target =
            proj.load(io::Project::resolveFull(obj->directory, inst.prototypeHref));
        QVERIFY(obj->Header.Prototype.target != nullptr);
        QVERIFY(render::prototypeOf(*w) != nullptr);
        QVERIFY(!render::effectiveChildren(*w).empty()); // inherited with no reload
    }

    // An install says which files it put where there were none, and taking it
    // back removes those and nothing else. The window does this when the new
    // widget's own file cannot be written: the template used to stay behind,
    // referred to by nothing.
    void anInstallIsTakenBackWithoutWhatStoodThere() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());
        const io::PrototypeVariant light =
            variant(QStringLiteral("WidgetPanel"), QStringLiteral("MsgBoxLight"));
        const fs::path mainFile = root / "Widgets" / "EditorCommon" / "MsgBox" /
                                  "MsgBoxLight.Prototype.(WidgetPanel).xdb";

        const io::TemplateInstall first = io::installTemplate(light, root, root / "Widgets");
        QVERIFY2(first.ok, first.error.toUtf8().constData());
        QVERIFY(std::ranges::contains(first.created, mainFile));
        // every file of the template, each one once
        QCOMPARE(first.created.size(), static_cast<std::size_t>(light.files.size()) + 1);
        for (const fs::path& file : first.created)
            QVERIFY2(fs::exists(file), io::pathToUtf8(file).c_str());

        // The same template again: everything stood there already, so there is
        // nothing of this install's to take back -- and taking it back leaves
        // the first widget's prototype where it is.
        const io::TemplateInstall again = io::installTemplate(light, root, root / "Widgets");
        QVERIFY2(again.ok, again.error.toUtf8().constData());
        QVERIFY(again.created.empty());
        io::removeInstalled(again);
        for (const fs::path& file : first.created)
            QVERIFY2(fs::exists(file), io::pathToUtf8(file).c_str());

        // A file of the author's own beside the template is not the install's.
        const fs::path own = mainFile.parent_path() / "Mine.txt";
        {
            QFile file{io::toQString(own)};
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("mine");
        }
        io::removeInstalled(first);
        for (const fs::path& file : first.created)
            QVERIFY2(!fs::exists(file), io::pathToUtf8(file).c_str());
        QVERIFY(fs::exists(own));
    }

    // A simpler template (MsgBoxLight) inherits its back layer through the chain.
    void msgBoxTemplateInheritsLayer() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();

        std::unique_ptr<model::WidgetForm> form;
        auto addon = buildAddon(root, form);
        io::Project proj{root};
        QVERIFY(proj.saveTree(*addon).ok());

        auto obj = model::createByTag("WidgetPanel");
        obj->file = "Tip.(WidgetPanel).xdb";
        obj->directory = root / "Widgets";
        auto* w = dynamic_cast<model::Widget*>(obj.get());
        w->Name = "Tip";
        const io::TemplateInstall inst = io::installTemplate(
            variant(QStringLiteral("WidgetPanel"), QStringLiteral("MsgBoxLight")), root,
            obj->directory);
        QVERIFY2(inst.ok, inst.error.toUtf8().constData());
        obj->Header.Prototype.href = inst.prototypeHref;
        fs::create_directories(obj->directory);
        QVERIFY(io::Project{obj->directory}.saveTree(*obj).ok());
        form->Children.push_back(model::Ref<model::Widget>{.target = w, .href = {}});
        QVERIFY(proj.saveTree(*addon).ok());

        io::Project reload{root};
        const auto* addon2 =
            dynamic_cast<model::UIAddon*>(reload.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY(addon2 != nullptr);
        QCOMPARE(reload.errorCount(), 0);
        const auto* form2 = dynamic_cast<model::Widget*>(addon2->Form.target);
        QVERIFY(form2 != nullptr);
        const model::Widget* tip = nullptr;
        for (const auto& ref : form2->Children)
            if (auto* c = dynamic_cast<const model::Widget*>(ref.target); c && c->Name == "Tip")
                tip = c;
        QVERIFY(tip != nullptr);
        QVERIFY(render::prototypeOf(*tip) != nullptr);
        // The tooltip panel's tiled back layer is inherited from the prototype.
        QVERIFY2(render::effectiveBackLayer(*tip) != nullptr, "back layer not inherited");
    }
};

} // namespace

QTEST_MAIN(TestTemplateCreate)
#include "test_template_create.moc"
