#pragma once

#include <filesystem>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QObject>
#include <QString>

#include "base/fs_util.h"
#include "base/job.h"
#include "model/textures.h"
#include "model/widget.h"
#include "model/xdb_object.h"

// Cross-addon widget transfer: copy a widget subtree's FILE CLOSURE out of a
// reference addon into the open one, mirroring the relative layout so every
// intra-closure href still resolves. The closure = each reachable object's own
// .xdb, texture binaries, and every inline TextRef payload (format .txt files,
// scripts) — walked reflectively, so new model fields are carried automatically.
namespace aoui::app::xfer {

namespace fs = std::filesystem;

struct ImportResult {
    bool ok = false;
    QString error;
    int copied = 0;     // files written under destBase
    fs::path widgetXdb; // the copied subtree root's new descriptor
};

// Copy `src`'s closure from `refRoot` (the reference addon's folder) into
// `destBase` (a folder inside the open addon). Files outside refRoot and
// in-game ("/") resources are left as references. Existing files are
// overwritten — re-importing refreshes a previous copy.
[[nodiscard]] inline ImportResult importWidgetFiles(const model::Widget& src,
                                                    const fs::path& refRoot,
                                                    const fs::path& destBase) {
    ImportResult res;
    const fs::path refNorm = refRoot.lexically_normal();

    // The closure's files, deduplicated, as (source, refRoot-relative) pairs.
    std::vector<std::pair<fs::path, fs::path>> files;
    std::unordered_set<std::string> seenFiles;
    const auto addFile = [&](const fs::path& abs) {
        const fs::path norm = abs.lexically_normal();
        const fs::path rel = norm.lexically_relative(refNorm);
        if (rel.empty() || rel.native().starts_with(io::utf8ToPath("..").native()))
            return; // outside the reference addon: stays a reference
        if (seenFiles.insert(io::pathToUtf8(norm)).second)
            files.emplace_back(norm, rel);
    };

    std::unordered_set<const model::XdbObject*> seenObjs;
    const auto walk = [&](this auto&& self, const model::XdbObject* obj) -> void {
        if (obj == nullptr || obj->isIngame || !seenObjs.insert(obj).second)
            return;
        addFile(obj->fullPath());
        if (const auto* t = dynamic_cast<const model::UITexture*>(obj);
            t != nullptr && !t->binaryFile.empty())
            addFile(t->directory / io::utf8ToPath(t->binaryFile));
        obj->collectTextRefs([&](const model::TextRef& r) {
            if (!r.isIngame && !r.file.empty())
                addFile(r.fullPath());
        });
        obj->collectChildren(
            [&](const QString&, model::XdbObject* child) { self(child); });
    };
    walk(&src);

    if (files.empty()) {
        res.error = QObject::tr("the widget has no file yet (unsaved reference addon?)");
        return res;
    }

    std::error_code ec;
    for (const auto& [from, rel] : files) {
        if (base::canceled())
            return res;
        if (base::currentJob())
            base::progress(io::toQString(rel), res.copied, static_cast<int>(files.size()));
        const fs::path to = destBase / rel;
        fs::create_directories(to.parent_path(), ec);
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            res.error = QObject::tr("cannot copy %1 → %2 (%3)")
                            .arg(io::toQString(from), io::toQString(to),
                                 QString::fromStdString(ec.message()));
            return res;
        }
        ++res.copied;
    }
    res.widgetXdb = destBase / src.fullPath().lexically_normal().lexically_relative(refNorm);
    res.ok = true;
    return res;
}

} // namespace aoui::app::xfer
