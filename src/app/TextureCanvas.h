#pragma once

#include <QImage>
#include <QPainter>
#include <QWidget>

namespace aoui::app {

// The image area of a texture view: a transparency checkerboard with the
// texture drawn on top, scaled to fit while preserving aspect and never
// enlarged past 1:1, so pixels stay crisp and alpha reads clearly.
//
// Its own widget rather than a member of one dock, because two now show
// textures the same way -- the texture preview, and the pak browser looking at
// a stock texture that has no descriptor.
class TextureCanvas : public QWidget {
public:
    explicit TextureCanvas(QWidget* parent = nullptr) : QWidget(parent) { setMinimumSize(64, 64); }

    void setImage(const QImage& img) {
        m_image = img;
        update();
    }
    [[nodiscard]] const QImage& image() const noexcept { return m_image; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        constexpr int cell = 8;
        const QColor a(90, 90, 90);
        const QColor b(60, 60, 60);
        for (int y = 0; y < height(); y += cell)
            for (int x = 0; x < width(); x += cell)
                p.fillRect(x, y, cell, cell, (x / cell + y / cell) % 2 != 0 ? a : b);
        if (m_image.isNull())
            return;

        const QSize avail = size();
        QSize shown = m_image.size();
        shown.scale(avail, Qt::KeepAspectRatio); // downscale to fit
        if (shown.width() >= m_image.width())
            shown = m_image.size(); // never blow it up past 1:1 -> centered, crisp
        const QRect target(QPoint((avail.width() - shown.width()) / 2,
                                  (avail.height() - shown.height()) / 2),
                           shown);
        p.setRenderHint(QPainter::SmoothPixmapTransform, shown != m_image.size());
        p.drawImage(target, m_image);
    }

private:
    QImage m_image;
};

} // namespace aoui::app
