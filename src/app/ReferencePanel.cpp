#include "app/ReferencePanel.h"

#include <filesystem>
#include <memory>
#include <utility>

#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "app/ObjectTreePanel.h"
#include "app/game_root.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/project.h"
#include "model/ui_addon.h"
#include "model/widget.h"

namespace aoui::app {

namespace fs = std::filesystem;

ReferencePanel::ReferencePanel(QWidget* parent) : QWidget(parent), m_tree(new ObjectTreePanel) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);

    auto* bar = new QHBoxLayout;
    auto* open = new QPushButton(tr("Open Reference…"));
    m_copyButton = new QPushButton(tr("Copy to Addon"));
    m_copyButton->setEnabled(false);
    m_copyButton->setToolTip(
        tr("Copy the selected widget — with its textures, texts and scripts — "
           "into the open addon, under the current selection"));
    bar->addWidget(open);
    bar->addWidget(m_copyButton);
    bar->addStretch(1);
    layout->addLayout(bar);

    m_header = new QLabel(tr("No reference addon open."));
    layout->addWidget(m_header);

    // The same tree component the main window uses — but nothing here connects
    // reparentRequested, so drags inside the reference change nothing.
    layout->addWidget(m_tree, 1);

    connect(open, &QPushButton::clicked, this, &ReferencePanel::openReference);
    connect(m_copyButton, &QPushButton::clicked, this, &ReferencePanel::requestCopy);
    connect(m_tree, &ObjectTreePanel::objectSelected, this, [this](model::XdbObject* obj) {
        m_selected = obj;
        m_copyButton->setEnabled(dynamic_cast<model::Widget*>(obj) != nullptr);
    });
}

ReferencePanel::~ReferencePanel() = default;

void ReferencePanel::openReference() {
    const QString file = QFileDialog::getOpenFileName(
        this, tr("Open reference addon (read-only)"), {},
        tr("Addon descriptor / widget (*.xdb);;All files (*)"));
    if (file.isEmpty())
        return;
    const fs::path rootFile = io::toPath(file);
    struct Reference {
        std::unique_ptr<io::Project> project;
        model::XdbObject* root = nullptr;
    };
    const auto ref = std::make_shared<Reference>();
    schedule(this, {.title = tr("Open Reference…"),
                    .work =
                        [ref, rootFile](base::Job&) {
                            auto project = std::make_unique<io::Project>(rootFile.parent_path());
                            // A reference addon is drawn on the same canvas, so it resolves the
                            // game's resources the same way the open one does.
                            project->setGameResources(gameResourcesFor(rootFile.parent_path()));
                            ref->root = project->load(rootFile);
                            ref->project = std::move(project);
                        },
                    .ready =
                        [this, ref, file, rootFile] {
                            auto* root = ref->root;
                            if (root == nullptr) {
                                m_header->setText(tr("Failed to load %1.").arg(file));
                                return;
                            }
                            m_project = std::move(ref->project);
                            m_root = root;
                            m_selected = nullptr;
                            m_copyButton->setEnabled(false);
                            m_tree->rebuild(m_root);
                            QString name;
                            if (const auto* addon = dynamic_cast<const model::UIAddon*>(m_root))
                                name = QString::fromStdString(addon->Name);
                            if (name.isEmpty())
                                name = io::toQString(rootFile.filename());
                            m_header->setText(tr("Reference: %1 (read-only)").arg(name));
                        },
                    .key = QStringLiteral("reference")});
}

void ReferencePanel::requestCopy() {
    auto* w = dynamic_cast<model::Widget*>(m_selected);
    if (w == nullptr || m_project == nullptr)
        return;
    emit copyRequested(w, m_project->location());
}

} // namespace aoui::app
