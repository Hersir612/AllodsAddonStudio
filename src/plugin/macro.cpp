#include "plugin/macro.h"

#include <expected>
#include <utility>

#include <QJsonArray>
#include <QJsonValue>

#include "plugin/command_registry.h"

namespace aoui::plugin {

namespace {

// A Lua string literal for `text`. Only the four escapes a recorded argument
// can actually contain are spelled out; anything else goes through as itself,
// because a widget name is a widget name.
[[nodiscard]] QString luaString(const QString& text) {
    QString out;
    out.reserve(text.size() + 2);
    out.append(u'"');
    for (const QChar ch : text) {
        switch (ch.unicode()) {
        case u'"':
            out.append(QStringLiteral("\\\""));
            break;
        case u'\\':
            out.append(QStringLiteral("\\\\"));
            break;
        case u'\n':
            out.append(QStringLiteral("\\n"));
            break;
        case u'\r':
            out.append(QStringLiteral("\\r"));
            break;
        default:
            out.append(ch);
            break;
        }
    }
    out.append(u'"');
    return out;
}

[[nodiscard]] QString luaValue(const QVariant& value) {
    if (value.typeId() == QMetaType::Bool)
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.typeId() == QMetaType::Int || value.typeId() == QMetaType::LongLong ||
        value.typeId() == QMetaType::Double)
        return value.toString();
    return luaString(value.toString());
}

} // namespace

QJsonObject macroToJson(const Macro& macro) {
    QJsonArray events;
    for (const MacroEvent& event : macro.events) {
        QJsonObject one;
        one.insert(QStringLiteral("id"), event.id);
        one.insert(QStringLiteral("args"), QJsonObject::fromVariantMap(event.args));
        events.append(one);
    }
    QJsonObject out;
    out.insert(QStringLiteral("name"), macro.name);
    out.insert(QStringLiteral("events"), events);
    return out;
}

std::expected<Macro, QString> macroFromJson(const QJsonObject& json) {
    Macro macro;
    macro.name = json.value(QStringLiteral("name")).toString();
    const QJsonValue events = json.value(QStringLiteral("events"));
    if (!events.isArray())
        return std::unexpected(QStringLiteral("a macro file needs an \"events\" array"));
    for (const auto& one : events.toArray()) {
        if (!one.isObject())
            return std::unexpected(QStringLiteral("every event must be an object"));
        const QJsonObject object = one.toObject();
        const QString id = object.value(QStringLiteral("id")).toString();
        // Checked against the catalog on the way IN: a macro file is a file,
        // and a file is untrusted input. Refusing here means replay never has
        // to wonder.
        if (findCommand(id) == nullptr)
            return std::unexpected(QStringLiteral("this build has no command \"%1\"").arg(id));
        macro.events.push_back(
            {.id = id, .args = object.value(QStringLiteral("args")).toObject().toVariantMap()});
    }
    return macro;
}

std::expected<void, QString> replayMacro(const Macro& macro, CommandRegistry& registry) {
    int at = 0;
    for (const MacroEvent& event : macro.events) {
        ++at;
        if (auto answer = registry.run(event.id, event.args); !answer)
            return std::unexpected(QStringLiteral("step %1 (%2): %3")
                                       .arg(QString::number(at), event.id, answer.error()));
    }
    return {};
}

QString macroToLuaPlugin(const Macro& macro, const QString& pluginId) {
    QString body;
    for (const MacroEvent& event : macro.events) {
        QString arguments;
        for (auto given = event.args.cbegin(); given != event.args.cend(); ++given) {
            if (!arguments.isEmpty())
                arguments.append(QStringLiteral(", "));
            arguments.append(QStringLiteral("%1 = %2").arg(given.key(), luaValue(given.value())));
        }
        // The command's id is the Lua path, verbatim -- see command_registry.h.
        body.append(QStringLiteral("            aoui.%1{ %2 }\n").arg(event.id, arguments));
    }
    if (body.isEmpty())
        body = QStringLiteral("            -- nothing was recorded\n");

    const QString title = macro.name.isEmpty() ? pluginId : macro.name;
    return QStringLiteral("-- Written by Allods Addon Studio from the macro \"%1\".\n"
                          "-- It is an ordinary plugin: edit it, add a shortcut, keep it.\n"
                          "return {\n"
                          "    Id = %2,\n"
                          "    Name = %3,\n"
                          "    Version = \"1.0.0\",\n"
                          "    Description = \"A recorded macro.\",\n"
                          "    setup = function()\n"
                          "        aoui.action.create(\"play\", {\n"
                          "            title = %3,\n"
                          "            onTrigger = function()\n"
                          "%4"
                          "            end,\n"
                          "        })\n"
                          "    end,\n"
                          "}\n")
        .arg(title.simplified(), luaString(pluginId), luaString(title), body);
}

void MacroRecorder::start(QString name) {
    macro_ = Macro{.name = std::move(name), .events = {}};
    recording_ = true;
}

Macro MacroRecorder::stop() {
    recording_ = false;
    return std::exchange(macro_, Macro{});
}

void MacroRecorder::note(const QString& id, const QVariantMap& args) {
    if (!recording_)
        return;
    macro_.events.push_back({.id = id, .args = args});
}

} // namespace aoui::plugin
