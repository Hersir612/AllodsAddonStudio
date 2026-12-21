#pragma once

// The armed breakpoint set, as text QSettings can keep between two runs of the
// editor.
//
// Its own header, and free of widgets, for the reason event_completer.h is: the
// question "does a stored set come back as the set that was stored" is a
// question about the text, and answering it should not need a window.
//
// One compact JSON object per breakpoint rather than parallel lists: a
// breakpoint carries ten fields today and has grown twice already, and parallel
// lists rot the first time an eleventh appears. A QVariantMap would do too, but
// INI stores that as a base64 @Variant blob -- unreadable, undiffable, and
// impossible to fix by hand when it goes wrong.

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "base/fs_util.h"
#include "base/narrow_number.h"
#include "emu/debugger.h"
#include "emu/report_labels.h"

namespace aoui::app {

namespace detail {

// The keys of the stored object. Named once: a typo in a writer that a reader
// repeats is a bug that round-trips perfectly and loses the data anyway.
inline constexpr auto kKindKey = "kind";
inline constexpr auto kChunkKey = "chunk";
inline constexpr auto kLineKey = "line";
inline constexpr auto kSeamKey = "seam";
inline constexpr auto kSubjectKey = "subject";
inline constexpr auto kMemberKey = "member";
inline constexpr auto kConditionKey = "if";
inline constexpr auto kLogKey = "log";
inline constexpr auto kSkipKey = "skip";
inline constexpr auto kArmedKey = "armed";

[[nodiscard]] inline QString kindName(emu::BreakKind kind) {
    switch (kind) {
    case emu::BreakKind::Line: return QStringLiteral("line");
    case emu::BreakKind::Seam: return QStringLiteral("seam");
    case emu::BreakKind::ApiCall: return QStringLiteral("api");
    case emu::BreakKind::Error: return QStringLiteral("error");
    }
    return QStringLiteral("line");
}

} // namespace detail

// The set as QSettings keeps it. A line breakpoint's chunk is written RELATIVE
// to the addon root when it sits inside it: the folder can be renamed or the
// addon copied to another machine, and the debugger matches a chunk by suffix
// anyway (emu/debugger.cpp, namesTheSameFile).
[[nodiscard]] inline QStringList breakpointsToSettings(std::span<const emu::Breakpoint> armed,
                                                       const std::filesystem::path& addonRoot) {
    QStringList out;
    out.reserve(static_cast<qsizetype>(armed.size()));
    for (const emu::Breakpoint& breakpoint : armed) {
        // insert() rather than operator[]: the subscript on QJsonObject is the
        // unchecked door (it inserts a null value when the key is absent), and
        // this file is only ever adding keys.
        QJsonObject object;
        object.insert(QLatin1String(detail::kKindKey), detail::kindName(breakpoint.kind));
        if (!breakpoint.chunk.empty()) {
            const std::filesystem::path chunk = io::toPath(
                QString::fromStdString(breakpoint.chunk));
            std::error_code failed;
            const std::filesystem::path relative =
                std::filesystem::relative(chunk, addonRoot, failed);
            // Compared and stored as UTF-8 with forward slashes, never through
            // path::native(): that is a wstring on Windows, where this file
            // cross-compiles, and a stored set has to read the same on both.
            const std::string relativeText =
                failed ? std::string() : io::pathToUtf8Generic(relative);
            // "../" means the script is not in this addon at all; such a
            // breakpoint keeps the absolute path it was armed with.
            const bool inside = !relativeText.empty() && !relativeText.starts_with("..");
            object.insert(QLatin1String(detail::kChunkKey),
                          QString::fromStdString(inside ? relativeText : breakpoint.chunk));
        }
        if (breakpoint.line > 0)
            object.insert(QLatin1String(detail::kLineKey), breakpoint.line);
        if (breakpoint.kind == emu::BreakKind::Seam)
            object.insert(QLatin1String(detail::kSeamKey), emu::siteKindLabel(breakpoint.seam));
        if (!breakpoint.subject.empty())
            object.insert(QLatin1String(detail::kSubjectKey),
                          QString::fromStdString(breakpoint.subject));
        if (!breakpoint.member.empty())
            object.insert(QLatin1String(detail::kMemberKey),
                          QString::fromStdString(breakpoint.member));
        if (!breakpoint.condition.empty())
            object.insert(QLatin1String(detail::kConditionKey),
                          QString::fromStdString(breakpoint.condition));
        if (!breakpoint.logMessage.empty())
            object.insert(QLatin1String(detail::kLogKey),
                          QString::fromStdString(breakpoint.logMessage));
        if (breakpoint.ignoreBefore > 0)
            object.insert(QLatin1String(detail::kSkipKey),
                          static_cast<double>(breakpoint.ignoreBefore));
        if (breakpoint.armed == emu::Breakpoint::Armed::No)
            object.insert(QLatin1String(detail::kArmedKey), false);
        out.append(QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)));
    }
    return out;
}

