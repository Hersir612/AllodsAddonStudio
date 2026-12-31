#include "app/PropertyModel.h"

#include <algorithm>
#include <any>
#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QColor>
#include <QFont>
#include <QHash>
#include <QSet>
#include <QUndoCommand>

#include "app/tasks.h"
#include "base/fs_util.h"
#include "io/api_docs.h"
#include "model/inspect.h"
#include "model/widget.h"
#include "model/xdb_object.h"
#include "render/inherit.h"

namespace aoui::app {

namespace {

// Fields an addon author must get right for a widget to work in-game — shown
// bold in the inspector so they stand out among the many optional properties.
// Visible/Enabled/PickChildrenOnly gate rendering and input on a form; Variants
// hold a button's state layers + reactions; Reaction is the click handler name.
[[nodiscard]] bool isMandatoryField(const QString& name) {
    static const QSet<QString> kMandatory = {
        QStringLiteral("Visible"), QStringLiteral("Enabled"),
        QStringLiteral("PickChildrenOnly"), QStringLiteral("Variants"),
        QStringLiteral("Reaction")};
    return kMandatory.contains(name);
}

// The slash-joined member path of a display-tree row — the same join
// annotateInherited() uses to match rows across node trees (keep the two
// conventions in lockstep). Addresses the row on any rebuilt tree.
[[nodiscard]] QString pathOf(const reflect::PropertyNode& node) {
    QString path;
    for (const auto* n = &node; n != nullptr; n = n->parent)
        path.prepend(u'/' + n->name);
    return path;
}

// Descend a node tree matching one path segment per level; nullptr on a miss.
[[nodiscard]] reflect::PropertyNode*
findAtPath(const std::vector<std::unique_ptr<reflect::PropertyNode>>& roots, const QString& path) {
    const auto* level = &roots;
    reflect::PropertyNode* found = nullptr;
    for (const QString& segment : path.split(u'/', Qt::SkipEmptyParts)) {
        const auto it = std::ranges::find(*level, segment,
                                          [](const auto& n) { return n->name; });
        if (it == level->end())
            return nullptr;
        found = it->get();
        level = &found->children;
    }
    return found;
}

// Undo commands address their row by (object, member path), NOT by model
// index: the addressing survives node-tree rebuilds and selection changes, so
// the stack stays live across both. The object pointer is registry-owned
// (io::Project / AddonDocument) and outlives the stack — every graph-replacing
// path (loadProject / openInMemoryRoot) clears the stack via setObject first.

// One scalar property edit; redo/undo re-apply the new/old text.
class SetPropertyCommand : public QUndoCommand {
public:
    SetPropertyCommand(PropertyModel* model, model::XdbObject* object, QString path,
                       const QString& name, QString oldText, QString newText)
        : m_model(model), m_object(object), m_path(std::move(path)), m_old(std::move(oldText)),
          m_new(std::move(newText)) {
        setText(PropertyModel::tr("edit %1").arg(name));
    }
    void redo() override { m_model->applyValueAt(m_object, m_path, m_new); }
    void undo() override { m_model->applyValueAt(m_object, m_path, m_old); }

private:
    PropertyModel* m_model;
    model::XdbObject* m_object;
    QString m_path;
    QString m_old;
    QString m_new;
};

// The same scalar edit on a whole multi-selection, as ONE undo step. Not N
// SetPropertyCommands under a macro: those go through applyValueAt, which
// retargets the inspector at whatever object they name -- N of them in a row
// would leave the inspector on the last peer instead of the primary.
class SetPropertyOnManyCommand : public QUndoCommand {
public:
    SetPropertyOnManyCommand(PropertyModel* model, QList<model::XdbObject*> objects, QString path,
                             const QString& name, QStringList oldTexts, const QString& newText)
        : m_model(model), m_objects(std::move(objects)), m_path(std::move(path)),
          m_old(std::move(oldTexts)), m_new(m_objects.size(), newText) {
        setText(PropertyModel::tr("edit %1 on %n object(s)", nullptr,
                                  static_cast<int>(m_objects.size()))
                    .arg(name));
    }
    void redo() override { m_model->applyValuesOn(m_objects, m_path, m_new); }
    void undo() override { m_model->applyValuesOn(m_objects, m_path, m_old); }

private:
    PropertyModel* m_model;
    QList<model::XdbObject*> m_objects;
    QString m_path;
    QStringList m_old; // each object's own former value
    QStringList m_new; // the one new value, repeated
};

// One Ref re-point; redo/undo swap the new/old (object, href).
class SetRefCommand : public QUndoCommand {
public:
    SetRefCommand(PropertyModel* model, model::XdbObject* object, QString path, const QString& name,
                  model::XdbObject* oldObj, QString oldHref, model::XdbObject* newObj,
                  QString newHref)
        : m_model(model), m_object(object), m_path(std::move(path)), m_oldObj(oldObj),
          m_oldHref(std::move(oldHref)), m_newObj(newObj), m_newHref(std::move(newHref)) {
        setText(PropertyModel::tr("set %1").arg(name));
    }
    void redo() override { m_model->applyRefTargetAt(m_object, m_path, m_newObj, m_newHref); }
    void undo() override { m_model->applyRefTargetAt(m_object, m_path, m_oldObj, m_oldHref); }

private:
    PropertyModel* m_model;
    model::XdbObject* m_object;
    QString m_path;
    model::XdbObject* m_oldObj;
    QString m_oldHref;
    model::XdbObject* m_newObj;
    QString m_newHref;
};

// One collection edit (add/remove/reorder/add-from-file); redo/undo restore
// whole-vector snapshots through closures that point at the graph data, so
// they stay valid across the model rebuilds these edits trigger. refreshFor
// retargets the inspector when the edited object is no longer the shown one.
class VectorEditCommand : public QUndoCommand {
public:
    VectorEditCommand(PropertyModel* model, model::XdbObject* object, const QString& name,
                      std::function<void(const std::any&)> restore, std::any before,
                      std::any after)
        : m_model(model), m_object(object), m_restore(std::move(restore)),
          m_before(std::move(before)), m_after(std::move(after)) {
        setText(PropertyModel::tr("edit %1 items").arg(name));
    }
    void redo() override {
        m_restore(m_after);
        m_model->refreshFor(m_object);
    }
    void undo() override {
        m_restore(m_before);
        m_model->refreshFor(m_object);
    }

private:
    PropertyModel* m_model;
    model::XdbObject* m_object;
    std::function<void(const std::any&)> m_restore;
    std::any m_before;
    std::any m_after;
};

// A readable label for a candidate object: its file path, else its type.
QString objectLabel(const model::XdbObject* obj) {
    if (obj == nullptr)
        return PropertyModel::tr("(none)");
    if (!obj->file.empty())
        return QString::fromStdString(obj->file);
    const auto t = obj->xdbType();
    return QStringLiteral("<%1>").arg(QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size())));
}

