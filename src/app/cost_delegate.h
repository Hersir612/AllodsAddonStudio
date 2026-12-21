#pragma once

#include <cstdint>

#include <QString>
#include <QStyledItemDelegate>

// How a cost cell reads, and the bar behind it.
//
// Qt Creator's callgrind view offers three readings of one number: the number
// itself, its share of the whole run, and its share of its parent group; and
// it paints a proportional bar under the cell, so the eye reads the bar and
// the number only confirms it. The same here, over the profile tree's cost
// column: the items carry their absolute value and both shares as roles, the
// dock writes the text for the chosen reading, the delegate draws the bar.
namespace aoui::app {

enum class CostFormat : std::uint8_t { Absolute, Relative, RelativeToParent };

namespace cost {
// Roles a cost cell carries beside its text.
constexpr int kAbsoluteRole = Qt::UserRole + 20;    // qlonglong: ticks, or calls
constexpr int kShareRole = Qt::UserRole + 21;       // double in [0, 1], of the whole run
constexpr int kParentShareRole = Qt::UserRole + 22; // double in [0, 1], of the parent group
} // namespace cost

// The cell's text under `format`: "1234", "12.3%" or "50.0%".
[[nodiscard]] QString formatCost(std::int64_t absolute, double share, double parentShare,
                                 CostFormat format);

class CostDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit CostDelegate(QObject* parent = nullptr);

    void setFormat(CostFormat format);
    [[nodiscard]] CostFormat format() const { return m_format; }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;

private:
    CostFormat m_format = CostFormat::Absolute;
};

} // namespace aoui::app
