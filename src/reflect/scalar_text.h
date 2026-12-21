#pragma once

#include <format>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <QString>

#include "reflect/enum_names.h"

#include "base/narrow_number.h"

// Scalar <-> text conversion shared by the serializer and the property
// inspector. Kept dependency-free (no model headers) so both can use it without
// an include cycle.
namespace aoui::reflect {

// UTF-8 std::string_view -> QString (shared by the serializer, the inspector
// and the self-test).
[[nodiscard]] inline QString qstr(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

// Anything that serializes as element/attribute text.
template <typename T>
concept ScalarLike = std::is_same_v<T, bool> || std::is_enum_v<T> ||
                     std::is_arithmetic_v<T> || std::is_same_v<T, std::string>;

template <typename V>
[[nodiscard]] QString scalarText(const V& value) {
    if constexpr (std::is_same_v<V, bool>)
        return value ? QStringLiteral("true") : QStringLiteral("false");
    else if constexpr (std::is_enum_v<V>) {
        const std::string_view name = enum_to_name(value);
        return qstr(name);
    } else if constexpr (std::is_floating_point_v<V>)
        return QString::fromStdString(std::format("{}", value));
    else if constexpr (std::is_integral_v<V>)
        return QString::number(value);
    else // std::string
        return QString::fromStdString(value);
}

// What parseScalar reads: a ScalarLike whose integers are the plain signed
// ones. A character type is not a number in a file, and an unsigned 64-bit
// field would need a reader of its own (toLongLong cannot hold its top half).
template <typename T>
concept ParsedScalar = ScalarLike<T> && (!std::is_integral_v<T> || std::is_same_v<T, bool> ||
                                         std::is_same_v<T, short> || std::is_same_v<T, int> ||
                                         std::is_same_v<T, long> || std::is_same_v<T, long long>);
static_assert(ParsedScalar<int> && ParsedScalar<bool> && ParsedScalar<float>);
static_assert(!ParsedScalar<char> && !ParsedScalar<unsigned long long> && !ParsedScalar<QString>);

// Returns false (leaving `out` unchanged) on text that is not a value of V:
// malformed numeric text, an integer V cannot hold, an unknown enum name, a
// bool that is neither word.
template <ParsedScalar V>
[[nodiscard]] bool parseScalar(V& out, const QString& text) {
    if constexpr (std::is_same_v<V, bool>) {
        // The two words the format has, in any case, with the whitespace a
        // number is already forgiven. `1`, `yes` and a typo used to read as
        // false without a word said.
        const QString word = text.trimmed();
        if (word.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0) {
            out = true;
            return true;
        }
        // An EMPTY bool is false, as it always read: `<AutoStart />` on a
        // field whose default is true has meant "off" to every version of
        // this reader, and nothing is reported for an empty element to say
        // that it changed.
        if (word.isEmpty() || word.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0) {
            out = false;
            return true;
        }
        return false;
    } else if constexpr (std::is_enum_v<V>) {
        const std::string name = text.toStdString();
        if (auto e = enum_from_name<V>(name)) {
            out = *e;
            return true;
        }
        return false;
    } else if constexpr (std::is_floating_point_v<V>) {
        bool ok = false;
        const double d = text.toDouble(&ok);
        if (ok) {
            // A number from a file: a finite one past float's range has no
            // conversion at all, so it saturates (base/narrow_number.h).
            if constexpr (std::is_same_v<V, float>)
                out = base::saturateToFloat(d);
            else
                out = static_cast<V>(d);
        }
        return ok;
    } else if constexpr (std::is_integral_v<V>) {
        bool ok = false;
        const qlonglong n = text.toLongLong(&ok);
        // A number past V's range has no value in V: the cast would keep its
        // low bits and call that the field.
        if (!ok || !std::in_range<V>(n))
            return false;
        out = static_cast<V>(n);
        return true;
    } else { // std::string
        out = text.toStdString();
        return true;
    }
}

} // namespace aoui::reflect
