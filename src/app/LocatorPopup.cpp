#include "app/LocatorPopup.h"
#include <algorithm>
#include <functional>
#include <memory>
#include <utility>

#include <QApplication>
#include <QFontMetrics>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QPainterStateGuard>
#include <QRangeModel>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QTimer>
#include <QVBoxLayout>
#include "app/locator.h"

// What a locator entry answers to each role the list and its delegate ask for.
// QRangeModel's customisation point: with it a QList<LocatorEntry> is a model
// as it stands.
template <>
struct QRangeModel::ItemAccess<aoui::app::LocatorEntry> {
    [[nodiscard]] static QVariant readRole(const aoui::app::LocatorEntry& entry, int role) {
        switch (role) {
            case Qt::DisplayRole: return entry.display;
            case aoui::app::LocatorPopup::kRoleExtra: return entry.extra;
            case aoui::app::LocatorPopup::kRoleRuns: return QVariant::fromValue(entry.highlights);
            default: return {};
        }
    }
};

namespace aoui::app {

namespace {

constexpr int kPopupWidth = 640;
constexpr int kMaxVisibleRows = 12;
constexpr int kRowPadding = 8;      // vertical padding per row
constexpr int kColumnGap = 24;      // between the name and the grey extra text
constexpr double kTopOffsetShare = 0.16; // popup y relative to the parent height

// Paints one result row: the entry name with the matched runs in bold accent,
// the extra text (path / scope) right-aligned in the placeholder color.
class LocatorRowDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);

        const bool selected = (opt.state & QStyle::State_Selected) != 0;
        const QPainterStateGuard state{painter};
        painter->fillRect(opt.rect,
                          selected ? opt.palette.highlight() : opt.palette.base());

        const QString display = index.data(Qt::DisplayRole).toString();
        const QString extra = index.data(LocatorPopup::kRoleExtra).toString();
        const QColor fg = selected ? opt.palette.highlightedText().color()
                                   : opt.palette.text().color();
        const QFontMetrics fm(opt.font);
        const QRect content = opt.rect.adjusted(kRowPadding, 0, -kRowPadding, 0);

        int extraWidth = 0;
        if (!extra.isEmpty()) {
            // Elide against the available space. The rounded advance of
            // the text itself can be a fraction too small at some scales.
            const QString elided = fm.elidedText(extra, Qt::ElideMiddle, content.width() / 2);
            extraWidth = fm.horizontalAdvance(elided);
            painter->setPen(selected ? fg
                                     : opt.palette.color(QPalette::PlaceholderText));
            painter->drawText(content, Qt::AlignRight | Qt::AlignVCenter, elided);
        }

        // The name, with the fuzzy-match runs bolded (accent-colored when the
        // row is not selected — selection already provides contrast).
        QTextLayout layout(display, opt.font);
        QList<QTextLayout::FormatRange> formats;
        const auto runs = index.data(LocatorPopup::kRoleRuns).value<QList<MatchRun>>();
        for (const MatchRun& run : runs) {
            QTextLayout::FormatRange range;
            range.start = run.start;
            range.length = run.length;
            range.format.setFontWeight(QFont::Bold);
            if (!selected)
                range.format.setForeground(opt.palette.color(QPalette::Highlight));
            formats.push_back(range);
        }
        layout.setFormats(formats);
        layout.beginLayout();
        QTextLine line = layout.createLine();
        line.setLineWidth(std::max(0, content.width() - extraWidth - kColumnGap));
        layout.endLayout();

        painter->setPen(fg);
        const double y = content.top() + (content.height() - line.height()) / 2.0;
        layout.draw(painter, QPointF(content.left(), y));
    }

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& /*index*/) const override {
        // The row spans the viewport, narrower than the popup by its
        // margins, frame and possibly a vertical scroll bar.
        return {0, QFontMetrics(option.font).height() + kRowPadding};
    }
};

} // namespace

LocatorPopup::LocatorPopup(QWidget* parent)
    : QFrame(parent), m_input(new QLineEdit(this)), m_list(new QListView(this)) {
    setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
    setFrameShape(QFrame::StyledPanel);

    m_input->setPlaceholderText(tr("Type to locate (widgets, files, > commands, ? API)"));
    m_input->setClearButtonEnabled(true);
    m_input->installEventFilter(this);

    m_list->setItemDelegate(new LocatorRowDelegate(m_list));
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setUniformItemSizes(true);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setFocusPolicy(Qt::NoFocus); // the input keeps the keyboard

    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(4, 4, 4, 4);
    box->setSpacing(4);
    box->addWidget(m_input);
    box->addWidget(m_list);

    connect(m_input, &QLineEdit::textChanged, this, [this] { refresh(); });
    connect(m_list, &QListView::clicked, this, [this](const QModelIndex& index) {
        m_list->setCurrentIndex(index);
        acceptCurrent();
    });
}

