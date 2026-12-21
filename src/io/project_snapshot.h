#pragma once

#include "io/project.h"

namespace aoui::io {

// Detached copy for the editor's workers. Copy fields directly: a round trip
// via XML would lose precisely the malformed values a save must diagnose.
class ProjectSnapshot {
public:
    ProjectSnapshot(const Project& source, const model::XdbObject& root);
    [[nodiscard]] model::XdbObject* copyOf(const model::XdbObject* object) const;
    void publish(Project& target);
    [[nodiscard]] std::expected<SaveResult, SaveAsRefusal> saveAs(const fs::path& path);
    void stageWrites(
        std::function<std::expected<void, QString>(const fs::path&, const QByteArray&)> writer);
    [[nodiscard]] Project& project() { return project_; }
    [[nodiscard]] const Project& project() const { return project_; }
    [[nodiscard]] model::XdbObject* root() const { return root_; }

private:
    Project project_;
    model::XdbObject* root_ = nullptr;
    std::unordered_map<const model::XdbObject*, model::XdbObject*> copies_;
    std::vector<std::unique_ptr<model::XdbObject>> extra_;
};

} // namespace aoui::io
