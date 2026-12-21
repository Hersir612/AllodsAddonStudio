#include "io/project_snapshot.h"

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <ranges>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QIODevice>
#include <QString>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/project.h"
#include "io/save_result.h"
#include "model/resource_copy.h"
#include "model/xdb_object.h"

namespace aoui::io {

ProjectSnapshot::ProjectSnapshot(const Project& source, const model::XdbObject& original)
    : project_(source.location_, source.remember_) {
    project_.diagnostics_ = source.diagnostics_;
    project_.loadedAs_ = source.loadedAs_;
    std::vector<model::XdbObject*> pending;
    const auto copy = [&](const model::XdbObject* src) {
        if (auto* existing = copyOf(src))
            return existing;
        auto obj = model::resourceCopier(src->xdbType()).clone(*src);
        auto* raw = obj.get();
        copies_.emplace(src, raw);
        pending.push_back(raw);
        if (const auto lent = source.lent_.find(src); lent != source.lent_.end())
            project_.lent_.emplace(raw, lent->second);
        const auto key = Project::keyOf(*src);
        const auto it = source.loaded_.find(key);
        if (it != source.loaded_.end() && it->second.get() == src)
            project_.loaded_.emplace(key, std::move(obj));
        else
            extra_.push_back(std::move(obj));
        return raw;
    };
    root_ = copy(&original);
    while (!pending.empty()) {
        auto* obj = pending.back();
        pending.pop_back();
        model::resourceCopier(obj->xdbType()).fix(*obj, copy);
    }
}

model::XdbObject* ProjectSnapshot::copyOf(const model::XdbObject* object) const {
    const auto it = copies_.find(object);
    return it == copies_.end() ? nullptr : it->second;
}

std::expected<SaveResult, SaveAsRefusal> ProjectSnapshot::saveAs(const fs::path& path) {
    const auto owned = extra_ | std::views::transform(&std::unique_ptr<model::XdbObject>::get) |
                       std::ranges::to<std::vector>();
    const auto source = project_.location_.lexically_normal();
    const auto copy = path.lexically_normal();
    const auto rel = fs::relative(copy, source);
    if (!rel.empty() && *rel.begin() != "..")
        return std::unexpected(SaveAsRefusal::InsideSource);
    fs::create_directories(copy);
    for (fs::recursive_directory_iterator it(source), end; it != end; ++it) {
        if (base::canceled() || it->is_symlink())
            return std::unexpected(SaveAsRefusal::CopyFailed);
        if (it->is_directory() && pathToUtf8(it->path().filename()).starts_with(".aoui-work-")) {
            it.disable_recursion_pending();
            continue;
        }
        const auto target = copy / it->path().lexically_relative(source);
        if (it->is_directory()) {
            fs::create_directory(target);
        } else if (it->is_regular_file()) {
            base::progress(toQString(it->path().filename()));
            fs::copy_file(it->path(), target);
        }
    }
    // This snapshot is disposable. Only publish files inside the staged tree.
    project_.moveGraph(*root_, owned, source, copy);
    project_.location_ = copy;
    stageWrites(
        [copy](const fs::path& file, const QByteArray& bytes) -> std::expected<void, QString> {
            const auto relative = file.lexically_normal().lexically_relative(copy);
            if (relative.empty() || *relative.begin() == "..")
                return std::unexpected(toQString(file));
            fs::create_directories(file.parent_path());
            QFile out(toQString(file));
            if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.flush())
                return std::unexpected(out.errorString());
            return {};
        });
    auto saved = project_.saveTree(*root_);
    stageWrites({});
    if (!saved.ok())
        return std::unexpected(SaveAsRefusal::WriteFailed);
    return saved;
}

void ProjectSnapshot::publish(Project& target) {
    target.loadedAs_ = std::move(project_.loadedAs_);
    for (const auto& [source, copy] : copies_)
        if (!project_.lent_.contains(copy))
            target.lent_.erase(source);
}

void ProjectSnapshot::stageWrites(
    std::function<std::expected<void, QString>(const fs::path&, const QByteArray&)> writer) {
    project_.stage_ = std::move(writer);
}

} // namespace aoui::io
