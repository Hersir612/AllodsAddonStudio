#pragma once

#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

#include <QDomDocument>
#include <QString>

#include "model/sounds.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/widget.h"
#include "model/widget_font_alias.h"
#include "model/widget_layer.h"
#include "model/widget_layer_animated.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "reflect/meta.h"

// Polymorphic construction by root tag -- the compile-time-built replacement for
// the C# `Type.GetType("AOUIEditor.ResourceSystem." + tag)` + Activator. The tag
// strings come from reflection (type_identifier<T>()), not hand-maintained.
namespace aoui::model {

using XdbFactory = std::unique_ptr<XdbObject> (*)();

// Transparent hasher so createByTag can look up by string_view without
// materializing a std::string key.
struct StringHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view sv) const { return std::hash<std::string_view>{}(sv); }
    std::size_t operator()(const std::string& s) const { return std::hash<std::string_view>{}(s); }
};

using XdbRegistry = std::unordered_map<std::string, XdbFactory, StringHash, std::equal_to<>>;

// A type list shared by the factory and the editor's detached graph copier.
// Deduce the pack at each call site, without constructing model instances.
template <std::derived_from<XdbObject>... Ts>
struct ResourceTypes {};

// Extend this list as more ResourceSystem types are ported.
inline constexpr ResourceTypes<
    UIAddon, Widget, WidgetForm, WidgetPanel, WidgetButton, WidgetTextView, WidgetControl3D,
    WidgetEditLine, WidgetEditBox, WidgetGlideScrollBar, WidgetDiscreteScrollBar, WidgetGlideSlider,
    WidgetDiscreteSlider, WidgetScrollableContainer, WidgetTextContainer,
    // Abstract-ish base widgets: not creatable/mapped in the C# XPointer, but
    // registered here so a stray file rooted on a base tag loads (fully
    // serializable) instead of failing as an unknown type.
    WidgetContainer, WidgetScrollBar, WidgetSlider, WidgetEditBase, WidgetLayer,
    WidgetLayerSimpleTexture, WidgetLayerTiledTexture, WidgetLayerAnimatedTexture, UITexture,
    UISingleTexture, UITextureElement, UIWidgetSound, FMODProject, WidgetCss, UIRelatedTexts,
    UIRelatedTextures, UIRelatedSounds, UIRelatedVisObjects, UIRelatedDecalObjects,
    UIRelatedWidgets, DecalTemplate, VisObjectTemplate, WidgetFontAlias>
    kResourceTypes{};

template <std::derived_from<XdbObject>... Ts>
[[nodiscard]] XdbRegistry makeRegistry(ResourceTypes<Ts...>) {
    XdbRegistry map;
    map.reserve(sizeof...(Ts));
    (map.emplace(std::string{reflect::type_identifier<Ts>()},
                 +[]() -> std::unique_ptr<XdbObject> { return std::make_unique<Ts>(); }),
     ...);
    return map;
}

[[nodiscard]] inline const XdbRegistry& registry() {
    static const auto map = makeRegistry(kResourceTypes);
    return map;
}

[[nodiscard]] inline std::unique_ptr<XdbObject> createByTag(std::string_view tag) {
    const auto it = registry().find(tag);
    return it == registry().end() ? nullptr : it->second();
}

// Parse a whole XDB document: the root tag selects the concrete type, then the
// reflective reader fills its members.
[[nodiscard]] inline std::unique_ptr<XdbObject> readDocument(const QString& xml) {
    QDomDocument doc;
    if (!doc.setContent(xml))
        return nullptr;
    const QDomElement root = doc.documentElement();
    std::unique_ptr<XdbObject> obj = createByTag(root.tagName().toStdString());
    if (obj)
        obj->readBody(root, nullptr); // ctx-less: hrefs round-trip verbatim
    return obj;
}

} // namespace aoui::model
