#pragma once

#include <QChar>
#include <QString>
#include <QStringView>

// Resource-name hygiene. Allods loads UI resources (textures, sound banks,
// their .xdb/.bin/.bsb/.bev files) by their exact byte name; a non-ASCII name
// -- a Cyrillic texture or "ported sound" file -- either fails to load or, on
// some clients, crashes. These helpers detect such names and propose a
// game-safe ASCII replacement (transliterating Cyrillic where possible).
namespace aoui::io::names {

// One Cyrillic letter -> its Latin transliteration ("" if `c` is not Cyrillic).
// BGN/PCGN-ish; enough to turn a Russian resource name into a readable ASCII one.
[[nodiscard]] inline QString transliterate(QChar c) {
    switch (c.unicode()) {
        case u'а': return QStringLiteral("a");
        case u'б': return QStringLiteral("b");
        case u'в': return QStringLiteral("v");
        case u'г': return QStringLiteral("g");
        case u'д': return QStringLiteral("d");
        case u'е': return QStringLiteral("e");
        case u'ё': return QStringLiteral("e");
        case u'ж': return QStringLiteral("zh");
        case u'з': return QStringLiteral("z");
        case u'и': return QStringLiteral("i");
        case u'й': return QStringLiteral("y");
        case u'к': return QStringLiteral("k");
        case u'л': return QStringLiteral("l");
        case u'м': return QStringLiteral("m");
        case u'н': return QStringLiteral("n");
        case u'о': return QStringLiteral("o");
        case u'п': return QStringLiteral("p");
        case u'р': return QStringLiteral("r");
        case u'с': return QStringLiteral("s");
        case u'т': return QStringLiteral("t");
        case u'у': return QStringLiteral("u");
        case u'ф': return QStringLiteral("f");
        case u'х': return QStringLiteral("h");
        case u'ц': return QStringLiteral("ts");
        case u'ч': return QStringLiteral("ch");
        case u'ш': return QStringLiteral("sh");
        case u'щ': return QStringLiteral("sch");
        case u'ъ': return {};
        case u'ы': return QStringLiteral("y");
        case u'ь': return {};
        case u'э': return QStringLiteral("e");
        case u'ю': return QStringLiteral("yu");
        case u'я': return QStringLiteral("ya");
        default: break;
    }
    // Uppercase: transliterate the lowercase form, then re-capitalize.
    if (c.isUpper()) {
        const QString low = transliterate(c.toLower());
        return low.isEmpty() ? QString() : (low.left(1).toUpper() + low.mid(1));
    }
    return {};
}

// True if `name` holds any character Allods can't safely use in a resource file
// name -- i.e. anything outside 7-bit ASCII (Cyrillic and the like).
[[nodiscard]] inline bool hasNonEnglish(QStringView name) {
    for (const QChar c : name)
        if (c.unicode() > 0x7F)
            return true;
    return false;
}

// A game-safe ASCII suggestion for `name`: transliterate Cyrillic, keep ASCII
// letters/digits and the usual filename punctuation, and replace anything else
// with '_' (collapsing runs). Never returns empty.
[[nodiscard]] inline QString toAsciiName(QStringView name) {
    QString out;
    out.reserve(name.size());
    bool lastFill = false;
    for (const QChar c : name) {
        if (c.unicode() < 0x80 &&
            (c.isLetterOrNumber() || c == u'_' || c == u'-' || c == u'.')) {
            out += c;
            lastFill = false;
        } else if (const QString tr = transliterate(c); !tr.isEmpty()) {
            out += tr;
            lastFill = false;
        } else if (!lastFill && !out.isEmpty()) {
            out += u'_'; // one separator for any run of dropped characters
            lastFill = true;
        }
    }
    while (out.endsWith(u'_'))
        out.chop(1);
    return out.isEmpty() ? QStringLiteral("resource") : out;
}

} // namespace aoui::io::names
