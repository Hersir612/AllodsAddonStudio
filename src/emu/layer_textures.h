#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>

namespace aoui::model {
class UITexture;
class Widget;
class WidgetLayer;
}

// What a running addon has done to its widgets' background textures.
//
// WidgetSafe:SetBackgroundTexture swaps the texture of a widget's back layer,
// and the corpus uses it to fill icon slots (buffs, spells, portraits) and --
// just as often -- to clear one: ModernUI drops a cloned BuffSlot's icon with
// SetBackgroundTexture( nil ) and paints a flat colour instead. None of that is
// in the XDB, so like the colour a script painted and the text it wrote, it
// lives beside the run and reaches the renderer through a hook.
//
// Kept apart from LayerColors on purpose: one is a colour, the other a
// resource, and folding two unrelated maps into one class would make the next
// reader guess which of them a lookup means.
namespace aoui::emu {

[[nodiscard]] bool acceptsLayerTexture(const model::WidgetLayer* layer,
                                       const model::UITexture* texture);

class LayerTextures {
public:
    // The run cleared the widget's texture: the layer keeps its colour and
    // draws no image, which is what the addon asked for.
    void clear(const model::Widget& widget);

    // The run named a texture we can actually resolve. The fixture mints no
    // texture ids yet, so nothing takes this path today -- but the hook is
    // shaped for it rather than for the clearing case alone, because a widget
    // whose icon "changed to something we cannot draw" and one whose icon was
    // removed are not the same state, and the day the world hands out real ids
    // the difference has to already be here.
    void set(const model::Widget& widget, const model::UITexture* texture) {
        set(widget, Layer::Background, texture);
    }

    // Which of the widget's two picture layers. The same split LayerColors
    // already makes, and for the same reason: SetBackgroundTexture and
    // SetForegroundTexture are one shape over two layers, and folding them into
    // one map would let an icon painted on the front erase the frame behind it.
    enum class Layer : std::uint8_t { Background, Foreground };

    void clear(const model::Widget& widget, Layer layer) {
        pick(layer).insert_or_assign(&widget, nullptr);
    }

    void set(const model::Widget& widget, Layer layer, const model::UITexture* texture) {
        pick(layer).insert_or_assign(&widget, texture);
    }

    // Drop the override so the widget draws the texture on its own layer.
    void reset(const model::Widget& widget, Layer layer = Layer::Background) {
        pick(layer).erase(&widget);
    }

    // Absent = the run never touched this widget, so the layer's own texture
    // stands. Present-but-null = the run cleared it.
    [[nodiscard]] std::optional<const model::UITexture*> value(
        const model::Widget& widget, Layer layer = Layer::Background) const {
        const Store& store = layer == Layer::Background ? background_ : foreground_;
        const auto it = store.find(&widget);
        return it == store.end() ? std::nullopt : std::optional{it->second};
    }

private:
    // Keyed by address: the widgets live in the sandbox arena for the whole run
    // (nothing is freed there, see GraphSnapshot's lifetime contract).
    using Store = std::unordered_map<const model::Widget*, const model::UITexture*>;

    [[nodiscard]] Store& pick(Layer layer) {
        return layer == Layer::Background ? background_ : foreground_;
    }

    Store background_;
    Store foreground_;
};

// Defined out of line: it names Layer, which is declared further down the class.
inline void LayerTextures::clear(const model::Widget& widget) {
    clear(widget, Layer::Background);
}

} // namespace aoui::emu
