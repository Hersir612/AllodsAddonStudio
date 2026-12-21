#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
class QWidget;

namespace aoui::app {
[[nodiscard]] QStringList checkManifest(const QByteArray& bytes);
[[nodiscard]] QStringList manifestImages(const QJsonObject& manifest);
[[nodiscard]] bool validRegistryPath(const QString& path);
[[nodiscard]] QString resourcePath(const QString& root, const QString& relative);
void editManifest(QWidget* parent, const QString& root, const QString& name, const QString& author);
} // namespace aoui::app
