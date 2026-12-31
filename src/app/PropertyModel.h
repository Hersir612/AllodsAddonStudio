#pragma once

#include <memory>
#include <vector>

#include <functional>

#include <cstdint>

#include <QAbstractItemModel>
#include <QList>
#include <QString>
#include <QUndoStack>

#include "model/inspect.h"

namespace aoui::model {
class XdbObject;
}

namespace aoui::app {

// A QAbstractItemModel whose rows come straight from reflection: it holds the
// PropertyNode tree built by XdbObject::propertyNodes() and edits write back
// through each node's reflective setter.
class PropertyModel : public QAbstractItemModel {
    Q_OBJECT

public:
    using PropertyNode = reflect::PropertyNode;

    // Custom role: the combo-box choices for an editable enum/bool leaf.
    // Scoped, so the value is spelled with its role type at every call; Qt
    // wants a plain int there, hence `std::to_underlying` on the way in.
    enum class Roles : std::uint16_t { EnumValues = Qt::UserRole + 1 };

    // A pickable target for a Ref leaf (label shown in the combo, object set).
    struct RefCandidate {
        QString label;
        model::XdbObject* object = nullptr;
    };

    explicit PropertyModel(QObject* parent = nullptr);

    // Whether the inspector offers to edit what it shows. A run's graph is
    // read-only: the undo stack belongs to the document and its commands hold
    // raw pointers, so a command recorded against the sandbox would point into
    // a freed arena the moment the run stops (graph_commands.h says as much).
    enum class EditPolicy : std::uint8_t { Editable, ReadOnly };
    void setEditPolicy(EditPolicy policy);
    [[nodiscard]] EditPolicy editPolicy() const { return m_editPolicy; }

    void setObject(model::XdbObject* object);

    // Multi-selection: the objects selected BESIDES the inspected one (the
    // canvas's Ctrl+click / marquee extras). With peers the inspector shows
    // only the rows all of them have, marks the ones whose values disagree,
    // and writes an edit to every one of them in a single undo step.
    //
    // Peers are a view onto the same document, not a second document: the
    // primary stays the inspected object, so every path that already jumps the
    // inspector (undo retargeting, graph commands) keeps working unchanged.
    void setPeers(const QList<model::XdbObject*>& peers);
    [[nodiscard]] qsizetype peerCount() const { return m_peers.size(); }
    // What a row shows when the selected objects disagree about it.
    [[nodiscard]] static QString differingPlaceholder();
    void setRoot(model::XdbObject* root); // the whole tree, for Ref candidates
    void refresh(); // rebuild after out-of-band graph edits (keeps the undo stack)
    // setObject that KEEPS the undo stack — for graph commands (delete/attach)
    // whose redo/undo moves the inspector; they live on that very stack.
    void switchObject(model::XdbObject* object);

    // Hide properties left at their default/null value (rebuilds the tree).
    void setHideEmpty(bool on);
    [[nodiscard]] bool hideEmpty() const { return m_hideEmpty; }

    [[nodiscard]] QUndoStack* undoStack() const { return m_undo; }

    // Apply a scalar value to a leaf and notify views (used by the undo command).
    void applyValue(const QModelIndex& index, const QString& value);
    // The multi-edit command's entry point: write one value per object, at the
    // same member path, without retargeting the inspector at any of them.
    // `values` is parallel to `objects`; redo passes the new value N times,
    // undo passes each object's own former value.
    void applyValuesOn(const QList<model::XdbObject*>& objects, const QString& path,
                       const QStringList& values);
    // Re-point a Ref leaf at an object (used by the Ref undo command).
    void applyRefTarget(const QModelIndex& index, model::XdbObject* object, const QString& href);

    // Command entry points addressed by (object, slash-joined member path), so
    // property edits stay undoable across selection changes and node-tree
    // rebuilds. When `object` is not the inspected one, the model switches to
    // it first and emits retargeted() so the window re-syncs tree/canvas.
    void applyValueAt(model::XdbObject* object, const QString& path, const QString& value);
    void applyRefTargetAt(model::XdbObject* object, const QString& path, model::XdbObject* target,
                          const QString& href);
    // Post-restore sync for collection commands: rebuild for `object`,
    // retargeting the inspector to it when needed.
    void refreshFor(model::XdbObject* object);

    // Ref-leaf support for the combo delegate.
    [[nodiscard]] bool isRefLeaf(const QModelIndex& index) const;
    [[nodiscard]] model::XdbObject* refTargetOf(const QModelIndex& index) const;
    [[nodiscard]] QList<RefCandidate> refCandidates(const QModelIndex& index) const;

    // Colour-leaf support (a packed "0xaarrggbb" string) for the picker editor.
    [[nodiscard]] bool isColorLeaf(const QModelIndex& index) const;

    // File-href-leaf support (TextRef / [[=FileRef]] string) for the browse editor.
    [[nodiscard]] bool isFileRefLeaf(const QModelIndex& index) const;
    // The inspected object's directory, so the browse editor can store a
    // game-ready relative href; empty if unknown.
    [[nodiscard]] QString objectDir() const;