// Visit the root and every object reachable through child references, once each.
void forEachObject(model::XdbObject* root, const std::function<void(model::XdbObject*)>& visit) {
    std::unordered_set<model::XdbObject*> seen;
    const auto rec = [&](this auto&& self, model::XdbObject* o) -> void {
        if (o == nullptr || !seen.insert(o).second)
            return;
        visit(o);
        o->collectChildren([&](const QString&, model::XdbObject* child) { self(child); });
    };
    rec(root);
}

} // namespace

PropertyModel::PropertyModel(QObject* parent)
    : QAbstractItemModel(parent), m_undo(new QUndoStack(this)) {
    // Name→id registration for the retargeted() payload, so QSignalSpy and
    // queued delivery can clone it (the LspClient pattern).
    qRegisterMetaType<model::XdbObject*>();
}

void PropertyModel::setObject(model::XdbObject* object) {
    m_object = object;
    m_peers.clear(); // a new primary is a new selection; the window re-supplies peers
    rebuildNodes();
    m_undo->clear(); // the old nodes (and any commands referencing them) are gone
}

void PropertyModel::refresh() {
    // Rebuild after an out-of-band graph edit. Unlike setObject this keeps the
    // undo stack -- the collection commands restore snapshots through closures
    // into the graph itself, so they survive the node-tree rebuild.
    rebuildNodes();
}

