#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QObject>
#include <QString>

#include "app/path_util.h"
#include "base/ascii.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/archive_write.h"
#include "io/lua_analysis.h"
#include "io/pak.h"
#include "io/release_modules.h"
#include "model/textures.h"
#include "model/xdb_object.h"

// File ▸ Export Addon: pack the addon into a player-ready zip holding only the
// files the addon actually uses. The live set = every .xdb/.bin the loaded
// graph reaches, plus anything a script mentions by base name (Lua loads
// resources by name at runtime — the validator's dead-resource rule, inverted);
// scripts and text resources always ship. Editor litter (source images, core
// dumps, backups, nested archives, VCS dirs) never does.
namespace aoui::app::pack {

namespace fs = std::filesystem;

enum class Profile : std::uint8_t { Release, Debug };

struct ScriptBuffer {
    fs::path file;
    QByteArray bytes;
};

struct ExportPlan {
    std::optional<ScriptBuffer> buffer{};
    std::map<fs::path, QByteArray> changes{};
    std::vector<fs::path> files;  // absolute paths that ship
    std::vector<QString> skipped; // "relative — reason", for the Output log
};

namespace detail {

using base::toLower;

[[nodiscard]] inline bool isJunkName(const std::string& lowerName) {
    // Only core and core.<pid> are dumps. Core.lua is an addon script.
    if (lowerName == "core" || (lowerName.starts_with("core.") && lowerName.size() > 5 &&
                                lowerName.find_first_not_of("0123456789", 5) == std::string::npos))
        return true;
    if (lowerName.ends_with('~') || lowerName.ends_with(".bak"))
        return true;
    return lowerName == "thumbs.db" || lowerName == ".ds_store" || lowerName == "desktop.ini";
}

[[nodiscard]] inline bool isSourceImage(const fs::path& p) {
    for (const char* ext : {".psd", ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".xcf"})
        if (hasExtension(p, ext))
            return true;
    return false;
}

[[nodiscard]] inline bool isNestedArchive(const fs::path& p) {
    for (const char* ext : {".zip", ".rar", ".7z", ".pak"})
        if (hasExtension(p, ext))
            return true;
    return false;
}

// Any path component hidden or VCS-ish ('.git', '.svn', '.claude'...).
[[nodiscard]] inline bool inHiddenDir(const fs::path& relative) {
    for (const fs::path& part : relative)
        if (const std::string s = io::pathToUtf8(part); s.size() > 1 && s.front() == '.')
            return true;
    return false;
}

} // namespace detail

// Decide what ships. `root` is the loaded addon graph rooted at `addonRoot`.
[[nodiscard]] inline ExportPlan planAddonExport(model::XdbObject* root, const fs::path& addonRoot,
                                                std::optional<ScriptBuffer> buffer = {}) {
    ExportPlan plan;
    plan.buffer = std::move(buffer);
    const auto norm = [](const fs::path& p) {
        return detail::toLower(io::pathToUtf8(p.lexically_normal()));
    };

    // Every file the graph points at: each reachable object's own .xdb, plus
    // texture binaries.
    std::unordered_set<std::string> reachable;
    std::unordered_set<model::XdbObject*> seen;
    const auto walk = [&](this auto&& self, model::XdbObject* obj) -> void {
        if (obj == nullptr || !seen.insert(obj).second)
            return;
        if (!obj->isIngame) {
            reachable.insert(norm(obj->fullPath()));
            if (const auto* t = dynamic_cast<const model::UITexture*>(obj);
                t != nullptr && !t->binaryFile.empty())
                reachable.insert(norm(t->directory / io::utf8ToPath(t->binaryFile)));
        }
        obj->collectChildren([&](const QString&, model::XdbObject* child) { self(child); });
    };
    walk(root);

    // Lowercased Lua concatenation: a resource whose base name a script mentions
    // is loaded by name at runtime and must ship even when no widget links it.
    std::string luaText;
    std::error_code ec;
    const bool manifest = fs::is_regular_file(addonRoot / "addon-manifest.json", ec);
    for (fs::recursive_directory_iterator it(addonRoot, ec), end; it != end && !base::canceled();
         it.increment(ec)) {
        if (ec)
            break;
        if (io::pathToUtf8(it->path().filename()).starts_with(".aoui-work-")) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_symlink(ec) && it->is_regular_file(ec) && hasExtension(it->path(), ".lua")) {
            if (plan.buffer && plan.buffer->file == it->path()) {
                luaText += detail::toLower(plan.buffer->bytes.toStdString());
                continue;
            }
            QFile f(io::toQString(it->path()));
            if (f.open(QIODevice::ReadOnly))
                luaText += detail::toLower(f.readAll().toStdString());
        }
    }

