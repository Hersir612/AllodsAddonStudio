#include "emu/config_json.h"

#include <cmath>
#include <cstddef>
#include <expected>
#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/world_ids.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {
constexpr int kMaxDepth = 64;
constexpr int kEntries = 1000000;
constexpr int kStackSlots = 8;
constexpr auto kArrayRegistry = "aoui.config.arrays";

// QJsonDocument accepts repeated keys and retains only the last value.
// Compare the structural colons with all members that survived parsing.
[[nodiscard]] qsizetype members(const QJsonValue& value) {
    qsizetype count = 0;
    for (const auto& child : value.toObject())
        count += 1 + members(child);
    for (const auto& child : value.toArray())
        count += members(child);
    return count;
}

[[nodiscard]] QString checkStore(const QJsonValue& store) {
    if (!store.isObject())
        return "Settings store must be an object";
    const auto sections = store.toObject();
    for (auto it = sections.constBegin(); it != sections.constEnd(); ++it) {
        const auto key = it.key();
        if (key.startsWith('$') && !key.startsWith("$$"))
            return "Escape leading $ in section name " + key;
        const auto section = it.value();
        const auto obj = section.toObject();
        if (!section.isArray() && (!section.isObject() || obj.contains("$wstring") ||
                                   obj.contains("$id") || obj.contains("$bytes")))
            return "Expected a table in settings section " + key;
    }
    return {};
}

// Lua has a single table type. Remember array identity even if the script moves or
// empties the table. Weak keys keep this bookkeeping invisible to the addon and GC.
void markArray(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kArrayRegistry);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_newtable(L);
        lua_pushliteral(L, "k");
        lua_setfield(L, -2, "__mode");
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kArrayRegistry);
    }
    lua_pushvalue(L, -2);
    lua_pushboolean(L, 1);
    lua_rawset(L, -3);
    lua_pop(L, 1);
}

[[nodiscard]] bool wasArray(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kArrayRegistry);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    lua_pushvalue(L, -2);
    lua_rawget(L, -2);
    const bool result = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return result;
}

void pushString(lua_State* L, const QByteArray& bytes) {
    lua_pushlstring(L, bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

[[nodiscard]] QString pushKey(lua_State* L, const QString& key) {
    if (!key.isValidUtf16())
        return "Invalid UTF-16 in settings key";
    if (key.startsWith("$int:")) {
        bool ok = false;
        const int index = key.mid(5).toInt(&ok);
        if (!ok || key != "$int:" + QString::number(index))
            return "Noncanonical or out-of-range settings key " + key;
        lua_pushinteger(L, index);
    } else {
        if (key.startsWith('$') && !key.startsWith("$$"))
            return "Invalid settings wrapper or unescaped $ in key " + key;
        pushString(L, (key.startsWith("$$") ? key.mid(1) : key).toUtf8());
    }
    return {};
}

[[nodiscard]] QString push(lua_State* L, const QJsonValue& value, int depth, int& left) {
    if (depth > kMaxDepth || --left < 0 || lua_checkstack(L, kStackSlots) == 0)
        return "Settings store too large or deeply nested";
    if (value.isBool())
        lua_pushboolean(L, value.toBool() ? 1 : 0);
    else if (value.isString()) {
        const auto text = value.toString();
        if (!text.isValidUtf16())
            return "Invalid UTF-16 in settings string";
        pushString(L, text.toUtf8());
    } else if (value.isDouble()) {
        const double number = value.toDouble();
        if (!std::isfinite(number) || QJsonValue(number).toInteger() != value.toInteger())
            return "Settings number cannot be represented exactly in Lua";
        lua_pushnumber(L, number);
    } else if (value.isArray()) {
        lua_newtable(L);
        markArray(L);
        int i = 0;
        for (const auto& item : value.toArray()) {
            if (const auto error = push(L, item, depth + 1, left); !error.isEmpty())
                return error;
            lua_rawseti(L, -2, ++i);
        }
    } else if (value.isObject()) {
        const auto obj = value.toObject();
        if (obj.size() == 1 && obj.value("$wstring").isString()) {
            const auto wide = obj.value("$wstring").toString();
            if (!wide.isValidUtf16())
                return "Invalid UTF-16 in $wstring";
            pushWString(L, wide);
        } else if (obj.size() == 1 && obj.value("$id").isString()) {
            bool ok = false;
            const auto text = obj.value("$id").toString();
            const auto id = text.toLongLong(&ok);
            if (!ok || text != QString::number(id))
                return "Invalid $id in settings";
            pushUniqueIdValue(L, id);
        } else if (obj.size() == 1 && obj.value("$bytes").isString()) {
            const auto encoded = obj.value("$bytes").toString().toLatin1();
            const auto decoded =
                QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded || decoded.decoded.toBase64() != encoded)
                return "Invalid Base64 in $bytes";
            pushString(L, decoded.decoded);
        } else {
            lua_newtable(L);
            for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
                if (const auto error = pushKey(L, it.key()); !error.isEmpty())
                    return error;
                if (const auto error = push(L, it.value(), depth + 1, left); !error.isEmpty())
                    return error;
                lua_rawset(L, -3);
            }
        }
    } else {
        return "Null settings cannot be represented in Lua";
    }
    return {};
}

