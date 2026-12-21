#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QFileDevice>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringConverter>
#include <QStringList>

#include "base/fs_util.h"

// The widget-prototype catalog: the port of the C# Prototype + Prototypes.json +
// the Widgets/ template asset folder. Each widget/resource type offers a list of
// starting-point "variants": the first is always the blank default, the rest are
// ready-made templates (a styled button, a scrollbar, a window, ...). Picking a
// template stamps out a new widget whose Header.Prototype points at a raw copy of
// the template files dropped into the addon's Widgets/ folder.
//
// The whole Widgets/ tree ships embedded as Qt resources under ":/templates" (see
// resources/templates/templates.qrc), so there is no external data folder to
// locate at runtime.
namespace aoui::io {

namespace fs = std::filesystem;

// std::filesystem::path <-> QString. path::string() uses the native narrow
// encoding, which mangles non-ASCII (e.g. Cyrillic addon paths) on Windows;
// round-trip through UTF-8 (u8string / fromUtf8) instead. The char <-> char8_t
// casts are the sanctioned byte-type aliasing (docs/guideline-exceptions.md#14).
// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
[[nodiscard]] inline QString pathToQString(const fs::path& p) {
    const std::u8string u8 = p.generic_u8string(); // forward slashes, as Qt expects
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}
[[nodiscard]] inline fs::path qstringToPath(const QString& s) {
    const QByteArray u8 = s.toUtf8();
    return fs::path{std::u8string_view{reinterpret_cast<const char8_t*>(u8.constData()),
                                       static_cast<std::size_t>(u8.size())}};
}
// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)

// One selectable starting point for a new widget file. An empty mainFile marks
// the blank default ("Empty"); a non-empty mainFile is a template whose files are
// copied into the addon and referenced as the new widget's prototype.
struct PrototypeVariant {
    QString name;
    QString icon;        // resource-relative icon path, e.g. "Icons/Empty.png"
    QString description; // shown in the dialog
    QString mainFile;    // template prototype file (addon-relative under Widgets/); empty => blank
    QString format;      // WidgetTextView Empty: the .txt format-file contents to author
    QStringList files;   // extra template files to copy alongside mainFile

    [[nodiscard]] bool isTemplate() const { return !mainFile.isEmpty(); }
};

// ":/templates/<rel>" for a catalog-relative path (JSON stores Windows "\" seps).
[[nodiscard]] inline QString templateResource(QString rel) {
    return QStringLiteral(":/templates/") + rel.replace(u'\\', u'/');
}

// Lazily-parsed singleton over the embedded Prototypes.json.
class PrototypeCatalog {
public:
    static const PrototypeCatalog& instance() {
        static const PrototypeCatalog cat;
        return cat;
    }

    // The variants for a widget/resource type, or null if the type has none in
    // the catalog (callers then offer just the blank default).
    [[nodiscard]] const QList<PrototypeVariant>* variantsFor(const QString& type) const {
        const auto it = byType_.constFind(type);
        return it == byType_.constEnd() ? nullptr : &it.value();
    }

    // Every widget/resource type the catalog knows (for the prototype palette).
    [[nodiscard]] QStringList types() const { return byType_.keys(); }

private:
    PrototypeCatalog() {
        QFile f(QStringLiteral(":/templates/Prototypes.json"));
        if (!f.open(QIODevice::ReadOnly))
            return;
        QByteArray json = f.readAll();
        if (json.startsWith("\xEF\xBB\xBF")) // QJsonDocument rejects a UTF-8 BOM
            json.remove(0, 3);
        const QJsonObject root = QJsonDocument::fromJson(json).object();
        for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
            QList<PrototypeVariant> variants;
            for (const auto& pv :
                 it.value().toObject().value(QStringLiteral("Prototypes")).toArray()) {
                const QJsonObject p = pv.toObject();
                PrototypeVariant v;
                v.name = p.value(QStringLiteral("Name")).toString();
                v.icon = p.value(QStringLiteral("Icon")).toString().replace(u'\\', u'/');
                v.description = p.value(QStringLiteral("Description")).toString();
                v.mainFile = p.value(QStringLiteral("MainFile")).toString();
                v.format = p.value(QStringLiteral("Format")).toString();
                for (const auto& fv : p.value(QStringLiteral("Files")).toArray())
                    v.files << fv.toString();
                variants.push_back(std::move(v));
            }
            byType_.insert(it.key(), std::move(variants));
        }
    }

