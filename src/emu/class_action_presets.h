#pragma once

#include <span>

#include <QByteArray>
#include <QString>
#include <QStringView>

class QJsonObject;

namespace aoui::emu {

struct DemoClass {
    QLatin1StringView sysName;
    QStringView label;
};

[[nodiscard]] std::span<const DemoClass> demoClasses();
[[nodiscard]] QByteArray demoClassWorld(QStringView sysName = u"WARRIOR");
[[nodiscard]] QByteArray expandClassActionDocument(const QByteArray& json);
void expandClassActionPreset(QJsonObject& root);

} // namespace aoui::emu
