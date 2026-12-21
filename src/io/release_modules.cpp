#include "io/release_modules.h"

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QSet>
#include <QString>

#include "base/fs_util.h"
#include "io/archive_write.h"
#include "io/lua_analysis.h"

namespace aoui::io {
namespace {
[[nodiscard]] QString key(QString name) {
    return QDir::cleanPath(name.replace(u'\\', u'/')).toCaseFolded();
}
} // namespace

bool debugModule(const QByteArray& bytes) {
    auto line = QByteArrayView(bytes);
    if (line.startsWith("\xef\xbb\xbf"))
        line = line.sliced(3);
    const auto end = line.indexOf('\n');
    return line.first(end < 0 ? line.size() : end).trimmed() == "--@debug-module";
}

std::expected<void, QString> stripDebugModules(std::vector<ZipEntry>& entries,
                                               const std::string& prefix) {
    QSet<QString> removed;
    for (const auto& file : entries) {
        if (!file.payload || !hasExtension(file.source, ".lua"))
            continue;
        if (debugModule(*file.payload))
            removed.insert(key(QString::fromStdString(file.entryName.substr(prefix.size()))));
    }
    if (removed.isEmpty())
        return {};
    std::erase_if(entries, [&](const ZipEntry& file) {
        return file.entryName.starts_with(prefix) &&
               removed.contains(key(QString::fromStdString(file.entryName.substr(prefix.size()))));
    });
    for (auto& file : entries) {
        if (!file.entryName.starts_with(prefix))
            continue;
        if (file.payload && hasExtension(file.source, ".lua")) {
            const auto code = QString::fromUtf8(*file.payload);
            const auto tokens = lua::tokenize(code);
            for (std::size_t i = 0; i < tokens.code.size(); ++i) {
                const auto name = tokens.code.at(i).text;
                if (name != u"require" && name != u"dofile" && name != u"loadfile")
                    continue;
                auto argument = i + 1;
                if (argument < tokens.code.size() && tokens.code.at(argument).text == u"(")
                    ++argument;
                if (argument >= tokens.code.size())
                    continue;
                const auto value = tokens.code.at(argument).literal();
                if (value.isEmpty())
                    continue;
                const auto literal = key(value.toString());
                auto module = literal;
                module.replace('.', '/');
                if (removed.contains(literal) || removed.contains(literal + ".lua") ||
                    removed.contains(module + ".lua") ||
                    removed.contains("scripts/" + module + ".lua"))
                    return std::unexpected(QStringLiteral("Debug dependency in %1: %2")
                                               .arg(toQString(file.source), literal));
            }
        }
        if (QString::fromStdString(file.entryName.substr(prefix.size()))
                .compare(QStringLiteral("AddonDesc.(UIAddon).xdb"), Qt::CaseInsensitive) != 0)
            continue;
        QFile input(toQString(file.source));
        QDomDocument doc;
        if (!input.open(QIODevice::ReadOnly) || !doc.setContent(&input))
            return std::unexpected(QStringLiteral("Cannot read ScriptFileRefs"));
        auto refs = doc.documentElement().firstChildElement(QStringLiteral("ScriptFileRefs"));
        bool changed = false;
        for (auto item = refs.firstChildElement(); !item.isNull();) {
            const auto next = item.nextSiblingElement();
            if (removed.contains(key(item.attribute(QStringLiteral("href"))))) {
                refs.removeChild(item);
                changed = true;
            }
            item = next;
        }
        if (changed) {
            // QDomDocument emits UTF-8 bytes but keeps the original XML
            // declaration. Without an encoding declaration UTF-8 is the default.
            const auto first = doc.firstChild();
            if (first.isProcessingInstruction() && first.nodeName() == u"xml")
                doc.removeChild(first);
            file.payload = doc.toByteArray();
        }
    }
    return {};
}
} // namespace aoui::io
