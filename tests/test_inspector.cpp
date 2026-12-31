#include <memory>
#include <cstddef>
#include <utility>

#include <QSignalSpy>
#include <QUndoStack>
#include <QtTest>

#include "app/PropertyModel.h"
#include "io/api_docs.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"

using namespace aoui;

namespace {

// The column-1 (value) index of a top-level property by name.
QModelIndex valueIndex(const app::PropertyModel& m, const QModelIndex& parent,
                       const QString& name) {
    for (int r = 0; r < m.rowCount(parent); ++r) {
        const QModelIndex label = m.index(r, 0, parent);
        if (m.data(label, Qt::DisplayRole).toString() == name)
            return m.index(r, 1, parent);
    }
    return {};
}

QModelIndex groupIndex(const app::PropertyModel& m, const QModelIndex& parent,
                       const QString& name) {
    for (int r = 0; r < m.rowCount(parent); ++r) {
        const QModelIndex label = m.index(r, 0, parent);
        if (m.data(label, Qt::DisplayRole).toString() == name)
            return label;
    }
    return {};
}

} // namespace

namespace {

class TestInspector : public QObject {
    Q_OBJECT

private slots:
    void editMutatesAndSignals();
    void aReadOnlyModelRefusesEveryEdit();
    void undoRedoRoundTrips();
    void undoSurvivesSwitchObject();
    void redoRetargetsAcrossSwitch();
    void refUndoAcrossSwitch();
    void vectorEditUndoAcrossSwitch();
    void hideEmptyKeepsUndoStack();
    void redoIntoPrunedRowApplies();
    void enumLeafExposesChoicesRole();
    void refLeafFiltersCandidatesAndUndoes();
    void editsVectorProperties();
    void hideEmptyPrunesNullProperties();
    void fileRefLeafIsFlagged();
    void colorUnpacksToComponents();
    void deprecatedFieldsHiddenFromInspector();
    void collectionAddFromFile();
    void apiDocsResolveFields();
    void tooltipCarriesApiDoc();
    void gameResourceIsReadOnly();
    void multiSelectionShowsOnlyCommonRows();
    void multiSelectionMarksAndWritesDisagreement();
    void multiSelectionEditIsOneUndoStep();
    void multiSelectionLeavesRefsAndVectorsAlone();
};

// Editing a value writes through to the model object and emits dataChanged
// (which drives the live re-render).
// A resource of the game's, resolved from its data folder, is shown but not
// edited: a save skips it, so an edit that looked accepted would simply vanish
// the next time the addon was opened.
void TestInspector::gameResourceIsReadOnly() {
    model::WidgetButton stock;
    stock.Name = "StockButton";
    stock.isIngame = true;
    app::PropertyModel m;
    m.setObject(&stock);

    const QModelIndex name = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(name.isValid());
    QVERIFY(!(m.flags(name) & Qt::ItemIsEditable));
    QVERIFY(!m.setData(name, QStringLiteral("Renamed"), Qt::EditRole));
    QCOMPARE(QString::fromStdString(stock.Name), QStringLiteral("StockButton"));

    // The addon's own widgets are unaffected.
    model::WidgetButton own;
    own.Name = "Mine";
    m.setObject(&own);
    const QModelIndex mine = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(m.flags(mine) & Qt::ItemIsEditable);
    QVERIFY(m.setData(mine, QStringLiteral("Renamed"), Qt::EditRole));
    QCOMPARE(QString::fromStdString(own.Name), QStringLiteral("Renamed"));
}

void TestInspector::editMutatesAndSignals() {
    model::WidgetButton btn;
    btn.Name = "OK";
    app::PropertyModel m;
    m.setObject(&btn);

    const QModelIndex name = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(name.isValid());
    const QSignalSpy spy(&m, &QAbstractItemModel::dataChanged);
    QVERIFY(m.setData(name, QStringLiteral("Cancel"), Qt::EditRole));
    QCOMPARE(QString::fromStdString(btn.Name), QStringLiteral("Cancel"));
    QCOMPARE(spy.count(), 1);

    // A no-op edit creates no command and emits nothing.
    QVERIFY(m.setData(name, QStringLiteral("Cancel"), Qt::EditRole));
    QCOMPARE(spy.count(), 1);
}

// While a run is on, the inspector shows the sandbox graph -- and must not
// offer to edit it. The undo stack belongs to the document and its commands
// hold raw pointers; a command recorded against the run's arena would point
// into freed memory the moment the run stopped.
void TestInspector::aReadOnlyModelRefusesEveryEdit() {
    model::WidgetButton btn;
    btn.Name = "OK";
    app::PropertyModel m;
    m.setObject(&btn);
    const QModelIndex name = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(name.isValid());
    QVERIFY(m.flags(name) & Qt::ItemIsEditable);

    m.setEditPolicy(app::PropertyModel::EditPolicy::ReadOnly);
    // The row is still shown and still selectable -- reading is the point --
    // but nothing about it is editable any more.
    const QModelIndex again = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(again.isValid());
    QVERIFY(!(m.flags(again) & Qt::ItemIsEditable));
    QVERIFY(!m.setData(again, QStringLiteral("Cancel"), Qt::EditRole));
    QCOMPARE(QString::fromStdString(btn.Name), QStringLiteral("OK"));
    // Collection context actions bypass setData. They must not leave
    // commands referring to storage owned by the temporary run either.
    const QModelIndex children = groupIndex(m, {}, QStringLiteral("Children"));
    QVERIFY(children.isValid());
    QVERIFY(!m.canAddItem(children));
    m.addVectorItem(children);
    QVERIFY(btn.Children.empty());
    QCOMPARE(m.undoStack()->count(), 0); // and nothing was recorded to undo

    // ...and it comes back, because Stop hands the document's own graph back.
    m.setEditPolicy(app::PropertyModel::EditPolicy::Editable);
    const QModelIndex editable = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(m.setData(editable, QStringLiteral("Cancel"), Qt::EditRole));
    QCOMPARE(QString::fromStdString(btn.Name), QStringLiteral("Cancel"));
}

// Each edit is one undo step; undo/redo move the model value back and forth.
void TestInspector::undoRedoRoundTrips() {
    model::WidgetButton btn;
    btn.Name = "OK";
    app::PropertyModel m;
    m.setObject(&btn);

    const QModelIndex name = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(m.setData(name, QStringLiteral("Cancel"), Qt::EditRole));
    QVERIFY(m.undoStack()->canUndo());

    m.undoStack()->undo();
    QCOMPARE(QString::fromStdString(btn.Name), QStringLiteral("OK"));
    m.undoStack()->redo();
    QCOMPARE(QString::fromStdString(btn.Name), QStringLiteral("Cancel"));

    // setObject (the load-path entry) clears the history — the pointer-safety
    // contract when the graph is replaced. Selection changes use switchObject.
    m.setObject(&btn);
    QVERIFY(!m.undoStack()->canUndo());
}

// A selection change (switchObject) keeps the history; undoing an edit made on
// a no-longer-inspected object restores it AND retargets the inspector to it.
void TestInspector::undoSurvivesSwitchObject() {
    model::WidgetButton a;
    a.Name = "A";
    model::WidgetButton b;
    b.Name = "B";
    app::PropertyModel m;
    m.setObject(&a);

    QVERIFY(m.setData(valueIndex(m, {}, QStringLiteral("Name")), QStringLiteral("A2"),
                      Qt::EditRole));
    m.switchObject(&b);
    QVERIFY(m.undoStack()->canUndo()); // the stack survived the switch

    const QSignalSpy spy(&m, &app::PropertyModel::retargeted);
    m.undoStack()->undo();
    QCOMPARE(QString::fromStdString(a.Name), QStringLiteral("A")); // reverted on A
    QCOMPARE(spy.count(), 1);
    QCOMPARE(qvariant_cast<model::XdbObject*>(spy.at(0).at(0)),
             static_cast<model::XdbObject*>(&a));
    // The model now shows A again (the retarget switched it).
    QCOMPARE(m.data(valueIndex(m, {}, QStringLiteral("Name")), Qt::DisplayRole).toString(),
             QStringLiteral("A"));
}

// The mirror image: redo across a switch re-applies the edit and retargets.
void TestInspector::redoRetargetsAcrossSwitch() {
    model::WidgetButton a;
    a.Name = "A";
    model::WidgetButton b;
    app::PropertyModel m;
    m.setObject(&a);

    QVERIFY(m.setData(valueIndex(m, {}, QStringLiteral("Name")), QStringLiteral("A2"),
                      Qt::EditRole));
    m.undoStack()->undo();
    m.switchObject(&b);

    const QSignalSpy spy(&m, &app::PropertyModel::retargeted);
    m.undoStack()->redo();
    QCOMPARE(QString::fromStdString(a.Name), QStringLiteral("A2"));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(m.data(valueIndex(m, {}, QStringLiteral("Name")), Qt::DisplayRole).toString(),
             QStringLiteral("A2"));
}

// A Ref re-point survives the switch the same way.
void TestInspector::refUndoAcrossSwitch() {
    model::Widget parent;
    const auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    parent.FrontLayer.target = layer.get();
    model::WidgetButton other;

    app::PropertyModel m;
    m.setRoot(&parent);
    m.setObject(&parent);
    const QModelIndex back = valueIndex(m, {}, QStringLiteral("BackLayer"));
    QVERIFY(m.setData(back, QVariant::fromValue(static_cast<model::XdbObject*>(layer.get())),
                      Qt::EditRole));
    QCOMPARE(parent.BackLayer.target, static_cast<model::XdbObject*>(layer.get()));

    m.switchObject(&other);
    m.undoStack()->undo();
    QCOMPARE(parent.BackLayer.target, static_cast<model::XdbObject*>(nullptr));
    m.undoStack()->redo(); // redo retargets back from `parent` (already shown)
    QCOMPARE(parent.BackLayer.target, static_cast<model::XdbObject*>(layer.get()));
}

// A collection edit's undo restores ITS object's vector after a switch (the
// snapshot closures were always graph-addressed; the refresh now follows).
void TestInspector::vectorEditUndoAcrossSwitch() {
    model::WidgetTextView tv;
    model::WidgetTextTaggedValue a;
    a.Tag = "a";
    tv.TextValues = {a};
    model::WidgetButton other;

    app::PropertyModel m;
    m.setObject(&tv);
    m.addVectorItem(groupIndex(m, {}, QStringLiteral("TextValues")));
    QCOMPARE(tv.TextValues.size(), static_cast<std::size_t>(2));

    m.switchObject(&other);
    const QSignalSpy spy(&m, &app::PropertyModel::retargeted);
    m.undoStack()->undo();
    QCOMPARE(tv.TextValues.size(), static_cast<std::size_t>(1));
    QCOMPARE(spy.count(), 1);
}

// Toggling "hide empty" re-inspects the same object — the history must live.
void TestInspector::hideEmptyKeepsUndoStack() {
    model::WidgetButton btn;
    btn.Name = "OK";
    app::PropertyModel m;
    m.setObject(&btn);

    QVERIFY(m.setData(valueIndex(m, {}, QStringLiteral("Name")), QStringLiteral("Cancel"),
                      Qt::EditRole));
    m.setHideEmpty(true);
    QVERIFY(m.undoStack()->canUndo());
    m.undoStack()->undo();
    QCOMPARE(QString::fromStdString(btn.Name), QStringLiteral("OK"));
    m.setHideEmpty(false);
}

// Redo of an empty→set edit while hide-empty prunes the row: the command
// resolves through a fresh full node tree (the fallback), and the now-set row
// reappears in the display tree.
void TestInspector::redoIntoPrunedRowApplies() {
    model::WidgetButton btn;
    btn.Name = "OK"; // keeps at least one visible row under hide-empty
    app::PropertyModel m;
    m.setObject(&btn);

    QVERIFY(m.setData(valueIndex(m, {}, QStringLiteral("TextTag")), QStringLiteral("tag"),
                      Qt::EditRole));
    m.undoStack()->undo(); // TextTag back to empty
    QCOMPARE(QString::fromStdString(btn.TextTag), std::string());

    m.setHideEmpty(true); // the empty TextTag row is pruned now
    QVERIFY(!valueIndex(m, {}, QStringLiteral("TextTag")).isValid());
    m.undoStack()->redo(); // applies via the full-tree fallback
    QCOMPARE(QString::fromStdString(btn.TextTag), QStringLiteral("tag"));
    QVERIFY(valueIndex(m, {}, QStringLiteral("TextTag")).isValid()); // row is back
    m.setHideEmpty(false);
}

// An enum leaf reports its choices through the custom role the combo delegate
// reads.
void TestInspector::enumLeafExposesChoicesRole() {
    model::WidgetButton btn;
    btn.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    app::PropertyModel m;
    m.setObject(&btn);

    const QModelIndex placement = groupIndex(m, {}, QStringLiteral("Placement"));
    QVERIFY(placement.isValid());
    const QModelIndex xAxis = groupIndex(m, placement, QStringLiteral("X"));
    QVERIFY(xAxis.isValid());
    const QModelIndex align = valueIndex(m, xAxis, QStringLiteral("Align"));
    QVERIFY(align.isValid());

    const QStringList choices =
        m.data(align, std::to_underlying(app::PropertyModel::Roles::EnumValues)).toStringList();
    QVERIFY(choices.contains(QStringLiteral("WIDGET_ALIGN_BOTH")));
    QVERIFY(choices.contains(QStringLiteral("WIDGET_ALIGN_CENTER")));
}

// A Ref leaf offers, as candidates, the reachable objects whose type matches the
// Ref's target type (others excluded); picking one re-points the model and is
// undoable.
void TestInspector::refLeafFiltersCandidatesAndUndoes() {
    model::Widget parent;
    const auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    const auto child = std::make_unique<model::Widget>();
    parent.FrontLayer.target = layer.get(); // make the layer reachable from the root
    parent.Children.push_back(model::Ref<model::Widget>{.target = child.get(), .href = {}});

    app::PropertyModel m;
    m.setRoot(&parent);
    m.setObject(&parent);

    const QModelIndex back = valueIndex(m, {}, QStringLiteral("BackLayer"));
    QVERIFY(back.isValid());
    QVERIFY(m.isRefLeaf(back));

    bool hasLayer = false, hasChild = false;
    for (const auto& c : m.refCandidates(back)) {
        hasLayer = hasLayer || c.object == layer.get();
        hasChild = hasChild || c.object == child.get(); // a Widget, not a WidgetLayer
    }
    QVERIFY(hasLayer);
    QVERIFY(!hasChild);

    QVERIFY(m.setData(back, QVariant::fromValue(static_cast<model::XdbObject*>(layer.get())),
                      Qt::EditRole));
    QCOMPARE(parent.BackLayer.target, static_cast<model::XdbObject*>(layer.get()));
    m.undoStack()->undo();
    QCOMPARE(parent.BackLayer.target, static_cast<model::XdbObject*>(nullptr));
    m.undoStack()->redo();
    QCOMPARE(parent.BackLayer.target, static_cast<model::XdbObject*>(layer.get()));
}

// A vector property can be grown, reordered, and shrunk through the model API
// the inspector's context menu uses.
void TestInspector::editsVectorProperties() {
    model::WidgetTextView tv;
    model::WidgetTextTaggedValue a;
    a.Tag = "a";
    model::WidgetTextTaggedValue b;
    b.Tag = "b";
    tv.TextValues = {a, b};

    app::PropertyModel m;
    m.setObject(&tv);

    QModelIndex group = groupIndex(m, {}, QStringLiteral("TextValues"));
    QVERIFY(group.isValid());
    QVERIFY(m.canAddItem(group));
    QVERIFY(m.isVectorElement(m.index(0, 0, group)));

    // Reorder: moving element [0] down swaps a and b.
    m.moveVectorItem(m.index(0, 0, group), +1);
    QCOMPARE(QString::fromStdString(tv.TextValues.at(0).Tag), QStringLiteral("b"));
    QCOMPARE(QString::fromStdString(tv.TextValues.at(1).Tag), QStringLiteral("a"));

    // Remove the first element (the model was rebuilt, so re-fetch the index).
    group = groupIndex(m, {}, QStringLiteral("TextValues"));
    m.removeVectorItem(m.index(0, 0, group));
    QCOMPARE(tv.TextValues.size(), static_cast<std::size_t>(1));
    QCOMPARE(QString::fromStdString(tv.TextValues.at(0).Tag), QStringLiteral("a"));

    // Add a default-constructed element.
    group = groupIndex(m, {}, QStringLiteral("TextValues"));
    m.addVectorItem(group);
    QCOMPARE(tv.TextValues.size(), static_cast<std::size_t>(2));
}

// "Hide empty properties" drops leaves left at their default/null value while
// keeping the set ones; the row count shrinks.
void TestInspector::hideEmptyPrunesNullProperties() {
    model::WidgetButton btn;
    btn.Name = "OK"; // the only non-default property

    app::PropertyModel m;
    m.setObject(&btn);
    const int full = m.rowCount({});
    QVERIFY(valueIndex(m, {}, QStringLiteral("Name")).isValid());
    QVERIFY(valueIndex(m, {}, QStringLiteral("TextTag")).isValid()); // empty string, shown for now

    m.setHideEmpty(true);
    const int pruned = m.rowCount({});
    QCOMPARE_LT(pruned, full);
    QVERIFY(valueIndex(m, {}, QStringLiteral("Name")).isValid());            // set -> kept
    QVERIFY(!valueIndex(m, {}, QStringLiteral("TextTag")).isValid());        // empty -> pruned
    QVERIFY(!groupIndex(m, {}, QStringLiteral("Placement")).isValid());      // all-default group pruned

    m.setHideEmpty(false);
    QCOMPARE(m.rowCount({}), full); // toggling back restores every property
}

// A TextRef / FileRef leaf is flagged so the delegate offers a file browser;
// ordinary scalars are not.
void TestInspector::fileRefLeafIsFlagged() {
    model::WidgetTextView tv;
    app::PropertyModel m;
    m.setObject(&tv);

    const QModelIndex format = valueIndex(m, {}, QStringLiteral("FormatFileRef"));
    QVERIFY(format.isValid());
    QVERIFY(m.isFileRefLeaf(format));

    const QModelIndex name = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(name.isValid());
    QVERIFY(!m.isFileRefLeaf(name));
}

// A packed Color string unpacks into editable A/R/G/B leaves; editing one
// re-packs the underlying string (which is what serialization writes).
void TestInspector::colorUnpacksToComponents() {
    model::WidgetLayerSimpleTexture layer;
    layer.Color = "0xff804020"; // a=255 r=128 g=64 b=32
    app::PropertyModel m;
    m.setObject(&layer);

    const QModelIndex group = groupIndex(m, {}, QStringLiteral("Color"));
    QVERIFY(group.isValid());
    const QModelIndex compA = valueIndex(m, group, QStringLiteral("Color A"));
    const QModelIndex compR = valueIndex(m, group, QStringLiteral("Color R"));
    QVERIFY(compA.isValid());
    QVERIFY(compR.isValid());
    QCOMPARE(m.data(compA, Qt::DisplayRole).toString(), QStringLiteral("255"));
    QCOMPARE(m.data(compR, Qt::DisplayRole).toString(), QStringLiteral("128"));

    // Editing R re-packs the shared color string (clamped to a byte).
    QVERIFY(m.setData(compR, QStringLiteral("16"), Qt::EditRole));
    QCOMPARE(QString::fromStdString(layer.Color), QStringLiteral("0xff104020"));
    m.undoStack()->undo();
    QCOMPARE(QString::fromStdString(layer.Color), QStringLiteral("0xff804020"));
}

// The deprecated-14.1 UIAddon fields ([[=Browsable{false}]]) are hidden from the
// inspector, while the active fields remain.
void TestInspector::deprecatedFieldsHiddenFromInspector() {
    model::UIAddon addon;
    app::PropertyModel m;
    m.setObject(&addon);

    QVERIFY(valueIndex(m, {}, QStringLiteral("Name")).isValid());        // active
    QVERIFY(valueIndex(m, {}, QStringLiteral("Form")).isValid());        // active single form
    QVERIFY(groupIndex(m, {}, QStringLiteral("textsGroups")).isValid()); // active

    for (const QString& hidden : {QStringLiteral("Forms"), QStringLiteral("MainFormId"),
                                  QStringLiteral("texts"), QStringLiteral("textures"),
                                  QStringLiteral("visObjects"), QStringLiteral("decalObjects")}) {
        QVERIFY2(!valueIndex(m, {}, hidden).isValid() && !groupIndex(m, {}, hidden).isValid(),
                 qPrintable(hidden));
    }
}

// A TextRef vector grows from a chosen file; a Ref vector grows from an object.
void TestInspector::collectionAddFromFile() {
    model::UIAddon addon;
    app::PropertyModel m;
    m.setObject(&addon);
    const QModelIndex scripts = groupIndex(m, {}, QStringLiteral("ScriptFileRefs"));
    QVERIFY(scripts.isValid());
    QVERIFY(m.canAddTextRefFromFile(scripts));
    m.addTextRefFromFile(scripts, QStringLiteral("/tmp/foo/bar.lua"));
    QCOMPARE(addon.ScriptFileRefs.size(), static_cast<std::size_t>(1));
    QCOMPARE(QString::fromStdString(addon.ScriptFileRefs.at(0).file), QStringLiteral("bar.lua"));

    model::Widget parent;
    const auto child = std::make_unique<model::Widget>();
    app::PropertyModel m2;
    m2.setObject(&parent);
    const QModelIndex children = groupIndex(m2, {}, QStringLiteral("Children"));
    QVERIFY(children.isValid());
    m2.addRefFromObject(children, child.get());
    QCOMPARE(parent.Children.size(), static_cast<std::size_t>(1));
    QCOMPARE(parent.Children.at(0).target, static_cast<model::XdbObject*>(child.get()));
}

// The embedded API database resolves fields by declaring type, with
// case-insensitive and unique-name fallbacks.
void TestInspector::apiDocsResolveFields() {
    const io::ApiDocs& docs = io::ApiDocs::instance();
    QVERIFY(docs.loaded());

    const auto* scaling = docs.fieldDoc(u"WidgetLayerSimpleTexture", u"Scaling");
    QVERIFY(scaling != nullptr);
    QCOMPARE(scaling->sig, QStringLiteral("boolean"));
    QCOMPARE(scaling->defaultValue, QStringLiteral("false"));
    QCOMPARE(scaling->page, QStringLiteral("WidgetLayer"));

    // Widget base fields resolve under their declaring type, and enum-like
    // fields carry their documented constants.
    QVERIFY(docs.fieldDoc(u"Widget", u"TransparentInput") != nullptr);
    const auto* align = docs.fieldDoc(u"WidgetPlacement", u"Align");
    QVERIFY(align != nullptr);
    QVERIFY(align->values.contains(QStringLiteral("WIDGET_ALIGN_BOTH")));

    // Widget pages exist for base and nested types; symbols resolve by name,
    // qualified name, and card stem.
    QVERIFY(!docs.widgetPage(u"Widget").isEmpty());
    QVERIFY(!docs.widgetPage(u"WidgetPlacement").isEmpty());
    const auto* fn = docs.symbol(u"GetChildChecked");
    QVERIFY(fn != nullptr);
    QCOMPARE(fn->kind, io::ApiSymbolDoc::Kind::Function);
    QVERIFY(docs.symbol(u"avatar.GetId") != nullptr);
    QVERIFY(docs.symbol(u"WidgetGetChildChecked") != nullptr);
}

// An inspector row whose field the database knows gets the official doc text
// as its tooltip (the declaring type rides on the node).
void TestInspector::tooltipCarriesApiDoc() {
    model::WidgetLayerSimpleTexture layer;
    app::PropertyModel m;
    m.setObject(&layer);

    const QModelIndex scaling = valueIndex(m, {}, QStringLiteral("Scaling"));
    QVERIFY(scaling.isValid());
    const QString tip = m.data(scaling, Qt::ToolTipRole).toString();
    QVERIFY(tip.contains(QStringLiteral("растягивать текстуру")));

    // A field the docs do not know keeps the plain C++ type tooltip.
    QCOMPARE(m.fieldKeyAt(scaling.siblingAtColumn(0)).ownerType,
             QStringLiteral("WidgetLayerSimpleTexture"));
}

// --- multi-selection (the canvas's Ctrl+click / marquee extras) -------------

// A mixed selection offers only what all of it has. A button carries Variants
// and a plain panel does not; offering that row over both would offer an edit
// that reached one object out of two.
void TestInspector::multiSelectionShowsOnlyCommonRows() {
    model::WidgetButton btn;
    model::WidgetPanel panel;
    app::PropertyModel m;
    m.setObject(&btn);
    QVERIFY(valueIndex(m, {}, QStringLiteral("Variants")).isValid());
    QVERIFY(valueIndex(m, {}, QStringLiteral("Name")).isValid());

    m.setPeers({&panel});
    QCOMPARE(m.peerCount(), 1);
    // Shared with the panel: still there. The button's own: gone.
    QVERIFY(valueIndex(m, {}, QStringLiteral("Name")).isValid());
    QVERIFY(!valueIndex(m, {}, QStringLiteral("Variants")).isValid());

    // And dropping the peers brings the button's own rows straight back.
    m.setPeers({});
    QCOMPARE(m.peerCount(), 0);
    QVERIFY(valueIndex(m, {}, QStringLiteral("Variants")).isValid());
}

void TestInspector::multiSelectionMarksAndWritesDisagreement() {
    model::WidgetPanel first;
    model::WidgetPanel second;
    first.Name = "Left";
    second.Name = "Right";
    app::PropertyModel m;
    m.setObject(&first);
    m.setPeers({&second});

    const QModelIndex name = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(name.isValid());
    // Two different names: the row says they differ instead of picking one...
    QCOMPARE(m.data(name, Qt::DisplayRole).toString(), app::PropertyModel::differingPlaceholder());
    // ...and hands the editor nothing, so opening it cannot silently propose
    // the primary's value as everybody's.
    QVERIFY(m.data(name, Qt::EditRole).toString().isEmpty());

    QVERIFY(m.setData(name, QStringLiteral("Both"), Qt::EditRole));
    QCOMPARE(QString::fromStdString(first.Name), QStringLiteral("Both"));
    QCOMPARE(QString::fromStdString(second.Name), QStringLiteral("Both"));
    // Now they agree, so the row shows the value itself again.
    QCOMPARE(m.data(valueIndex(m, {}, QStringLiteral("Name")), Qt::DisplayRole).toString(),
             QStringLiteral("Both"));
}

void TestInspector::multiSelectionEditIsOneUndoStep() {
    model::WidgetPanel first;
    model::WidgetPanel second;
    model::WidgetPanel third;
    first.Name = "A";
    second.Name = "B";
    third.Name = "C";
    app::PropertyModel m;
    m.setObject(&first);
    m.setPeers({&second, &third});

    QVERIFY(
        m.setData(valueIndex(m, {}, QStringLiteral("Name")), QStringLiteral("Same"), Qt::EditRole));
    QCOMPARE(m.undoStack()->count(), 1); // ONE step for three objects
    QCOMPARE(QString::fromStdString(third.Name), QStringLiteral("Same"));

    // And undoing it gives each object ITS OWN former value back, not a
    // shared one -- the command carries three olds, not one.
    m.undoStack()->undo();
    QCOMPARE(QString::fromStdString(first.Name), QStringLiteral("A"));
    QCOMPARE(QString::fromStdString(second.Name), QStringLiteral("B"));
    QCOMPARE(QString::fromStdString(third.Name), QStringLiteral("C"));

    m.undoStack()->redo();
    QCOMPARE(QString::fromStdString(second.Name), QStringLiteral("Same"));
}

// An edit that has no meaning across a selection is not offered. A Ref's href
// is resolved against one object's directory and a collection edit is undone
// by restoring one object's whole vector: neither survives being applied to
// five objects at once.
void TestInspector::multiSelectionLeavesRefsAndVectorsAlone() {
    model::WidgetPanel first;
    model::WidgetPanel second;
    app::PropertyModel m;
    m.setObject(&first);

    const QModelIndex children = valueIndex(m, {}, QStringLiteral("Children"));
    QVERIFY(children.isValid());
    QVERIFY(m.canAddItem(children.siblingAtColumn(0)));
    const QModelIndex name = valueIndex(m, {}, QStringLiteral("Name"));
    QVERIFY(m.flags(name) & Qt::ItemIsEditable);

    m.setPeers({&second});
    // The plain scalar stays editable; the collection stops being so.
    QVERIFY(m.flags(valueIndex(m, {}, QStringLiteral("Name"))) & Qt::ItemIsEditable);
    QVERIFY(!(m.flags(valueIndex(m, {}, QStringLiteral("Children"))) & Qt::ItemIsEditable));
    QVERIFY(!m.canAddItem(groupIndex(m, {}, QStringLiteral("Children"))));
}

} // namespace

QTEST_MAIN(TestInspector)
#include "test_inspector.moc"