[[nodiscard]] QByteArray bytesAt(lua_State* L, int at) {
    std::size_t size = 0;
    const auto* data = lua_tolstring(L, at, &size);
    return {data, static_cast<qsizetype>(size)};
}

[[nodiscard]] QJsonValue get(lua_State* L, int depth, int& left, const QJsonValue& original) {
    if (depth > kMaxDepth || --left < 0 || lua_checkstack(L, kStackSlots) == 0)
        return {};
    if (lua_type(L, -1) == LUA_TBOOLEAN)
        return lua_toboolean(L, -1) != 0;
    if (lua_type(L, -1) == LUA_TNUMBER) {
        const double number = lua_tonumber(L, -1);
        return std::isfinite(number) ? QJsonValue(number) : QJsonValue{};
    }
    if (lua_type(L, -1) == LUA_TSTRING) {
        const auto bytes = bytesAt(L, -1);
        if (!bytes.isValidUtf8() || original.toObject().contains("$bytes") ||
            QString::fromUtf8(bytes).toUtf8() != bytes)
            return QJsonObject{{"$bytes", QString::fromLatin1(bytes.toBase64())}};
        return QString::fromUtf8(bytes);
    }
    if (const auto wide = asWString(L, -1))
        return QJsonObject{{"$wstring", *wide}};
    if (const auto id = uniqueIdValueAt(L, -1))
        return QJsonObject{{"$id", QString::number(*id)}};
    if (!lua_istable(L, -1))
        return {};
    QJsonObject obj;
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        QString key;
        QJsonValue previous;
        if (lua_type(L, -2) == LUA_TSTRING) {
            const auto bytes = bytesAt(L, -2);
            if (!bytes.isValidUtf8())
                return {};
            key = QString::fromUtf8(bytes);
            if (key.toUtf8() != bytes)
                return {};
            if (key.startsWith('$'))
                key.prepend('$');
        } else if (lua_type(L, -2) == LUA_TNUMBER && lua_tonumber(L, -2) == intFromStack(L, -2)) {
            const int index = intFromStack(L, -2);
            key = "$int:" + QString::number(index);
            if (original.isArray() && index > 0)
                previous = original.toArray().at(index - 1);
        } else {
            return {};
        }
        if (original.isObject())
            previous = original.toObject().value(key);
        const auto value = get(L, depth + 1, left, previous);
        if (value.isNull())
            return {};
        obj.insert(key, value);
        lua_pop(L, 1);
    }
    if (original.isObject() && !obj.isEmpty())
        return obj;
    QJsonArray array;
    for (int i = 1; i <= obj.size(); ++i) {
        const auto key = "$int:" + QString::number(i);
        if (!obj.contains(key))
            return obj;
        array.append(obj.value(key));
    }
    if (!array.isEmpty() || wasArray(L))
        return array;
    return obj;
}

// Qt can parse an integer as double before we see it, e.g. for an exponent
// or a value outside qint64. At 2^53 a double can no longer represent every
// integer. Compare the original decimal digits, without rounding or expanding
// a potentially huge exponent supplied in the input.
[[nodiscard]] bool exactLargeNumber(QByteArray token) {
    constexpr double kFirstSparseInteger = 0x1p53;
    const auto magnitude = std::abs(token.toDouble());
    if (magnitude < kFirstSparseInteger)
        return true;
    if (token.startsWith('-'))
        token.remove(0, 1);
    int exponent = 0;
    const auto e = token.toLower().indexOf('e');
    if (e >= 0) {
        bool ok = false;
        exponent = token.mid(e + 1).toInt(&ok);
        if (!ok)
            return false;
        token.truncate(e);
    }
    const auto point = token.indexOf('.');
    const auto decimals = point < 0 ? 0 : token.size() - point - 1;
    if (point >= 0)
        token.remove(point, 1);
    qsizetype start = 0;
    while (start < token.size() && token.at(start) == '0')
        ++start;
    token.remove(0, start);
    auto exact = QByteArray::number(magnitude, 'f', 0);
    if (exact.size() - token.size() + decimals != exponent)
        return false;
    while (token.endsWith('0'))
        token.chop(1);
    while (exact.endsWith('0'))
        exact.chop(1);
    return token == exact;
}
} // namespace

