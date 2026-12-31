#include "app/ObjectTreePanel.h"

#include <algorithm>
#include <memory>
#include <unordered_set>

#include <QAbstractItemView>
#include <QAction>
#include <QColor>
#include <QDropEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QSettings>
#include <QString>
#include <QToolButton>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include "app/TreeIcons.h"
#include "base/fs_util.h"
#include "model/ref.h"
#include "model/widget.h"
#include "model/xdb_object.h"
#include "render/inherit.h"

namespace aoui::app {

void DraggableTree::dropEvent(QDropEvent* event) {
    QTreeWidgetItem* dragged = selectedItems().value(0);
    QTreeWidgetItem* target = itemAt(event->position().toPoint());
    DropWhere where = DropWhere::Viewport;
    switch (dropIndicatorPosition()) { // protected enum -- reachable from this subclass
        case OnItem: where = DropWhere::On; break;
        case AboveItem: where = DropWhere::Above; break;
        case BelowItem: where = DropWhere::Below; break;
        case OnViewport: where = DropWhere::Viewport; break;
    }
    // Do not let the view move rows: report the drop and let the model rebuild.
    // IgnoreAction also stops the drag source from auto-removing the moved row.
    event->setDropAction(Qt::IgnoreAction);
    event->accept();
    if (dragged != nullptr)
        emit moveRequested(dragged, target, static_cast<int>(where));
}

namespace {

QString typeName(const model::XdbObject& obj) {
    const auto sv = obj.xdbType();
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] QString widgetName(const model::Widget& widget) {
    return widget.Name.empty() ? typeName(widget) : QString::fromStdString(widget.Name);
}

// Does this object derive from a prototype (has a Prototype link)?
bool derivesFromPrototype(const model::XdbObject& obj) {
    return obj.Header.Prototype.target != nullptr || !obj.Header.Prototype.href.empty();
}

bool isPrototypeDefinition(const model::XdbObject& obj) {
    return obj.Header.isPrototype.value_or(false);
}

// Extra icon columns after the label: the editor-only visibility / lock flags.
constexpr int kEyeColumn = 1;
constexpr int kLockColumn = 2;
constexpr int kFlagColumnWidth = 24;
constexpr int kNoteMargin = 4; // around the strip above the rows
// The row's XDB class, stashed on the row for the class filter.
constexpr int kTypeRole = Qt::UserRole + 1;

// Hand-painted 16×16 glyphs (Qt ships no eye/padlock icons). The "off" state
// paints dim so an untouched tree stays visually quiet.
QIcon eyeIcon(bool visible, const QPalette& pal) {
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QColor c = pal.color(QPalette::Text);
    if (!visible)
        c = pal.color(QPalette::PlaceholderText);
    p.setPen(QPen(c, 1.4));
    p.drawArc(QRectF(2, 4, 12, 8), 0, 180 * 16);   // upper lid
    p.drawArc(QRectF(2, 4, 12, 8), 0, -180 * 16);  // lower lid
    if (visible) {
        p.setBrush(c);
        p.drawEllipse(QPointF(8, 8), 2.2, 2.2); // pupil
    } else {
        p.drawLine(QPointF(3, 13), QPointF(13, 3)); // struck through
    }
    return {pm};
}

QIcon lockIcon(bool locked, const QPalette& pal) {
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c =
        locked ? pal.color(QPalette::Text) : pal.color(QPalette::PlaceholderText);
    p.setPen(QPen(c, 1.4));
    if (locked) {
        p.setBrush(c);
        p.drawRect(QRectF(4, 8, 8, 6));            // body
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(5, 3, 6, 8), 0, 180 * 16); // closed shackle
    } else {
        p.drawRect(QRectF(4, 8, 8, 6));
        p.drawArc(QRectF(7, 2, 6, 8), 20 * 16, 150 * 16); // open shackle
    }
    return {pm};
}

} // namespace

