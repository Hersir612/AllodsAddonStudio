#pragma once

#include <filesystem>
#include <memory>
#include <utility>

#include <QTemporaryDir>

#include "app/ScriptEditor.h"
#include "base/job.h"
#include "io/project.h"

namespace aoui::app {

// Keep the old document visible until the replacement and its script index
// are complete. A post-write reload runs inside FileBatch's rollback window.
struct PendingProject {
    explicit PendingProject(std::filesystem::path file) : descriptor(std::move(file)) {}
    void read();
    void verify(base::Job& job);

    std::filesystem::path descriptor;
    std::unique_ptr<QTemporaryDir> archive;
    std::unique_ptr<io::Project> project;
    model::XdbObject* root = nullptr;
    ScriptEditor::Index scripts;
    bool afterWrite = false;
};

} // namespace aoui::app
