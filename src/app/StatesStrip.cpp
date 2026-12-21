#include "app/StatesStrip.h"

#include <chrono>
#include <array>
#include <utility>
#include <memory>

#include <QHBoxLayout>
#include <QPixmap>
#include <QTimer>
#include <QToolButton>

#include "model/widget.h"
#include "render/button_state.h"
#include "render/layout.h"
#include "render/offscreen.h"
#include "render/text.h"

namespace aoui::app {

namespace {
constexpr int kThumbWidth = 120;
constexpr int kThumbHeight = 72;
constexpr std::chrono::milliseconds kRefreshDebounce{250};
// The thumbnails lay the form out on the smallest supported canvas.
constexpr float kVirtualW = 1280.0f;
constexpr float kVirtualH = 1024.0f;
} // namespace

StatesStrip::StatesStrip(QWidget* parent) : QWidget(parent), m_debounce(new QTimer(this)) {
    auto* box = new QHBoxLayout(this);
    box->setContentsMargins(4, 2, 4, 2);
    box->setSpacing(4);

    struct Item {
        QString label;
        render::ButtonStateSel state;
    };
    // std::array and not a C array: a range-for over the latter decays it to a
    // pointer, and the count is then no longer part of the thing being walked.
    const std::array<Item, 5> items{{
        {.label = tr("Normal"), .state = render::ButtonStateSel::Normal},
        {.label = tr("Highlighted"), .state = render::ButtonStateSel::Highlighted},
        {.label = tr("Pushed"), .state = render::ButtonStateSel::Pushed},
        {.label = tr("Pushed+Hl."), .state = render::ButtonStateSel::PushedHighlighted},
        {.label = tr("Disabled"), .state = render::ButtonStateSel::Disabled},
    }};
    for (const Item& item : items) {
        auto* card = new QToolButton(this);
        card->setText(item.label);
        card->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        card->setIconSize(QSize(kThumbWidth, kThumbHeight));
        card->setCheckable(true);
        card->setAutoExclusive(true);
        card->setToolTip(tr("Preview every button in this state"));
        const render::ButtonStateSel state = item.state;
        connect(card, &QToolButton::clicked, this,
                [this, state] { emit stateChosen(state); });
        box->addWidget(card);
        m_cards.push_back({.button = card, .state = state});
    }
    m_cards.front().button->setChecked(true);
    box->addStretch(1);

    m_debounce->setSingleShot(true);
    m_debounce->setInterval(kRefreshDebounce);
    connect(m_debounce, &QTimer::timeout, this, &StatesStrip::rebuildThumbnails);

    hide();
}

StatesStrip::~StatesStrip() = default;

void StatesStrip::setTextContext(render::TextContext context) {
    m_context = std::move(context);
    if (m_renderer != nullptr)
        m_renderer->setTextContext(m_context);
}

// Lifetime contract: `root`/`button` are observing pointers into the addon
// graph — every code path that frees the graph (loadProject) must call
// setButton(nullptr, nullptr) BEFORE the free (MainWindow::resetCanvas and
// the selection reset do). Stopping the debounce here guarantees no queued
// rebuild can fire against a dead graph.
void StatesStrip::setButton(model::Widget* root, model::Widget* button) {
    m_root = root;
    m_button = button;
    if (m_root == nullptr || m_button == nullptr) {
        m_debounce->stop();
        hide();
        return;
    }
    show();
    m_debounce->start();
}

void StatesStrip::setCurrentState(render::ButtonStateSel state) {
    for (const Card& card : m_cards)
        if (card.state == state) {
            const QSignalBlocker block(card.button);
            card.button->setChecked(true);
        }
}

void StatesStrip::refreshThumbnails() {
    if (isVisible())
        m_debounce->start();
}

void StatesStrip::rebuildThumbnails() {
    if (m_root == nullptr || m_button == nullptr)
        return;
    if (m_renderer == nullptr) {
        m_renderer = std::make_unique<render::OffscreenRenderer>();
        m_renderer->setTextContext(m_context);
    }
    if (!m_renderer->valid()) {
        hide(); // no offscreen RHI on this box — the strip quietly stays away
        return;
    }
    for (const Card& card : m_cards) {
        // Isolate mode draws only the button's subtree; the renderer then
        // fits the output to that content, giving a tight thumbnail.
        const render::LayoutOptions options{.buttonState = card.state,
                                            .isolate = m_button};
        const render::Layout lay =
            render::layoutWidget(*m_root, kVirtualW, kVirtualH, options);
        const QImage image = m_renderer->render(lay, QSize(kThumbWidth, kThumbHeight));
        card.button->setIcon(image.isNull() ? QIcon() : QIcon(QPixmap::fromImage(image)));
    }
}

} // namespace aoui::app