ObjectTreePanel::ObjectTreePanel(QWidget* parent)
    : QWidget(parent), m_tree(new DraggableTree), m_search(new QLineEdit),
      m_typeFilter(new QToolButton(this)), m_note(new QLabel(this)) {
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("Objects"), QString(), QString()});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(kEyeColumn, QHeaderView::Fixed);
    m_tree->header()->setSectionResizeMode(kLockColumn, QHeaderView::Fixed);
    m_tree->setColumnWidth(kEyeColumn, kFlagColumnWidth);
    m_tree->setColumnWidth(kLockColumn, kFlagColumnWidth);
    connect(m_tree, &QTreeWidget::itemClicked, this,
            [this](QTreeWidgetItem* item, int column) {
                if (column == kEyeColumn || column == kLockColumn)
                    toggleFlag(item, column);
            });
    // Drag a direct child widget to reparent / reorder it (own widgets accept
    // drops; the model, not the view, performs the move).
    m_tree->setDragEnabled(true);
    m_tree->setAcceptDrops(true);
    m_tree->setDragDropMode(QAbstractItemView::InternalMove);
    m_tree->setDefaultDropAction(Qt::MoveAction);
    m_tree->setDropIndicatorShown(true);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this,
            [this] { emit objectSelected(currentObject()); });
    connect(m_tree, &DraggableTree::moveRequested, this, &ObjectTreePanel::onMoveRequested);
    // Right click: the window builds the menu (the actions are its own); the
    // tree only says where and on what.
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        emit contextMenuRequested(m_tree->viewport()->mapToGlobal(pos),
                                  m_itemObjects.value(m_tree->itemAt(pos), nullptr));
    });
    // Search field above the tree: filters rows by the visible label (name+type),
    // keeping ancestors of matches visible and expanded.
    m_search->setPlaceholderText(tr("Filter by name or type… (Ctrl+F)"));
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& t) { applyFilter(t); });
    // Beside it, the class filter: the classes present in THIS document, each
    // one switchable off (scxmleditor's setVisibleTags). On a form that is
    // mostly layers and masks, switching those off is what makes the widget
    // skeleton readable at all.
    m_typeFilter->setPopupMode(QToolButton::InstantPopup);
    m_typeFilter->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_typeFilter->setMenu(new QMenu(m_typeFilter));
    m_typeFilter->setToolTip(tr("Which widget classes the tree shows"));
    rebuildTypeMenu();
    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(2);
    top->addWidget(m_search, 1);
    top->addWidget(m_typeFilter);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addLayout(top);
    m_note->setWordWrap(true);
    m_note->setContentsMargins(kNoteMargin, kNoteMargin, kNoteMargin, kNoteMargin);
    connect(m_note, &QLabel::linkActivated, this, [this] { clearFilters(); });
    layout->addWidget(m_note);
    layout->addWidget(m_tree, 1);
    showFilterNote(0);
}

void ObjectTreePanel::setEditPolicy(EditPolicy policy) {
    // Only the rearranging goes away. The eye and the padlock stay live during
    // a run on purpose: hiding a widget to see what is under it is exactly what
    // the tree is for while something is running.
    const bool editable = policy == EditPolicy::Editable;
    m_tree->setDragEnabled(editable);
    m_tree->setDragDropMode(editable ? QAbstractItemView::InternalMove
                                     : QAbstractItemView::NoDragDrop);
}

