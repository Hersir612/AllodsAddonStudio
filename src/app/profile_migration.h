#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace aoui::app {

// Copy only persistent user files. Caches and staged executables never migrate.
[[nodiscard]] inline bool importProfileDirectory(const QDir& source, const QDir& destination) {
    if (!source.exists() || QFileInfo(source.path()).isSymLink())
        return true;
    using Flag = QDirListing::IteratorFlag;
    for (const auto& entry :
         QDirListing(source.path(), Flag::Recursive | Flag::FilesOnly | Flag::IncludeHidden)) {
        if (entry.isSymLink())
            continue;
        const QString path = destination.filePath(source.relativeFilePath(entry.filePath()));
        if (!QFileInfo::exists(path) && (!QDir().mkpath(QFileInfo(path).absolutePath()) ||
                                         !QFile::copy(entry.filePath(), path)))
            return false;
    }
    return true;
}

// Resolve both platform-specific locations with Qt before constructing any
// editor services. A failed copy can resume on the next launch.
inline void initializeProfile() {
    QCoreApplication::setOrganizationName(QStringLiteral("ltr"));
    QCoreApplication::setApplicationName(QStringLiteral("AOUIEditor"));
    QSettings previous;
    previous.setFallbacksEnabled(false);
    const auto data = [] {
        return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    };
    const auto config = [] {
        return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
    };
    const QDir oldData = data();
    const QDir oldConfig = config();
    QCoreApplication::setOrganizationName(QStringLiteral("Hersir"));
    QCoreApplication::setApplicationName(QStringLiteral("AllodsAddonStudio"));
#ifdef Q_OS_WIN
    // An update installed by v0.48 uses the old helper and does not run NSIS.
    QSettings installed(
        QStringLiteral("HKEY_CURRENT_"
                       "USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AOUIEditor"),
        QSettings::NativeFormat);
    const auto location = installed.value(QStringLiteral("InstallLocation")).toString();
    if (!location.isEmpty() && QDir(location) == QDir(QCoreApplication::applicationDirPath()) &&
        installed.value(QStringLiteral("DisplayName")).toString() == QStringLiteral("AOUIEditor")) {
        installed.setValue(QStringLiteral("DisplayName"), QStringLiteral("Allods Addon Studio"));
        installed.setValue(QStringLiteral("Publisher"), QStringLiteral("Hersir"));
        installed.setValue(
            QStringLiteral("DisplayIcon"),
            QDir::toNativeSeparators(QDir(location).filePath(QStringLiteral("aas.exe"))));
    }
#endif
    QSettings current;
    current.setFallbacksEnabled(false);
    const QString marker = QStringLiteral("migration/profile049");
    if (current.value(marker).toBool())
        return;
    const auto keys = previous.allKeys();
    for (const auto& key : keys) {
        if (!current.contains(key))
            current.setValue(key, previous.value(key));
    }
    for (const auto& folder : {QStringLiteral("autosave"), QStringLiteral("plugins"),
                               QStringLiteral("plugin-data"), QStringLiteral("macros")}) {
        if (!importProfileDirectory(QDir(oldData.filePath(folder)), QDir(data().filePath(folder))))
            return;
    }
    const QString themes = QStringLiteral("themes");
    if (importProfileDirectory(QDir(oldConfig.filePath(themes)), QDir(config().filePath(themes))) &&
        previous.status() == QSettings::NoError)
        current.setValue(marker, true);
}

} // namespace aoui::app