// The set back, with relative chunks resolved against the addon root again.
// Anything unreadable is skipped rather than guessed at: a settings file
// somebody edited by hand must not arm a breakpoint nobody asked for.
[[nodiscard]] inline std::vector<emu::Breakpoint> breakpointsFromSettings(
    const QStringList& stored, const std::filesystem::path& addonRoot) {
    std::vector<emu::Breakpoint> out;
    out.reserve(static_cast<std::size_t>(stored.size()));
    for (const QString& text : stored) {
        const QJsonObject object =
            QJsonDocument::fromJson(text.toUtf8()).object();
        if (object.isEmpty())
            continue;
        const QString kind = object.value(QLatin1String(detail::kKindKey)).toString();
        // Built through the named constructors, never a brace list: this tree
        // compiles with -Wmissing-field-initializers as an error, and the day a
        // field is added a partial list would stop building here of all places.
        emu::Breakpoint breakpoint;
        if (kind == QStringLiteral("line")) {
            const QString chunk = object.value(QLatin1String(detail::kChunkKey)).toString();
            const int line = object.value(QLatin1String(detail::kLineKey)).toInt();
            if (chunk.isEmpty() || line <= 0)
                continue;
            const std::filesystem::path path = io::toPath(chunk);
            const std::filesystem::path full =
                path.is_absolute() ? path : addonRoot / path;
            breakpoint = emu::Breakpoint::onLine(io::toQString(full).toStdString(), line);
        } else if (kind == QStringLiteral("seam")) {
            const std::optional<emu::SiteKind> seam =
                emu::siteKindFrom(object.value(QLatin1String(detail::kSeamKey)).toString());
            if (!seam)
                continue;
            breakpoint = emu::Breakpoint::onSeam(
                *seam, object.value(QLatin1String(detail::kSubjectKey)).toString().toStdString());
        } else if (kind == QStringLiteral("api")) {
            const QString member = object.value(QLatin1String(detail::kMemberKey)).toString();
            if (member.isEmpty())
                continue;
            breakpoint = emu::Breakpoint::onApi(member.toStdString());
        } else if (kind == QStringLiteral("error")) {
            breakpoint = emu::Breakpoint::onError();
        } else {
            continue; // a kind this build does not know
        }
        breakpoint.condition =
            object.value(QLatin1String(detail::kConditionKey)).toString().toStdString();
        breakpoint.logMessage =
            object.value(QLatin1String(detail::kLogKey)).toString().toStdString();
        // The file is text a person (or another process) can edit, so the skip
        // count is an untrusted number: saturate rather than narrow it.
        breakpoint.ignoreBefore = base::saturateToInteger<std::int64_t>(
            object.value(QLatin1String(detail::kSkipKey)).toDouble());
        breakpoint.armed = object.value(QLatin1String(detail::kArmedKey)).toBool(true)
                               ? emu::Breakpoint::Armed::Yes
                               : emu::Breakpoint::Armed::No;
        out.push_back(std::move(breakpoint));
    }
    return out;
}

} // namespace aoui::app
