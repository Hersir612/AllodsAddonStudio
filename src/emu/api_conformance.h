#pragma once

#include <expected>

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace aoui::emu {

// Each contract owns its world. A command in one script must never establish
// the preconditions of the next one.
[[nodiscard]] std::expected<void, QString>
checkApiContract(const QByteArray& source, const QString& name, const QJsonObject& spec);

} // namespace aoui::emu
