#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include <QColor>

namespace aoui::model {
class Widget;
}

// What a running addon has painted its widgets with.
//
// WidgetSafe:SetBackgroundColor tints a widget's background layer, and the
// corpus leans on it hard -- ModernUI colours every bar, panel and AceGUI
// element that way, 123 calls of it. None of that is in the XDB: the layer is,
// the colour is a decision the script makes at runtime, so it lives here beside
// the other run-only state (the text SetVal wrote, the variant a button shows)
// and reaches the renderer through a hook rather than by touching the document.
namespace aoui::emu {

class LayerColors {
public:
    // Which of a widget's two generic layers is being painted. The docs give
    // SetBackgroundColor and SetForegroundColor the same shape and the same
    // rules, so they are one store with two lanes rather than two stores --
    // but they are separate lanes, because a widget can carry both.
    enum class Layer : std::uint8_t { Background, Foreground };

    // Applies a partial colour: the docs are explicit that
    // `SetBackgroundColor{ r = 1.0 }` changes only the red component, so the
    // caller passes what the widget shows now as `base` and only the components
    // the script named are replaced.
    struct Components {
        std::optional<float> r, g, b, a;
    };

    void set(const model::Widget& widget, Layer layer, const QColor& base,
             const Components& parts) {
        QColor colour = value(widget, layer).value_or(base);
        const auto channel = [](std::optional<float> given, int current) {
            if (!given.has_value())
                return current;
            const float clamped = given.value() < 0.0F ? 0.0F : (given.value() > 1.0F ? 1.0F : given.value());
            return static_cast<int>(std::lround(clamped * 255.0F));
        };
        colour.setRed(channel(parts.r, colour.red()));
        colour.setGreen(channel(parts.g, colour.green()));
        colour.setBlue(channel(parts.b, colour.blue()));
        colour.setAlpha(channel(parts.a, colour.alpha()));
        lane(layer).insert_or_assign(&widget, colour);
    }

    // The two colours of Set{Background,Foreground}ClearMaskEffect.
    //
    // "Специальный эффект используется для текстуры подложки гильдийских
    // плащей" -- a mask the engine mixes two colours through. There is no
    // documented reader for it anywhere in the API and the canvas does not draw
    // it, so what a run can promise is narrower than for the colours above: the
    // call is ACCEPTED only where the client would accept it (the layer has to
    // be there), and what it was given is remembered rather than dropped.
    struct ClearMask {
        QColor primary;
        QColor secondary;
    };

    void setClearMask(const model::Widget& widget, Layer layer, ClearMask mask) {
        (layer == Layer::Foreground ? frontMasks_ : backMasks_)
            .insert_or_assign(&widget, mask);
    }

    [[nodiscard]] std::optional<ClearMask> clearMask(const model::Widget& widget,
                                                     Layer layer) const {
        const auto& lane = layer == Layer::Foreground ? frontMasks_ : backMasks_;
        const auto it = lane.find(&widget);
        return it == lane.end() ? std::nullopt : std::optional{it->second};
    }

    [[nodiscard]] std::optional<QColor> value(const model::Widget& widget, Layer layer) const {
        const Painted& painted = layer == Layer::Background ? background_ : foreground_;
        const auto it = painted.find(&widget);
        return it == painted.end() ? std::nullopt : std::optional{it->second};
    }

private:
    // Keyed by address: the widgets live in the sandbox arena for the whole run
    // (nothing is freed there, see GraphSnapshot's lifetime contract).
    using Painted = std::unordered_map<const model::Widget*, QColor>;

    [[nodiscard]] Painted& lane(Layer layer) {
        return layer == Layer::Background ? background_ : foreground_;
    }

    Painted background_;
    Painted foreground_;
    std::unordered_map<const model::Widget*, ClearMask> backMasks_;
    std::unordered_map<const model::Widget*, ClearMask> frontMasks_;
};

} // namespace aoui::emu