void PropertyModel::switchObject(model::XdbObject* object) {
    // Like setObject but KEEPS the undo stack: selection changes and command
    // redo/undo move the inspector without losing history. Property commands
    // address rows by (object, member path), so they re-resolve on the fresh
    // node tree instead of going inert.
    m_object = object;
    m_peers.clear(); // ditto: peers belong to the selection this replaces
    rebuildNodes();
}

void PropertyModel::retargetTo(model::XdbObject* object) {
    switchObject(object);
    emit retargeted(object);
}

PropertyModel::PropertyNode* PropertyModel::nodeAtPath(const QString& path) const {
    return findAtPath(m_roots, path);
}

void PropertyModel::applyValueAt(model::XdbObject* object, const QString& path,
                                 const QString& value) {
    if (object != m_object)
        retargetTo(object);
    if (const PropertyNode* node = nodeAtPath(path); node != nullptr) {
        applyValue(createIndex(node->row, 1, node), value);
        return;
    }
    // The row is pruned from the display tree (hide-empty): apply through a
    // fresh full node tree (its setters point into the graph), then rebuild so
    // the now-set row appears.
    if (object == nullptr)
        return;
    const auto full = object->propertyNodes();
    if (const PropertyNode* node = findAtPath(full, path);
        node != nullptr && node->setter && node->setter(value))
        rebuildNodes();
}

void PropertyModel::applyRefTargetAt(model::XdbObject* object, const QString& path,
                                     model::XdbObject* target, const QString& href) {
    if (object != m_object)
        retargetTo(object);
    if (const PropertyNode* node = nodeAtPath(path); node != nullptr) {
        applyRefTarget(createIndex(node->row, 1, node), target, href);
        return;
    }
    if (object == nullptr)
        return;
    const auto full = object->propertyNodes();
    if (const PropertyNode* node = findAtPath(full, path); node != nullptr && node->refSet) {
        node->refSet(target, href.toStdString());
        rebuildNodes();
    }
}

void PropertyModel::refreshFor(model::XdbObject* object) {
    if (object != m_object)
        retargetTo(object); // switchObject rebuilds the tree
    else
        rebuildNodes();
}

void PropertyModel::rebuildNodes() {
    beginResetModel();
    m_roots = m_object ? m_object->propertyNodes()
                       : std::vector<std::unique_ptr<PropertyNode>>{};
    annotateInherited();
    if (m_hideEmpty) { // drop default/null properties, then re-row the survivors
        // The answer ("was anything kept?") is for a parent deciding whether
        // to keep ITSELF; the roots have none, and an empty tree is a tree.
        static_cast<void>(reflect::pruneEmpty(m_roots));
        reflect::linkTree(m_roots, nullptr);
    }
    rebuildPeerNodes();
    pruneToCommonRows();
    endResetModel();
}

void PropertyModel::rebuildPeerNodes() {
    m_peerRoots.clear();
    m_peerRoots.reserve(static_cast<std::size_t>(m_peers.size()));
    for (model::XdbObject* peer : m_peers)
        m_peerRoots.push_back(peer != nullptr ? peer->propertyNodes()
                                              : std::vector<std::unique_ptr<PropertyNode>>{});
}

void PropertyModel::pruneToCommonRows() {
    if (m_peers.isEmpty())
        return;
    // A row survives when every peer has the same member path -- a widget and
    // a button share Placement and Visible but not Variants, and offering
    // Variants over a mixed selection would offer an edit that reached one
    // object out of five.
    const auto prune = [&](this auto&& self,
                           std::vector<std::unique_ptr<PropertyNode>>& nodes) -> void {
        std::erase_if(nodes, [&](const std::unique_ptr<PropertyNode>& n) {
            const QString path = pathOf(*n);
            return std::ranges::any_of(
                m_peerRoots, [&](const auto& roots) { return findAtPath(roots, path) == nullptr; });
        });
        for (auto& n : nodes)
            self(n->children);
    };
    prune(m_roots);
    reflect::linkTree(m_roots, nullptr); // rows renumbered after the removals

    // Mark the rows the selection disagrees about, once per rebuild rather
    // than per repaint: data() is called for every visible cell on every paint,
    // and resolving a path through N peer trees there would put a string split
    // and N tree walks into the paint loop.
    const auto annotate = [&](this auto&& self,
                              std::vector<std::unique_ptr<PropertyNode>>& nodes) -> void {
        for (auto& n : nodes) {
            const QString path = pathOf(*n);
            n->differsAcrossSelection = std::ranges::any_of(m_peerRoots, [&](const auto& roots) {
                const PropertyNode* peer = findAtPath(roots, path);
                return peer != nullptr && peer->value != n->value;
            });
            self(n->children);
        }
    };
    annotate(m_roots);
}

