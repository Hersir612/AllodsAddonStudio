#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/fwd.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "model/value_types.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "model/xml.h"

namespace aoui::model {

// A named form entry of the deprecated multi-form addon layout (UIAddon.Forms).
struct UIAddonForm {
    std::string Id;
    Ref<WidgetForm> Form;
};

// Optional author metadata block (`<userAddonInfo>`). Newer than the C# original
// (which has no such field), but real addons -- e.g. ModernUI -- carry it, so we
// model it for lossless round-trip and let the generator/inspector edit it. Each
// field is written only when set; the whole block is omitted when all are empty.
//
// Member order IS output order (there is no rename/reorder annotation), so it
// follows the official samples and the published addons exactly: the localized
// texts and links first, then the author block, then the build stamp. Anything
// missing here is silently dropped on save -- which is what used to happen to
// buildTime and useCommonScripts, present in every sample descriptor.
struct UserAddonInfo {
    TextRef name;        // localized addon name (a .txt beside the descriptor)
    TextRef description; // localized description
    TextRef license;     // licence text, as UniverseMeter ships it
    TextRef sourceLink;
    TextRef supportLink;
    std::string author;
    std::string version;
    std::optional<int> apiVersion;
    // Milliseconds since the epoch, as the addon packer stamps it; too large
    // for int (the samples carry 1782156742954).
    std::optional<std::int64_t> buildTime;
    // Whether the client loads its own common scripts for this addon. The
    // emulator asks the same question of its setting, and the descriptor is
    // where the real answer lives.
    std::optional<bool> useCommonScripts;
};

// The addon root (AddonDesc.(UIAddon).xdb).
class UIAddon : public XdbObject {
public:
    AOUI_XDB(UIAddon)

    std::string Name;
    TextRef localizedNameFileRef;
    TextRef localizedDescFileRef;
    bool AutoStart = true;
    UserAddonInfo userAddonInfo;
    std::vector<std::string> addonGroups;
    std::vector<TextRef> ScriptFileRefs;
    Ref<WidgetForm> Form;

    // The "DEPRECATED 14.1" block: commented out in the C# original, so it
    // neither reads nor writes these. We keep them (empty -> no output) so a
    // pre-14.1 addon that still carries them round-trips losslessly instead of
    // being silently dropped, but hide them from the inspector ([[=Browsable]])
    // so they don't clutter it. Field order matches the original source.
    AOUI_ANNOTATE(ar::Browsable{}) std::vector<UIAddonForm> Forms;
    AOUI_ANNOTATE(ar::Browsable{}) std::string MainFormId;
    AOUI_ANNOTATE(ar::Browsable{}) Ref<UIRelatedVisObjects> visObjects;
    AOUI_ANNOTATE(ar::Browsable{}) Ref<UIRelatedVisObjects> aliasVisObjects;
    AOUI_ANNOTATE(ar::Browsable{}) Ref<UIRelatedTexts> texts;
    AOUI_ANNOTATE(ar::Browsable{}) Ref<UIRelatedTextures> textures;
    AOUI_ANNOTATE(ar::Browsable{}) Ref<UIRelatedSounds> sounds;
    AOUI_ANNOTATE(ar::Browsable{}) Ref<UIRelatedDecalObjects> decalObjects;

    std::vector<UIRelatedTextsGroup> textsGroups;
    std::vector<UIRelatedTexturesGroup> texturesGroups;
    std::vector<UIRelatedSoundsGroup> soundsGroups;
    std::vector<UIRelatedWidgetsGroup> widgetGroups;
    std::vector<Ref<WidgetCss>> styleSheets;
};

} // namespace aoui::model
