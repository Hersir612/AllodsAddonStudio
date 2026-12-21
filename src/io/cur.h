#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

#include <QImage>
#include <QLatin1StringView>
#include <QString>
#include <QStringView>

// Windows cursor files (.cur): the client's own pointers.
//
// common.SetCursor: «Задает текущий курсор, курсор берется по указанному имени
// (alias) из ресурсной системы». The client keeps them in Interface.Mini.pak,
// Interface/System/Cursors/, one file per name -- Default, Drag, Use, Cast and
// the rest, each with its *Disabled twin. No descriptor maps an alias to a
// file; the name a script passes IS the file's stem (the only alias the docs
// show is "default", LibDnD adds "drag"), which is an inference and is written
// down as one.
//
// Read here rather than through Qt: the Windows build ships no imageformats
// plugin at all, and Qt's .ico/.cur reader drops the hotspot anyway -- the one
// number that makes a cursor point where it should.
namespace aoui::io {

enum class CurError : std::uint8_t {
    Truncated,        // a length or an offset reaches past the end of the file
    NotACursor,       // not an ICONDIR of type 2
    NoImage,          // a cursor directory with nothing in it
    UnsupportedImage, // an image form this reader does not know (compressed, > 256 px, ...)
};

struct CurImage {
    int hotspotX = 0;
    int hotspotY = 0;
    QImage image{};
};

// The first image of the cursor and its hotspot. The file comes from the
// game's packs -- untrusted input -- so every length is checked against the
// bytes before it is read, and a file that does not add up is refused with a
// reason rather than half-read.
[[nodiscard]] std::expected<CurImage, CurError> readCur(std::span<const char> bytes);

// A refusal in words, for the one line a run's log says about a client cursor
// that is there but did not read.
[[nodiscard]] std::string_view whyRefused(CurError error);

// The client's cursors, by file stem: every Interface/System/Cursors/*.cur in
// Interface.Mini.pak. Header-only, so the emulator -- which only has to know
// whether the client HAS a cursor by some name -- needs no image reader.
inline constexpr std::array<std::string_view, 22> kClientCursors{
    "Attack", "AttackDisabled", "Cast",    "CastDisabled",    "Default", "DefaultDisabled",
    "Drag",   "DragDisabled",   "Inspect", "InspectDisabled", "Loot",    "LootDisabled",
    "Repair", "RepairDisabled", "Talk",    "TalkDisabled",    "Trade",   "TradeDisabled",
    "Train",  "TrainDisabled",  "Use",     "UseDisabled"};

// The stem of the client's cursor a script's alias names, whatever its case
// ("drag" -> "Drag"), or nothing for a name the client has no cursor for.
[[nodiscard]] inline std::optional<std::string_view> clientCursorStem(QStringView alias) {
    const auto it = std::ranges::find_if(kClientCursors, [alias](std::string_view stem) {
        return alias.compare(QLatin1StringView(stem.data(), static_cast<qsizetype>(stem.size())),
                             Qt::CaseInsensitive) == 0;
    });
    return it == kClientCursors.end() ? std::nullopt : std::optional<std::string_view>(*it);
}

// Whether `alias` is the client's own pointer -- Default.cur, the one every run
// ends with -- however a script spells it; the same case-blind reading as
// clientCursorStem, so "Default" is not taken for a cursor an addon left up.
[[nodiscard]] inline bool isDefaultCursor(QStringView alias) {
    return clientCursorStem(alias) == std::optional<std::string_view>("Default");
}

// Where that cursor lives among the client's resources, as an in-game href.
[[nodiscard]] inline QString clientCursorHref(std::string_view stem) {
    return QStringLiteral("/Interface/System/Cursors/") +
           QLatin1StringView(stem.data(), static_cast<qsizetype>(stem.size())) +
           QStringLiteral(".cur");
}

} // namespace aoui::io
