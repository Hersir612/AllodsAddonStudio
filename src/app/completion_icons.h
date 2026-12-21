#pragma once

#include <QColor>
#include <QHash>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QString>

// Letter-glyph icons for the completion popup, keyed by the LSP
// CompletionItemKind (the same style as TreeIcons: a tinted rounded square
// with a single letter). Kind 0 = unknown/none.
namespace aoui::app::completion_icons {

struct KindGlyph {
    QChar letter;
    QColor color;
};

[[nodiscard]] inline KindGlyph glyphForKind(int lspKind) {
    switch (lspKind) {
    case 2: // Method
    case 3: // Function
    case 4: // Constructor
        return {.letter = u'f', .color = QColor(80, 140, 220)};
    case 5:  // Field
    case 10: // Property
        return {.letter = u'p', .color = QColor(70, 170, 160)};
    case 6: // Variable
        return {.letter = u'v', .color = QColor(90, 170, 90)};
    case 7:  // Class
    case 8:  // Interface
    case 22: // Struct
    case 25: // TypeParameter
        return {.letter = u't', .color = QColor(220, 150, 70)};
    case 9:  // Module
    case 17: // File
    case 19: // Folder
        return {.letter = u'm', .color = QColor(160, 120, 90)};
    case 12: // Value
    case 13: // Enum
    case 20: // EnumMember
    case 21: // Constant
        return {.letter = u'c', .color = QColor(150, 110, 200)};
    case 14: // Keyword
        return {.letter = u'k', .color = QColor(130, 130, 130)};
    case 15: // Snippet
        return {.letter = u's', .color = QColor(200, 90, 160)};
    case 23: // Event
        return {.letter = u'e', .color = QColor(200, 90, 90)};
    default:
        return {.letter = u'·', .color = QColor(120, 120, 120)};
    }
}

[[nodiscard]] inline QIcon completionKindIcon(int lspKind) {
    static QHash<int, QIcon> cache;
    if (const auto it = cache.constFind(lspKind); it != cache.constEnd())
        return *it;
    const KindGlyph glyph = glyphForKind(lspKind);
    constexpr int kSize = 16;
    QPixmap pm(kSize, kSize);
    pm.fill(Qt::transparent);
    {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        QColor bg = glyph.color;
        bg.setAlpha(60);
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(0.5, 0.5, kSize - 1, kSize - 1), 3, 3);
        p.setPen(glyph.color);
        QFont f = p.font();
        f.setBold(true);
        f.setPixelSize(11);
        p.setFont(f);
        p.drawText(QRectF(0, 0, kSize, kSize), Qt::AlignCenter, QString(glyph.letter));
    }
    const QIcon icon(pm);
    cache.insert(lspKind, icon);
    return icon;
}

} // namespace aoui::app::completion_icons