void ObjectTreePanel::rebuild(model::XdbObject* root) {
    // The maps go first: if clearing the view surfaces any selection-model
    // activity, its slots must resolve items to nullptr — never to a pointer
    // into the old (possibly already destroyed) graph.
    m_itemObjects.clear();
    m_objectItems.clear();
    m_parentOf.clear();
    m_flagSuffixes.clear();
    m_typesPresent.clear();
    m_tree->clear();
    if (root == nullptr) {
        rebuildTypeMenu(); // an empty document offers no classes to filter by
        return;
    }

    // Build the subtree detached. Publishing thousands of separate insert and
    // data-change signals stalls the view when switching to the client HUD.
    auto top = std::make_unique<QTreeWidgetItem>();
    std::unordered_set<model::XdbObject*> visited;
    // direct: reached through Children (vs a sub-object / inherited property,
    // shown in [brackets] + italic); protoChild: sourced from a prototype (green).
    const auto add = [&](this auto&& self, QTreeWidgetItem* parentItem, model::XdbObject* obj,
                         const QString& label, bool direct, bool protoChild) -> void {
        const QString type = typeName(*obj);
        const QString text = direct ? QStringLiteral("%1 — %2").arg(label, type)
                                    : QStringLiteral("[%1] — %2").arg(label, type);
        auto* item = parentItem ? new QTreeWidgetItem(parentItem) : top.get();
        item->setText(0, text);

        item->setIcon(0, iconForType(type));
        // The row's class, kept on the row: the class filter asks every row for
        // it on every keystroke, and re-deriving it from the object would be a
        // map lookup plus a dynamic_cast ladder each time.
        item->setData(0, kTypeRole, type);
        m_typesPresent.insert(type);
        QFont font = item->font(0);
        if (derivesFromPrototype(*obj) || isPrototypeDefinition(*obj))
            font.setBold(true); // prototype-based / prototype definition
        if (!direct)
            font.setItalic(true);
        item->setFont(0, font);
        if (protoChild)
            item->setForeground(0, QColor(60, 170, 60)); // green: inherited from a prototype
        if (obj->isIngame)
            item->setForeground(0, QColor(150, 150, 150)); // grey: the game's, read-only

        // Only the addon's own direct-child widgets take part in drag reparenting;
        // the root can be a drop target but is never itself dragged. Inherited /
        // sub-object rows carry neither flag, so the native drop indicator stays
        // off them -- and neither do the game's own resources, which are here to
        // be looked at, not moved.
        const bool ownWidget =
            direct && !obj->isIngame && dynamic_cast<model::Widget*>(obj) != nullptr;
        Qt::ItemFlags flags = item->flags();
        flags.setFlag(Qt::ItemIsDragEnabled, ownWidget && parentItem != nullptr);
        flags.setFlag(Qt::ItemIsDropEnabled, ownWidget);
        item->setFlags(flags);
        if (ownWidget)
            applyFlagIcons(item, obj); // the eye / padlock columns

        m_itemObjects.insert(item, obj);
        if (!m_objectItems.contains(obj))
            m_objectItems.insert(obj, item); // first occurrence is the canonical item
        if (!visited.insert(obj).second)
            return; // already expanded elsewhere -- avoid cycles / duplication

        if (const auto* widget = dynamic_cast<model::Widget*>(obj)) {
            // Effective children: own + sub-objects + inherited-from-prototype,
            // in Priority order (mirrors the C# Item tree).
            const auto children = render::effectiveChildren(*widget);
            QHash<QString, int> counts;
            for (const auto& child : children)
                ++counts[widgetName(*child.widget)];
            int position = 0;
            for (const render::EffectiveChild& ch : children) {
                ++position;
                // const_cast: the resolver is const-in, but these children belong
                // to the mutable graph rooted at root; the tree stores/edits
                // them as non-const. Safe -- the objects are not actually const
                // (см. docs/guideline-exceptions.md#5).
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                auto* cw = const_cast<model::Widget*>(ch.widget);
                const QString name = widgetName(*cw);
                if (!m_parentOf.contains(cw)) {
                    m_parentOf.insert(cw, obj);
                    // Keep the familiar name paths for unique siblings. For
                    // collisions use the XDB path so a reorder keeps the flag.
                    if (counts.value(name) > 1) {
                        const auto relative = cw->fullPath().lexically_relative(widget->directory);
                        const QString id =
                            cw->file.empty()
                                ? QString::number(position)
                                : io::toQString(relative.empty() ? cw->fullPath() : relative);
                        m_flagSuffixes.insert(
                            cw, u'#' + QString::fromLatin1(id.toUtf8().toPercentEncoding()));
                    }
                }
                self(item, cw, name, ch.direct, ch.prototypeChild);
            }
            // Non-widget object refs (layers, masks, sounds): kept as inspectable
            // leaves the way they were -- widgets already came from above.
            obj->collectChildren([&](const QString& childLabel, model::XdbObject* child) {
                if (dynamic_cast<model::Widget*>(child) != nullptr)
                    return;
                if (!m_parentOf.contains(child))
                    m_parentOf.insert(child, obj);
                self(item, child, childLabel, /*direct=*/false, /*prototypeChild=*/false);
            });
        } else {
            obj->collectChildren([&](const QString& childLabel, model::XdbObject* child) {
                if (!m_parentOf.contains(child))
                    m_parentOf.insert(child, obj);
                self(item, child, childLabel,
                     childLabel.startsWith(QStringLiteral("Children")), false);
            });
        }
    };
    add(nullptr, root, tr("root"), /*direct=*/true, /*prototypeChild=*/false);
    m_tree->addTopLevelItem(top.release());
    m_tree->expandToDepth(2);
    // The class menu is per document -- the classes it lists are the ones this
    // document contains -- but the choice of what to hide survives the rebuild:
    // reloading an addon is not a reason to un-hide the layers somebody hid.
    rebuildTypeMenu();
    if (!m_search->text().isEmpty() || !m_hiddenTypes.isEmpty())
        applyFilter(m_search->text()); // keep the active filters after reloads
}

bool ObjectTreePanel::knowsObject(model::XdbObject* obj) const {
    return m_objectItems.contains(obj);
}

