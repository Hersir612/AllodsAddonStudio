#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <optional>

#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include "app/addon_export.h"
#include "app/dependencies.h"
#include "app/manifest.h"
#include "base/fs_util.h"
#include "cli/common.h"
#include "cli/emulate_run.h"
#include "cli/modes.h"
#include "io/archive_extract.h"
#include "io/lua_analysis.h"
#include "io/pak.h"
#include "io/project.h"
#include "model/ui_addon.h"

namespace aoui::cli {
namespace {
constexpr qint64 kMiB = qint64{1024} * 1024;

[[nodiscard]] QByteArray read(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 16 * kMiB)
        return {};
    return f.readAll();
}

void checkResources(const QJsonObject& manifest, const QString& source, const QString& version,
                    QStringList& errors) {
    const auto changes =
        manifest.value("changelog").toObject().value("ru").toString("CHANGELOG.md");
    const auto heading = QRegularExpression(
        QStringLiteral(R"((?im)^\h*(?:#+\h*|Изменения\h+|Version\h+)?\[?v?%1(?=\]|:|\s|$))")
            .arg(QRegularExpression::escape(version)));
    if (!heading.match(QString::fromUtf8(read(app::resourcePath(source, changes)))).hasMatch())
        errors << "Missing changelog section for " + version;
    if (manifest.isEmpty())
        return;
    QStringList docs{manifest.value("license").toObject().value("file").toString()};
    for (const auto& localized :
         {manifest.value("description").toObject().value("full"), manifest.value("changelog")})
        for (const auto& doc : localized.toObject())
            docs << doc.toString();
    const auto readme =
        manifest.value("assets").toObject().value("docs").toObject().value("readme");
    if (readme.isString())
        docs << readme.toString();
    for (const auto& doc : docs) {
        const auto data = read(app::resourcePath(source, doc));
        if (data.isEmpty() || data.size() > kMiB / 2 || !data.isValidUtf8())
            errors << "Missing or invalid document " + doc;
    }
    const auto images = manifest.value("assets").toObject().value("images").toObject();
    for (const auto& image : app::manifestImages(manifest)) {
        const auto path = app::resourcePath(source, image);
        QImageReader reader(path);
        const auto size = reader.size();
        const bool icon = images.value("icon") == image;
        const qint64 limit = icon ? kMiB / 2 : images.value("main") == image ? 3 * kMiB : 5 * kMiB;
        if (path.isEmpty() || QFileInfo(path).size() > limit || !size.isValid() ||
            size.width() * qint64{size.height()} > 12000000 || (icon && size != QSize(256, 256)) ||
            reader.imageCount() > 1 || reader.read().isNull())
            errors << "Invalid registry image " + image;
    }
}

// Accept literal VERSION, local VERSION and Addon.VERSION assignments.
// The version fields inside table constructors describe the data in those tables.
void collectVersions(const QByteArray& bytes, QStringList& versions) {
    const auto code = QString::fromLatin1(bytes);
    const auto tokens = io::lua::tokenize(code);
    qsizetype tables = 0;
    for (qsizetype i = 0; i + 2 < std::ssize(tokens.code); ++i) {
        const auto token = tokens.at(i);
        if (token == u"{")
            ++tables;
        if (token == u"}" && tables > 0)
            --tables;
        if (tables != 0 || token != u"VERSION" || tokens.at(i + 1) != u"=" ||
            tokens.at(i + 3) == u"..")
            continue;
        const auto literal = tokens.code.at(static_cast<std::size_t>(i + 2)).literal();
        if (!literal.isNull())
            versions << literal.toString();
    }
}

[[nodiscard]] bool validXdb(const QByteArray& data) {
    QXmlStreamReader xml(data);
    while (!xml.atEnd()) {
        if (xml.readNext() == QXmlStreamReader::DTD)
            return false;
    }
    return !xml.hasError();
}

[[nodiscard]] bool validDescriptor(const QByteArray& data, const QString& folder,
                                   const QString& version) {
    QDomDocument doc;
    if (!doc.setContent(data))
        return false;
    const auto root = doc.documentElement();
    return root.tagName() == "UIAddon" && root.firstChildElement("Name").text() == folder &&
           root.firstChildElement("userAddonInfo").firstChildElement("version").text() == version;
}

// Compare file contents independently of timestamps, order and compression.
// Extract only validated bytes, then run that exact build.
void verifyPackage(const QString& package, const QString& expected, const QString& prefix,
                   const QString& version, const QString& dest, QStringList& errors) {
    const auto actual = io::PakArchive::open(io::toPath(package));
    const auto built = io::PakArchive::open(io::toPath(expected));
    if (!actual || !built || QFileInfo(package).size() > 50 * kMiB ||
        actual->entries().size() > 10000) {
        errors << "Invalid or oversized ZIP/PAK";
        return;
    }
    QSet<QString> missing;
    for (const auto& entry : built->entries())
        if (!entry.isDirectory())
            missing.insert(QString::fromStdString(entry.name));
    quint64 size = 0;
    QStringList versions;
    QSet<QString> seen;
    const auto descriptor = prefix + "AddonDesc.(UIAddon).xdb";
    const auto folder = prefix.section('/', -2, -2);
    if (!missing.contains(descriptor))
        errors << "Missing package descriptor";
    for (const auto& entry : actual->entries()) {
        const auto name = QString::fromStdString(entry.name);
        const auto pathName = entry.isDirectory() ? name.chopped(1) : name;
        const auto key = pathName.toCaseFolded();
        if (!io::isSafeEntryName(entry.name) || !app::validRegistryPath(pathName) ||
            seen.contains(key)) {
            errors << "Duplicate or invalid package path " + name;
            return;
        }
        seen.insert(key);
        if (entry.isDirectory() && (prefix.startsWith(name) || name.startsWith(prefix)))
            continue;
        if (!name.startsWith(prefix) || !missing.remove(name) ||
            entry.uncompressedSize > 16 * kMiB || entry.uncompressedSize > 150 * kMiB - size) {
            errors << "Invalid package entry " + name;
            return;
        }
        size += entry.uncompressedSize;
        const auto bytes = actual->read(entry);
        const auto* original = built->find(entry.name);
        if (!bytes || !original || built->read(*original) != bytes) {
            errors << "Release content mismatch " + name;
            return;
        }
        const auto path = QDir(dest).filePath(name);
        QFile file(path);
        if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !file.open(QIODevice::WriteOnly) ||
            file.write(*bytes) != bytes->size() || !file.flush()) {
            errors << "Cannot unpack " + name;
            return;
        }
        if (bytes->startsWith("MZ") || bytes->startsWith("PK\x03\x04") ||
            bytes->startsWith("\x7f"
                              "ELF")) {
            errors << "Unexpected binary " + name;
        } else if (name.endsWith(".lua", Qt::CaseInsensitive)) {
            if (bytes->startsWith('\x1b') || bytes->contains('\0'))
                errors << "Unreadable Lua " + name;
            collectVersions(*bytes, versions);
        } else if (name.endsWith(".xdb", Qt::CaseInsensitive)) {
            if (!validXdb(*bytes) ||
                (name == descriptor && !validDescriptor(*bytes, folder, version)))
                errors << "Invalid XDB " + name;
        }
    }
    if (versions.isEmpty())
        errors << "Missing Lua VERSION";
    else if (versions.size() != 1)
        errors << "Ambiguous Lua VERSION";
    else if (versions.first() != version)
        errors << "Lua version mismatch: " + versions.first();
    if (!missing.isEmpty())
        errors << "Missing package entries: " + missing.values().join(", ");
}
} // namespace