    for (fs::recursive_directory_iterator it(addonRoot, ec), end; it != end && !base::canceled();
         it.increment(ec)) {
        if (ec)
            break;
        if (io::pathToUtf8(it->path().filename()).starts_with(".aoui-work-")) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_symlink(ec) || !it->is_regular_file(ec))
            continue;
        const fs::path& p = it->path();
        const fs::path rel = p.lexically_relative(addonRoot);
        const QString relQ = QString::fromStdString(io::pathToUtf8(rel));
        const std::string lowerName = detail::toLower(io::pathToUtf8(p.filename()));
        if (detail::inHiddenDir(rel)) {
            plan.skipped.push_back(
                QObject::tr("%1 — hidden / VCS directory").arg(relQ));
            continue;
        }
        if (detail::isJunkName(lowerName)) {
            plan.skipped.push_back(QObject::tr("%1 — editor litter").arg(relQ));
            continue;
        }
        if (detail::isSourceImage(p)) {
            plan.skipped.push_back(
                QObject::tr("%1 — source image (the game loads .bin textures)").arg(relQ));
            continue;
        }
        if (detail::isNestedArchive(p)) {
            plan.skipped.push_back(QObject::tr("%1 — nested archive").arg(relQ));
            continue;
        }
        if ((hasExtension(p, ".xdb") || hasExtension(p, ".bin")) &&
            !reachable.contains(norm(p))) {
            const std::string stem = detail::toLower(io::pathToUtf8(p.filename()));
            const std::string base = stem.substr(0, stem.find('.'));
            if (base.empty() || luaText.find(base) == std::string::npos) {
                plan.skipped.push_back(
                    QObject::tr("%1 — not referenced by any widget or script").arg(relQ));
                continue;
            }
        }
        // FMODProject refers to the converted project and banks by file name.
        // The texture reachability walk above does not see those files.
        if (manifest && rel != "addon-manifest.json" && !hasExtension(p, ".lua") &&
            !hasExtension(p, ".xdb") && !hasExtension(p, ".bin") && !hasExtension(p, ".txt") &&
            !hasExtension(p, ".bev") && !hasExtension(p, ".bsb")) {
            plan.skipped.push_back(QObject::tr("%1 — outside registry package format").arg(relQ));
            continue;
        }
        plan.files.push_back(p);
    }
    return plan;
}

// ZIP extracts under Addons/. PAK starts at the game data root.
[[nodiscard]] inline std::expected<std::size_t, QString>
exportAddonZip(const ExportPlan& plan, const fs::path& addonRoot, const fs::path& outZip,
               Profile profile = Profile::Release) {
    const bool pak = hasExtension(outZip, ".pak");
    if (!pak && !hasExtension(outZip, ".zip"))
        return std::unexpected(QObject::tr("Choose a .zip or .pak file."));
    std::error_code ec;
    const auto normalized = fs::absolute(addonRoot, ec).lexically_normal();
    const auto folder = normalized.has_filename() ? normalized : normalized.parent_path();
    const auto name = io::pathToUtf8(folder.filename());
    if (ec || name.empty() || name.contains('\\') || !io::isSafeEntryName(name))
        return std::unexpected(QObject::tr("Invalid addon folder name."));
    const std::string top = (pak ? "Mods/Addons/" : "") + name + "/";
    bool hasDescriptor = false;
    std::unordered_set<std::string> directories;
    const std::string outNorm =
        detail::toLower(io::pathToUtf8(outZip.lexically_normal()));
    std::vector<io::ZipEntry> entries;
    entries.reserve(plan.files.size());
    int done = 0;
    for (const fs::path& p : plan.files) {
        if (base::canceled())
            return std::unexpected(QObject::tr("Canceled"));
        if (base::currentJob())
            base::progress(io::toQString(p.filename()), ++done,
                           static_cast<int>(plan.files.size()));
        if (detail::toLower(io::pathToUtf8(p.lexically_normal())) == outNorm)
            continue; // never pack the archive being written
        auto rel = io::pathToUtf8Generic(p.lexically_relative(addonRoot));
        if (!io::isSafeEntryName(rel) || rel.contains('\\'))
            return std::unexpected(QObject::tr("Invalid addon entry: %1").arg(io::toQString(p)));
        if (detail::toLower(rel) == "addondesc.(uiaddon).xdb") {
            if (pak)
                rel = "AddonDesc.(UIAddon).xdb";
            hasDescriptor = true;
        }
        const auto path = top + rel;
        if (pak) {
            for (auto pos = path.find('/'); pos != std::string::npos;
                 pos = path.find('/', pos + 1)) {
                const auto directory = path.substr(0, pos + 1);
                // The PAK reader folds case. A Linux checkout may have both
                // Scripts/ and scripts/ with distinct files. Emit one directory
                // record while preserving every file and checking its CRC.
                if (directories.insert(detail::toLower(directory)).second)
                    entries.push_back({.source = {}, .entryName = directory});
            }
        }
        auto& entry = entries.emplace_back(io::ZipEntry{.source = p, .entryName = path});
        if (const auto change = plan.changes.find(p); change != plan.changes.end())
            entry.payload = change->second;
        if (plan.buffer && plan.buffer->file == p)
            entry.payload = plan.buffer->bytes;
        if (profile == Profile::Release && hasExtension(p, ".lua")) {
            QFile input(io::toQString(p));
            if (!entry.payload && !input.open(QIODevice::ReadOnly))
                return std::unexpected(input.errorString());
            const auto bytes = entry.payload ? *entry.payload : input.readAll();
            if (io::debugModule(bytes)) {
                entry.payload = bytes;
                continue;
            }
            auto payload = io::lua::releaseSource(bytes);
            if (input.error() != QFileDevice::NoError)
                return std::unexpected(input.errorString());
            if (!payload)
                return std::unexpected(io::toQString(p) + QStringLiteral(": ") + payload.error());
            const auto source = QString::fromUtf8(*payload);
            const auto errors = io::lua::violations(source, io::lua::policyFor(p, source));
            if (!errors.empty())
                return std::unexpected(QStringLiteral("%1:%2: %3")
                                           .arg(io::toQString(p))
                                           .arg(errors.front().line)
                                           .arg(io::lua::explanation(errors.front().text)));
            entry.payload = std::move(*payload);
        }
    }
    if (pak && !hasDescriptor)
        return std::unexpected(QObject::tr("Missing AddonDesc.(UIAddon).xdb in addon root."));
    if (profile == Profile::Release)
        if (auto result = io::stripDebugModules(entries, top); !result)
            return std::unexpected(result.error());
    if (const auto written = io::writeZipArchive(outZip, entries); !written)
        return std::unexpected(written.error());
    // PAK adds directory records. The UI reports only files actually shipped.
    return entries.size() - directories.size();
}

} // namespace aoui::app::pack