QStringList PropertyModel::valuesAtPath(const QString& path) const {
    QStringList out;
    if (const PropertyNode* own = findAtPath(m_roots, path); own != nullptr)
        out << own->value;
    for (const auto& roots : m_peerRoots)
        if (const PropertyNode* n = findAtPath(roots, path); n != nullptr)
            out << n->value;
    return out;
}

QString PropertyModel::differingPlaceholder() {
    return tr("⟨differs⟩");
}

void PropertyModel::setPeers(const QList<model::XdbObject*>& peers) {
    QList<model::XdbObject*> cleaned;
    for (model::XdbObject* peer : peers)
        if (peer != nullptr && peer != m_object && !cleaned.contains(peer))
            cleaned.push_back(peer);
    if (cleaned == m_peers)
        return;
    m_peers = std::move(cleaned);
    rebuildNodes(); // the shown rows and their agreement both change
}

void PropertyModel::applyValuesOn(const QList<model::XdbObject*>& objects, const QString& path,
                                  const QStringList& values) {
    // Straight through each object's own node tree, so no object here becomes
    // "the inspected one" on the way. The inspected object's display tree is
    // rebuilt afterwards, once, rather than per write.
    for (qsizetype i = 0; i < objects.size() && i < values.size(); ++i) {
        model::XdbObject* object = objects.at(i);
        if (object == nullptr)
            continue;
        const auto full = object->propertyNodes();
        if (const PropertyNode* node = findAtPath(full, path); node != nullptr && node->setter)
            static_cast<void>(node->setter(values.at(i))); // a rejected value leaves the old one
    }
    rebuildNodes();
}

// For a widget with a prototype: any unset scalar row whose property path the
// prototype chain defines shows the inherited value (greyed italic in data()).
// The row also stops counting as "empty" so the hide-empty filter keeps it.
void PropertyModel::annotateInherited() {
    const auto* w = dynamic_cast<const model::Widget*>(m_object);
    if (w == nullptr || render::prototypeOf(*w) == nullptr)
        return;

    // Nearest prototype wins: first writer of a path keeps it.
    QHash<QString, QString> protoValues;
    const auto collect = [&](this auto&& self,
                             const std::vector<std::unique_ptr<PropertyNode>>& nodes,
                             const QString& prefix) -> void {
        for (const auto& n : nodes) {
            const QString path = prefix + u'/' + n->name;
            if (n->children.empty() && !n->empty && !n->value.isEmpty() &&
                !protoValues.contains(path))
                protoValues.insert(path, n->value);
            self(n->children, path);
        }
    };
    for (const model::Widget* p = render::prototypeOf(*w); p != nullptr;
         p = render::prototypeOf(*p)) {
        // propertyNodes() only reads here; the temporary node tree is discarded.
        // The prototype chain is const-in, the objects behind it are the
        // document's own and mutable (см. docs/guideline-exceptions.md#5).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const auto nodes = const_cast<model::Widget*>(p)->propertyNodes();
        collect(nodes, QString());
    }
    if (protoValues.isEmpty())
        return;

    const auto annotate = [&](this auto&& self, std::vector<std::unique_ptr<PropertyNode>>& nodes,
                              const QString& prefix) -> void {
        for (auto& n : nodes) {
            const QString path = prefix + u'/' + n->name;
            if (n->children.empty() && n->value.isEmpty()) {
                if (const auto it = protoValues.constFind(path); it != protoValues.constEnd()) {
                    n->inheritedValue = *it;
                    n->empty = false;
                }
            }
            self(n->children, path);
        }
    };
    annotate(m_roots, QString());
}

void PropertyModel::setRoot(model::XdbObject* root) {
    m_root = root;
}

