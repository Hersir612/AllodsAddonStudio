#pragma once

#include <string>
#include <vector>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/text_ref.h"
#include "model/value_types.h"
#include "model/xdb_object.h"
#include "model/xml.h"

namespace aoui::model {

// One FMOD event and the banks it lives in.
struct EventInfo {
    std::string eventName{};
    std::vector<std::string> bankNames{};
};

// An FMOD project descriptor (referenced by Sound2D). Reference-only.
class FMODProject : public XdbObject {
public:
    AOUI_XDB(FMODProject)
    [[nodiscard]] bool shouldSave() const override { return false; }

    TextRef fmodProject;
    std::vector<TextRef> fmodBanks;
    std::vector<EventInfo> eventsInfo;
};

// Base of the widget sound resources (Widget.soundShow / soundHide point here).
class WidgetSoundBase : public XdbObject {
public:
    AOUI_XDB(WidgetSoundBase)
};

// A 2D widget sound (the common concrete sound resource).
class UIWidgetSound : public WidgetSoundBase {
public:
    AOUI_XDB(UIWidgetSound)

    Sound2D sound;
};

} // namespace aoui::model
