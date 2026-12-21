#pragma once

// FMOD's Vorbis setup-header table: the game's FMOD runtime rebuilds the
// headers of an FSB5 Vorbis sample from the CRC32 the bank stores, resolved
// against a table of setup packets baked into FMOD itself. This is our copy of
// that table (vendored from python-fsb5, see third_party/fsb5_headers/) — the
// decode fallback for banks encoded by a different libvorbis build than ours,
// whose setup our own encoder cannot regenerate.

#include <cstdint>
#include <optional>

#include <QByteArray>

namespace aoui::io {

// The raw Vorbis setup packet stored under `crc32`, or nullopt if the table
// doesn't know it. The table loads lazily from the embedded resource on first
// call and stays cached.
[[nodiscard]] std::optional<QByteArray> fmodSetupHeader(std::uint32_t crc32);

} // namespace aoui::io