model::XdbObject* ObjectTreePanel::currentObject() const {
    // No current item is simply a key the map does not hold, so the lookup's
    // default answers that case too.
    return m_itemObjects.value(m_tree->currentItem(), nullptr);
}

void ObjectTreePanel::select(model::XdbObject* obj) {
    QTreeWidgetItem* const item = m_objectItems.value(obj, nullptr);
    if (item == nullptr)
        return;
    // A row the filter hid is still the row that was asked for: a click on the
    // canvas that selects nothing visible reads as a click that did nothing.
    // Show it, with the ancestors it hangs from; the filter itself stays, and
    // re-hides the row the next time it is applied.
    for (QTreeWidgetItem* up = item; up != nullptr; up = up->parent()) {
        if (up->isHidden()) {
            up->setHidden(false);
            m_hiddenRows = std::max(0, m_hiddenRows - 1);
        }
        if (up != item)
            up->setExpanded(true);
    }
    showFilterNote(m_hiddenRows);
    m_tree->setCurrentItem(item);
    m_tree->scrollToItem(item);
}

QString ObjectTreePanel::flagPath(model::XdbObject* obj) const {
    QStringList parts;
    for (const model::XdbObject* cur = obj; cur != nullptr && parts.size() <= m_parentOf.size();
         cur = m_parentOf.value(cur, nullptr)) {
        const auto* w = dynamic_cast<const model::Widget*>(cur);
        parts.prepend(w != nullptr ? widgetName(*w) + m_flagSuffixes.value(cur) : typeName(*cur));
    }
    return parts.join(u'/');
}

void ObjectTreePanel::toggleFlag(QTreeWidgetItem* item, int column) {
    model::XdbObject* obj = m_itemObjects.value(item, nullptr);
    if (obj == nullptr || dynamic_cast<model::Widget*>(obj) == nullptr)
        return;
    const QString path = flagPath(obj);
    QSet<QString>& set = column == kEyeColumn ? m_hiddenPaths : m_lockedPaths;
    if (!set.remove(path))
        set.insert(path);
    // Every row of this object (prototype instances repeat) shows one state.
    for (auto it = m_itemObjects.cbegin(); it != m_itemObjects.cend(); ++it)
        if (it.value() == obj)
            applyFlagIcons(it.key(), obj);
    saveFlags();
    emit editorFlagsChanged();
}

void ObjectTreePanel::applyFlagIcons(QTreeWidgetItem* item, model::XdbObject* obj) {
    const QString path = flagPath(obj);
    const bool hidden = m_hiddenPaths.contains(path);
    const bool locked = m_lockedPaths.contains(path);
    // All rows with the same palette share four pixmaps.
    struct Icons {
        qint64 key;
        QIcon visible;
        QIcon hidden;
        QIcon locked;
        QIcon unlocked;
    };
    static Icons icons{};
    const auto pal = palette();
    if (icons.key != pal.cacheKey() || icons.visible.isNull())
        icons = {.key = pal.cacheKey(),
                 .visible = eyeIcon(true, pal),
                 .hidden = eyeIcon(false, pal),
                 .locked = lockIcon(true, pal),
                 .unlocked = lockIcon(false, pal)};
    item->setIcon(kEyeColumn, hidden ? icons.hidden : icons.visible);
    item->setIcon(kLockColumn, locked ? icons.locked : icons.unlocked);
    item->setToolTip(kEyeColumn,
                     hidden ? tr("Hidden on the canvas (editor only) — click to show")
                            : tr("Click to hide on the canvas (editor only)"));
    item->setToolTip(
        kLockColumn,
        locked ? tr("Locked on the canvas, including resize and arrow keys — click to unlock")
               : tr("Lock selection, movement and resizing on the canvas for this widget and its "
                    "children"));
}

QSet<const model::Widget*> ObjectTreePanel::hiddenWidgets() const {
    QSet<const model::Widget*> out;
    for (auto it = m_objectItems.cbegin(); it != m_objectItems.cend(); ++it)
        if (const auto* w = dynamic_cast<const model::Widget*>(it.key());
            w != nullptr && m_hiddenPaths.contains(flagPath(it.key())))
            out.insert(w);
    return out;
}

QSet<const model::Widget*> ObjectTreePanel::lockedWidgets() const {
    QSet<const model::Widget*> out;
    for (auto it = m_objectItems.cbegin(); it != m_objectItems.cend(); ++it)
        if (const auto* w = dynamic_cast<const model::Widget*>(it.key());
            w != nullptr && m_lockedPaths.contains(flagPath(it.key())))
            out.insert(w);
    return out;
}

