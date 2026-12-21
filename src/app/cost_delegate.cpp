#include "app/cost_delegate.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <QColor>
#include <QModelIndex>
#include <QPainter>
#include <QRect>
#include <QString>
#include <QStyleOptionViewItem>
#include <QVariant>

namespace aoui::app {

namespace {

// How much of the cell's own background survives under the bar.
constexpr int kBarAlpha = 60;
constexpr int kBarInset = 2;
constexpr double kPercent = 100.0;

} // namespace

QString formatCost(std::int64_t absolute, double share, double parentShare, CostFormat format) {
    switch (format) {
    case CostFormat::Absolute:
        return QString::number(absolute);
    case CostFormat::Relative:
        return QStringLiteral("%1%").arg(share * kPercent, 0, 'f', 1);
    case CostFormat::RelativeToParent:
        return QStringLiteral("%1%").arg(parentShare * kPercent, 0, 'f', 1);
    }
    return QString::number(absolute);
}

CostDelegate::CostDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

void CostDelegate::setFormat(CostFormat format) {
    m_format = format;
}

void CostDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                         const QModelIndex& index) const {
    const QVariant share = index.data(
        m_format == CostFormat::RelativeToParent ? cost::kParentShareRole : cost::kShareRole);
    if (share.isValid()) {
        const double fraction = std::clamp(share.toDouble(), 0.0, 1.0);
        QRect bar = option.rect.adjusted(1, kBarInset, -1, -kBarInset);
        bar.setWidth(static_cast<int>(std::lround(bar.width() * fraction)));
        QColor fill = option.palette.highlight().color();
        fill.setAlpha(kBarAlpha);
        painter->fillRect(bar, fill);
    }
    QStyledItemDelegate::paint(painter, option, index);
}

} // namespace aoui::app