void PropertyModel::setHideEmpty(bool on) {
    if (m_hideEmpty == on)
        return;
    m_hideEmpty = on;
    refresh(); // rebuild with / without the empty nodes; same object, stack kept
}

PropertyModel::PropertyNode* PropertyModel::nodeFor(const QModelIndex& index) const {
    return index.isValid() ? static_cast<PropertyNode*>(index.internalPointer()) : nullptr;
}

QModelIndex PropertyModel::index(int row, int column, const QModelIndex& parent) const {
    if (!hasIndex(row, column, parent))
        return {};
    const auto& siblings = parent.isValid() ? nodeFor(parent)->children : m_roots;
    if (row < 0 || std::cmp_greater_equal(row, siblings.size()))
        return {};
    // The line above is the bound: `row` is inside `siblings`.
    return createIndex(row, column,
                       std::span{siblings}.subspan(static_cast<std::size_t>(row)).front().get());
}

QModelIndex PropertyModel::parent(const QModelIndex& child) const {
    const PropertyNode* node = nodeFor(child);
    if (node == nullptr || node->parent == nullptr)
        return {};
    return createIndex(node->parent->row, 0, node->parent);
}

int PropertyModel::rowCount(const QModelIndex& parent) const {
    if (parent.column() > 0)
        return 0;
    return static_cast<int>(parent.isValid() ? nodeFor(parent)->children.size() : m_roots.size());
}

int PropertyModel::columnCount(const QModelIndex&) const {
    return 2;
}

QVariant PropertyModel::data(const QModelIndex& index, int role) const {
    const PropertyNode* node = nodeFor(index);
    if (node == nullptr)
        return {};
    if (std::cmp_equal(role, std::to_underlying(Roles::EnumValues)))
        return index.column() == 1 ? node->enumValues : QStringList{};
    // A row whose local value is unset shows the prototype-resolved value,
    // greyed and italic so overrides read differently from inheritance.
    const bool inherited =
        index.column() == 1 && node->value.isEmpty() && !node->inheritedValue.isEmpty();
    if (role == Qt::ToolTipRole) {
        if (inherited)
            return tr("Inherited from the prototype");
        // Official Allods docs for the field, when the embedded API database
        // knows it; the raw C++ member type otherwise.
        if (const auto* fd = io::ApiDocs::instance().fieldDoc(node->ownerType, node->name);
            fd != nullptr) {
            QString tip = QStringLiteral("<p><b>%1</b>%2 — %3</p>")
                              .arg(node->name.toHtmlEscaped(),
                                   fd->sig.isEmpty()
                                       ? QString()
                                       : QStringLiteral(": %1").arg(fd->sig.toHtmlEscaped()),
                                   fd->doc.toHtmlEscaped());
            if (!fd->values.isEmpty()) {
                constexpr qsizetype kMaxListed = 8;
                QStringList vals;
                for (const QString& v : fd->values.mid(0, kMaxListed))
                    vals << v.toHtmlEscaped();
                if (fd->values.size() > kMaxListed)
                    vals << QStringLiteral("…");
                tip += QStringLiteral("<p>%1</p>").arg(vals.join(QStringLiteral("<br>")));
            }
            tip += QStringLiteral("<p><i>%1 · F1</i></p>").arg(node->typeName.toHtmlEscaped());
            return tip;
        }
        return node->typeName.isEmpty() ? QVariant() : QVariant(node->typeName);
    }
    if (role == Qt::ForegroundRole) {
        if (inherited)
            return QColor(Qt::gray);
        // The positive counterpart of the inherited grey: an optional field
        // carrying its OWN value is explicitly set — its name reads accented,
        // so overrides stand out from defaults at a glance.
        if (index.column() == 0 && node->optionalLike && !node->value.isEmpty())
            return QColor(70, 140, 220);
        return {};
    }
    if (role == Qt::FontRole) {
        QFont f;
        bool styled = false;
        if (inherited) { // prototype-resolved value: italic
            f.setItalic(true);
            styled = true;
        }
        if (isMandatoryField(node->name)) { // must-set field: bold
            f.setBold(true);
            styled = true;
        }
        return styled ? QVariant(f) : QVariant{};
    }
    if (role == Qt::DisplayRole && inherited)
        return node->inheritedValue;
    // A small colour swatch next to a packed-colour value.
    if (role == Qt::DecorationRole) {
        if (index.column() == 1 && node->color && !node->value.isEmpty()) {
            const auto [a, r, g, b] = reflect::parseArgb(node->value.toStdString());
            return QColor(r, g, b, a);
        }
        return {};
    }
    if (role != Qt::DisplayRole && role != Qt::EditRole)
        return {};
    if (index.column() == 0)
        return node->name;
    // A row the selection disagrees about shows that it disagrees, and hands
    // the editor an EMPTY string rather than one object's value: opening the
    // editor must not silently propose the primary's value as everybody's.
    if (node->differsAcrossSelection)
        return role == Qt::DisplayRole ? differingPlaceholder() : QString();
    return node->value;
}