void ObjectTreePanel::setFlagsKey(const QString& key) {
    m_flagsKey = key;
    m_hiddenPaths.clear();
    m_lockedPaths.clear();
    if (!key.isEmpty()) {
        const QSettings settings;
        const QStringList h = settings.value(key + QStringLiteral("/hidden")).toStringList();
        const QStringList l = settings.value(key + QStringLiteral("/locked")).toStringList();
        m_hiddenPaths = QSet<QString>(h.cbegin(), h.cend());
        m_lockedPaths = QSet<QString>(l.cbegin(), l.cend());
    }
    for (auto it = m_itemObjects.cbegin(); it != m_itemObjects.cend(); ++it)
        if (dynamic_cast<model::Widget*>(it.value()) != nullptr)
            applyFlagIcons(it.key(), it.value());
    emit editorFlagsChanged();
}

void ObjectTreePanel::saveFlags() const {
    if (m_flagsKey.isEmpty())
        return;
    QSettings settings;
    settings.setValue(m_flagsKey + QStringLiteral("/hidden"),
                      QStringList(m_hiddenPaths.cbegin(), m_hiddenPaths.cend()));
    settings.setValue(m_flagsKey + QStringLiteral("/locked"),
                      QStringList(m_lockedPaths.cbegin(), m_lockedPaths.cend()));
}

model::XdbObject* ObjectTreePanel::parentOf(model::XdbObject* obj) const {
    return m_parentOf.value(obj, nullptr);
}

int ObjectTreePanel::topLevelCount() const {
    return m_tree->topLevelItemCount();
}

void ObjectTreePanel::focusFilter() {
    m_search->setFocus();
    m_search->selectAll();
}

const model::Widget* ObjectTreePanel::widgetByName(const QString& name) const {
    for (auto it = m_itemObjects.constBegin(); it != m_itemObjects.constEnd(); ++it)
        if (const auto* w = dynamic_cast<const model::Widget*>(it.value()))
            if (QString::fromStdString(w->Name) == name)
                return w;
    return nullptr;
}

void ObjectTreePanel::revealByLabel(const QString& substr) {
    for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it)
        if ((*it)->text(0).contains(substr, Qt::CaseInsensitive)) {
            m_tree->setCurrentItem(*it); // fires objectSelected -> showObject
            break;
        }
}

int ObjectTreePanel::walkAll() {
    int count = 0;
    for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it) {
        m_tree->setCurrentItem(*it); // fires objectSelected -> all docks
        ++count;
    }
    return count;
}

void ObjectTreePanel::onMoveRequested(QTreeWidgetItem* dragged, QTreeWidgetItem* target,
                                      int where) {
    auto* child = dynamic_cast<model::Widget*>(m_itemObjects.value(dragged, nullptr));
    if (child == nullptr)
        return;
    auto* oldParent = dynamic_cast<model::Widget*>(m_parentOf.value(child, nullptr));
    if (oldParent == nullptr)
        return; // the root / a non-widget parent -- nothing to move it out of
    // Defence in depth over the drag flags: the child must be an OWN direct child.
    if (std::ranges::find(oldParent->Children, static_cast<model::XdbObject*>(child),
                          &model::Ref<model::Widget>::target) == oldParent->Children.end())
        return;

    using DropWhere = DraggableTree::DropWhere;
    const auto drop = static_cast<DropWhere>(where);
    model::XdbObject* targetObj = m_itemObjects.value(target, nullptr);
    model::Widget* newParent = nullptr;
    int index = -1;
    if (drop == DropWhere::On) {
        newParent = dynamic_cast<model::Widget*>(targetObj);
        if (newParent != nullptr)
            index = static_cast<int>(newParent->Children.size()); // append inside the target
    } else if (drop == DropWhere::Above || drop == DropWhere::Below) {
        newParent = dynamic_cast<model::Widget*>(m_parentOf.value(targetObj, nullptr));
        if (newParent != nullptr) {
            const auto& ch = newParent->Children;
            const auto it = std::ranges::find(ch, targetObj, &model::Ref<model::Widget>::target);
            if (it == ch.end())
                return; // the sibling is inherited, not an indexable own child
            index = static_cast<int>(it - ch.begin()) + (drop == DropWhere::Below ? 1 : 0);
        }
    }
    if (newParent == nullptr || index < 0 || newParent == child)
        return;
    // Reject dropping a widget into its own subtree (that would form a cycle).
    for (const model::XdbObject* p = newParent; p != nullptr; p = m_parentOf.value(p, nullptr))
        if (p == child)
            return;

    emit reparentRequested(child, oldParent, newParent, index);
}

