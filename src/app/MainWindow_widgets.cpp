// MainWindow, the Edit menu's work on widgets: delete, copy / paste /
// duplicate (the widget and its properties), the stacking order among
// siblings, and bringing a widget in from a reference addon -- with the one
// question they all ask first, whether the widget is the addon's to edit.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include <QSignalBlocker>
#include <QUndoStack>

#include "app/AddonDocument.h"
#include "app/EmulatorSession.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/addon_import.h"
#include "app/fading_indicator.h"
#include "app/file_batch.h"
#include "app/graph_commands.h"
#include "app/mainwindow_detail.h"
#include "app/pending_project.h"
#include "app/staged_project.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/project.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "render/inherit.h"

namespace aoui::app {

namespace fs = std::filesystem;

void MainWindow::reorderSelectedWidget(ReorderMove move) {
    auto* child = dynamic_cast<model::Widget*>(m_treePanel->currentObject());
    if (child == nullptr || !requireEditable(child))
        return;
    auto* parent = dynamic_cast<model::Widget*>(m_treePanel->parentOf(child));
    if (parent == nullptr)
        return;
    const auto found =
        std::ranges::find(parent->Children, child, &model::Ref<model::Widget>::target);
    if (found == parent->Children.end())
        return;
    const auto index = static_cast<int>(std::distance(parent->Children.begin(), found));
    const int count = static_cast<int>(parent->Children.size());
    // reparentChild takes the index in PRE-removal coordinates and shifts it
    // down when the erase precedes the insert — so a move toward the end
    // must aim one PAST the target slot (and may aim at size()).
    int to = index;
    switch (move) {
    case ReorderMove::Lower: to = index - 1; break;
    case ReorderMove::Raise: to = index + 2; break;
    case ReorderMove::ToBack: to = 0; break;
    case ReorderMove::ToFront:
        if (index == count - 1)
            return; // already frontmost
        to = count;
        break;
    }
    if (to < 0 || to > count || to == index)
        return;
    auto refresh = [this, child] {
        const QSignalBlocker block(m_treePanel);
        m_treePanel->rebuild(m_doc->root());
        m_treePanel->select(child);
        m_propModel->refresh();
        m_render->setSelected(child);
        m_render->update();
    };
    m_propModel->undoStack()->push(
        new ReparentCommand(child, parent, parent, to, std::move(refresh)));
}

model::Widget* MainWindow::targetParentWidget() {
    // Where a new widget would be attached. During a run the tree's selection is
    // a widget of the sandbox, and attaching to that would put a freshly written
    // .xdb of the DOCUMENT under a parent that dies at Stop -- the file outlives
    // everything and belongs to nothing. The document's own form is the honest
    // answer while something runs; the callers' requireEditable refuses first
    // anyway, and this is what keeps the two answers from disagreeing.
    model::XdbObject* sel =
        m_emuSession != nullptr && m_emuSession->active() ? nullptr
                                                          : m_treePanel->currentObject();
    if (auto* parent = dynamic_cast<model::Widget*>(sel))
        return parent;
    if (const auto* addon = dynamic_cast<const model::UIAddon*>(m_doc->root()))
        return dynamic_cast<model::Widget*>(addon->Form.target);
    return dynamic_cast<model::Widget*>(m_doc->root());
}

// A game resource is in the graph to be looked at, not changed: it lives in the
// client's own tree, a save skips it, and an operation like Rename would go on
// to rewrite the addon's scripts for a widget the addon does not own. Every
// structural command asks this first.
//
// And so is a graph that a RUN owns. The tree stays clickable while something
// runs -- the eye and the padlock are useful then -- but what it shows is the
// sandbox, and the sandbox dies at Stop: a command recorded against it
// snapshots a Children vector the scripts are still changing, so undoing it
// afterwards would restore a pre-run list over whatever they made since
// (graph_snapshot.h names this exact hazard). Both refusals are one question,
// because both answer "this object is not yours to change right now" and every
// caller wants to hear it in one place.
bool MainWindow::requireEditable(const model::XdbObject* obj) {
    if (documentBusy())
        return false;
    if (m_emuSession != nullptr && m_emuSession->active()) {
        hint(tr("A run owns this graph — stop the emulator before editing it."),
            LogLevel::Warning);
        return false;
    }
    if (obj == nullptr || !obj->isIngame)
        return true;
    log(tr("This is a game resource, opened read-only — it belongs to the client, "
           "not to the addon."),
        LogLevel::Warning);
    return false;
}

void MainWindow::deleteWidget() {
    model::XdbObject* sel =
        m_treePanel->currentObject();
    auto* w = dynamic_cast<model::Widget*>(sel);
    if (w == nullptr || !requireEditable(w))
        return;
    auto* parent = dynamic_cast<model::Widget*>(m_treePanel->parentOf(sel));
    if (parent == nullptr) {
        hint(tr("Can't delete the root — select a child widget."));
        return;
    }
    if (!std::ranges::contains(parent->Children, w, &model::Ref<model::Widget>::target)) {
        log(tr("Selected widget isn't in its parent's Children (can't delete)."));
        return;
    }
    // The object stays owned (by the document); only the ref is dropped, so
    // undo can re-attach it. Files on disk are untouched (as before).
    m_propModel->undoStack()->push(
        new DetachWidgetCommand(w, parent, graphCommandRefresh()));
    log(tr("Deleted widget."));
}

void MainWindow::copyProperties() {
    const auto* w = dynamic_cast<const model::Widget*>(m_treePanel->currentObject());
    if (w == nullptr) {
        hint(tr("Select a widget to copy properties from."));
        return;
    }
    m_doc->copyProperties(*w);
    fading::showText(m_render, tr("Properties copied"));
    log(tr("Copied properties of %1.")
            .arg(QString::fromStdString(w->Name.empty() ? w->file : w->Name)));
}

void MainWindow::pasteProperties() {
    auto* w = dynamic_cast<model::Widget*>(m_treePanel->currentObject());
    if (w == nullptr) {
        hint(tr("Select a widget to paste properties onto."));
        return;
    }
    if (!requireEditable(w))
        return;
    if (!m_doc->hasPropertyClipboard()) {
        hint(tr("No properties copied yet — use Copy Properties first."));
        return;
    }
    // Refresh without setObject/setRoot (the load-path undo-stack clear).
    auto refresh = [this] {
        m_propModel->refresh();
        m_render->update();
    };
    m_propModel->undoStack()->push(
        new PastePropertiesCommand(w, *m_doc->propertyClipboard(), std::move(refresh)));
    log(tr("Pasted properties onto %1.")
            .arg(QString::fromStdString(w->Name.empty() ? w->file : w->Name)));
}

void MainWindow::attachClone(model::Widget* clone, model::Widget* parent) {
    // Widget names have sibling scope. A free file name alone does not
    // distinguish two copies for GetChild or account for inherited children.
    if (!clone->Name.empty()) {
        std::unordered_set<std::string_view> taken;
        for (const auto& child : render::effectiveChildren(*parent))
            taken.insert(child.widget->Name);
        const std::string base = clone->Name + "_copy";
        clone->Name = base;
        for (std::size_t number = 2; taken.contains(clone->Name); ++number)
            clone->Name = base + std::to_string(number);
    }
    // The clone graph is fully linked (cloneTree resolved every ref), so no
    // reload is needed; the clone's files are written by the next Ctrl+S and
    // undo before that leaves no trace on disk.
    m_propModel->undoStack()->push(new AttachWidgetCommand(clone, parent, graphCommandRefresh()));
    log(tr("Pasted %1 under %2.")
            .arg(QString::fromStdString(clone->file),
                 QString::fromStdString(parent->Name.empty() ? parent->file : parent->Name)));
}

void MainWindow::copyWidget() {
    model::XdbObject* sel =
        m_treePanel->currentObject();
    auto* w = dynamic_cast<model::Widget*>(sel);
    if (w == nullptr || !m_doc->project()) {
        hint(tr("Select a widget to copy."));
        return;
    }
    if (w->file.empty()) {
        hint(tr("This widget has no file yet — Save first, then copy."));
        return;
    }
    m_doc->copyToClipboard(*w);
    fading::showText(m_render, tr("Copied"));
    log(tr("Copied %1.").arg(QString::fromStdString(w->file)));
}

void MainWindow::pasteWidget() {
    if (!m_doc->isOpen() || !m_doc->hasClipboard()) {
        hint(tr("Nothing to paste — copy a widget first."));
        return;
    }
    // Target parent: the selected widget, else the addon's form (as Add Widget).
    model::Widget* parent = targetParentWidget();
    if (parent == nullptr) {
        hint(tr("Select a widget to paste into."));
        return;
    }
    if (!requireEditable(parent))
        return;
    // Materialized against the live graph and deep-copied the same way
    // Duplicate does (fresh files, shared layers/textures).
    model::Widget* clone = m_doc->pasteClipboard();
    if (clone == nullptr) {
        log(tr("The copied widget no longer loads (files changed on disk?)."));
        return;
    }
    attachClone(clone, parent);
}

void MainWindow::duplicateWidget() {
    model::XdbObject* sel =
        m_treePanel->currentObject();
    auto* w = dynamic_cast<model::Widget*>(sel);
    if (w == nullptr || !m_doc->project()) {
        hint(tr("Select a widget to duplicate."));
        return;
    }
    if (!requireEditable(w))
        return;
    auto* parent = dynamic_cast<model::Widget*>(m_treePanel->parentOf(sel));
    if (parent == nullptr) {
        log(tr("The root widget cannot be duplicated (no parent)."));
        return;
    }
    model::Widget* clone = m_doc->cloneTree(*w);
    if (clone == nullptr) {
        hint(tr("This widget has no file yet — Save first, then duplicate."));
        return;
    }
    attachClone(clone, parent);
}

void MainWindow::importReferenceWidget(model::Widget* widget, const fs::path& refRoot) {
    if (!m_doc->isOpen()) {
        hint(tr("Open (or create) your addon first, then copy from the reference."));
        return;
    }
    const model::Widget* parent = targetParentWidget();
    if (parent == nullptr) {
        hint(tr("Select a widget (or open a form) to copy the reference widget under."));
        return;
    }
    // The copy lands under Imported/<reference folder name>/, mirroring the
    // reference's relative layout — re-copying the same widget refreshes it.
    const fs::path destBase = m_doc->root()->directory / "Imported" / refRoot.filename();
    const auto copy = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    auto* destination = dynamic_cast<model::Widget*>(copy->copyOf(parent));
    if (!destination || !requireEditable(parent))
        return;
    const auto reference = std::make_shared<io::ProjectSnapshot>(io::Project(refRoot), *widget);
    const auto reload = std::make_shared<PendingProject>(m_doc->root()->fullPath());
    const auto files = std::make_shared<xfer::ImportResult>();
    const QString what = QString::fromStdString(widget->Name.empty() ? widget->file : widget->Name);
    const QString under = QString::fromStdString(parent->Name.empty() ? parent->file : parent->Name);
    schedule(this,
             {.title = tr("Importing widget…"),
              .work =
                  [copy, reference, destination, files, refRoot, destBase, reload](base::Job& job) {
                      FileBatch batch(job);
                      const auto tmp = batch.folder(destBase);
                      *files = xfer::importWidgetFiles(
                          dynamic_cast<const model::Widget&>(*reference->root()), refRoot, tmp);
                      if (!files->ok) {
                          job.error() = tr("Reference copy failed: %1").arg(files->error);
                          return;
                      }
                      const auto relative = files->widgetXdb.lexically_relative(tmp);
                      if (relative.empty() || *relative.begin() == ".." ||
                          !fs::is_regular_file(files->widgetXdb)) {
                          job.error() = io::toQString(files->widgetXdb);
                          return;
                      }
                      destination->Children.push_back(
                          {.target = nullptr,
                           .href = io::Project::gameReadyRelative(destination->directory,
                                                                  destBase / relative)});
                      batch.includeTree(tmp, destBase);
                      const auto saved = stageProject(*copy, batch);
                      if (!saved.ok()) {
                          job.error() = QString::fromStdString(saved.firstError);
                          return;
                      }
                      batch.commit([&] {
                          io::Project check(destBase);
                          if (!dynamic_cast<model::Widget*>(check.load(destBase / relative)))
                              job.error() = tr("Reference copy failed: %1")
                                                .arg(io::toQString(destBase / relative));
                          reload->verify(job);
                      });
                  },
              .ready =
                  [this, what, files, under, reload] {
                      suppressWatch();
                      installPrepared(*reload);
                      log(tr("Imported %1 (%2 file(s)) from the reference under %3.")
                              .arg(what)
                              .arg(files->copied)
                              .arg(under));
                  },
              .access = Access::Document});
}

} // namespace aoui::app
