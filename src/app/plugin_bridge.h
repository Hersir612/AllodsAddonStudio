#pragma once

// What a plugin can reach in THIS editor.
//
// Three installations, kept apart because they answer three different
// questions. installPluginCommands says what a plugin may DO (the catalog's
// handlers, driven through the same doors a person uses); installPluginHooks
// says what a plugin may HEAR; installEditorApi says what a plugin may SAY --
// a log line, a row in Problems, a menu item, a file in its own folder.
//
// All three live outside PluginService.cpp so that file stays about lifetime
// and policy. They are free functions rather than methods for the same reason
// MainWindow's own work is spread over five translation units.

namespace aoui::plugin {
class PluginHost;
}

namespace aoui::app {

class PluginService;

// The handlers behind every command in the catalog, against this window.
void installPluginCommands(PluginService& service);

// Every hook point the editor offers, wired to the signals that raise them.
void installPluginHooks(PluginService& service);

// The `aoui.*` tables that are not commands, into one plugin's state.
void installEditorApi(PluginService& service, plugin::PluginHost& host);

// `aoui.ui`: a panel of the plugin's own, and a line it can say without a
// dialog. Its own translation unit, because a declarative widget builder is a
// different kind of code from a binding.
void installPluginUi(plugin::PluginHost& host);

} // namespace aoui::app
