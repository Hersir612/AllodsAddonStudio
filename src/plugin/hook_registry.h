#pragma once

#include <expected>
#include <functional>
#include <map>

#include <QObject>
#include <QString>
#include <QStringList>

#include "plugin/plugin_host.h"

namespace aoui::plugin {

// The host's ready-made door into one plugin function: the caller writes the
// payload, the host arms the watchdog and reports what went wrong.
using HookInvoker = std::function<void(const PayloadWriter&)>;

// Wires `invoke` to whatever C++ signal the hook's name stands for, for as long
// as `guard` lives. Every provider is one QObject::connect with `guard` as the
// receiver context -- that, and nothing else, is what makes unloading a plugin
// a matter of deleting one object.
using HookProvider = std::function<void(const HookInvoker& invoke, QObject* guard)>;

// The hook points this editor offers, and the walk that connects a plugin to
// them.
//
// Hooks are DECLARATIVE: a plugin returns a nested table
//
//     hooks = { canvas = { selectionChanged = function(names) … end } }
//
// and the walk joins the keys with '.' to look the name up. Declarative rather
// than a `registerHook("canvas.selectionChanged", fn)` call inside `setup`
// buys one thing worth the asymmetry: the hooks are known and connected BEFORE
// setup runs, so a plugin cannot miss the very first event by having been slow
// to subscribe. An unknown name is a hard refusal at that point, not a
// callback that silently never fires.
class HookRegistry {
public:
    void add(QString name, HookProvider provider);

    [[nodiscard]] bool has(const QString& name) const;
    // Sorted; the settings page and the guide both print this.
    [[nodiscard]] QStringList names() const;

    // Connects every function in the `hooks` table at `index` and answers how
    // many were connected. Refusals name the path that was wrong, because that
    // path is what the author typed.
    [[nodiscard]] std::expected<int, QString> connectTable(PluginHost& host, int index);

private:
    [[nodiscard]] std::expected<int, QString> walk(PluginHost& host, int index,
                                                   const QString& prefix, int depth);

    std::map<QString, HookProvider> providers_;
};

} // namespace aoui::plugin
