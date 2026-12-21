#pragma once

#include <utility>

#include <QHash>
#include <QString>
#include <QStringList>

// The game's WidgetFontAlias table: a CSS `fontname` resolves to a font fallback
// chain plus bold/italic flags. Seeded with the standard aliases shipped in
// FontAlias.(WidgetFontAlias).xdb; a parsed table can override or extend it.
namespace aoui::render {

struct ResolvedFont {
    QStringList families; // fallback chain (first available wins)
    bool bold = false;
    bool italic = false;
};

class FontAliasTable {
public:
    void set(const QString& alias, ResolvedFont font) {
        m_aliases.insert(alias, std::move(font));
    }
    [[nodiscard]] bool contains(QStringView alias) const {
        return m_aliases.contains(alias.toString());
    }

    // A known alias, else the name treated as a literal family.
    [[nodiscard]] ResolvedFont resolve(QStringView name) const {
        const auto it = m_aliases.constFind(name.toString());
        if (it != m_aliases.constEnd())
            return it.value();
        return ResolvedFont{
            .families = QStringList{name.toString()}, .bold = false, .italic = false};
    }

    // The standard aliases from the shipped FontAlias.xdb: the Allods* aliases
    // end in the bundled "AllodsWest" (Allods.ttf); "Consolas" is bundled too.
    static FontAliasTable builtin() {
        const QString west = QStringLiteral("AllodsWest");
        FontAliasTable t;
        t.set(QStringLiteral("AllodsFantasy"),
              {.families = {west}, .bold = false, .italic = false});
        t.set(QStringLiteral("AllodsSystem"),
              {.families = {QStringLiteral("Arial"), QStringLiteral("Arial Unicode MS"), west},
               .bold = false,
               .italic = false});
        t.set(QStringLiteral("AllodsConsole"),
              {.families = {QStringLiteral("Consolas"), QStringLiteral("Arial Unicode MS"), west},
               .bold = false,
               .italic = false});
        t.set(QStringLiteral("Content"),
              {.families = {QStringLiteral("Arial Unicode MS"), QStringLiteral("Arial Narrow"),
                            QStringLiteral("Arial")},
               .bold = false,
               .italic = false});
        t.set(QStringLiteral("ContentNarrow"),
              {.families = {QStringLiteral("Arial Narrow"), QStringLiteral("Arial")},
               .bold = false,
               .italic = false});
        t.set(QStringLiteral("ContentNarrowBold"),
              {.families = {QStringLiteral("Arial Narrow Bold"), QStringLiteral("Arial Narrow"),
                            QStringLiteral("Arial Bold"), QStringLiteral("Arial")},
               .bold = true,
               .italic = false});
        t.set(QStringLiteral("ContentNarrowItalic"),
              {.families = {QStringLiteral("Arial Italic"), QStringLiteral("Arial"),
                            QStringLiteral("Arial Regular")},
               .bold = false,
               .italic = true});
        t.set(QStringLiteral("ContentNarrowBoldItalic"),
              {.families = {QStringLiteral("Arial Bold Italic"), QStringLiteral("Arial Bold"),
                            QStringLiteral("Arial"), QStringLiteral("Arial Regular")},
               .bold = true,
               .italic = true});
        return t;
    }

private:
    QHash<QString, ResolvedFont> m_aliases;
};

} // namespace aoui::render
