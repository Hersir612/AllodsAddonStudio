#pragma once

#include <optional>
#include <string>
#include <vector>

#include <QString>

#include "emu/host_common.h"
#include "emu/lua_vm.h"
#include "render/layout.h"

struct lua_State;

namespace aoui::model {
class Widget;
}

// Reactions: what the engine sends when the player clicks a button, moves the
// cursor over a widget or presses a bound key. Events describe the world;
// reactions describe the addon's own window, so they are dispatched from the
// canvas and from the graph's declared reaction names rather than from a queue.
namespace aoui::emu {

class WidgetBinding;

// The table a reaction handler receives, field for field as the client
// documents OnReaction<Name>( params ).
struct ReactionParams {
    SeamOrigin origin = SeamOrigin::Other;
    model::Widget* widget = nullptr;
    // The widget's name. Addons that clone one template many times tell the
    // copies apart by renaming them and reading this back.
    std::string sender;
    int kbFlags = 0; // KBF_* modifiers, as the canvas read them off the keyboard
    int x = 0;
    int y = 0;
    int count = 1;
    // For pointing, whether the cursor entered (true) or left (false). A click
    // is a single notification, active on press or inactive on ReactionOnUp.
    bool active = true;
};

// What the addon last asked common.CallTooltip for. The emulator draws no
// tooltip; keeping the request observable is what lets a run assert that
// hovering a button assembled the tooltip the author meant.
struct TooltipRequest {
    bool active = false;
    QString name{};
    QString description{};
    std::optional<render::Rect> rect{};
};

class ReactionBus {
public:
    ReactionBus(LuaVm& vm, WidgetBinding& binding, LogSink sink);

    // Installed into one Lua state, which stores a pointer back to it -- so it
    // is neither copied (two identities) nor moved (a dangling pointer).
    ReactionBus(const ReactionBus&) = delete("the reaction bus is installed into one Lua state");
    ReactionBus& operator=(const ReactionBus&) = delete("the reaction bus is installed into one Lua state");
    ReactionBus(ReactionBus&&) = delete("the Lua state points at this bus");
    ReactionBus& operator=(ReactionBus&&) = delete("the Lua state points at this bus");
    ~ReactionBus() = default;

    // Installs common.RegisterReactionHandler and friends over the stubs.
    void install();

    // Runs every handler subscribed to `name`. Reactions carry no filter --
    // the client calls all subscribers and the common scripts route by widget
    // on top of that -- and a throwing handler does not stop the others.
    void deliver(const std::string& name, const ReactionParams& params);

    // Whether anything is listening. The dock greys out an "invoke" button for
    // a reaction the graph declares but no script subscribed to.
    [[nodiscard]] bool hasHandlers(const std::string& name);

    [[nodiscard]] const std::vector<ScriptError>& errors() const { return errors_; }
    void clearErrors() { errors_.clear(); }

    [[nodiscard]] const TooltipRequest& tooltip() const { return tooltip_; }
    void setTooltip(TooltipRequest request) { tooltip_ = std::move(request); }

private:
    LuaVm* vm_;
    WidgetBinding* binding_;
    LogSink sink_;
    std::vector<ScriptError> errors_;
    TooltipRequest tooltip_;
};

} // namespace aoui::emu
