#include "app/run_cursor.h"

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <QByteArray>
#include <QCoreApplication>
#include <QCursor>
#include <QFile>
#include <QPixmap>
#include <QStringView>

#include "base/fs_util.h"
#include "io/cur.h"
#include "io/game_resources.h"

namespace aoui::app {

Qt::CursorShape fallbackShapeFor(QStringView alias) {
    if (alias.endsWith(u"Disabled", Qt::CaseInsensitive))
        return Qt::ForbiddenCursor;
    const auto is = [alias](QStringView name) {
        return alias.compare(name, Qt::CaseInsensitive) == 0;
    };
    if (is(u"drag"))
        return Qt::ClosedHandCursor;
    if (is(u"use") || is(u"talk") || is(u"trade") || is(u"train") || is(u"repair"))
        return Qt::PointingHandCursor;
    if (is(u"cast") || is(u"attack"))
        return Qt::CrossCursor;
    if (is(u"inspect"))
        return Qt::WhatsThisCursor;
    if (is(u"loot"))
        return Qt::OpenHandCursor;
    return Qt::ArrowCursor; // "default", and every name nobody knows
}

RunCursors::RunCursors(std::optional<io::GameResources> resources, Teller tell)
    : resources_(std::move(resources)), tell_(std::move(tell)) {}

QCursor RunCursors::cursorFor(QStringView alias) {
    const std::optional<std::string_view> stem = io::clientCursorStem(alias);
    if (!stem.has_value())
        return {fallbackShapeFor(alias)};
    const std::string key{*stem};
    if (const auto known = byStem_.find(key); known != byStem_.end())
        return known->second;

    QCursor cursor(fallbackShapeFor(alias));
    const auto refused = [this](const QString& href, const QString& why) {
        if (tell_)
            tell_(QCoreApplication::translate("RunCursors", "cursor %1: %2 — the canvas shows a "
                                                            "system pointer instead")
                      .arg(href, why));
    };
    if (resources_.has_value()) {
        const QString href = io::clientCursorHref(*stem);
        if (const auto path = resources_->resolve(href.toStdString()); path.has_value()) {
            QFile file(io::toQString(*path));
            if (!file.open(QIODevice::ReadOnly)) {
                refused(href, file.errorString());
            } else {
                const QByteArray bytes = file.readAll();
                const std::expected<io::CurImage, io::CurError> read =
                    io::readCur(std::span<const char>(bytes.constData(),
                                                      static_cast<std::size_t>(bytes.size())));
                if (read.has_value())
                    cursor =
                        QCursor(QPixmap::fromImage(read->image), read->hotspotX, read->hotspotY);
                else
                    refused(href, QString::fromLatin1(io::whyRefused(read.error())));
            }
        }
    }
    byStem_.emplace(key, cursor);
    return cursor;
}

} // namespace aoui::app
