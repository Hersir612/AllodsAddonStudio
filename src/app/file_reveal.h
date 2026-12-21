#pragma once

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QString>
#include <QUrl>

// Open the folder holding `path` in the platform's file manager (Qt Creator's
// FileUtils::showInGraphicalShell). Explorer can select the file itself; the
// rest open its folder -- no two of them agree on a "select" verb.
namespace aoui::app {

inline void revealInFileManager(const QString& path) {
#ifdef Q_OS_WIN
    // A shell that refuses to start has nobody to report to.
    static_cast<void>(QProcess::startDetached(
        QStringLiteral("explorer"), {QStringLiteral("/select,"), QDir::toNativeSeparators(path)}));
#else
    static_cast<void>(
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath())));
#endif
}

} // namespace aoui::app
