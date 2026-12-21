#include "app/PlacementToolbar.h"

#include <optional>
#include <string_view>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>

#include "model/widget_align.h"
#include "model/widget_types.h"
#include "reflect/enum_names.h"
#include "render/inherit.h"

namespace aoui::app {

PlacementToolbar::PlacementToolbar(QWidget* parent) : QToolBar(parent) {
    setWindowTitle(tr("Placement"));

    // An enum picker (Align or Sizing) that commits an undoable placement change.
    const auto makeEnumCombo = [this]<typename E>()
        requires std::is_scoped_enum_v<E>
    {
        auto* combo = new QComboBox;
        for (const std::string_view sv : reflect::enum_names<E>())
            combo->addItem(QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size())));
        connect(combo, &QComboBox::currentIndexChanged, this, [this] {
            if (!m_syncing)
                commit();
        });
        return combo;
    };
    const auto makeAlign = [&] { return makeEnumCombo.template operator()<model::WidgetAlign>(); };
    const auto makeSizing = [&] { return makeEnumCombo.template operator()<model::WidgetSizing>(); };
    const auto makeSpin = [this]() {
        auto* spin = new QDoubleSpinBox;
        spin->setRange(-100000.0, 100000.0);
        spin->setDecimals(1);
        // Wide enough for a typical "-9999.9" at the active font/DPI plus the
        // step buttons and frame — the old fixed 72px clipped the digits on
        // scaled displays.
        const int textW = spin->fontMetrics().horizontalAdvance(QStringLiteral("-9999.9"));
        spin->setMinimumWidth(textW + 40);
        spin->setMaximumWidth(textW + 56);
        connect(spin, &QDoubleSpinBox::editingFinished, this, [this] {
            if (!m_syncing)
                commit();
        });
        return spin;
    };
    const auto axis = [&](const QString& label, QComboBox*& align, QComboBox*& sizing,
                          QDoubleSpinBox*& pos, QDoubleSpinBox*& size, QDoubleSpinBox*& high) {
        addWidget(new QLabel(QStringLiteral(" %1 ").arg(label)));
        align = makeAlign();
        align->setToolTip(tr("Align"));
        addWidget(align);
        sizing = makeSizing();
        sizing->setToolTip(tr("Sizing (Default / Children / Internal)"));
        addWidget(sizing);
        // Breathing space around the labels so they never glue to the fields.
        const auto addLabel = [&](const QString& text) {
            addWidget(new QLabel(QStringLiteral(" %1 ").arg(text)));
        };
        addLabel(tr("Pos"));
        pos = makeSpin();
        pos->setToolTip(tr("Low-edge position"));
        addWidget(pos);
        addLabel(tr("Size"));
        size = makeSpin();
        size->setToolTip(tr("Size along this axis"));
        addWidget(size);
        addLabel(tr("High"));
        high = makeSpin();
        high->setToolTip(tr("High-edge position (used by ALIGN_HIGH / ALIGN_BOTH)"));
        addWidget(high);
    };
    axis(tr("X"), m_alignX, m_sizingX, m_posX, m_sizeX, m_highX);
    addSeparator();
    axis(tr("Y"), m_alignY, m_sizingY, m_posY, m_sizeY, m_highY);
    setEnabled(false);
}

void PlacementToolbar::setWidget(model::Widget* w) {
    m_widget = w;
    setEnabled(m_widget != nullptr);
    if (m_widget == nullptr)
        return;

    m_syncing = true;
    const model::WidgetPlacementXY eff = render::effectivePlacement(*m_widget);
    const model::WidgetPlacement& ownX = m_widget->Placement.X;
    const model::WidgetPlacement& ownY = m_widget->Placement.Y;
    // Inherited (own field null) values are tinted, matching the C# MistyRose cue.
    const auto tint = [](QWidget* widget, bool inherited) {
        widget->setStyleSheet(inherited ? QStringLiteral("background: mistyrose;") : QString());
    };
    const auto setSpin = [&](QDoubleSpinBox* s, std::optional<float> v, bool inherited) {
        s->setValue(v.value_or(0.0f));
        tint(s, inherited);
    };
    // One combo setter for any placement enum (Align, Sizing): the enum's ordinal
    // is its combo index (enum_names emits declaration order).
    const auto setEnum = [&]<typename E>(QComboBox* c, std::optional<E> v, bool inherited)
        requires std::is_scoped_enum_v<E>
    {
        c->setCurrentIndex(v ? static_cast<int>(*v) : 0);
        tint(c, inherited);
    };
    setEnum(m_alignX, eff.X.Align, !ownX.Align.has_value());
    setEnum(m_sizingX, eff.X.Sizing, !ownX.Sizing.has_value());
    setSpin(m_posX, eff.X.Pos, !ownX.Pos.has_value());
    setSpin(m_sizeX, eff.X.Size, !ownX.Size.has_value());
    setSpin(m_highX, eff.X.HighPos, !ownX.HighPos.has_value());
    setEnum(m_alignY, eff.Y.Align, !ownY.Align.has_value());
    setEnum(m_sizingY, eff.Y.Sizing, !ownY.Sizing.has_value());
    setSpin(m_posY, eff.Y.Pos, !ownY.Pos.has_value());
    setSpin(m_sizeY, eff.Y.Size, !ownY.Size.has_value());
    setSpin(m_highY, eff.Y.HighPos, !ownY.HighPos.has_value());
    m_syncing = false;
}

void PlacementToolbar::commit() {
    if (m_widget == nullptr)
        return;
    const model::WidgetPlacementXY before = m_widget->Placement;
    model::WidgetPlacementXY after = before;
    after.X.Align = static_cast<model::WidgetAlign>(m_alignX->currentIndex());
    after.X.Sizing = static_cast<model::WidgetSizing>(m_sizingX->currentIndex());
    after.X.Pos = static_cast<float>(m_posX->value());
    after.X.Size = static_cast<float>(m_sizeX->value());
    after.X.HighPos = static_cast<float>(m_highX->value());
    after.Y.Align = static_cast<model::WidgetAlign>(m_alignY->currentIndex());
    after.Y.Sizing = static_cast<model::WidgetSizing>(m_sizingY->currentIndex());
    after.Y.Pos = static_cast<float>(m_posY->value());
    after.Y.Size = static_cast<float>(m_sizeY->value());
    after.Y.HighPos = static_cast<float>(m_highY->value());
    emit placementCommitted(m_widget, before, after);
}

} // namespace aoui::app