    QHash<QString, QList<PrototypeVariant>> byType_;
};

// Write a UTF-16LE (BOM) text file -- the game's .txt format-file encoding
// (Encoding.Unicode in the C#). Returns false on any filesystem error.
[[nodiscard]] inline bool writeUtf16File(const fs::path& path, const QString& text) {
    std::error_code ec;
    if (path.has_parent_path())
        fs::create_directories(path.parent_path(), ec);
    QFile f(pathToQString(path));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    QStringEncoder enc(QStringConverter::Utf16LE);
    const QByteArray body = enc(text);
    return f.write("\xff\xfe", 2) == 2 && f.write(body) == body.size();
}

// The outcome of stamping a template into an addon.
struct TemplateInstall {
    bool ok = false;
    QString error;
    std::string prototypeHref; // game-ready relative href from newWidgetDir -> copied mainFile
    // The files this install put where there was none. A file that was already
    // there (an earlier widget made from the same template) is overwritten with
    // the same bytes and is NOT listed: it is not this install's to take back.
    std::vector<fs::path> created;
};

// Take back what an install put into the addon: the files it created, and
// nothing that stood there before it. For the caller whose next step failed --
// a template nothing refers to is litter in the author's folder.
inline void removeInstalled(const TemplateInstall& install) {
    for (const fs::path& file : install.created) {
        std::error_code ec;
        fs::remove(file, ec); // best effort: there is no one left to tell
    }
}

// Copy a template variant's files (mainFile + files[]) from the embedded catalog
// into <addonRoot>/Widgets/<same-relative-path> as RAW byte copies (never through
// the serializer, so the hand-authored templates stay byte-exact -- mirrors the
// C# File.Copy), and return the prototype href the new widget should carry.
[[nodiscard]] inline TemplateInstall installTemplate(const PrototypeVariant& v,
                                                     const fs::path& addonRoot,
                                                     const fs::path& newWidgetDir) {
    const fs::path destRoot = resolveCaseInsensitive(addonRoot / "Widgets");
    TemplateInstall install;
    const auto copyOne = [&](const QString& relBackslashed) -> QString {
        const QString rel = QString(relBackslashed).replace(u'\\', u'/');
        if (rel.isEmpty())
            return {};
        const QString src = QStringLiteral(":/templates/") + rel;
        if (!QFile::exists(src))
            return QObject::tr("template file missing from catalog: %1").arg(rel);
        const fs::path dst = destRoot / qstringToPath(rel);
        std::error_code ec;
        if (dst.has_parent_path())
            fs::create_directories(dst.parent_path(), ec);
        const QString dstStr = pathToQString(dst);
        const bool stoodThere = QFile::exists(dstStr);
        QFile::remove(dstStr); // QFile::copy won't overwrite
        if (!QFile::copy(src, dstStr))
            return QObject::tr("could not write %1").arg(dstStr);
        if (!stoodThere)
            install.created.push_back(dst);
        // Resource copies come read-only; make the addon file writable/editable.
        QFile::setPermissions(dstStr, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                          QFileDevice::ReadGroup | QFileDevice::ReadOther);
        return {};
    };

    // A refusal part-way takes back the part that was made: the caller gets
    // either the whole template or the folder it had.
    const auto refused = [&install](const QString& why) {
        removeInstalled(install);
        return TemplateInstall{.ok = false, .error = why, .prototypeHref = {}, .created = {}};
    };
    if (v.mainFile.isEmpty())
        return refused(QObject::tr("variant has no MainFile"));
    if (const QString e = copyOne(v.mainFile); !e.isEmpty())
        return refused(e);
    for (const QString& file : v.files)
        if (const QString e = copyOne(file); !e.isEmpty())
            return refused(e);

    const fs::path mainDst = destRoot / qstringToPath(QString(v.mainFile).replace(u'\\', u'/'));
    install.ok = true;
    install.prototypeHref = pathToUtf8Generic(fs::relative(mainDst, newWidgetDir));
    return install;
}

} // namespace aoui::io
