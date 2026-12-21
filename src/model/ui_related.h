#pragma once

#include <string>
#include <vector>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/fwd.h"
#include "model/ref.h"
#include "model/value_types.h"
#include "model/xdb_object.h"
#include "model/xml.h"

// The UIRelated* resource tables and the templates they point at. Member names
// (items vs Items) match the original XDB element names exactly.
namespace aoui::model {

class UIRelatedTexts : public XdbObject {
public:
    AOUI_XDB(UIRelatedTexts)
    std::string mergePolicy;
    std::vector<UITextResource> items;
};

class UIRelatedTextures : public XdbObject {
public:
    AOUI_XDB(UIRelatedTextures)
    std::string mergePolicy;
    std::vector<UITextureResource> Items;
};

class UIRelatedSounds : public XdbObject {
public:
    AOUI_XDB(UIRelatedSounds)
    std::string mergePolicy;
    std::vector<UISoundResource> Items;
};

class UIRelatedVisObjects : public XdbObject {
public:
    AOUI_XDB(UIRelatedVisObjects)
    std::vector<UIVisObjectResource> Items;
};

class UIRelatedDecalObjects : public XdbObject {
public:
    AOUI_XDB(UIRelatedDecalObjects)
    std::vector<UIDecalObjectResource> Items;
};

class UIRelatedWidgets : public XdbObject {
public:
    AOUI_XDB(UIRelatedWidgets)
    std::string mergePolicy;
    std::vector<UIWidgetResource> items;
};

// Vis/decal templates: referenced and displayed, never written back.
class DecalTemplate : public XdbObject {
public:
    AOUI_XDB(DecalTemplate)
    [[nodiscard]] bool shouldSave() const override { return false; }
};

class VisObjectTemplate : public XdbObject {
public:
    AOUI_XDB(VisObjectTemplate)
    [[nodiscard]] bool shouldSave() const override { return false; }
};

class WidgetCss : public XdbObject {
public:
    AOUI_XDB(WidgetCss)
    std::string Id;
    Ref<WidgetCss> Parent;
    std::vector<WidgetCssSelector> Selectors;
};

} // namespace aoui::model
