#pragma once

#include <QCoreApplication>
#include <QString>

namespace aoui::emu {

[[nodiscard]] inline QString clientTeamName(const QString& mark) {
    if (mark == QStringLiteral("League"))
        return QCoreApplication::translate("ClientHud", "League");
    if (mark == QStringLiteral("Empire"))
        return QCoreApplication::translate("ClientHud", "Empire");
    return mark;
}

[[nodiscard]] inline QString clientHeading(const QString& text) {
    return QStringLiteral("<body alignx='center' aligny='middle' color='0xffffde9f'>%1</body>")
        .arg(text.toHtmlEscaped());
}

[[nodiscard]] inline QString clientParchmentText(const QString& text) {
    auto escaped = text.toHtmlEscaped();
    escaped.replace(u'\n', QStringLiteral("<br/>"));
    return QStringLiteral("<body color='0xff40230f'>%1</body>").arg(escaped);
}

} // namespace aoui::emu
