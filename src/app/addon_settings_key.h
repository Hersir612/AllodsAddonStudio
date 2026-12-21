#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QLatin1Char>
#include <QLatin1StringView>
#include <QString>

#include "base/fs_util.h"
#include "io/project.h"

namespace aoui::app {

// The QSettings group for something the open addon owns: paths make poor
// settings keys ('/' nests groups), so key by a hash of the location. Every
// kind of per-addon state shares this -- guides, tree flags, breakpoints, the
// session, what the emulator dock remembers -- and they must key the same way
// or an addon would answer to several names.
[[nodiscard]] inline QString addonSettingsKey(const io::Project* project,
                                              QLatin1StringView prefix) {
    if (project == nullptr)
        return {};
    const QByteArray path = io::toQString(project->location()).toUtf8();
    return QString::fromLatin1(prefix.data(), prefix.size()) + QLatin1Char('/') +
           QString::fromLatin1(
               QCryptographicHash::hash(path, QCryptographicHash::Md5).toHex());
}

[[nodiscard]] inline QString guidesSettingsKey(const io::Project* project) {
    return addonSettingsKey(project, QLatin1StringView("guides"));
}

} // namespace aoui::app
