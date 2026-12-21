#pragma once

#include <optional>
#include <unordered_map>

#include "render/turn.h"

namespace aoui::model {
class Widget;
}

// How far a running addon has turned a widget, and how much it has scaled a
// TextView's text.
//
// Beside the graph rather than in it, for the same reason the colours and the
// text values are: the XDB has no field for either, and the document must not
// gain one because a run animated something. Both live for the run and die with
// it.
//
// The canvas draws both (render::RunHooks): the text scale as a TextView's
// glyphs scaled about the widget's centre (render::textQuad), the angle as the
// BackLayer and FrontLayer textures turned about it and cut to the widget
// unless it says clipContent = false (render/quad_geometry.h). And the STATE
// and the TIMING are the run's: the angle a script set or animated is
// remembered and read back honestly (GetRotation used to answer a flat zero),
// the effect runs on the virtual clock like every other one, and
// EVENT_EFFECT_FINISHED arrives when it ends. That is what an addon actually waits on -- ModernUI spins a cast icon
// and does the next thing when the spin reports finished, and MSBT scales a
// scrolling number up and back -- and a run that never finished the effect left
// those addons waiting forever.
namespace aoui::emu {

class Transforms {
public:
    // Radians, counter-clockwise, as WidgetSafe:GetRotation reports them. The
    // turn keeps how far it reaches: an effect animating the angle of a
    // subtree turn is still turning the subtree.
    void setRotation(const model::Widget& widget, float radians) {
        turns_[&widget].radians = radians;
    }
    [[nodiscard]] float rotation(const model::Widget& widget) const { return turn(widget).radians; }
    // How far the turn reaches (render/turn.h): the widget's own textures
    // (Rotate, PlayRotationEffect) or its whole subtree (RotateWithChildren,
    // PlayRotationWithChildrenEffect), and the point of the screen, in real
    // pixels, the subtree turns about when RotateWithChildren remembered one.
    // The last call decides, as it does for the angle.
    void setReach(const model::Widget& widget, render::TurnReach reach,
                  std::optional<render::Point> screenPivot) {
        render::Turn& turn = turns_[&widget];
        turn.reach = reach;
        turn.screenPivot = screenPivot;
    }
    [[nodiscard]] render::Turn turn(const model::Widget& widget) const {
        const auto it = turns_.find(&widget);
        return it == turns_.end() ? render::Turn{} : it->second;
    }

    // The text scale factor: 1.0 is unscaled, and "nil для возвращения текста в
    // исходное состояние" is what clearing it means.
    void setTextScale(const model::Widget& widget, std::optional<float> scale) {
        if (scale.has_value())
            scales_.insert_or_assign(&widget, *scale);
        else
            scales_.erase(&widget);
    }
    [[nodiscard]] float textScale(const model::Widget& widget) const {
        const auto it = scales_.find(&widget);
        return it == scales_.end() ? 1.0F : it->second;
    }

private:
    // Keyed by address: the widgets live in the sandbox arena for the whole run
    // (nothing is freed there, see GraphSnapshot's lifetime contract).
    std::unordered_map<const model::Widget*, render::Turn> turns_;
    std::unordered_map<const model::Widget*, float> scales_;
};

} // namespace aoui::emu
