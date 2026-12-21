// MainWindow, Tools ▸ Compare with Addon: the open graph against another
// addon's, field by field. Kept apart from the rest of the window because the
// comparison walks the model by reflection (model/graph_diff.h) -- syntax
// clang cannot parse, so this file is all the tidy gate cannot see of the
// window (tools/run_tidy.sh).

#include <filesystem>
#include <vector>

#include <QFileDialog>
#include <QMessageBox>

#include "app/AddonDocument.h"
#include "app/DiffView.h"
#include "app/MainWindow.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "io/project_snapshot.h"
#include "model/graph_diff.h"

namespace aoui::app {

namespace fs = std::filesystem;

void MainWindow::compareAddon() {
    if (!m_doc->isOpen()) {
        QMessageBox::information(this, tr("Compare with Addon"),
                                 tr("Open an addon first, then compare another one against it."));
        return;
    }
    const QString startDir = io::toQString(m_doc->root()->directory);
    const QString chosen = QFileDialog::getOpenFileName(
        this, tr("Compare against addon (pick its .xdb root)"), startDir,
        tr("Addon descriptor / widget (*.xdb);;All files (*)"));
    if (chosen.isEmpty())
        return;

    // Load the other addon into a throwaway graph -- diffGraph copies every value
    // it needs into strings, so this Project (and its objects) may die right after.
    const fs::path file = io::toPath(chosen);
    auto snapshot = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    auto differences = std::make_shared<std::vector<reflect::GraphDelta>>();
    schedule(this, {.title = tr("Compare with Addon"),
                    .work =
                        [file, chosen, snapshot, differences](base::Job& job) {
                            io::Project other{file.parent_path()};
                            const model::XdbObject* otherRoot = other.load(file);
                            if (otherRoot == nullptr) {
                                job.error() = tr("Compare: failed to load %1").arg(chosen);
                                return;
                            }
                            *differences = reflect::diffGraph(snapshot->root(), otherRoot);
                        },
                    .ready =
                        [this, file, snapshot, differences] {
                            const auto& deltas = *differences;
                            const QString baseName = QString::fromStdString(snapshot->root()->file);
                            const QString otherName = io::toQString(file.filename());
                            m_diffView->showDeltas(baseName, otherName, deltas);
                            showDock(m_diffDock);
                            log(tr("Compare: %1 vs %2 — %3 difference(s).")
                                    .arg(baseName, otherName)
                                    .arg(deltas.size()));
                        },
                    .key = QStringLiteral("compare")});
}

} // namespace aoui::app