    // Loads an external xdb into the project graph (set by MainWindow). Used by
    // the Ref browse editor and the collection "Add from file…" action.
    void setLoader(std::function<model::XdbObject*(const QString&)> loader);
    [[nodiscard]] model::XdbObject* loadFile(const QString& file) const;

    // Objects a Ref of type `refType` may point at that the graph does not
    // reference yet (set by MainWindow). The combo lists what is reachable from
    // the root; a sound the addon declares but no widget plays is not, and a
    // list of the sounds already in use is a list one cannot pick a new one
    // from.
    void setCandidateSource(std::function<std::vector<model::XdbObject*>(const QString& refType)> source);

    // Collection "add from file" support for Ref / TextRef vector nodes.
    [[nodiscard]] bool canAddRefFromFile(const QModelIndex& index) const;
    [[nodiscard]] bool canAddTextRefFromFile(const QModelIndex& index) const;
    void addRefFromObject(const QModelIndex& index, model::XdbObject* object);
    void addTextRefFromFile(const QModelIndex& index, const QString& fullPath);

    // An optional-backed leaf with a local value: can be cleared back to the
    // inherited/default state (the context menu's "Reset" action).
    [[nodiscard]] bool isResettableLeaf(const QModelIndex& index) const;

    // The API-docs key of a row: the declaring XDB type + field name (empty
    // key when the row is not a reflected member, e.g. a vector element).
    // MainWindow's F1 / context-menu help looks the docs up with it.
    struct FieldKey {
        QString ownerType;
        QString name;
    };
    [[nodiscard]] FieldKey fieldKeyAt(const QModelIndex& index) const;

    // Array (vector-property) editing, used by the inspector's context menu.
    [[nodiscard]] bool canAddItem(const QModelIndex& index) const;       // a vector node
    [[nodiscard]] bool isVectorElement(const QModelIndex& index) const;  // an element of one
    void addVectorItem(const QModelIndex& index);
    void removeVectorItem(const QModelIndex& index);
    void moveVectorItem(const QModelIndex& index, int direction); // -1 up, +1 down

signals:
    // An undo/redo command jumped the inspector to `object` (already switched,
    // stack intact) — the window must re-sync the tree selection and canvas.
    // Fully qualified: moc stores the literal spelling, and QSignalSpy/queued
    // delivery resolve the metatype by that name.
    void retargeted(aoui::model::XdbObject* object);

public:
    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex& parent) const override;
    [[nodiscard]] QModelIndex parent(const QModelIndex& child) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role) const override;
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

private:
    [[nodiscard]] bool editableObject() const;
    [[nodiscard]] bool editableCollection() const;
    [[nodiscard]] PropertyNode* nodeFor(const QModelIndex& index) const;
    // switchObject + retargeted() — the command path onto another object.
    void retargetTo(model::XdbObject* object);
    // Resolve a slash-joined member path on the current display tree; nullptr
    // when the row is pruned (hide-empty) or the path no longer exists.
    [[nodiscard]] PropertyNode* nodeAtPath(const QString& path) const;
    void rebuildNodes();      // regenerate the node tree from m_object
    void rebuildPeerNodes();  // and one full node tree per peer, for lookups
    // Drop the rows the peers do not all have. Called from rebuildNodes while
    // peers are set: a row the whole selection does not share cannot be shown
    // as a common property, and showing it as the primary's alone would invite
    // an edit that silently applied to one object out of five.
    void pruneToCommonRows();
    // The values the selection holds at `path`, primary first; a missing row
    // yields no entry (pruning means that cannot happen for a shown row).
    [[nodiscard]] QStringList valuesAtPath(const QString& path) const;
    void annotateInherited(); // fill inheritedValue from the prototype chain
    // Run a collection mutation, recording an undoable snapshot pair when the
    // element type is copyable.
    void pushVectorEdit(PropertyNode* vectorNode, std::function_ref<void()> edit);
    // After a colour edit, refresh the packed row and its A/R/G/B children (or
    // vice-versa) so both representations stay consistent.
    void syncColorRelatives(const QModelIndex& index, PropertyNode* node);

    std::vector<std::unique_ptr<PropertyNode>> m_roots;
    QList<model::XdbObject*> m_peers; // selected besides m_object (multi-selection)
    // One FULL node tree per peer, in m_peers order. Full, not display: the
    // lookups here address rows by path, and the display tree is pruned.
    std::vector<std::vector<std::unique_ptr<PropertyNode>>> m_peerRoots;
    QUndoStack* m_undo = nullptr;
    model::XdbObject* m_root = nullptr;   // tree root for Ref candidate enumeration
    model::XdbObject* m_object = nullptr;
    EditPolicy m_editPolicy = EditPolicy::Editable; // the inspected object (to rebuild after array edits)
    bool m_hideEmpty = false;             // prune null/default properties from the tree
    std::function<model::XdbObject*(const QString&)> m_loader; // loads an external xdb
    std::function<std::vector<model::XdbObject*>(const QString&)> m_candidateSource;
};

} // namespace aoui::app

// So an object pointer can travel through QVariant (Ref editor / model edits)
// type-safely, without reinterpret_cast to quintptr. Opaque: the pointee is only
// forward-declared here.
Q_DECLARE_OPAQUE_POINTER(aoui::model::XdbObject*)
Q_DECLARE_METATYPE(aoui::model::XdbObject*)