void LocatorPopup::addFilter(std::unique_ptr<LocatorFilter> filter) {
    m_filters.push_back(std::move(filter));
}

void LocatorPopup::open() {
    emit opened();
    m_previousFocus = QApplication::focusWidget();
    positionOverParent();
    m_input->clear();
    refresh();
    show();
    m_input->setFocus();
}

void LocatorPopup::setQuery(const QString& text) {
    m_input->setText(text); // textChanged runs refresh()
}

void LocatorPopup::positionOverParent() {
    const QWidget* host = parentWidget();
    if (host == nullptr)
        return;
    const QRect area = host->rect();
    const int width = std::min(kPopupWidth, area.width() - 2 * kRowPadding);
    const int rowH = QFontMetrics(font()).height() + kRowPadding;
    const int height = m_input->sizeHint().height() + kMaxVisibleRows * rowH + 16;
    const QPoint topLeft = host->mapToGlobal(
        QPoint((area.width() - width) / 2,
               static_cast<int>(area.height() * kTopOffsetShare)));
    setGeometry(QRect(topLeft, QSize(width, height)));
}

void LocatorPopup::refresh() {
    const QString text = m_input->text();
    m_entries = runLocatorQuery(m_filters, text);

    if (m_entries.isEmpty() && text.trimmed().isEmpty()) {
        // The filter directory: every prefix as a completable row.
        for (const auto& filter : m_filters) {
            if (filter->prefix().isEmpty())
                continue;
            const QString prefix = filter->prefix();
            m_entries.push_back({.display = prefix,
                                 .extra = filter->displayName(),
                                 .accept = [this, prefix] { setQuery(prefix + QChar::Space); },
                                 .keepOpen = true});
        }
    }

    // The model is a view of m_entries (QRangeModel, Qt 6.10), rebuilt with the
    // list rather than refilled row by row: there is no second copy of the
    // results to keep in step, and no item allocated per row per keystroke.
    // A view does not own its models -- nor the selection model setModel()
    // makes for each one -- so both of the previous pair are deleted here.
    const QAbstractItemModel* const staleModel = m_list->model();
    const QItemSelectionModel* const staleSelection = m_list->selectionModel();
    m_list->setModel(new QRangeModel(std::cref(m_entries), m_list));
    delete staleSelection;
    if (staleModel != nullptr && staleModel->parent() == m_list)
        delete staleModel;
    if (!m_entries.isEmpty())
        m_list->setCurrentIndex(m_list->model()->index(0, 0));
}

void LocatorPopup::acceptCurrent() {
    const int row = m_list->currentIndex().row();
    if (row < 0 || row >= m_entries.size())
        return;
    const LocatorEntry entry = m_entries.at(row);
    if (entry.keepOpen) {
        if (entry.accept)
            entry.accept();
        return;
    }
    hide();
    if (entry.accept) {
        // Run after the popup is gone so focus/dock raising isn't undone by
        // the popup teardown. Parented to the window: dies with it.
        QTimer::singleShot(0, parentWidget(), entry.accept);
    }
}

void LocatorPopup::completeCurrent() {
    const int row = m_list->currentIndex().row();
    if (row < 0 || row >= m_entries.size())
        return;
    const LocatorQuery query = parseLocatorInput(m_filters, m_input->text());
    const QString prefix =
        (query.filters.size() == 1 && !query.filters.front()->prefix().isEmpty())
            ? query.filters.front()->prefix() + QChar::Space
            : QString();
    setQuery(prefix + m_entries.at(row).display);
}

void LocatorPopup::moveSelection(int delta) {
    const int count = static_cast<int>(m_entries.size());
    if (count == 0)
        return;
    const int current = std::max(0, m_list->currentIndex().row());
    const int next = ((current + delta) % count + count) % count; // wraps around
    m_list->setCurrentIndex(m_list->model()->index(next, 0));
}

bool LocatorPopup::eventFilter(QObject* watched, QEvent* event) {
    // QEvent is a closed tagged union: type() has already picked the concrete
    // class, and dynamic_cast states that instead of asserting it.
    if (const auto* key = dynamic_cast<const QKeyEvent*>(event);
        key != nullptr && watched == m_input && event->type() == QEvent::KeyPress) {
        switch (key->key()) {
        case Qt::Key_Up:
            moveSelection(-1);
            return true;
        case Qt::Key_Down:
            moveSelection(+1);
            return true;
        case Qt::Key_PageUp:
            moveSelection(-kMaxVisibleRows);
            return true;
        case Qt::Key_PageDown:
            moveSelection(+kMaxVisibleRows);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            acceptCurrent();
            return true;
        case Qt::Key_Tab:
            completeCurrent();
            return true;
        case Qt::Key_Escape:
            hide();
            return true;
        default:
            break;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void LocatorPopup::hideEvent(QHideEvent* event) {
    if (m_previousFocus)
        m_previousFocus->setFocus();
    QFrame::hideEvent(event);
}

} // namespace aoui::app
