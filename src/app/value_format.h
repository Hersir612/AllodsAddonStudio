#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include <QByteArrayView>
#include <QString>

#include "base/narrow_number.h"
#include "emu/debugger.h"

// How a value the debugger read is shown (Qt Creator's "Change Value Display
// Format", cut to what Lua has). Three choices that matter: a number as
// decimal or hexadecimal (flags, colours, handles), a string as the text it
// is, as escapes (a control byte hidden in a name) or as hexadecimal bytes
// (a cp1251 literal nobody can otherwise read).
namespace aoui::app {

enum class NumberFormat : std::uint8_t { Decimal, Hexadecimal };
enum class StringFormat : std::uint8_t { Raw, Escaped, Hex };

struct ValueFormats {
    NumberFormat number = NumberFormat::Decimal;
    StringFormat string = StringFormat::Raw;

    [[nodiscard]] bool operator==(const ValueFormats&) const = default;
};

// How many bytes the hexadecimal view shows before it says "…".
constexpr std::size_t kHexBytesShown = 64;

// A string's bytes, each as two hexadecimal digits.
[[nodiscard]] inline QString hexBytes(const std::string& bytes) {
    const std::size_t shown = std::min(bytes.size(), kHexBytesShown);
    // Qt's own spelling of "two lower-case digits a byte, a space between":
    // no digit table to index and no index to prove.
    QString out = QString::fromLatin1(
        QByteArrayView{bytes.data(), static_cast<qsizetype>(shown)}.toByteArray().toHex(' '));
    if (bytes.size() > shown)
        out += QStringLiteral(" …");
    return out;
}

// A string's bytes with everything a person cannot see spelled out, the way a
// Lua source would write them: \n, \t, \r, \\, \", and \xNN for the rest.
[[nodiscard]] inline QString escapedBytes(const std::string& bytes) {
    QString out = QStringLiteral("\"");
    for (const char c : bytes) {
        const auto byte = static_cast<unsigned char>(c);
        switch (c) {
        case '\n':
            out += QStringLiteral("\\n");
            break;
        case '\t':
            out += QStringLiteral("\\t");
            break;
        case '\r':
            out += QStringLiteral("\\r");
            break;
        case '\\':
            out += QStringLiteral("\\\\");
            break;
        case '"':
            out += QStringLiteral("\\\"");
            break;
        default:
            if (byte < 0x20U || byte == 0x7FU || byte >= 0x80U)
                out += QStringLiteral("\\x%1").arg(byte, 2, 16, QLatin1Char('0'));
            else
                out += QLatin1Char(c);
        }
    }
    out += u'"';
    return out;
}

// Whether a number can be shown in hexadecimal at all: an integer that fits.
// The same question the MCP schema check asks of a JSON number, and answered in
// one place (base/narrow_number.h) rather than twice -- a debugger value comes
// from a running addon, so "is this a whole number a double carries exactly"
// guards a narrowing here just as it guards one there.
[[nodiscard]] inline bool isHexable(double number) {
    return base::representsExactInteger(number);
}

// The value's text under `formats`. `decode` is how the caller turns the
// raw bytes into readable text (the panel's cp1251-aware reader); it gets
// the ALREADY QUOTED rendering the debugger made, as it always did.
[[nodiscard]] inline QString renderValue(const emu::Variable& value, const ValueFormats& formats,
                                         std::function_ref<QString(const std::string&)> decode) {
    if (value.number && formats.number == NumberFormat::Hexadecimal && isHexable(*value.number)) {
        const auto integer = static_cast<std::int64_t>(*value.number);
        return integer < 0 ? QStringLiteral("-0x%1").arg(QString::number(-integer, 16))
                           : QStringLiteral("0x%1").arg(QString::number(integer, 16));
    }
    if (value.type == "string") {
        if (formats.string == StringFormat::Hex)
            return hexBytes(value.bytes);
        if (formats.string == StringFormat::Escaped)
            return escapedBytes(value.bytes);
    }
    return decode(value.value);
}

} // namespace aoui::app