QVariant PropertyModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
        return {};
    return section == 0 ? tr("Property") : tr("Value");
}

void PropertyModel::setEditPolicy(EditPolicy policy) {
    if (m_editPolicy == policy)
        return;
    m_editPolicy = policy;
    // Every row's editability changed at once, and flags() is not something a
    // view re-reads on its own: a full reset is the honest way to say so.
    beginResetModel();
    endResetModel();
}

bool PropertyModel::editableObject() const {
    return m_editPolicy == EditPolicy::Editable && m_object != nullptr && !m_object->isIngame;
}

bool PropertyModel::editableCollection() const {
    // A snapshot stores a closure over exactly one document-owned vector.
    return editableObject() && m_peers.isEmpty();
}

Qt::ItemFlags PropertyModel::flags(const QModelIndex& index) const {
    if (!index.isValid())
        return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    const PropertyNode* node = nodeFor(index);
    // A game resource is shown but not edited: it belongs to the client, and a
    // save skips it, so an edit here would look accepted and vanish.
    if (index.column() == 1 && editableObject() && node != nullptr && node->editable &&
        node->setter)
        f |= Qt::ItemIsEditable;
    // Over a multi-selection only plain scalars are editable. A Ref carries an
    // href resolved against ONE object's directory, and a collection edit is
    // recorded as a whole-vector snapshot of ONE object -- neither has a
    // meaning that survives being applied to five objects at once, and there
    // is no "common value" to show for them either. They stay readable.
    if (!m_peers.isEmpty() && node != nullptr && (node->refSet || node->vectorAdd))
        f &= ~Qt::ItemIsEditable;
    return f;
}

bool PropertyModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (Tasks::writing())
        return false;
    if (role != Qt::EditRole || index.column() != 1)
        return false;
    if (!editableObject())
        return false; // read-only: see flags()
    const PropertyNode* node = nodeFor(index);
    if (node == nullptr)
        return false;

    // A Ref leaf receives the chosen object as a pointer from the combo delegate,
    // not text (carried type-safely via the registered metatype).
    if (node->refSet) {
        auto* newObj = value.value<model::XdbObject*>();
        const auto [oldObj, oldHrefStd] = node->refGet ? node->refGet()
                                                       : std::pair<model::XdbObject*, std::string>{};
        if (newObj == oldObj)
            return true;
        const QString oldHref = QString::fromStdString(oldHrefStd);
        const QString newHref = newObj ? QString::fromStdString(newObj->file) : QString();
        m_undo->push(new SetRefCommand(this, m_object, pathOf(*node), node->name, oldObj, oldHref,
                                       newObj, newHref));
        return true;
    }

    if (!node->setter)
        return false;
    const QString newText = value.toString();
    const QString path = pathOf(*node);
    if (!m_peers.isEmpty()) {
        // One value onto the whole selection, one undo step. The "no-op edit"
        // shortcut below must NOT be taken here: the primary may already hold
        // this value while the peers do not, and that edit is the whole point.
        QList<model::XdbObject*> objects{m_object};
        objects.append(m_peers);
        const QStringList olds = valuesAtPath(path);
        if (olds.size() != objects.size())
            return false; // the row is not shared after all -- refuse rather than half-write
        if (std::ranges::all_of(olds, [&](const QString& v) { return v == newText; }))
            return true;
        m_undo->push(new SetPropertyOnManyCommand(this, objects, path, node->name, olds, newText));
        return true;
    }
    if (newText == node->value)
        return true; // no-op edit, no undo entry
    // The command's redo() applies the value; pushing runs it immediately.
    m_undo->push(new SetPropertyCommand(this, m_object, path, node->name, node->value, newText));
    return true;
}

