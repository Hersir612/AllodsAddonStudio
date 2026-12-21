#pragma once

#include <expected>
#include <vector>

#include <QJsonObject>
#include <QString>
#include <QVariantMap>

#include "plugin/command_registry.h"

// Recorded work.
//
// A macro is a list of calls to the SAME command registry a plugin's Lua API
// calls -- not a second vocabulary of "recordable operations". Three things
// follow from that and they are the reason this lives in the plugin milestone
// rather than beside it: everything a plugin can do is recordable, everything
// recorded is expressible as a plugin, and "export this macro as a plugin" is a
// printer rather than a translator.
//
// Qt Creator's macros carry an untyped `{Utils::Id, QMap<quint8, QVariant>}` per
// event so that handlers can evolve independently. This one keeps names instead
// of numbers, because the names are the catalog's and the catalog is checked.
namespace aoui::plugin {

struct MacroEvent {
    QString id{};
    QVariantMap args{};
};

struct Macro {
    QString name{};
    std::vector<MacroEvent> events{};
};

[[nodiscard]] QJsonObject macroToJson(const Macro& macro);
[[nodiscard]] std::expected<Macro, QString> macroFromJson(const QJsonObject& json);

// Runs the macro's events in order. Stops at the first refusal and says which
// step it was: a macro that half-applied is a fact the user has to be told, and
// the undo stack has the halves.
[[nodiscard]] std::expected<void, QString> replayMacro(const Macro& macro,
                                                       CommandRegistry& registry);

// The macro as a plugin's spec file: an action whose handler makes the same
// calls. `pluginId` is both the folder name and the Id field.
[[nodiscard]] QString macroToLuaPlugin(const Macro& macro, const QString& pluginId);

// Collects events while it is recording. Hand `note()` to
// CommandRegistry::setRecorder and every command that moved something lands
// here.
class MacroRecorder {
public:
    void start(QString name);
    [[nodiscard]] bool recording() const noexcept { return recording_; }
    [[nodiscard]] const Macro& current() const noexcept { return macro_; }
    [[nodiscard]] Macro stop();

    void note(const QString& id, const QVariantMap& args);

private:
    Macro macro_{};
    bool recording_ = false;
};

} // namespace aoui::plugin