void ObjectTreePanel::applyFilter(const QString& text) {
    // Two filters, one pass: the text, and the classes switched off in the
    // class menu. A row matches when it satisfies BOTH; a row stays visible
    // when it or any descendant matches, because a tree that dropped the
    // parents would drop the matches with them. Ancestors of matches are
    // expanded so the hits are actually on screen.
    const bool filtering = !text.isEmpty() || !m_hiddenTypes.isEmpty();
    int hidden = 0;
    const auto filter = [&](this auto&& self, QTreeWidgetItem* item) -> bool {
        const bool textOk = item->text(0).contains(text, Qt::CaseInsensitive);
        const bool classOk = !m_hiddenTypes.contains(item->data(0, kTypeRole).toString());
        bool any = textOk && classOk;
        for (int i = 0; i < item->childCount(); ++i)
            any = self(item->child(i)) || any;
        item->setHidden(filtering && !any);
        if (filtering && !any)
            ++hidden;
        if (filtering && any)
            item->setExpanded(true);
        return any;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        filter(m_tree->topLevelItem(i));
    showFilterNote(hidden);
}

// The strip between the filter field and the rows. A tree with rows missing
// looks like a broken tree unless it says the rows are filtered -- and says how
// to get them back in the same breath.
void ObjectTreePanel::showFilterNote(int hiddenRows) {
    m_hiddenRows = hiddenRows;
    if (m_tree->topLevelItemCount() == 0) {
        m_note->setText(tr("No addon is open. File ▸ New Addon… or Open Addon… — its widgets "
                           "are listed here."));
        m_note->setVisible(true);
        return;
    }
    m_note->setVisible(hiddenRows > 0);
    if (hiddenRows > 0)
        m_note->setText(tr("%n row(s) hidden by the filter — <a href=\"#clear\">show all</a>", "",
                           hiddenRows));
}

void ObjectTreePanel::clearFilters() {
    const bool hadTypes = !m_hiddenTypes.isEmpty();
    m_hiddenTypes.clear();
    rebuildTypeMenu();
    m_search->clear(); // textChanged re-applies the filter
    applyFilter(m_search->text());
    if (hadTypes)
        emit typeFilterChanged();
}

QStringList ObjectTreePanel::hiddenTypes() const {
    QStringList out(m_hiddenTypes.cbegin(), m_hiddenTypes.cend());
    out.sort();
    return out;
}

void ObjectTreePanel::setHiddenTypes(const QStringList& types) {
    m_hiddenTypes = QSet<QString>(types.cbegin(), types.cend());
    rebuildTypeMenu();
    applyFilter(m_search->text());
}

void ObjectTreePanel::rebuildTypeMenu() {
    QMenu* menu = m_typeFilter->menu();
    menu->clear();
    // Only the classes this document actually contains: a menu of every widget
    // class the format defines would be a list to search rather than read.
    QStringList present(m_typesPresent.cbegin(), m_typesPresent.cend());
    present.sort();
    for (const QString& type : present) {
        QAction* action = menu->addAction(type);
        action->setCheckable(true);
        action->setChecked(!m_hiddenTypes.contains(type));
        connect(action, &QAction::toggled, this, [this, type](bool on) {
            if (on)
                m_hiddenTypes.remove(type);
            else
                m_hiddenTypes.insert(type);
            applyFilter(m_search->text());
            updateTypeFilterLook();
            emit typeFilterChanged();
        });
    }
    if (!present.isEmpty())
        menu->addSeparator();
    menu->addAction(tr("Show all classes"), this, [this] {
        m_hiddenTypes.clear();
        rebuildTypeMenu();
        applyFilter(m_search->text());
        updateTypeFilterLook();
        emit typeFilterChanged();
    });
    updateTypeFilterLook();
}

void ObjectTreePanel::updateTypeFilterLook() {
    // The button says how many classes are switched off, because a filter you
    // cannot see is a filter you forget you set -- and then the tree looks
    // broken rather than filtered.
    const qsizetype off = m_hiddenTypes.size();
    m_typeFilter->setText(off == 0 ? tr("Classes") : tr("Classes (%1 off)").arg(off));
    QFont f = m_typeFilter->font();
    f.setBold(off != 0);
    m_typeFilter->setFont(f);
}

} // namespace aoui::app