void PropertyModel::applyValue(const QModelIndex& index, const QString& value) {
    PropertyNode* node = nodeFor(index);
    if (node == nullptr || !node->setter)
        return;
    if (!node->setter(value))
        return;
    node->value = value;
    emit dataChanged(index, index, {Qt::DisplayRole, Qt::EditRole, Qt::DecorationRole});
    syncColorRelatives(index, node);
}

void PropertyModel::syncColorRelatives(const QModelIndex&, PropertyNode* node) {
    // The packed-colour row was edited -> refresh its A/R/G/B children.
    if (node->color) {
        const std::array<int, 4> c = reflect::parseArgb(node->value.toStdString());
        for (auto& child : node->children) {
            if (child->row < 0 || child->row >= 4)
                continue;
            // `row` was just clamped to [0, 4), the width of the ARGB array.
            child->value =
                QString::number(std::span{c}.subspan(static_cast<std::size_t>(child->row)).front());
            const QModelIndex ci = createIndex(child->row, 1, child.get());
            emit dataChanged(ci, ci, {Qt::DisplayRole, Qt::EditRole});
        }
        return;
    }
    // An A/R/G/B child was edited -> repack the parent row (value + swatch).
    PropertyNode* parent = node->parent;
    if (parent != nullptr && parent->color) {
        std::array<int, 4> c{255, 255, 255, 255};
        for (auto& child : parent->children)
            // The condition is the bound: `row` names one of the four channels.
            if (child->row >= 0 && child->row < 4)
                std::span{c}.subspan(static_cast<std::size_t>(child->row)).front() =
                    std::clamp(child->value.toInt(), 0, 255);
        parent->value = QString::fromStdString(reflect::formatArgb(c));
        const QModelIndex pi = createIndex(parent->row, 1, parent);
        emit dataChanged(pi, pi, {Qt::DisplayRole, Qt::EditRole, Qt::DecorationRole});
    }
}

void PropertyModel::applyRefTarget(const QModelIndex& index, model::XdbObject* object,
                                   const QString& href) {
    PropertyNode* node = nodeFor(index);
    if (node == nullptr || !node->refSet)
        return;
    node->refSet(object, href.toStdString());
    node->value = object != nullptr ? objectLabel(object) : href;
    emit dataChanged(index, index, {Qt::DisplayRole, Qt::EditRole});
}

bool PropertyModel::isRefLeaf(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return node != nullptr && static_cast<bool>(node->refSet);
}

model::XdbObject* PropertyModel::refTargetOf(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return (node != nullptr && node->refGet) ? node->refGet().first : nullptr;
}

bool PropertyModel::isColorLeaf(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return node != nullptr && node->color && node->editable && static_cast<bool>(node->setter);
}

bool PropertyModel::isFileRefLeaf(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return node != nullptr && node->fileRef && static_cast<bool>(node->setter);
}

QString PropertyModel::objectDir() const {
    return m_object != nullptr ? io::toQString(m_object->directory) : QString();
}

PropertyModel::FieldKey PropertyModel::fieldKeyAt(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return node != nullptr ? FieldKey{.ownerType = node->ownerType, .name = node->name}
                           : FieldKey{};
}

void PropertyModel::setLoader(std::function<model::XdbObject*(const QString&)> loader) {
    m_loader = std::move(loader);
}

model::XdbObject* PropertyModel::loadFile(const QString& file) const {
    return m_loader ? m_loader(file) : nullptr;
}

bool PropertyModel::canAddRefFromFile(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return editableCollection() && node != nullptr && static_cast<bool>(node->vectorAddRef) &&
           static_cast<bool>(m_loader);
}

bool PropertyModel::canAddTextRefFromFile(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return editableCollection() && node != nullptr && static_cast<bool>(node->vectorAddTextRef);
}

