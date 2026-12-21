// The emulator's sandbox graph: a deep copy the running scripts may wreck
// without the edited document noticing.

#include <memory>
#include <vector>

#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/graph_snapshot.h"
#include "io/project.h"
#include "model/ui_addon.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "model/xml.h"

using namespace aoui;
using emu::GraphSnapshot;

class TestGraphSnapshot : public QObject {
    Q_OBJECT

public:
    template <typename T>
    T* keep(std::unique_ptr<T> object) {
        T* const raw = object.get();
        m_keep.push_back(std::move(object));
        return raw;
    }

private slots:
    void init() { m_keep.clear(); }

    void copiesTopologyWithoutSharingObjects();
    void wreckingTheCloneLeavesTheSourceByteIdentical();
    void keepsTextRefsPointingAtTheSameFiles();
    void terminatesOnReferenceCycles();
    void clonesARealAddon();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;

    // addon -> form -> {panel, button}, with one layer shared by both widgets.
    model::UIAddon* buildAddon(const std::filesystem::path& root) {
        auto* layer = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
        layer->file = "Shared.(WidgetLayerSimpleTexture).xdb";
        layer->directory = root;
        layer->Color = "0xff00ff00";

        auto* panel = keep(std::make_unique<model::WidgetPanel>());
        panel->Name = "Panel";
        panel->file = "Panel.(WidgetPanel).xdb";
        panel->directory = root;
        panel->BackLayer.target = layer;

        auto* button = keep(std::make_unique<model::WidgetButton>());
        button->Name = "Button";
        button->file = "Button.(WidgetButton).xdb";
        button->directory = root;
        button->BackLayer.target = layer; // the same layer object

        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "MainForm";
        form->file = "MainForm.(WidgetForm).xdb";
        form->directory = root;
        form->Children.push_back(model::Ref<model::Widget>{panel, {}});
        form->Children.push_back(model::Ref<model::Widget>{button, {}});

        auto* addon = keep(std::make_unique<model::UIAddon>());
        addon->Name = "Sandbox";
        addon->file = "AddonDesc.(UIAddon).xdb";
        addon->directory = root;
        addon->Form.target = form;
        return addon;
    }
};

void TestGraphSnapshot::copiesTopologyWithoutSharingObjects() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    model::UIAddon* const addon = buildAddon(io::toPath(tmp.path()));

    const GraphSnapshot snapshot = GraphSnapshot::clone(*addon);
    auto* const copy = dynamic_cast<model::UIAddon*>(snapshot.root());
    QVERIFY(copy != nullptr);
    QCOMPARE_NE(copy, addon);
    QCOMPARE(copy->Name, std::string("Sandbox"));

    auto* const form = dynamic_cast<model::WidgetForm*>(copy->Form.target);
    QVERIFY(form != nullptr);
    QCOMPARE_NE(form, addon->Form.target);
    QCOMPARE(form->Children.size(), std::size_t(2));
    QCOMPARE(form->Children[0].target->file, std::string("Panel.(WidgetPanel).xdb"));

    // A shared object stays shared: one copy, referenced twice -- otherwise a
    // script editing a layer would see the change on only one of its users.
    auto* const panel = dynamic_cast<model::Widget*>(form->Children[0].target);
    auto* const button = dynamic_cast<model::Widget*>(form->Children[1].target);
    QVERIFY(panel->BackLayer.target != nullptr);
    QCOMPARE(panel->BackLayer.target, button->BackLayer.target);
    QCOMPARE_NE(panel->BackLayer.target, addon->Form.target);

    // Source objects map to their copies, and nothing maps to itself.
    QCOMPARE(snapshot.cloneOf(addon), snapshot.root());
    QCOMPARE_EQ(snapshot.cloneOf(addon->Form.target), form);
}