int checkRelease(const QStringList& args) {
    QStringList errors;
    QJsonObject result;
    const auto finish = [&] {
        result.insert("passed", errors.isEmpty());
        result.insert("errors", QJsonArray::fromStringList(errors));
        QTextStream(stdout) << QJsonDocument(result).toJson();
        return errors.isEmpty() ? 0 : 1;
    };
    QMap<QString, QString> flags;
    for (qsizetype i = 3; i < args.size(); ++i) {
        const auto& key = args.at(i);
        if (key == "--json")
            continue;
        if (!QStringList{"--source", "--package", "--tag", "--test", "--common", "--game-root",
                         "--ticks"}
                 .contains(key) ||
            flags.contains(key) || args.value(i + 1).isEmpty()) {
            errors << "Invalid release option " + key;
            return finish();
        }
        flags.insert(key, args.at(++i));
    }
    const auto tag = flags.value("--tag");
    const auto descriptor =
        args.size() < 3
            ? std::nullopt
            : io::findAddonDesc(io::toPath(QFileInfo(args.value(2)).absoluteFilePath()));
    if (args.size() < 3 || !descriptor || tag.size() >= 100 ||
        !QRegularExpression(
             R"(^v?(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})(?:-[a-zA-Z0-9-]+(?:\.[a-zA-Z0-9-]+)*)?$)")
             .match(tag)
             .hasMatch()) {
        errors << "usage: --check-release <addon folder> --tag vX.Y.Z [--source repository] "
                  "[--package file] [--test file]";
        return finish();
    }
    if (tag.contains('-')) {
        for (const auto& part : tag.mid(tag.indexOf('-') + 1).split('.'))
            if (part.size() > 1 && part.startsWith('0') &&
                std::ranges::all_of(part, [](QChar c) { return c.isDigit(); }))
                errors << "Invalid numeric prerelease identifier";
    }
    const auto root = descriptor->parent_path();
    const auto folder = io::toQString(root.filename());
    const auto source = flags.value("--source", io::toQString(root));
    const auto version = tag.startsWith('v') ? tag.mid(1) : tag;
    const auto path = QDir(source).filePath("addon-manifest.json");
    for (const auto& directory : {source, io::toQString(root)})
        for (const auto* other : {"addon-manifest.yml", "addon-manifest.yaml"})
            if (QFileInfo::exists(QDir(directory).filePath(other)))
                errors << "Expected exactly one JSON manifest in " + directory;
    const auto bytes = read(path);
    const auto manifest = QJsonDocument::fromJson(bytes).object();
    const auto staged = io::toQString(root / "addon-manifest.json");
    if (QFileInfo::exists(path) || QFileInfo::exists(staged)) {
        errors << app::checkManifest(bytes);
        if (QFileInfo(path).isSymLink() || QFileInfo(staged).isSymLink())
            errors << "The manifest cannot be a symbolic link";
        if (bytes != read(staged))
            errors << "Manifest bytes differ from source";
        if (manifest.value("installName").toString(manifest.value("name").toString()) != folder)
            errors << "Manifest installation name differs from folder";
    }
    const auto asset =
        manifest.value("release").toObject().value("asset").toString(folder + ".zip");
    const QTemporaryDir scratch;
    const auto expected = scratch.filePath(asset);
    const auto package = flags.value("--package", expected);
    if (QFileInfo(package).fileName() != asset || !scratch.isValid())
        errors << "Invalid release asset " + asset;
    io::Project project(root);
    project.setGameResources(cliGameResources(args, root));
    auto* addon = dynamic_cast<model::UIAddon*>(project.load(*descriptor));
    if (!addon || QString::fromStdString(addon->Name) != folder ||
        QString::fromStdString(addon->userAddonInfo.version) != version)
        errors << "XDB name or version mismatch";
    errors << app::deps::validate(io::toQString(root));
    checkResources(manifest, source, version, errors);
    if (!errors.isEmpty())
        return finish();
    const auto plan = app::pack::planAddonExport(addon, root);
    if (const auto packed = app::pack::exportAddonZip(plan, root, io::toPath(expected)); !packed) {
        errors << packed.error();
        return finish();
    }
    const auto prefix =
        (asset.endsWith(".pak") ? QStringLiteral("Mods/Addons/") : QString{}) + folder + "/";
    verifyPackage(package, expected, prefix, version, scratch.path(), errors);
    if (!errors.isEmpty())
        return finish();
    EmulateSettings settings;
    settings.output = EmulateSettings::Output::Json;
    settings.commonScriptsDir = io::toPath(flags.value("--common"));
    settings.testFile = flags.value("--test");
    if (!settings.testFile.isEmpty()) {
        settings.testSource = read(settings.testFile);
        if (settings.testSource.isEmpty())
            errors << "Cannot read test";
    }
    bool ok = false;
    settings.ticks = flags.value("--ticks", "60").toInt(&ok);
    if (!ok || settings.ticks < 0)
        errors << "Invalid ticks";
    if (!errors.isEmpty())
        return finish();
    QTextStream log(stderr);
    const auto run = emulateOne(io::toPath(scratch.filePath(prefix + "AddonDesc.(UIAddon).xdb")),
                                settings, args, log);
    if (!run || run->report.exitCode() != 0 || run->report.scriptsMissing != 0)
        errors << "Packaged addon failed";
    if (run) {
        auto report = run->report.toJson();
        report.insert("path", asset);
        result.insert("run", report);
    }
    return finish();
}
} // namespace aoui::cli
