#pragma once

#include <cstdint>

#include <QHash>
#include <QSet>
#include <QTreeWidget>
#include <QWidget>

class QTreeWidgetItem;
class QLabel;
class QLineEdit;
class QToolButton;
class QString;

// Forward-declared (not included): the signal/members only use these as opaque
// pointers, matching RenderView's XdbObject* signals. Including the full headers
// would make moc instantiate QMetaTypeId<XdbObject*> before PropertyModel.h's
// Q_DECLARE_METATYPE, which is an error.
namespace aoui::model {
class XdbObject;
class Widget;
}

namespace aoui::app {

// A QTreeWidget that reports drops instead of performing them: the model is the
// source of truth, so a drop emits moveRequested and the panel translates it into
// an undoable reparent/reorder, then rebuilds. Draggability/droppability is gated
// per item via the standard item flags (only own direct-child widgets drag; only
// own widgets accept drops), so the native drop indicator already shows validity.
class DraggableTree : public QTreeWidget {
    Q_OBJECT

public:
    using QTreeWidget::QTreeWidget;

    // Where the drop landed relative to the target item (a public mirror of the
    // protected QAbstractItemView::DropIndicatorPosition).
    enum class DropWhere : std::uint8_t { On, Above, Below, Viewport };

signals:
    // dragged: the moved item; target: the item under the cursor (may be null);
    // where: DropWhere as an int (signals stay metatype-free like objectSelected).
    void moveRequested(QTreeWidgetItem* dragged, QTreeWidgetItem* target, int where);

protected:
    void dropEvent(QDropEvent* event) override;
};

// The object-tree dock: a filter field over a QTreeWidget that mirrors the addon
// graph (effective children in Priority order, prototype styling, per-type
// icons). It owns the item<->object maps and turns a tree selection into an
// `objectSelected` signal; the window wires that to the inspector / canvas /
// docks. Rebuild it from a root with rebuild(); it does not own the model.
class ObjectTreePanel : public QWidget {
    Q_OBJECT

public:
    explicit ObjectTreePanel(QWidget* parent = nullptr);

    // Clear and repopulate the tree (and the item/object/parent maps) from `root`
    // (null clears). Keeps an active filter applied after the rebuild.
    // Whether the tree lets the user rearrange what it shows. A run's graph is
    // shown for reading only: a drag would build an undo command against a
    // graph that dies when the run stops.
    enum class EditPolicy : std::uint8_t { Editable, ReadOnly };
    void setEditPolicy(EditPolicy policy);

    void rebuild(model::XdbObject* root);

    [[nodiscard]] model::XdbObject* currentObject() const;   // the selected object, or null
    // Whether the last rebuild reached this object (drill-in sanity checks).
    [[nodiscard]] bool knowsObject(model::XdbObject* obj) const;
    void select(model::XdbObject* obj);                      // select its canonical tree item
    [[nodiscard]] model::XdbObject* parentOf(model::XdbObject* obj) const; // tree parent, for delete
    [[nodiscard]] int topLevelCount() const;                 // top-level item count (for logs)
    void focusFilter();                                      // focus + select the search field (Ctrl+F)

    // Headless helpers (screenshot / stress hooks).
    [[nodiscard]] const model::Widget* widgetByName(const QString& name) const;
    void revealByLabel(const QString& substr); // select the first item whose label contains substr
    int walkAll();                             // select every node in turn; returns the count

    // Editor-only per-widget toggles (the eye / padlock columns): hidden
    // subtrees vanish from the canvas, locked ones render but can't be picked
    // there. Resolved against the CURRENT graph — re-query after a rebuild.
    [[nodiscard]] QSet<const model::Widget*> hiddenWidgets() const;
    [[nodiscard]] QSet<const model::Widget*> lockedWidgets() const;
    // Per-addon persistence: load the flag sets stored under this QSettings
    // group (toggles save there). Empty = in-memory only.
    void setFlagsKey(const QString& key);

    // The class filter beside the search field: which XDB classes the tree is
    // currently hiding. A hidden class's rows go away unless a descendant of
    // theirs still matches -- a tree that dropped the parents would drop the
    // matches with them. The window persists the set per addon.
    [[nodiscard]] QStringList hiddenTypes() const;
    void setHiddenTypes(const QStringList& types);

signals:
    void objectSelected(model::XdbObject* obj);
    // A right click on a row (already made current by the view) or on the
    // empty space under the rows, where `under` is null.
    void contextMenuRequested(QPoint globalPos, model::XdbObject* under);
    // A class was switched on or off in that menu (the window re-saves the set).
    void typeFilterChanged();
    // An eye / padlock toggled: the window re-pushes the sets to the canvas.
    void editorFlagsChanged();
    // A drag reordered/reparented a direct child widget: move `child` (currently
    // under `oldParent`) into `newParent` at `index` in its Children vector. The
    // window makes this an undoable model edit and rebuilds the tree.
    void reparentRequested(model::Widget* child, model::Widget* oldParent,
                           model::Widget* newParent, int index);

private:
    void applyFilter(const QString& text);
    // Repopulate the class menu from the classes the last rebuild found.
    void rebuildTypeMenu();
    void updateTypeFilterLook(); // the button's label and weight
    // The strip above the rows: what the filter is hiding, or that there is
    // nothing to list yet.
    void showFilterNote(int hiddenRows);
    void clearFilters(); // the text and the classes, both
    void onMoveRequested(QTreeWidgetItem* dragged, QTreeWidgetItem* target, int indicator);
    // The eye/padlock persistence key of a widget: its name path from the
    // root ("Form/Panel/Button") — stable across saves and reloads.
    [[nodiscard]] QString flagPath(model::XdbObject* obj) const;
    void toggleFlag(QTreeWidgetItem* item, int column);
    void applyFlagIcons(QTreeWidgetItem* item, model::XdbObject* obj);
    void saveFlags() const;

    DraggableTree* m_tree = nullptr;
    QLineEdit* m_search = nullptr;
    QToolButton* m_typeFilter = nullptr; // the class menu beside the search field
    QLabel* m_note = nullptr;            // the strip between the filter and the rows
    int m_hiddenRows = 0;                // rows the filters hide right now
    QSet<QString> m_hiddenTypes;         // classes switched off there
    QSet<QString> m_typesPresent;        // classes the last rebuild actually found
    QHash<QTreeWidgetItem*, model::XdbObject*> m_itemObjects;
    QHash<model::XdbObject*, QTreeWidgetItem*> m_objectItems; // first occurrence = canonical item
    // Keyed by const pointer: the map is only ever LOOKED UP through it, and a
    // read-only walk up the parent chain must not have to un-const its cursor.
    QHash<const model::XdbObject*, model::XdbObject*> m_parentOf; // child -> parent, for delete
    QHash<const model::XdbObject*, QString> m_flagSuffixes;       // distinguish same-named siblings
    QSet<QString> m_hiddenPaths; // eye off (by flagPath)
    QSet<QString> m_lockedPaths; // padlock on
    QString m_flagsKey;          // QSettings group; empty = don't persist
};

} // namespace aoui::app
