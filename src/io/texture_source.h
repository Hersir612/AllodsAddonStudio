#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "base/fs_util.h"
#include "base/job.h"

// Sidecars linking an imported texture to its source image, so the artist can
// iterate on the PNG/PSD and re-run one command instead of repeating the whole
// import. Each import writes `.<descriptor name>.aouisrc` next to the
// descriptor — a tiny JSON with the source path (relative to the folder when
// possible), the DXT type and the mip flag. The dot name keeps it invisible to
// the game, out of Export Addon and out of the dead-resource scan.
namespace aoui::io {

namespace fs = std::filesystem;

// Whether an import builds the halved levels below the image itself. Named,
// because `import(image, xdb, type, true)` says nothing at the call.
enum class Mipmaps : std::uint8_t { None, Generate };

struct TextureSourceLink {
    fs::path sidecar; // the .aouisrc file itself
    fs::path xdb;     // the (UITexture).xdb it belongs to
    fs::path source;  // the source image, absolute
    QString type;     // "DXT1" / "DXT5" / "" = auto by alpha
    Mipmaps mips = Mipmaps::None;
    bool sourceExists = false;
    bool changed = false; // source newer than the descriptor
};

[[nodiscard]] inline fs::path textureSidecarPath(const fs::path& xdbPath) {
    return xdbPath.parent_path() / utf8ToPath("." + pathToUtf8(xdbPath.filename()) + ".aouisrc");
}

// Remember where `xdbPath` was imported from. Failures are ignored — the link
// is a convenience, never a reason to fail an import.
inline void writeTextureSource(const QString& xdbPath, const QString& imagePath,
                               const QString& type, Mipmaps mips) {
    const fs::path xdb = toPath(xdbPath).lexically_normal();
    const fs::path img = toPath(imagePath).lexically_normal();
    std::error_code ec;
    const fs::path rel = fs::relative(img, xdb.parent_path(), ec);
    QJsonObject o;
    o.insert(QStringLiteral("source"),
             toQString(!ec && !rel.empty() ? rel : img));
    o.insert(QStringLiteral("type"), type);
    o.insert(QStringLiteral("mips"), mips == Mipmaps::Generate);
    if (QFile f(toQString(textureSidecarPath(xdb))); f.open(QIODevice::WriteOnly))
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

// Every texture-source link under `root`, with `changed` set when the source
// image is newer than its descriptor (or the descriptor is gone).
[[nodiscard]] inline std::vector<TextureSourceLink> scanTextureSources(const fs::path& root) {
    std::vector<TextureSourceLink> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; it != end && !base::canceled();
         it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        const fs::path& p = it->path();
        const std::string name = pathToUtf8(p.filename());
        if (!name.starts_with('.') || !name.ends_with(".aouisrc"))
            continue;
        QFile f(toQString(p));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        const QString source = o.value(QStringLiteral("source")).toString();
        if (source.isEmpty())
            continue;
        TextureSourceLink link;
        link.sidecar = p;
        // ".<xdb name>.aouisrc" -> "<xdb name>"
        link.xdb = p.parent_path() /
                   utf8ToPath(name.substr(1, name.size() - 1 - std::string(".aouisrc").size()));
        fs::path src = toPath(source);
        if (src.is_relative())
            src = p.parent_path() / src;
        link.source = src.lexically_normal();
        link.type = o.value(QStringLiteral("type")).toString();
        link.mips = o.value(QStringLiteral("mips")).toBool() ? Mipmaps::Generate : Mipmaps::None;
        link.sourceExists = fs::exists(link.source, ec);
        if (link.sourceExists) {
            const auto srcTime = fs::last_write_time(link.source, ec);
            const bool xdbThere = fs::exists(link.xdb, ec);
            link.changed = !xdbThere || (!ec && srcTime > fs::last_write_time(link.xdb, ec));
        }
        out.push_back(std::move(link));
    }
    return out;
}

} // namespace aoui::io
