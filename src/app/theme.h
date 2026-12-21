#pragma once

#include <vector>

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMetaEnum>
#include <QPalette>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>

// Data-driven UI themes (View ▸ Theme): each theme is an INI token file —
// built-ins under :/themes/*.ini, user ones in <config>/themes/*.ini — with a
// [General] block (name; style, the QStyle to force) and a [Palette] block
// mapping QPalette::ColorRole names to rrggbb/aarrggbb colors ("Disabled/…"
// keys hit the disabled group). "default" reverts to the platform look.
// Palette themes default to Fusion — native styles ignore custom palettes.
namespace aoui::app {

struct ThemeSpec {
    QString id;    // settings value + file stem
    QString name;  // display name from the file
    QString style; // QStyle to apply; empty = Fusion for palette themes
    QPalette palette;
    bool hasPalette = false;
};

namespace detail {

[[nodiscard]] inline QColor parseThemeColor(const QString& hex) {
    return {hex.startsWith(u'#') ? hex : u'#' + hex};
}

[[nodiscard]] inline ThemeSpec loadThemeFile(const QString& path, const QString& id) {
    QSettings ini(path, QSettings::IniFormat);
    ThemeSpec spec;
    spec.id = id;
    spec.name = ini.value(QStringLiteral("General/name"), id).toString();
    spec.style = ini.value(QStringLiteral("General/style")).toString();

    const QMetaEnum roles = QMetaEnum::fromType<QPalette::ColorRole>();
    ini.beginGroup(QStringLiteral("Palette"));
    for (const QString& key : ini.childKeys()) {
        const int role = roles.keyToValue(key.toLatin1().constData());
        const QColor color = parseThemeColor(ini.value(key).toString());
        if (role >= 0 && color.isValid()) {
            spec.palette.setColor(static_cast<QPalette::ColorRole>(role), color);
            spec.hasPalette = true;
        }
    }
    ini.beginGroup(QStringLiteral("Disabled")); // nested: Palette/Disabled/<Role>
    for (const QString& key : ini.childKeys()) {
        const int role = roles.keyToValue(key.toLatin1().constData());
        const QColor color = parseThemeColor(ini.value(key).toString());
        if (role >= 0 && color.isValid()) {
            spec.palette.setColor(QPalette::Disabled, static_cast<QPalette::ColorRole>(role),
                                  color);
            spec.hasPalette = true;
        }
    }
    return spec;
}

} // namespace detail

// Built-in themes first (default, dark, nord), then the user's
// <config>/themes/*.ini sorted by file name (same-id user files are shadowed).
[[nodiscard]] inline std::vector<ThemeSpec> availableThemes() {
    std::vector<ThemeSpec> out;
    for (const QString& id :
         {QStringLiteral("default"), QStringLiteral("dark"), QStringLiteral("nord")})
        out.push_back(detail::loadThemeFile(QStringLiteral(":/themes/%1.ini").arg(id), id));

    const QDir userDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                       QStringLiteral("/themes"));
    for (const QFileInfo& fi :
         userDir.entryInfoList({QStringLiteral("*.ini")}, QDir::Files, QDir::Name)) {
        const QString id = fi.completeBaseName();
        if (std::ranges::none_of(out, [&](const ThemeSpec& t) { return t.id == id; }))
            out.push_back(detail::loadThemeFile(fi.absoluteFilePath(), id));
    }
    return out;
}

// Whether a palette is a dark one: what the platform has to be told so that
// the parts of a window Qt does not paint -- the title bar, a native file
// dialog -- match a theme the editor painted itself. Decided by the window
// colour, the way a person would call it.
[[nodiscard]] inline Qt::ColorScheme colorSchemeOf(const QPalette& palette) {
    constexpr int kMidLightness = 128; // of 0..255
    return palette.color(QPalette::Window).lightness() < kMidLightness ? Qt::ColorScheme::Dark
                                                                      : Qt::ColorScheme::Light;
}

// Apply by id; "default" (or an unknown/palette-less id) reverts to the
// platform look.
inline void applyThemeById(const QString& id) {
    static const QString defaultStyle = QApplication::style()->name();

    const std::vector<ThemeSpec> themes = availableThemes();
    const auto it =
        std::ranges::find_if(themes, [&](const ThemeSpec& t) { return t.id == id; });
    if (it == themes.end() || !it->hasPalette) {
        // "System": the scheme and the palette are handed back to the platform
        // rather than set to a copy taken at startup, so a light/dark switch
        // made in the system while the editor runs is followed (a
        // default-constructed palette is Qt's spelling of "yours again").
        QGuiApplication::styleHints()->unsetColorScheme();
        if (QStyle* s = QStyleFactory::create(defaultStyle))
            QApplication::setStyle(s); // takes ownership
        QApplication::setPalette(QPalette{});
        return;
    }
    // Before the palette: a scheme change makes Qt rebuild the application
    // palette, and the theme's own has to be what stays.
    // A theme that never set the window colour has no scheme of its own to
    // name: its palette's Window is whatever the previous theme left there.
    if (it->palette.isBrushSet(QPalette::Active, QPalette::Window))
        QGuiApplication::styleHints()->setColorScheme(colorSchemeOf(it->palette));
    else
        QGuiApplication::styleHints()->unsetColorScheme();
    // A bogus style= in a user INI must not leave a native style that
    // ignores custom palettes — fall back to Fusion.
    const QString styleName = it->style.isEmpty() ? QStringLiteral("Fusion") : it->style;
    QStyle* s = QStyleFactory::create(styleName);
    if (s == nullptr)
        s = QStyleFactory::create(QStringLiteral("Fusion"));
    if (s != nullptr)
        QApplication::setStyle(s); // takes ownership
    QApplication::setPalette(it->palette);
}

// The persisted theme id, migrating the pre-0.12 ui/darkTheme boolean.
[[nodiscard]] inline QString savedThemeId() {
    const QSettings settings;
    QString id = settings.value(QStringLiteral("ui/theme")).toString();
    if (id.isEmpty())
        id = settings.value(QStringLiteral("ui/darkTheme"), false).toBool()
                 ? QStringLiteral("dark")
                 : QStringLiteral("default");
    return id;
}

} // namespace aoui::app
