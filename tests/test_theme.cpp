// UI themes (app/theme.h): which built-in ones there are, what applying one
// does to the application, and that the "System" theme really hands the look
// back to the platform instead of pinning a copy of it.

#include <algorithm>
#include <vector>

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QString>
#include <QtTest/QtTest>

#include "app/theme.h"

using namespace aoui::app;

namespace {

class TestTheme : public QObject {
    Q_OBJECT

private slots:
    void aPaletteIsDarkByItsWindowColour();
    void theBuiltInThemesAreThere();
    void aPaletteThemePaintsTheApplication();
    void theSystemThemeHandsThePaletteBack();
};

// What the platform is told so that a title bar matches the theme: decided by
// the window colour, not by the theme's name (a user's INI can be called
// anything).
void TestTheme::aPaletteIsDarkByItsWindowColour() {
    QPalette palette;
    palette.setColor(QPalette::Window, QColor(0x20, 0x20, 0x20));
    QCOMPARE(colorSchemeOf(palette), Qt::ColorScheme::Dark);
    palette.setColor(QPalette::Window, QColor(0xef, 0xef, 0xef));
    QCOMPARE(colorSchemeOf(palette), Qt::ColorScheme::Light);
    // Saturated but dark is still dark; pale but coloured is still light.
    palette.setColor(QPalette::Window, QColor(0x2e, 0x34, 0x40)); // nord's window
    QCOMPARE(colorSchemeOf(palette), Qt::ColorScheme::Dark);
    palette.setColor(QPalette::Window, QColor(0xd8, 0xde, 0xe9));
    QCOMPARE(colorSchemeOf(palette), Qt::ColorScheme::Light);
}

void TestTheme::theBuiltInThemesAreThere() {
    const std::vector<ThemeSpec> themes = availableThemes();
    const auto has = [&themes](const QString& id) {
        return std::ranges::any_of(themes, [&id](const ThemeSpec& t) { return t.id == id; });
    };
    QVERIFY(has(QStringLiteral("default")));
    QVERIFY(has(QStringLiteral("dark")));
    QVERIFY(has(QStringLiteral("nord")));
}

void TestTheme::aPaletteThemePaintsTheApplication() {
    applyThemeById(QStringLiteral("dark"));
    QCOMPARE(colorSchemeOf(QApplication::palette()), Qt::ColorScheme::Dark);
    QCOMPARE_NE(QApplication::palette().resolveMask(), QPalette::ResolveMask{0});
    applyThemeById(QStringLiteral("default"));
}

// "System" must leave no palette of the editor's own behind: a palette that
// was SET stays set, and the platform's later light/dark switch would then be
// ignored for as long as the editor runs. A resolve mask of zero is Qt's own
// record that nothing was set.
void TestTheme::theSystemThemeHandsThePaletteBack() {
    const QColor platformWindow = QApplication::palette().color(QPalette::Window);
    applyThemeById(QStringLiteral("nord"));
    QCOMPARE_NE(QApplication::palette().color(QPalette::Window), platformWindow);
    applyThemeById(QStringLiteral("default"));
    QCOMPARE(QApplication::palette().resolveMask(), QPalette::ResolveMask{0});
    QCOMPARE(QApplication::palette().color(QPalette::Window), platformWindow);
    // An id nobody knows is the system theme too, not a half-applied one.
    applyThemeById(QStringLiteral("dark"));
    applyThemeById(QStringLiteral("no-such-theme"));
    QCOMPARE(QApplication::palette().resolveMask(), QPalette::ResolveMask{0});
}

} // namespace

QTEST_MAIN(TestTheme)
#include "test_theme.moc"
