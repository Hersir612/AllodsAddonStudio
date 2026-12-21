#pragma once

#include <memory>
#include <vector>

#include <QWidget>

#include "render/button_state.h"
#include "render/text.h"

class QToolButton;
class QTimer;

namespace aoui::model {
class Widget;
}
namespace aoui::render {
class OffscreenRenderer;
}

namespace aoui::app {

// The button-states filmstrip under the canvas (QmlDesigner's states editor,
// scaled down): one card per ButtonStateSel with a live offscreen-rendered
// thumbnail of the selected button in that state; clicking a card switches
// the whole canvas preview (same as View ▸ Button State). Hidden while the
// selection isn't a button.
class StatesStrip : public QWidget {
    Q_OBJECT

public:
    explicit StatesStrip(QWidget* parent = nullptr);
    ~StatesStrip() override; // out-of-line: unique_ptr member holds an incomplete type

    // A QWidget with live child pointers: copying/moving is meaningless.
    StatesStrip(const StatesStrip&) = delete("widgets are not copyable");
    StatesStrip& operator=(const StatesStrip&) = delete("widgets are not copyable");
    StatesStrip(StatesStrip&&) = delete("widgets are not copyable");
    StatesStrip& operator=(StatesStrip&&) = delete("widgets are not copyable");

    // Addon CSS/strings/fonts for the thumbnails' text rendering.
    void setTextContext(render::TextContext context);
    // Show the strip for `button` laid out under `root` (null button hides).
    void setButton(model::Widget* root, model::Widget* button);
    void setCurrentState(render::ButtonStateSel state); // sync from the View menu
    void refreshThumbnails();                           // model edits (debounced)

signals:
    void stateChosen(render::ButtonStateSel state);

private:
    void rebuildThumbnails();

    struct Card {
        QToolButton* button = nullptr;
        render::ButtonStateSel state = render::ButtonStateSel::Normal;
    };
    std::vector<Card> m_cards;
    std::unique_ptr<render::OffscreenRenderer> m_renderer; // lazy: QRhi on first use
    render::TextContext m_context;
    model::Widget* m_root = nullptr;
    model::Widget* m_button = nullptr;
    QTimer* m_debounce = nullptr;
};

} // namespace aoui::app
