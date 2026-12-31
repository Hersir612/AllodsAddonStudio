// The structural edits, reachable from outside the menus.
//
// Its own translation unit for the reason MainWindow_insert.cpp and
// MainWindow_files.cpp are theirs: MainWindow.cpp is long enough, and these
// five belong together -- they are the same five gestures, minus the dialogs,
// with the answer returned instead of logged.
//
// Every one of them goes through the SAME undo command the menu item pushes and
// refuses in the SAME places a person is refused: a run owning the graph, a
// game resource opened read-only, a root with no parent to detach from. An
// agent that took a shortcut past those would be able to do what the editor
// spent releases learning not to let a person do.

#include <algorithm>
#include <expected>
#include <string>

#include <QAbstractItemModel>
#include <QModelIndex>
#include <QString>
#include <QStringList>
#include <QUndoStack>

#include "app/AddonDocument.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/document_lookup.h"
#include "app/graph_commands.h"
#include "app/references.h"
#include "io/ascii_names.h"
#include "io/project.h"
#include "model/ref.h"
#include "model/widget.h"

namespace aoui::app {

namespace {

// The column the inspector edits in. Named because `setData(index(row, 1))`
// says nothing about why 1.
constexpr int kValueColumn = 1;

} // namespace

std::expected<QString, QString>
MainWindow::addChildWidget(model::Widget& parent, const QString& tag, const QString& name) {
    if (!m_doc->isOpen())
        return std::unexpected(QStringLiteral("no addon is open"));
    if (!requireEditable(&parent))
        return std::unexpected(QStringLiteral("the graph is not editable right now -- a run "
                                              "owns it, or this is a game resource"));
    const std::expected<model::Widget*, QString> added = m_doc->quickAddWidget(tag.toStdString());
    if (!added)
        return std::unexpected(added.error());
    if (!name.isEmpty()) {
        if (io::names::hasNonEnglish(name))
            return std::unexpected(
                QStringLiteral("\"%1\" is not ASCII -- the game's Lua (ANSI) cannot match such "
                               "a name against the XDB (UTF-8); try \"%2\"")
                    .arg(name, io::names::toAsciiName(name)));
        (*added)->Name = name.toStdString();
    }
    // Attached through the undo stack, exactly as Add Widget does: the files
    // are written by the next save, and an undo before that leaves no trace on
    // disk.
    m_propModel->undoStack()->push(new AttachWidgetCommand(*added, &parent, graphCommandRefresh()));
    return QString::fromStdString((*added)->Name);
}

std::expected<void, QString> MainWindow::removeWidget(model::Widget& widget) {
    if (!requireEditable(&widget))
        return std::unexpected(QStringLiteral("the graph is not editable right now -- a run "
                                              "owns it, or this is a game resource"));
    auto* const parent = dynamic_cast<model::Widget*>(m_treePanel->parentOf(&widget));
    if (parent == nullptr)
        return std::unexpected(QStringLiteral("that is the root widget -- it has no parent to "
                                              "be detached from"));
    if (!std::ranges::contains(parent->Children, &widget, &model::Ref<model::Widget>::target))
        return std::unexpected(QStringLiteral("the widget is not in its parent's Children"));
    // The object stays owned by the document; only the reference is dropped,
    // so undo can re-attach it and the files on disk are untouched.
    m_propModel->undoStack()->push(new DetachWidgetCommand(&widget, parent, graphCommandRefresh()));
    return {};
}

std::expected<MainWindow::RenameOutcome, QString>
MainWindow::renameWidgetTo(model::Widget& widget, const QString& newName) {
    if (!m_doc->isOpen())
        return std::unexpected(QStringLiteral("no addon is open"));
    if (!requireEditable(&widget))
        return std::unexpected(QStringLiteral("the graph is not editable right now -- a run "
                                              "owns it, or this is a game resource"));
    if (m_doc->isTemporary())
        return std::unexpected(tr("Use Save As to keep changes outside the archive."));
    const QString wanted = newName.trimmed();
    if (wanted.isEmpty())
        return std::unexpected(QStringLiteral("a widget needs a name"));
    // GetChild matches BYTES: a non-ASCII name spelled in cp1251 by Lua never
    // equals its UTF-8 XDB spelling, so such a name breaks in-game. The same
    // refusal the dialog gives a person.
    if (io::names::hasNonEnglish(wanted))
        return std::unexpected(
            QStringLiteral("\"%1\" is not ASCII -- the game's Lua (ANSI) cannot match such a "
                           "name against the XDB (UTF-8); try \"%2\"")
                .arg(wanted, io::names::toAsciiName(wanted)));
    const QString oldName = QString::fromStdString(widget.Name);
    if (wanted == oldName)
        return RenameOutcome{};

    widget.Name = wanted.toStdString();
    // The string references in the addon's scripts follow, as they do for the
    // menu item: a rename that left `GetChildChecked("OldName")` behind is a
    // rename that broke the addon.
    refs::ScriptRename applied{};
    if (!oldName.isEmpty())
        applied = refs::renameInScripts(m_doc->project()->location(), oldName, wanted,
                                        refs::RenameMode::Apply);
    suppressWatch();
    const int saveErrors = saveTreeLogged().errors;
    if (saveErrors != 0)
        m_propModel->undoStack()->resetClean();
    m_propModel->refresh();
    return RenameOutcome{
        .replacements = applied.replacements, .files = applied.files, .saveErrors = saveErrors};
}

std::expected<void, QString>
MainWindow::setWidgetProperty(model::Widget& widget, const QString& path, const QString& value) {
    if (!requireEditable(&widget))
        return std::unexpected(QStringLiteral("the graph is not editable right now -- a run "
                                              "owns it, or this is a game resource"));
    // Through the inspector's own model, so the edit lands on the undo stack
    // and the window sees it: the alternative -- calling the node's setter --
    // would change the graph behind the view that is showing it.
    m_treePanel->select(&widget);
    m_propModel->switchObject(&widget);

    QModelIndex parent;
    const QStringList segments = path.split(QLatin1Char('.'), Qt::SkipEmptyParts);
    if (segments.isEmpty())
        return std::unexpected(QStringLiteral("name a property"));
    for (const QString& segment : segments) {
        QModelIndex found;
        for (int row = 0; row < m_propModel->rowCount(parent); ++row) {
            const QModelIndex at = m_propModel->index(row, 0, parent);
            if (m_propModel->data(at, Qt::DisplayRole).toString() == segment) {
                found = at;
                break;
            }
        }
        if (!found.isValid())
            return std::unexpected(
                QStringLiteral("no property \"%1\" (in \"%2\")").arg(segment, path));
        parent = found;
    }
    const QModelIndex leaf = m_propModel->index(parent.row(), kValueColumn, parent.parent());
    if ((m_propModel->flags(leaf) & Qt::ItemIsEditable) == 0)
        return std::unexpected(QStringLiteral("\"%1\" is not editable").arg(path));
    if (!m_propModel->setData(leaf, value, Qt::EditRole))
        return std::unexpected(QStringLiteral("\"%1\" did not accept \"%2\"").arg(path, value));
    return {};
}

std::expected<int, QString> MainWindow::saveOpenAddon() {
    if (documentBusy())
        return std::unexpected(tr("Operation in progress"));
    if (!m_doc->isOpen())
        return std::unexpected(QStringLiteral("no addon is open"));
    if (m_doc->isTemporary())
        return std::unexpected(tr("Use Save As to keep changes outside the archive."));
    suppressWatch(); // our own writes must not trigger the reload prompt
    const io::SaveResult saved = saveTreeLogged();
    if (saved.ok())
        m_propModel->undoStack()->setClean();
    logSaved(saved); // an agent's save leaves the same line a person's does
    return saved.errors;
}

std::expected<void, QString> MainWindow::selectWidgetNamed(const QString& name) {
    if (!m_doc->isOpen())
        return std::unexpected(QStringLiteral("no addon is open"));
    model::Widget* const found = widgetNamed(formOf(*m_doc), name);
    if (found == nullptr)
        return std::unexpected(QStringLiteral("no widget named \"%1\"").arg(name));
    // Through the tree, which is where a click lands: the tree's selection
    // signal is what carries the change on to the canvas, the inspector, the
    // states strip and the placement bar. Setting the canvas directly would
    // leave the other four showing the widget that was selected before.
    m_render->setExtraSelection({});
    m_treePanel->select(found);
    return {};
}

void MainWindow::clearWidgetSelection() {
    m_render->setExtraSelection({});
    m_treePanel->select(nullptr);
}

QStringList MainWindow::selectedWidgetNames() const {
    QStringList names;
    if (const model::XdbObject* current = m_treePanel->currentObject(); current != nullptr)
        if (const auto* const widget = dynamic_cast<const model::Widget*>(current))
            names.append(QString::fromStdString(widget->Name));
    for (const model::Widget* extra : m_render->extraSelection())
        if (extra != nullptr)
            names.append(QString::fromStdString(extra->Name));
    return names;
}

} // namespace aoui::app
