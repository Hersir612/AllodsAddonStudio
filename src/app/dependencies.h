#pragma once
#include <functional>
#include <optional>

#include <QJsonObject>
#include <QMap>
#include <QStringList>

#include "base/job.h"

class QWidget;
namespace aoui::app::deps {
struct Change {
    std::optional<QByteArray> before{};
    std::optional<QByteArray> after{};
};
struct Plan {
    QString root{};
    QMap<QString, Change> files{};
    QMap<QString, std::optional<QByteArray>> inputs{};
    QJsonObject report{};
    QStringList errors{};
    QString preview{};
};
[[nodiscard]] Plan prepare(const QStringList& arguments, base::Job& job);
void apply(const Plan& plan, base::Job& job);
[[nodiscard]] int command(const QStringList& arguments);
[[nodiscard]] QStringList validate(const QString& folder);
[[nodiscard]] QWidget* panel(QWidget* parent, std::function<QString()> folder,
                             std::function<bool()> clean, std::function<void()> reload);
} // namespace aoui::app::deps
