#pragma once

#include <expected>

#include <QByteArray>
#include <QJsonObject>
#include <QString>

struct lua_State;

namespace aoui::emu {
[[nodiscard]] std::expected<QJsonObject, QString> parseSettings(const QByteArray& bytes);
[[nodiscard]] QString restoreSettings(lua_State* state, const QJsonObject& data,
                                      const QString& avatar);
[[nodiscard]] QString saveSettings(lua_State* state, QJsonObject& data, const QString& avatar);
[[nodiscard]] QJsonObject compareSettings(const QJsonObject& before, const QJsonObject& after);
} // namespace aoui::emu
