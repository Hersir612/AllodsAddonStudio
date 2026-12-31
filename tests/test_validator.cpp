// Addon validator (app/validator.h): build an in-memory addon with known defects
// and assert each is reported, and that a clean addon reports nothing.
#include <filesystem>
#include <memory>
#include <system_error>
#include <vector>

#include <QFile>
#include <QStandardPaths>
#include <QStringView>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/issue.h"
#include "app/validator.h"
#include "io/ascii_names.h"
#include "io/project.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

int countCategory(const std::vector<app::validate::Issue>& v, const QString& cat) {
    int n = 0;
    for (const auto& i : v)
        n += (i.category == cat) ? 1 : 0;
    return n;
}

bool hasLuac() {
    return !QStandardPaths::findExecutable(QStringLiteral("luac5.1")).isEmpty() ||
           !QStandardPaths::findExecutable(QStringLiteral("luac")).isEmpty();
}

class TestValidator : public QObject {
    Q_OBJECT

    // Objects the graph points at must outlive validateAddon(); a slot keeps them.
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;

    template <typename T>
    T* keep(std::unique_ptr<T> p) {
        T* raw = p.get();
        m_keep.push_back(std::move(p));
        return raw;
    }

private slots:
    void init() { m_keep.clear(); }

    void reportsDefects() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root}; // no load -> no loader diagnostics

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "Form";
        form->directory = root;

        // A button with no Variants.
        auto* btn = keep(std::make_unique<model::WidgetButton>());
        btn->Name = "Btn";

        // An edit line missing all three required layers.
        auto* edit = keep(std::make_unique<model::WidgetEditLine>());
        edit->Name = "Edit";

        // A texture whose .bin does not exist, reached via a back layer.
        auto* tex = keep(std::make_unique<model::UITexture>());
        tex->file = "T.(UITexture).xdb";
        tex->directory = root;
        tex->binaryFile = "does-not-exist.bin";
        auto* single = keep(std::make_unique<model::UISingleTexture>());
        single->singleTexture.target = tex;
        auto* layer = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
        layer->textureItem.target = single;
        form->BackLayer.target = layer;

        // Two children sharing a Name.
        auto* d1 = keep(std::make_unique<model::WidgetPanel>());
        d1->Name = "Dup";
        auto* d2 = keep(std::make_unique<model::WidgetPanel>());
        d2->Name = "Dup";

        for (model::Widget* c : {static_cast<model::Widget*>(btn),
                                 static_cast<model::Widget*>(edit),
                                 static_cast<model::Widget*>(d1),
                                 static_cast<model::Widget*>(d2)})
            form->Children.push_back(model::Ref<model::Widget>{.target = c, .href = {}});

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Form.target = form;

        const auto issues = app::validate::validateAddon(addon, proj);
        QCOMPARE(countCategory(issues, QStringLiteral("Button")), 1);
        QCOMPARE(countCategory(issues, QStringLiteral("Edit widget")), 3); // 3 missing layers
        QCOMPARE(countCategory(issues, QStringLiteral("Missing texture")), 1);
        QCOMPARE(countCategory(issues, QStringLiteral("Duplicate name")), 1);
    }

    // Published addons ship compiled: AddonDesc lists Scripts/Foo.lua while the
    // folder holds Foo.luac, with the sources parked where the descriptor never
    // points. The client substitutes the dump, so neither the entry nor those
    // sources are defects -- before this was understood, UniverseMeter reported
    // twenty missing scripts and twenty unregistered ones.
    void acceptsBytecodeScripts() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        std::error_code ec;
        fs::create_directories(root / "Scripts" / "!sources", ec);
        const auto writeFile = [](const fs::path& p, const QByteArray& content) {
            QFile f(QString::fromStdString(p.string()));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(content);
        };
        writeFile(root / "Scripts" / "Main.luac", QByteArray("\x1bLJ\xa1\x0a", 5));
        writeFile(root / "Scripts" / "!sources" / "Main.lua", "local x = 1\n");

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "Form";
        form->directory = root;

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Form.target = form;
        addon->directory = root;
        model::TextRef script;
        script.href = "Scripts/Main.lua";
        script.file = "Main.lua";
        script.directory = root / "Scripts";
        addon->ScriptFileRefs.push_back(script);

        const auto issues = app::validate::validateAddon(addon, proj);
        QCOMPARE(countCategory(issues, QStringLiteral("Scripts")), 0);
    }

    void checksEditedScriptWithoutWritingIt() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project project{root};
        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->directory = root;
        model::TextRef script;
        script.file = "Main.lua";
        script.directory = root;
        addon->ScriptFileRefs.push_back(script);
        QFile file(tmp.filePath(QStringLiteral("Main.lua")));
        const QByteArray original("local n = 1\n");
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), original.size());
        file.close();
        const auto issues = app::validate::validateAddon(addon, project, script.fullPath(),
                                                         QStringLiteral("local n = )"));
        QCOMPARE(countCategory(issues, QStringLiteral("Scripts")), hasLuac() ? 1 : 0);
        QCOMPARE(
            countCategory(app::validate::validateAddon(addon, project), QStringLiteral("Scripts")),
            0);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }

    void anUnlistedBufferSuppliesNamesResourcesAndSyntax() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project project{root};
        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->directory = root;
        const auto write = [&tmp](const QString& name, const QByteArray& bytes) {
            QFile file(tmp.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
        };
        write(QStringLiteral("Extra.lua"), "root:GetChildChecked('OnDisk')\n");
        write(QStringLiteral("OnlyInBuffer.(UITexture).xdb"), "<UITexture/>");
        const auto file = root / "Extra.lua";
        const auto issues = app::validate::validateAddon(
            addon, project, file,
            QStringLiteral("root:GetChildChecked('NewName')\n"
                           "local texture = 'OnlyInBuffer'\nlocal bad = )\n"));
        // The unlisted warning is independent of the syntax check.
        const bool syntax = hasLuac();
        QCOMPARE(countCategory(issues, QStringLiteral("Scripts")), syntax ? 2 : 1);
        QCOMPARE(countCategory(issues, QStringLiteral("Script widget names")), 1);
        QCOMPARE(countCategory(issues, QStringLiteral("Unused resource")), 0);
        bool located = false;
        for (const auto& issue : issues) {
            if (issue.category == QStringLiteral("Script widget names"))
                QVERIFY(issue.message.contains(QStringLiteral("NewName")));
            if (issue.category == QStringLiteral("Scripts") && issue.line == 3)
                located = issue.message.contains(QStringLiteral("Extra.lua:3:")) &&
                          issue.target == tmp.filePath(QStringLiteral("Extra.lua"));
        }
        QCOMPARE(located, syntax);

        const auto empty = app::validate::validateAddon(addon, project, file, QStringView{});
        QCOMPARE(countCategory(empty, QStringLiteral("Script widget names")), 0);
        QCOMPARE(countCategory(empty, QStringLiteral("Unused resource")), 1);
        QCOMPARE(countCategory(empty, QStringLiteral("Scripts")), 1);
    }

    void engineNamesFollowTheEditedScript() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project project{root};
        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->directory = root;
        auto* form = keep(std::make_unique<model::WidgetForm>());
        addon->Form.target = form;
        auto* list = keep(std::make_unique<model::WidgetScrollableContainer>());
        form->Children.push_back(model::Ref<model::Widget>{.target = list, .href = {}});
        auto* bar = keep(std::make_unique<model::WidgetGlideScrollBar>());
        bar->Name = "VisBar";
        list->scrollBar.target = bar;
        const QByteArray original("local m = common.GetAddonMainForm('Main')\n"
                                  "m:GetChildUnchecked('MainScreenControl3D')\n"
                                  "c:GetChildUnchecked('__ScrollBar')\n");
        QFile file(tmp.filePath(QStringLiteral("Main.lua")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), original.size());
        file.close();
        const auto category = QStringLiteral("Script widget names");
        QCOMPARE(countCategory(app::validate::validateAddon(addon, project), category), 0);
        const auto edited = QStringLiteral("local m = common.GetAddonMainForm('Other')\n"
                                           "m:GetChildUnchecked('MainScreenControl3D')\n"
                                           "c:GetChildUnchecked('__ScrollBra')\n");
        const auto issues = app::validate::validateAddon(addon, project, root / "Main.lua", edited);
        QCOMPARE(countCategory(issues, category), 2);
        QCOMPARE(countCategory(app::validate::validateAddon(addon, project), category), 0);
    }

    void reportsNonEnglishResourceName() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "Form";
        form->directory = root;

        // A texture whose .bin is named in Cyrillic (loads/crashes in-game).
        auto* tex = keep(std::make_unique<model::UITexture>());
        tex->file = "Малахит.(UITexture).xdb";
        tex->directory = root;
        tex->binaryFile = "Малахит.bin";
        auto* single = keep(std::make_unique<model::UISingleTexture>());
        single->singleTexture.target = tex;
        auto* layer = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
        layer->textureItem.target = single;
        form->BackLayer.target = layer;

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Form.target = form;

        const auto issues = app::validate::validateAddon(addon, proj);
        // Both the descriptor name and the binary name are flagged.
        QCOMPARE(countCategory(issues, QStringLiteral("Non-English name")), 2);
    }

    void asciiNameSuggestion() {
        using namespace aoui::io::names;
        QVERIFY(hasNonEnglish(QStringLiteral("Малахит")));
        QVERIFY(!hasNonEnglish(QStringLiteral("Malachiticus")));
        QCOMPARE(toAsciiName(QStringLiteral("Малахит")), QStringLiteral("Malahit"));
        QCOMPARE(toAsciiName(QStringLiteral("Иконка щита")), QStringLiteral("Ikonka_schita"));
        // ASCII stays byte-for-byte; only the unsafe run collapses.
        QCOMPARE(toAsciiName(QStringLiteral("Alarm 2!")), QStringLiteral("Alarm_2"));
    }

    void reportsDeadResources() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        const auto writeFile = [](const fs::path& p, const QByteArray& content) {
            QFile f(QString::fromStdString(p.string()));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(content);
        };
        // Three .xdb on disk: one referenced by the graph, one loaded by a script
        // at runtime, one truly orphaned.
        writeFile(root / "Used.(WidgetPanel).xdb", "<WidgetPanel/>");
        writeFile(root / "Runtime.(UITexture).xdb", "<UITexture/>");
        writeFile(root / "Orphan.(WidgetPanel).xdb", "<WidgetPanel/>");
        writeFile(root / "logic.lua", "local tex = GetTexture(\"Runtime\")\n");

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "Form";
        form->directory = root;
        auto* used = keep(std::make_unique<model::WidgetPanel>());
        used->Name = "Used";
        used->file = "Used.(WidgetPanel).xdb";
        used->directory = root;
        form->Children.push_back(model::Ref<model::Widget>{.target = used, .href = {}});
        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->directory = root;
        addon->Form.target = form;

        const auto issues = app::validate::validateAddon(addon, proj);
        // Only Orphan is dead: Used is reachable, Runtime is named in the script.
        QCOMPARE(countCategory(issues, QStringLiteral("Unused resource")), 1);
        bool orphanNamed = false;
        for (const auto& i : issues)
            if (i.category == QStringLiteral("Unused resource"))
                orphanNamed = i.message.contains(QStringLiteral("Orphan"));
        QVERIFY(orphanNamed);
    }

    // The reported MainForm footguns: a form anchored LOW/HIGH with no size
    // (zero extent -> children invisible) and input-blocking flags with an
    // interactive child (Visible=false / TransparentInput=true / no
    // PickChildrenOnly). Each is one "Form" issue.
    void reportsBrokenMainForm() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "MainForm";
        form->directory = root;
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW; // + no Size -> collapses
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        form->Visible = false;         // hides everything
        form->TransparentInput = true; // clicks pass through
        // PickChildrenOnly left unset -> should also warn.

        auto* btn = keep(std::make_unique<model::WidgetButton>());
        btn->Name = "Btn";
        btn->Variants.push_back({}); // a Variant, so the Button check stays quiet
        form->Children.push_back(model::Ref<model::Widget>{.target = btn, .href = {}});

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Form.target = form;

        const auto issues = app::validate::validateAddon(addon, proj);
        // zero-size + Visible=false + TransparentInput=true + PickChildrenOnly.
        QCOMPARE(countCategory(issues, QStringLiteral("Form")), 4);
    }

    // A correctly set-up MainForm (BOTH, visible, opaque, picks children) raises
    // no "Form" issue even with an interactive child.
    void goodMainFormIsQuiet() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "MainForm";
        form->directory = root;
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Visible = true;
        form->TransparentInput = false;
        form->PickChildrenOnly = true;

        auto* btn = keep(std::make_unique<model::WidgetButton>());
        btn->Name = "Btn";
        btn->Variants.push_back({});
        btn->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        btn->Placement.X.Pos = 20.0f;
        btn->Placement.X.Size = 120.0f;
        btn->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        btn->Placement.Y.Pos = 20.0f;
        btn->Placement.Y.Size = 40.0f;
        form->Children.push_back(model::Ref<model::Widget>{.target = btn, .href = {}});

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Form.target = form;

        QCOMPARE(countCategory(app::validate::validateAddon(addon, proj),
                               QStringLiteral("Form")),
                 0);
    }

    void cleanAddonHasNoIssues() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "Form";
        form->directory = root;
        auto* panel = keep(std::make_unique<model::WidgetPanel>());
        panel->Name = "Panel";
        form->Children.push_back(model::Ref<model::Widget>{.target = panel, .href = {}});
        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Form.target = form;

        QVERIFY(app::validate::validateAddon(addon, proj).empty());
    }

    // A widget laid out completely outside the 1280×1024 canvas is flagged once
    // (its contained children are not re-reported).
    void reportsOffscreenWidgets() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "Form";
        form->directory = root;
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;

        auto* lost = keep(std::make_unique<model::WidgetPanel>());
        lost->Name = "Lost";
        lost->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        lost->Placement.X.Pos = -5000.0f;
        lost->Placement.X.Size = 200.0f;
        lost->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        lost->Placement.Y.Pos = -5000.0f;
        lost->Placement.Y.Size = 200.0f;
        auto* lostChild = keep(std::make_unique<model::WidgetPanel>());
        lostChild->Name = "LostChild";
        lostChild->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        lostChild->Placement.X.Pos = 10.0f;
        lostChild->Placement.X.Size = 50.0f;
        lostChild->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        lostChild->Placement.Y.Pos = 10.0f;
        lostChild->Placement.Y.Size = 50.0f;
        lost->Children.push_back(model::Ref<model::Widget>{.target = lostChild, .href = {}});
        form->Children.push_back(model::Ref<model::Widget>{.target = lost, .href = {}});

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Name = "A";
        addon->directory = root;
        addon->Form.target = form;

        const auto issues = app::validate::validateAddon(addon, proj);
        QCOMPARE(countCategory(issues, QStringLiteral("Off-screen")), 1);
    }

    // Two buttons covering each other by more than half are flagged as a pair.
    void reportsOverlappingButtons() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "Form";
        form->directory = root;
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;

        const auto button = [&](const char* name, float x) {
            auto* b = keep(std::make_unique<model::WidgetButton>());
            b->Name = name;
            b->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
            b->Placement.X.Pos = x;
            b->Placement.X.Size = 100.0f;
            b->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
            b->Placement.Y.Pos = 50.0f;
            b->Placement.Y.Size = 40.0f;
            const model::WidgetButtonVariant v; // silences the no-variant warning
            b->Variants.push_back(v);
            form->Children.push_back(model::Ref<model::Widget>{.target = b, .href = {}});
            return b;
        };
        button("A", 50.0f);
        button("B", 70.0f);  // 80% horizontal overlap with A
        button("C", 400.0f); // far away: no report

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Name = "A";
        addon->directory = root;
        addon->Form.target = form;

        const auto issues = app::validate::validateAddon(addon, proj);
        QCOMPARE(countCategory(issues, QStringLiteral("Overlapping buttons")), 1);
    }

    // A key present in one locale but missing from another is reported for the
    // locale that lacks it.
    void reportsLocaleGaps() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = tmp.path().toStdString();
        const io::Project proj{root};

        auto* rus = keep(std::make_unique<model::UIRelatedTexts>());
        rus->items.push_back({.name = "greeting"});
        rus->items.push_back({.name = "farewell"});
        auto* eng = keep(std::make_unique<model::UIRelatedTexts>());
        eng->items.push_back({.name = "greeting"});

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Name = "A";
        addon->directory = root;
        addon->textsGroups.push_back(
            {.groupName = "rus",
             .texts = model::Ref<model::UIRelatedTexts>{.target = rus, .href = {}}});
        addon->textsGroups.push_back(
            {.groupName = "eng",
             .texts = model::Ref<model::UIRelatedTexts>{.target = eng, .href = {}}});

        const auto issues = app::validate::validateAddon(addon, proj);
        QCOMPARE(countCategory(issues, QStringLiteral("Locales")), 1);
        bool namesEng = false;
        for (const auto& i : issues)
            if (i.category == QLatin1String("Locales") &&
                i.message.contains(QLatin1String("eng")) &&
                i.message.contains(QLatin1String("farewell")))
                namesEng = true;
        QVERIFY(namesEng);
    }
};

} // namespace

QTEST_MAIN(TestValidator)
#include "test_validator.moc"
