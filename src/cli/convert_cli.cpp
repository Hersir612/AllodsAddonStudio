#include "cli/modes.h"

// почему NOLINT: `stdout` -- макрос; хостовая карта заголовков clang относит
// его к <stdio.h> и зовёт <cstdio> лишним, а на mingw-полосе без <cstdio> имя
// ничьё (см. docs/guideline-exceptions.md#9).
#include <cstdio> // NOLINT(misc-include-cleaner)
#include <filesystem>
#include <optional>
#include <string>
#include <vector>


#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTextStream>

#include "base/fs_util.h"
#include "io/project.h"
#include "io/sound_import.h"
#include "io/texture_import.h"
#include "io/texture_loader.h"
#include "io/texture_source.h"
#include "model/textures.h"

namespace aoui::cli {

// `--convert-texture <image> <out.(UITexture).xdb> [DXT1|DXT5] [--mips]`: convert
// a JPEG/PNG/PSD to an Allods texture (.bin + descriptor).
int convertTexture(const QString& image, const QString& outXdb, const QString& type,
                   aoui::io::Mipmaps mips) {
    QTextStream out(stdout);
    if (image.isEmpty() || outXdb.isEmpty()) {
        out << "usage: --convert-texture <image.png|jpg|psd> <out.(UITexture).xdb> "
               "[DXT1|DXT5] [--mips]\n";
        return 2;
    }
    const auto r = aoui::io::importImageAsTexture(image, outXdb, type, mips);
    if (!r.ok) {
        out << "convert failed: " << r.error << "\n";
        return 1;
    }
    out << "Wrote " << r.xdbPath << " + " << QFileInfo(r.binPath).fileName() << "  (" << r.type
        << " " << r.storW << "x" << r.storH << ", content " << r.realW << "x" << r.realH << ", "
        << r.mips << " mip" << (r.mips == 1 ? "" : "s") << ")\n";
    return 0;
}

// `--export-texture <in.(UITexture).xdb> <out.png>`: decode an Allods texture
// (the .bin its descriptor references) back into a PNG.
int exportTexture(const QString& inXdb, const QString& outPng) {
    QTextStream out(stdout);
    if (inXdb.isEmpty() || outPng.isEmpty()) {
        out << "usage: --export-texture <in.(UITexture).xdb> <out.png>\n";
        return 2;
    }
    const std::filesystem::path xdb = aoui::io::toPath(inXdb);
    aoui::io::Project project{xdb.parent_path()};
    const auto* tex = dynamic_cast<const aoui::model::UITexture*>(project.load(xdb));
    if (tex == nullptr) {
        out << "not a loadable UITexture descriptor: " << inXdb << "\n";
        return 1;
    }
    QFile bin(aoui::io::toQString(tex->directory / aoui::io::utf8ToPath(tex->binaryFile)));
    if (tex->binaryFile.empty() || !bin.open(QIODevice::ReadOnly)) {
        out << "cannot open the texture's .bin: " << QString::fromStdString(tex->binaryFile)
            << "\n";
        return 1;
    }
    const std::optional<QImage> img = aoui::io::decodeAllodsTexture(
        bin.readAll(), tex->width.value_or(0), tex->height.value_or(0),
        tex->realWidth.value_or(0), tex->realHeight.value_or(0),
        QString::fromStdString(tex->type));
    if (!img || !img->save(outPng, "PNG")) {
        out << "decode/save failed (corrupt .bin or unwritable output?)\n";
        return 1;
    }
    out << "Wrote " << outPng << "  (" << img->width() << "x" << img->height() << ", from "
        << QString::fromStdString(tex->type) << ")\n";
    return 0;
}

// `--convert-sounds <outDir> <project> <group> [--vorbis|--mp3|--pcm] [--quality N]
//  [--mono] [--bitrate N] <audio...>`:
// build an Allods addon sound bank (.bsb/.bev + 2 XDBs) from wav/mp3/ogg/flac files.
// Default codec is Vorbis (what real game banks use); quality 45 = the proven
// game setting, bitrate applies to MP3 only.
int convertSounds(const QStringList& a) {
    QTextStream out(stdout);
    aoui::io::SoundImportOptions opt;
    opt.outDir = a.value(2);
    opt.projectName = a.value(3);
    opt.groupName = a.value(4);
    std::vector<aoui::io::SoundImportItem> items;
    for (int i = 5; i < a.size(); ++i) {
        const QString& s = a.at(i);
        if (s == QLatin1String("--vorbis")) { opt.codec = aoui::io::SoundCodec::Vorbis; continue; }
        if (s == QLatin1String("--mp3")) { opt.codec = aoui::io::SoundCodec::Mp3; continue; }
        if (s == QLatin1String("--pcm")) { opt.codec = aoui::io::SoundCodec::Pcm16; continue; }
        if (s == QLatin1String("--quality")) { opt.vorbisQuality = a.value(++i).toInt(); continue; }
        if (s == QLatin1String("--mono")) { opt.mono = true; continue; }
        if (s == QLatin1String("--bitrate")) { opt.bitrateKbps = a.value(++i).toInt(); continue; }
        items.push_back({.audioPath = s, .name = {}});
    }
    if (opt.outDir.isEmpty() || opt.projectName.isEmpty() || opt.groupName.isEmpty() || items.empty()) {
        out << "usage: --convert-sounds <outDir> <project> <group> [--vorbis|--mp3|--pcm] "
               "[--quality N] [--mono] [--bitrate N] <audio1.wav|mp3|ogg|flac> [audio2 ...]\n";
        return 2;
    }
    const auto r = aoui::io::importSoundsAsBank(opt, items);
    if (!r.ok) { out << "convert failed: " << r.error << "\n"; return 1; }
    out << "Wrote " << r.soundCount << " sounds -> " << QFileInfo(r.bsbPath).fileName() << " + "
        << QFileInfo(r.bevPath).fileName() << " + " << QFileInfo(r.fmodXdbPath).fileName() << " + "
        << QFileInfo(r.relatedXdbPath).fileName() << "\n";
    return 0;
}

} // namespace aoui::cli