void TestGraphSnapshot::wreckingTheCloneLeavesTheSourceByteIdentical() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    model::UIAddon* const addon = buildAddon(io::toPath(tmp.path()));
    auto* const sourceForm = dynamic_cast<model::WidgetForm*>(addon->Form.target);

    const QString before = reflect::xml::writeDocument(*sourceForm);

    GraphSnapshot snapshot = GraphSnapshot::clone(*addon);
    auto* const copyAddon = dynamic_cast<model::UIAddon*>(snapshot.root());
    auto* const copyForm = dynamic_cast<model::WidgetForm*>(copyAddon->Form.target);

    // Everything a running script might do to the tree.
    copyForm->Name = "Renamed";
    copyForm->Visible = false;
    copyForm->Children.clear();
    auto extra = std::make_unique<model::WidgetPanel>();
    extra->Name = "MadeByScript";
    auto* const adopted = dynamic_cast<model::Widget*>(snapshot.adopt(std::move(extra)));
    copyForm->Children.push_back(model::Ref<model::Widget>{adopted, {}});

    QCOMPARE(reflect::xml::writeDocument(*sourceForm), before);
    QCOMPARE(sourceForm->Name, std::string("MainForm"));
    QCOMPARE(sourceForm->Children.size(), std::size_t(2));
}

void TestGraphSnapshot::keepsTextRefsPointingAtTheSameFiles() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());
    model::UIAddon* const addon = buildAddon(root);

    // Scripts and localized texts are TextRefs: the emulator reads those very
    // files, so the copy must resolve to the same absolute paths.
    model::TextRef script;
    script.href = "Scripts/Main.lua";
    script.file = "Main.lua";
    script.directory = root / "Scripts";
    addon->ScriptFileRefs.push_back(script);

    const GraphSnapshot snapshot = GraphSnapshot::clone(*addon);
    auto* const copy = dynamic_cast<model::UIAddon*>(snapshot.root());
    QCOMPARE(copy->ScriptFileRefs.size(), std::size_t(1));
    QCOMPARE(copy->ScriptFileRefs[0].fullPath(), script.fullPath());
    QCOMPARE(copy->ScriptFileRefs[0].href, script.href);
}

void TestGraphSnapshot::terminatesOnReferenceCycles() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    model::UIAddon* const addon = buildAddon(io::toPath(tmp.path()));
    auto* const form = dynamic_cast<model::WidgetForm*>(addon->Form.target);
    auto* const panel = dynamic_cast<model::Widget*>(form->Children[0].target);

    // A child pointing back at its parent: legal (sizing follows another
    // widget) and a cycle for anything that walks refs naively.
    panel->Placement.sizingWidget.target = form;

    const GraphSnapshot snapshot = GraphSnapshot::clone(*addon);
    auto* const copyForm = dynamic_cast<model::WidgetForm*>(
        dynamic_cast<model::UIAddon*>(snapshot.root())->Form.target);
    auto* const copyPanel = dynamic_cast<model::Widget*>(copyForm->Children[0].target);
    QCOMPARE(copyPanel->Placement.sizingWidget.target, static_cast<model::XdbObject*>(copyForm));
    QCOMPARE(snapshot.size(), std::size_t(5)); // addon, form, panel, button, layer
}

// Opt-in: point AOUI_EMU_ADDON at a real addon folder. A hand-built graph
// cannot show what 200+ objects of every ported type do to the clone.
void TestGraphSnapshot::clonesARealAddon() {
    const QByteArray dir = qgetenv("AOUI_EMU_ADDON");
    if (dir.isEmpty())
        QSKIP("set AOUI_EMU_ADDON to an addon folder");
    const auto root = io::toPath(QString::fromLocal8Bit(dir));

    io::Project project{root};
    model::XdbObject* const addon = project.load(root / "AddonDesc.(UIAddon).xdb");
    QVERIFY(addon != nullptr);

    const QString before = reflect::xml::writeDocument(*addon);
    GraphSnapshot snapshot = GraphSnapshot::clone(*addon);
    QVERIFY(snapshot.root() != nullptr);
    QCOMPARE_NE(snapshot.root(), addon);
    QVERIFY2(snapshot.size() > 10, qPrintable(QString::number(snapshot.size())));

    // Every clone is a distinct object of the same type as its source.
    QCOMPARE(snapshot.root()->xdbType(), addon->xdbType());
    QCOMPARE(reflect::xml::writeDocument(*addon), before);
    qInfo() << "cloned" << snapshot.size() << "objects";
}

QTEST_MAIN(TestGraphSnapshot)
#include "test_graph_snapshot.moc"
