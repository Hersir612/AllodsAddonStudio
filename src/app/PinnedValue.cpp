#include "app/PinnedValue.h"

#include <utility>

#include <QColor>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QToolButton>

namespace aoui::app {

namespace {

constexpr int kMaxPinWidth = 420; // wider than this and the pin covers the code

} // namespace

PinnedValue::PinnedValue(QString path, int line, QString identifier, QWidget* parent)
    : QFrame(parent), m_path(std::move(path)), m_line(line), m_identifier(std::move(identifier)),
      m_text(new QLabel(this)) {
    setObjectName(QStringLiteral("pinnedValue"));
    setFrameShape(QFrame::StyledPanel);
    // Painted, not transparent: it sits over the text and has to be readable
    // against whatever line it covers. The tooltip's own colours, because that
    // is what it is -- a tooltip that stayed.
    setAutoFillBackground(true);
    QPalette colours = palette();
    colours.setColor(QPalette::Window, colours.color(QPalette::ToolTipBase));
    colours.setColor(QPalette::WindowText, colours.color(QPalette::ToolTipText));
    setPalette(colours);

    auto* const row = new QHBoxLayout(this);
    row->setContentsMargins(6, 2, 2, 2);
    row->setSpacing(4);
    m_text->setObjectName(QStringLiteral("pinnedValueText"));
    m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_text->setMaximumWidth(kMaxPinWidth);
    row->addWidget(m_text);

    auto* const close = new QToolButton(this);
    close->setObjectName(QStringLiteral("pinnedValueClose"));
    close->setText(QStringLiteral("×"));
    close->setAutoRaise(true);
    close->setToolTip(tr("Unpin this value"));
    connect(close, &QToolButton::clicked, this, &PinnedValue::unpinned);
    row->addWidget(close);

    m_text->setText(m_identifier);
    applyFreshness();
}

void PinnedValue::setValue(const QString& text, Freshness freshness) {
    if (!text.isEmpty())
        m_text->setText(text);
    m_freshness = freshness;
    applyFreshness();
    adjustSize();
}

QString PinnedValue::text() const {
    return m_text->text();
}

void PinnedValue::applyFreshness() {
    // Dimmed rather than emptied: a value the run has moved past is still worth
    // reading, and greyed text is how every debugger says "not from this stop".
    QPalette colours = m_text->palette();
    const QColor live = palette().color(QPalette::ToolTipText);
    colours.setColor(QPalette::WindowText,
                     m_freshness == Freshness::Stale ? QColor(live.red(), live.green(), live.blue(),
                                                              120)
                                                     : live);
    m_text->setPalette(colours);
    m_text->setToolTip(m_freshness == Freshness::Stale
                           ? tr("%1, as of the last stop — the run has moved on").arg(m_identifier)
                           : m_identifier);
}

} // namespace aoui::app
