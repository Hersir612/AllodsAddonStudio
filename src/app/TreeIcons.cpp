#include "app/TreeIcons.h"

#include <array>
#include <cstdint>

#include <QColor>
#include <QFont>
#include <QHash>
#include <QPainter>
#include <QPixmap>
#include <QRectF>
#include <QString>

namespace aoui::app {

namespace {

// A category color for a type, so the tree icons read at a glance.
QColor colorForType(const QString& type) {
    if (type.contains(QStringLiteral("Addon")))
        return {200, 70, 70};
    if (type.contains(QStringLiteral("Form")))
        return {70, 160, 160};
    if (type.contains(QStringLiteral("Button")))
        return {220, 140, 50};
    if (type.contains(QStringLiteral("Panel")))
        return {70, 110, 200};
    if (type.contains(QStringLiteral("Text")))
        return {80, 170, 90};
    if (type.contains(QStringLiteral("Edit")))
        return {180, 90, 170};
    if (type.contains(QStringLiteral("Scroll")) || type.contains(QStringLiteral("Slider")))
        return {80, 170, 190};
    if (type.contains(QStringLiteral("Layer")))
        return {150, 110, 200};
    if (type.contains(QStringLiteral("Texture")))
        return {160, 120, 80};
    if (type.contains(QStringLiteral("Sound")))
        return {200, 180, 70};
    if (type.contains(QStringLiteral("Container")))
        return {110, 140, 110};
    return {130, 130, 130};
}

// A drawn glyph per widget category -- recognizable iconography rather than a
// letter, replacing the C# editor's per-type image list.
enum class IconKind : std::uint8_t {
    Addon,
    Form,
    Panel,
    Button,
    Text,
    Edit,
    ScrollSlider,
    Container,
    Layer,
    Texture,
    Sound,
    Css,
    Related,
    Font,
    Generic
};

IconKind iconKindOf(const QString& t) {
    if (t.contains(QStringLiteral("Addon"))) return IconKind::Addon;
    if (t.contains(QStringLiteral("Related"))) return IconKind::Related; // before Text/Texture
    if (t.contains(QStringLiteral("Css"))) return IconKind::Css;
    if (t.contains(QStringLiteral("Font"))) return IconKind::Font;
    if (t.contains(QStringLiteral("Form"))) return IconKind::Form;
    if (t.contains(QStringLiteral("Button"))) return IconKind::Button;
    if (t.contains(QStringLiteral("Edit"))) return IconKind::Edit;
    if (t.contains(QStringLiteral("ScrollBar")) || t.contains(QStringLiteral("Slider")))
        return IconKind::ScrollSlider;
    if (t.contains(QStringLiteral("Text"))) return IconKind::Text; // TextView/TextContainer
    if (t.contains(QStringLiteral("Container"))) return IconKind::Container;
    if (t.contains(QStringLiteral("Texture"))) return IconKind::Texture;
    if (t.contains(QStringLiteral("Sound"))) return IconKind::Sound;
    if (t.contains(QStringLiteral("Layer"))) return IconKind::Layer;
    if (t.contains(QStringLiteral("Panel"))) return IconKind::Panel;
    return IconKind::Generic;
}

// Draw the glyph in a 16x16 logical box. `c` is the type's accent color.
void drawTypeGlyph(QPainter& p, IconKind kind, const QColor& c) {
    p.setRenderHint(QPainter::Antialiasing);
    const QColor line = c.darker(170);
    const QPen stroke(line, 1.3);
    switch (kind) {
        case IconKind::Form: { // window: frame + title bar
            p.setPen(stroke);
            p.setBrush(c.lighter(150));
            p.drawRoundedRect(QRectF(2, 2.5, 12, 11), 1.5, 1.5);
            p.setBrush(c);
            p.drawRect(QRectF(2.6, 3, 10.8, 3));
            break;
        }
        case IconKind::Panel: { // filled rounded rectangle
            p.setPen(stroke);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(2.5, 3.5, 11, 9), 2, 2);
            break;
        }
        case IconKind::Button: { // 3D button: lighter top half
            p.setPen(stroke);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(2, 5, 12, 6), 2.5, 2.5);
            p.setPen(Qt::NoPen);
            p.setBrush(c.lighter(160));
            p.drawRoundedRect(QRectF(2.6, 5.4, 10.8, 2.4), 1.5, 1.5);
            break;
        }
        case IconKind::Text: { // document with text lines
            p.setPen(stroke);
            p.setBrush(QColor(245, 245, 245));
            p.drawRoundedRect(QRectF(3, 2, 10, 12), 1, 1);
            p.setPen(QPen(c, 1.2));
            for (double const y : {4.5, 7.0, 9.5, 12.0})
                p.drawLine(QPointF(4.5, y), QPointF(11.5, y));
            break;
        }
        case IconKind::Edit: { // input field with a caret
            p.setPen(stroke);
            p.setBrush(QColor(250, 250, 250));
            p.drawRoundedRect(QRectF(2, 5.5, 12, 5), 1, 1);
            p.setPen(QPen(c, 1.2));
            p.drawLine(QPointF(4, 6.5), QPointF(4, 9.5)); // caret
            p.drawLine(QPointF(6, 8), QPointF(9, 8));
            break;
        }
        case IconKind::ScrollSlider: { // vertical track + thumb
            p.setPen(stroke);
            p.setBrush(c.lighter(170));
            p.drawRoundedRect(QRectF(6, 2, 4, 12), 2, 2);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(6, 6, 4, 4), 1.5, 1.5); // thumb
            break;
        }
        case IconKind::Container: { // box holding a small list
            p.setPen(stroke);
            p.setBrush(c.lighter(165));
            p.drawRoundedRect(QRectF(2, 2.5, 12, 11), 1.5, 1.5);
            p.setPen(QPen(line, 1.1));
            for (double const y : {5.0, 8.0, 11.0})
                p.drawLine(QPointF(4.5, y), QPointF(11.5, y));
            break;
        }
        case IconKind::Layer: { // two stacked squares
            p.setPen(stroke);
            p.setBrush(c.lighter(150));
            p.drawRect(QRectF(2.5, 5.5, 8, 8));
            p.setBrush(c);
            p.drawRect(QRectF(5.5, 2.5, 8, 8));
            break;
        }
        case IconKind::Texture: { // picture: sun + mountain
            p.setPen(stroke);
            p.setBrush(QColor(235, 235, 240));
            p.drawRoundedRect(QRectF(2, 3, 12, 10), 1, 1);
            p.setPen(Qt::NoPen);
            p.setBrush(c.lighter(140));
            p.drawEllipse(QPointF(5, 6), 1.4, 1.4); // sun
            p.setBrush(c);
            const std::array<QPointF, 3> tri{{{4, 12.5}, {8, 7}, {13, 12.5}}};
            p.drawPolygon(tri.data(), static_cast<int>(tri.size())); // mountain
            break;
        }
        case IconKind::Sound: { // speaker + waves
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            const std::array<QPointF, 4> spk{{{3, 6.5}, {6, 6.5}, {8.5, 4}, {8.5, 12}}};
            p.drawPolygon(spk.data(), static_cast<int>(spk.size()));
            p.drawRect(QRectF(3, 6.5, 3, 3));
            p.setPen(QPen(c, 1.3));
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(7, 5, 5, 6), -60 * 16, 120 * 16);
            break;
        }
        case IconKind::Css: { // braces { }
            p.setPen(QPen(c, 1.6));
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(3, 2, 5, 12), 70 * 16, 130 * 16);
            p.drawArc(QRectF(8, 2, 5, 12), -110 * 16, 130 * 16);
            break;
        }
        case IconKind::Related: { // a list with bullets
            p.setPen(QPen(c, 1.2));
            p.setBrush(c);
            for (double const y : {4.0, 8.0, 12.0}) {
                p.drawEllipse(QPointF(4, y), 1.0, 1.0);
                p.drawLine(QPointF(6.5, y), QPointF(13, y));
            }
            break;
        }
        case IconKind::Font: { // glyph "Aa"
            p.setPen(Qt::NoPen);
            QFont f;
            f.setPixelSize(12);
            f.setBold(true);
            p.setFont(f);
            p.setPen(c.darker(140));
            p.drawText(QRectF(0, 0, 16, 16), Qt::AlignCenter, QStringLiteral("Aa"));
            break;
        }
        case IconKind::Addon: { // package box
            p.setPen(stroke);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(2.5, 4, 11, 9.5), 1.5, 1.5);
            p.setPen(QPen(line, 1.2));
            p.drawLine(QPointF(2.5, 7), QPointF(13.5, 7)); // lid
            p.drawLine(QPointF(8, 4), QPointF(8, 7));      // seam
            break;
        }
        case IconKind::Generic:
        default: {
            p.setPen(stroke);
            p.setBrush(c);
            p.drawEllipse(QPointF(8, 8), 4.5, 4.5);
            break;
        }
    }
}

} // namespace

QIcon iconForType(const QString& type) {
    static QHash<QString, QIcon> cache;
    if (const auto it = cache.constFind(type); it != cache.constEnd())
        return it.value();

    constexpr qreal dpr = 2.0;
    QPixmap pm(QSize(16, 16) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    {
        QPainter p(&pm);
        drawTypeGlyph(p, iconKindOf(type), colorForType(type));
    }

    const QIcon icon(pm);
    cache.insert(type, icon);
    return icon;
}

} // namespace aoui::app
