#pragma once

// Little-endian integers appended to a byte buffer: what every file the suites
// build by hand (a zip, a Windows cursor) is made of. One spelling, so two
// builders cannot disagree about the byte order of the same field.

#include <cstdint>

#include <QByteArray>

namespace aoui::testsupport {

inline void appendLe16(QByteArray& out, std::uint16_t value) {
    out.append(static_cast<char>(value & 0xFFU));
    out.append(static_cast<char>((static_cast<unsigned>(value) >> 8U) & 0xFFU));
}

inline void appendLe32(QByteArray& out, std::uint32_t value) {
    appendLe16(out, static_cast<std::uint16_t>(value & 0xFFFFU));
    appendLe16(out, static_cast<std::uint16_t>(value >> 16U));
}

} // namespace aoui::testsupport
