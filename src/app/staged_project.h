#pragma once

#include <QScopeGuard>

#include "app/file_batch.h"
#include "io/project_snapshot.h"

namespace aoui::app {

// Serialize at the original paths so relative hrefs and authored XML are
// preserved. Only the writer sees the temporary names.
inline io::SaveResult stageProject(io::ProjectSnapshot& copy, FileBatch& batch,
                                   io::SaveScope scope = io::SaveScope::Changed) {
    copy.stageWrites([&batch](const std::filesystem::path& path, const QByteArray& bytes) {
        return batch.write(path, bytes);
    });
    const auto reset = qScopeGuard([&copy] { copy.stageWrites({}); });
    return copy.project().saveTree(*copy.root(), scope);
}

} // namespace aoui::app
