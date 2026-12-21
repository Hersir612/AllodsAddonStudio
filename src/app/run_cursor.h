#pragma once

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

#include <QCursor>
#include <QString>
#include <QStringView>

#include "io/game_resources.h"

// The cursor a run's canvas wears in Play: common.SetCursor( "drag" ) and the
// like (emu/host_common.cpp keeps the alias, io/cur.h reads the client's file).
namespace aoui::app {

// A shape Qt can draw when the client's own cursor cannot be read -- no game
// configured, or a name the client has no cursor by. Close to what the client's
// picture shows; for a name nobody knows, the plain arrow.
[[nodiscard]] Qt::CursorShape fallbackShapeFor(QStringView alias);

// The client's cursors, read once each: the file the alias names among the
// game's resources (loose files, then the client's paks), with its hotspot, or
// the fallback shape when there is no game or no such file.
class RunCursors {
public:
    // Hears, once per name, why a client cursor that is there did not read --
    // the canvas then shows the fallback shape, and says so rather than pass it
    // off as the client's.
    using Teller = std::function<void(const QString&)>;

    RunCursors() = default;
    explicit RunCursors(std::optional<io::GameResources> resources, Teller tell = {});

    [[nodiscard]] QCursor cursorFor(QStringView alias);

private:
    std::optional<io::GameResources> resources_;
    Teller tell_;
    std::unordered_map<std::string, QCursor> byStem_;
};

} // namespace aoui::app
