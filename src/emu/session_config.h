#pragma once

#include <QJsonObject>
#include <QString>

#include "emu/config_json.h"

struct lua_State;

namespace aoui::emu {

// A relogin uses the same representation with or without a JSON file.
// Event payload limits are unrelated to the shape of saved addon settings.
[[nodiscard]] inline QString transferConfig(lua_State* from, lua_State* to, QJsonObject& data,
                                            const QString& previous, const QString& current) {
    if (const auto error = saveSettings(from, data, previous); !error.isEmpty())
        return error;
    return restoreSettings(to, data, current);
}

} // namespace aoui::emu