void PropertyModel::addRefFromObject(const QModelIndex& index, model::XdbObject* object) {
    PropertyNode* node = nodeFor(index);
    if (node == nullptr || !node->vectorAddRef || object == nullptr)
        return;
    pushVectorEdit(node, [&] { node->vectorAddRef(object); });
}

void PropertyModel::addTextRefFromFile(const QModelIndex& index, const QString& fullPath) {
    PropertyNode* node = nodeFor(index);
    if (node == nullptr || !node->vectorAddTextRef || fullPath.isEmpty())
        return;
    pushVectorEdit(node,
                   [&] { node->vectorAddTextRef(io::toPath(fullPath)); });
}

bool PropertyModel::isResettableLeaf(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return editableObject() && node != nullptr && node->optionalLike && node->editable &&
           static_cast<bool>(node->setter) && !node->value.isEmpty();
}

bool PropertyModel::canAddItem(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return editableCollection() && node != nullptr && static_cast<bool>(node->vectorAdd);
}

bool PropertyModel::isVectorElement(const QModelIndex& index) const {
    const PropertyNode* node = nodeFor(index);
    return editableCollection() && node != nullptr && node->parent != nullptr &&
           static_cast<bool>(node->parent->vectorRemove);
}

void PropertyModel::addVectorItem(const QModelIndex& index) {
    PropertyNode* node = nodeFor(index);
    if (node == nullptr || !node->vectorAdd)
        return;
    pushVectorEdit(node, [&] { node->vectorAdd(); });
}

void PropertyModel::removeVectorItem(const QModelIndex& index) {
    PropertyNode* node = nodeFor(index);
    if (node == nullptr || node->parent == nullptr || !node->parent->vectorRemove)
        return;
    pushVectorEdit(node->parent, [&] { node->parent->vectorRemove(node->row); });
}

void PropertyModel::moveVectorItem(const QModelIndex& index, int direction) {
    PropertyNode* node = nodeFor(index);
    if (node == nullptr || node->parent == nullptr || !node->parent->vectorSwap)
        return;
    pushVectorEdit(node->parent,
                   [&] { node->parent->vectorSwap(node->row, node->row + direction); });
}

// Run a collection mutation and, when the vector supports snapshots, record it
// on the undo stack (before/after copies). Falls back to a plain non-undoable
// edit for element types that cannot be copied.
void PropertyModel::pushVectorEdit(PropertyNode* vectorNode, std::function_ref<void()> edit) {
    if (!editableCollection() || Tasks::writing())
        return;
    if (vectorNode->vectorSnapshot && vectorNode->vectorRestore) {
        std::any before = vectorNode->vectorSnapshot();
        edit();
        // push() runs redo(), which re-applies the after-snapshot (idempotent)
        // and rebuilds the node tree.
        m_undo->push(new VectorEditCommand(this, m_object, vectorNode->name,
                                           vectorNode->vectorRestore, std::move(before),
                                           vectorNode->vectorSnapshot()));
    } else {
        edit();
        refresh(); // indices/links changed -- rebuild the tree
        // A non-undoable graph edit: the stack can never report "clean" again
        // until the next save, or the [*] star would lie about this change.
        m_undo->resetClean();
    }
}

QList<PropertyModel::RefCandidate> PropertyModel::refCandidates(const QModelIndex& index) const {
    QList<RefCandidate> out{{.label = objectLabel(nullptr), .object = nullptr}};
    const PropertyNode* node = nodeFor(index);
    if (node == nullptr || node->refTypeName.isEmpty() || m_root == nullptr)
        return out;
    const std::string type = node->refTypeName.toStdString();
    forEachObject(m_root, [&](model::XdbObject* obj) {
        if (obj->isA(type))
            out.push_back({.label = objectLabel(obj), .object = obj});
    });
    // And the ones nothing references yet (the window knows which those are).
    if (m_candidateSource)
        for (model::XdbObject* const obj : m_candidateSource(node->refTypeName))
            if (obj != nullptr && obj->isA(type) &&
                !std::ranges::contains(out, obj, &RefCandidate::object))
                out.push_back({.label = objectLabel(obj), .object = obj});
    return out;
}

void PropertyModel::setCandidateSource(
    std::function<std::vector<model::XdbObject*>(const QString& refType)> source) {
    m_candidateSource = std::move(source);
}

} // namespace aoui::app