std::expected<QJsonObject, QString> parseSettings(const QByteArray& bytes) {
    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isObject())
        return std::unexpected(QStringLiteral("Expected JSON settings object"));
    bool quoted = false;
    bool escape = false;
    qsizetype count = 0;
    QByteArray token;
    for (const char c : bytes) {
        if (escape) {
            escape = false;
        } else if (quoted && c == '\\') {
            escape = true;
        } else if (c == '"') {
            quoted = !quoted;
        } else if (!quoted) {
            if (c == ':')
                ++count;
            if ((c >= '0' && c <= '9') || c == '-' ||
                (!token.isEmpty() && (c == '+' || c == '.' || c == 'e' || c == 'E'))) {
                token.append(c);
            } else if (!token.isEmpty()) {
                if (!exactLargeNumber(token))
                    return std::unexpected(
                        QStringLiteral("Settings number cannot be represented exactly in Lua"));
                token.clear();
            }
        }
    }
    auto data = document.object();
    if (count != members(data))
        return std::unexpected(QStringLiteral("Duplicate key in JSON settings"));
    const auto avatars = data.value("avatars");
    if (!avatars.isUndefined() && !avatars.isObject())
        return std::unexpected(QStringLiteral("Invalid avatars object"));
    for (const auto& store : avatars.toObject())
        if (const auto error = checkStore(store); !error.isEmpty())
            return std::unexpected(error);
    if (data.contains("global"))
        if (const auto error = checkStore(data.value("global")); !error.isEmpty())
            return std::unexpected(error);
    return data;
}

QString restoreSettings(lua_State* L, const QJsonObject& data, const QString& avatar) {
    const auto base = lua_gettop(L);
    const auto restore = qScopeGuard([&] { lua_settop(L, base); });
    int left = kEntries;
    const auto avatars = data.value("avatars");
    if (!avatars.isUndefined() && !avatars.isObject())
        return "Invalid avatars object";
    for (const auto* key : {"global", "avatar"}) {
        const auto sections = QStringView(u"global") == QLatin1StringView(key)
                                  ? data.value("global")
                                  : avatars.toObject().value(avatar);
        if (sections.isUndefined())
            continue;
        if (const auto error = checkStore(sections); !error.isEmpty())
            return error;
        if (const auto error = push(L, sections, 0, left); !error.isEmpty())
            return error;
        lua_setfield(L, LUA_REGISTRYINDEX, (QByteArray("aoui.config.") + key).constData());
    }
    return {};
}

QString saveSettings(lua_State* L, QJsonObject& data, const QString& avatar) {
    const auto base = lua_gettop(L);
    const auto restore = qScopeGuard([&] { lua_settop(L, base); });
    int left = kEntries;
    auto avatars = data.value("avatars").toObject();
    auto result = data;
    for (const auto* key : {"global", "avatar"}) {
        const bool global = QLatin1StringView(key) == u"global";
        const auto previous = global ? data.value("global") : avatars.value(avatar);
        lua_getfield(L, LUA_REGISTRYINDEX, (QByteArray("aoui.config.") + key).constData());
        const auto store = lua_isnil(L, -1) ? QJsonValue(QJsonObject{}) : get(L, 0, left, previous);
        if (!store.isObject())
            return "Unsupported, cyclic or oversized settings";
        if (!previous.isUndefined() || !store.toObject().isEmpty()) {
            if (global)
                result.insert("global", store);
            else
                avatars.insert(avatar, store);
        }
        lua_pop(L, 1);
    }
    if (!avatars.isEmpty())
        result.insert("avatars", avatars);
    data = std::move(result);
    return {};
}

QJsonObject compareSettings(const QJsonObject& before, const QJsonObject& after) {
    QJsonObject diff;
    const auto compare = [&](this auto&& self, const QString& path, const QJsonValue& a,
                             const QJsonValue& b) -> void {
        if (a == b)
            return;
        if ((a.isObject() && b.isObject()) ||
            (a.isUndefined() && b.isObject() && !b.toObject().isEmpty()) ||
            (b.isUndefined() && a.isObject() && !a.toObject().isEmpty())) {
            auto keys = a.toObject().keys() + b.toObject().keys();
            keys.removeDuplicates();
            for (const auto& key : keys) {
                const auto escaped = QString(key).replace("~", "~0").replace("/", "~1");
                self(path + "/" + escaped, a.toObject().value(key), b.toObject().value(key));
            }
        } else {
            diff.insert(path, QJsonObject{{"before", a}, {"after", b}});
        }
    };
    compare({}, before, after);
    return diff;
}
} // namespace aoui::emu
