#include "app/PlacementToolbar.h"

#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QScopedValueRollback>
#include <QStringList>

#include "model/widget_align.h"
#include "model/widget_types.h"
#include "reflect/enum_names.h"
#include "render/inherit.h"

namespace aoui::app {

PlacementToolbar::PlacementToolbar(QWidget* parent) : QToolBar(parent) {
    setWindowTitle(tr("Placement"));
    setObjectName(QStringLiteral("placementToolbar"));

    // Keep each axis together even when the toolbar overflows. Short labels
    // leave room for both axes; each choice still exposes its XDB spelling.
    using Placement = model::WidgetPlacement;
    using Pair = model::WidgetPlacementXY;
    const auto axis = [this](const QString& name, Placement Pair::* side) {
        auto* group = new QWidget(this);
        auto* row = new QHBoxLayout(group);
        row->setContentsMargins(2, 0, 2, 0);
        row->setSpacing(3);
        row->addWidget(new QLabel(name, group));

        const auto makeCombo = [&]<typename E>(const QStringList& labels, const QString& tip,
                                               std::optional<E> Placement::* field)
            requires std::is_scoped_enum_v<E>
        {
            auto* combo = new QComboBox(group);
            for (const std::string_view sv : reflect::enum_names<E>()) {
                const QString id = QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
                combo->addItem(labels.value(combo->count(), id));
                combo->setItemData(combo->count() - 1, id, Qt::ToolTipRole);
            }
            combo->setToolTip(tip);
            combo->setAccessibleName(name + u' ' + tip);
            connect(combo, &QComboBox::currentIndexChanged, this, [this, side, field](int index) {
                if (m_syncing || !m_widget || index < 0)
                    return;
                Pair after = m_widget->Placement;
                (after.*side).*field = static_cast<E>(index);
                emit placementCommitted(m_widget, m_widget->Placement, std::move(after));
            });
            row->addWidget(combo);
            return combo;
        };
        const auto makeSpin = [&](const QString& label, const QString& tip,
                                  std::optional<float> Placement::* field) {
            auto* spin = new QDoubleSpinBox(group);
            spin->setRange(-100000.0, 100000.0);
            spin->setDecimals(1);
            spin->setKeyboardTracking(false); // one edit on Enter or focus loss
            const int textW = spin->fontMetrics().horizontalAdvance(QStringLiteral("-9999.9"));
            spin->setMinimumWidth(textW + 32);
            spin->setMaximumWidth(textW + 44);
            spin->setToolTip(tip);
            spin->setAccessibleName(name + u' ' + label);
            // The controls display rounded, inherited values. Only the
            // control that actually changed contributes an override.
            connect(spin, &QDoubleSpinBox::valueChanged, this, [this, side, field](double value) {
                if (m_syncing || !m_widget)
                    return;
                Pair after = m_widget->Placement;
                (after.*side).*field = static_cast<float>(value);
                emit placementCommitted(m_widget, m_widget->Placement, std::move(after));
            });
            auto* caption = new QLabel(label, group);
            caption->setBuddy(spin);
            row->addWidget(caption);
            row->addWidget(spin);
            return spin;
        };
        const Controls controls{
            .align = makeCombo({tr("Low"), tr("High"), tr("Center"), tr("Both"), tr("Low (px)")},
                               tr("Align"), &Placement::Align),
            .sizing = makeCombo({tr("Default"), tr("Children"), tr("Internal")},
                                tr("Sizing (Default / Children / Internal)"), &Placement::Sizing),
            .pos = makeSpin(tr("Pos"), tr("Low-edge position"), &Placement::Pos),
            .size = makeSpin(tr("Size"), tr("Size along this axis"), &Placement::Size),
            .high = makeSpin(tr("High"), tr("High-edge position (used by ALIGN_HIGH / ALIGN_BOTH)"),
                             &Placement::HighPos)};
        addWidget(group);
        return controls;
    };
    m_x = axis(tr("X"), &Pair::X);
    m_x.pos->setObjectName(QStringLiteral("placementXPos"));
    m_x.size->setObjectName(QStringLiteral("placementXSize"));
    addSeparator();
    m_y = axis(tr("Y"), &Pair::Y);
    m_y.pos->setObjectName(QStringLiteral("placementYPos"));
    m_y.size->setObjectName(QStringLiteral("placementYSize"));
    setEnabled(false);
}

void PlacementToolbar::setWidget(model::Widget* w) {
    const QScopedValueRollback sync(m_syncing, true);
    m_widget = w;
    setEnabled(w != nullptr && !w->isIngame);
    if (!w)
        return;

    const auto tint = [](QWidget* widget, bool inherited) {
        widget->setStyleSheet(inherited ? QStringLiteral("background: mistyrose; color: #242424;")
                                        : QString());
    };
    const auto setAxis = [&](const Controls& controls, const model::WidgetPlacement& effective,
                             const model::WidgetPlacement& own) {
        const auto spin = [&](QDoubleSpinBox* s, std::optional<float> value, bool inherited) {
            s->setValue(value.value_or(0.0F));
            tint(s, inherited);
        };
        const auto combo = [&]<typename E>(QComboBox* c, std::optional<E> value, bool inherited)
            requires std::is_scoped_enum_v<E>
        {
            c->setCurrentIndex(value ? static_cast<int>(*value) : 0);
            tint(c, inherited);
        };
        combo(controls.align, effective.Align, !own.Align);
        combo(controls.sizing, effective.Sizing, !own.Sizing);
        spin(controls.pos, effective.Pos, !own.Pos);
        spin(controls.size, effective.Size, !own.Size);
        spin(controls.high, effective.HighPos, !own.HighPos);
    };
    const auto effective = render::effectivePlacement(*w);
    setAxis(m_x, effective.X, w->Placement.X);
    setAxis(m_y, effective.Y, w->Placement.Y);
}

} // namespace aoui::app
