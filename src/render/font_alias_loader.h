#pragma once

#include <QFontDatabase>
#include <QString>
#include <QStringList>

#include "base/fs_util.h"
#include "model/widget_font_alias.h"
#include "render/font_alias.h"
#include "render/text.h" // readTextFile

// Build a font-alias table from a parsed WidgetFontAlias (Fonts/FontAlias.xdb),
// layered over a base table (the builtin defaults). Each alias's system-font
// fallbacks come from its UTF-16 .txt list; its embedded TTF is registered with
// Qt and appended as the final fallback family.
namespace aoui::render {

inline FontAliasTable buildFontTable(const model::WidgetFontAlias& fa,
                                     FontAliasTable table = FontAliasTable::builtin()) {
    for (const model::WidgetFontAliasItem& item : fa.Aliases) {
        ResolvedFont font;
        if (!item.systemFontsFileName.empty()) {
            const QString list = readTextFile(item.systemFontsFileName.fullPath());
            for (const QString& raw : list.split(u'\n')) {
                const QString name = raw.trimmed();
                if (!name.isEmpty())
                    font.families << name;
            }
        }
        if (!item.fontFileName.empty()) {
            const int id = QFontDatabase::addApplicationFont(
                io::toQString(item.fontFileName.fullPath()));
            const QStringList fams = QFontDatabase::applicationFontFamilies(id);
            if (!fams.isEmpty())
                font.families << fams.first();
        }
        font.bold = item.bold.value_or(false);
        font.italic = item.italic.value_or(false);
        if (!font.families.isEmpty())
            table.set(QString::fromStdString(item.alias), std::move(font));
    }
    return table;
}

} // namespace aoui::render
