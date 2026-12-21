#pragma once

#include <QFontDatabase>
#include <QString>

namespace aoui::app {

// The bundled fonts the aliases resolve to (render::FontAliasTable): the game
// fonts (Allods.ttf -> "AllodsWest", consolas.ttf -> "Consolas") and the system
// families the Content*/AllodsSystem chains use (Arial, Arial Narrow), so text
// renders faithfully even where those are not installed.
inline void loadBundledFonts() {
    for (const char* font :
         {":/fonts/Allods.ttf", ":/fonts/consolas.ttf", ":/fonts/system/arialmt.ttf",
          ":/fonts/system/arial_bolditalicmt.ttf", ":/fonts/system/arialnarrow.ttf",
          ":/fonts/system/arialnarrow_bold.ttf", ":/fonts/system/arialnarrow_italic.ttf",
          ":/fonts/system/arialnarrow_bolditalic.ttf"})
        QFontDatabase::addApplicationFont(QString::fromUtf8(font));
}

} // namespace aoui::app
