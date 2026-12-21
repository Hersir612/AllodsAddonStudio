#pragma once

#include <expected>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>

namespace aoui::io {

// The plugin API's LuaCATS stubs (resources/plugins/meta/aoui.lua), unpacked
// where lua-language-server can read them.
//
// The same shape as ensureLspStubs(), and deliberately a second function rather
// than a parameter on the first: the two stub libraries answer different
// questions (what the GAME's Lua offers an addon, what the EDITOR offers a
// plugin), a plugin's file must not see the game's API in its completions, and
// an addon's script must not see the editor's.
[[nodiscard]] inline std::expected<QString, QString> ensurePluginStubs() {
    QFile res(QStringLiteral(":/plugins/meta/aoui.lua"));
    if (!res.open(QIODevice::ReadOnly))
        return std::unexpected(QStringLiteral("embedded plugin stubs missing"));
    const QByteArray content = res.readAll();

    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        return std::unexpected(QStringLiteral("no writable app-data location"));
    const QDir dir(base + QStringLiteral("/plugin-stubs"));
    if (!dir.exists() && !dir.mkpath(QStringLiteral(".")))
        return std::unexpected(QStringLiteral("cannot create %1").arg(dir.absolutePath()));
    const QString target = dir.absoluteFilePath(QStringLiteral("aoui.lua"));

    // Rewritten only when the shipped content changed, so the startup path
    // stays read-only after the first run of a given version.
    if (QFile existing(target); existing.open(QIODevice::ReadOnly)) {
        const auto hashOf = [](const QByteArray& data) {
            return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
        };
        if (hashOf(existing.readAll()) == hashOf(content))
            return dir.absolutePath();
    }

    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly))
        return std::unexpected(QStringLiteral("cannot write %1").arg(target));
    out.write(content);
    if (!out.commit())
        return std::unexpected(QStringLiteral("cannot write %1").arg(target));
    return dir.absolutePath();
}

} // namespace aoui::io
