#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include <QString>

namespace aoui::emu {

// The client's OWN interface, as the two pieces of evidence the client itself
// left behind (scripts/build-stock-interface.py builds both):
//
//   * which stock addons exist, and in what z-order -- from the prelude
//     Interface/Common/Script/AddonBase.lua, decompiled and verified;
//   * which named widgets their forms hold -- from a walk of the live client's
//     widget graph, kept as names only.
//
// Why a run needs this at all. common.GetAddonMainForm is documented to answer
// `nil` for an addon that does not exist and `false` for one that is unloaded,
// and an addon that reaches into the client's interface asks its forms for
// children by name. The emulator used to mint an empty form for ANY name and a
// child for ANY ask, so all three questions came back "yes": a typo produced a
// window, GetChildUnchecked answered nil for children that DO exist (nothing
// had minted them yet), and GetNamedChildren answered nothing at all. An addon
// feature-detecting a stock widget took the wrong branch about its own client.
//
// What this is not: a model of those widgets. There are no classes, no
// geometry, no textures and no behaviour here -- only which names exist and
// where. A stand-in is still a stand-in; it just stands in the right places.
namespace stock {

// The two lists the prelude keeps apart: the addons it stamps a priority on and
// can load and unload, and the login-flow addons it merely knows the names of.
enum class Kind : std::uint8_t { State, Wrap };

// How strictly a run holds an ask against the map. Names an emulator-wide
// policy, not a per-ask decision, because the answer has to be the same all
// through one run for the run to be comparable with another.
enum class Policy : std::uint8_t {
    // As it was before the map existed: any name is an addon, any child exists.
    Off,
    // The map decides what exists. An ask it does not KNOW ABOUT (a form with
    // no captured tree) is still answered with a stand-in and reported, because
    // the map is incomplete and a run must not fail on our missing evidence.
    Lenient,
    // The map is taken as complete: a child it does not list raises, exactly as
    // a missing child of the addon's own form does.
    Strict,
};

struct Addon {
    QString name;
    Kind kind = Kind::State;
    int priority = 0;
    // The form's own name, which is the addon's name for all but one of them:
    // the prelude renames every main form to ADDON_NAME except the one already
    // called MainAddonMainForm, which is the addon `Main`.
    QString formName;
    // Whether the walk captured this form's children. 129 of the 206 rows did;
    // the rest are addons that were not on screen when it ran, and asking about
    // their children is answered by policy rather than by evidence.
    bool hasTree = false;
};

} // namespace stock

class StockInterface {
public:
    // The embedded map, parsed once per process. Empty when the resources are
    // missing, which only happens in a build that dropped them -- and an empty
    // map means every policy behaves as Off, so a run still works.
    [[nodiscard]] static const StockInterface& builtin();

    // The same parse builtin() runs, over rows a caller supplies -- which is
    // what lets a test hold the format (the optional class column included)
    // without editing the shipped map.
    [[nodiscard]] static StockInterface fromRows(const QList<QByteArray>& addonRows,
                                                 const QList<QByteArray>& formRows);

    [[nodiscard]] const stock::Addon* addon(const QString& name) const;
    [[nodiscard]] const std::vector<stock::Addon>& addons() const { return addons_; }

    // Whether the walk captured this path at all ("Plates", "Plates/Party").
    [[nodiscard]] bool knowsPath(const QString& path) const;
    // The named children of a captured path, as full paths. Empty for a path
    // that is captured and childless, which is a different fact from unknown --
    // ask knowsPath to tell them apart.
    [[nodiscard]] const std::vector<QString>& childrenOf(const QString& path) const;
    // Whether `path` names a child the walk captured under `parent`.
    [[nodiscard]] bool hasChild(const QString& parentPath, const QString& childName) const;

    // The widget's class at `path`, as the client's apitype() spells it
    // ("PanelSafe"), or empty where the walk recorded only a name. The shipped
    // map is names-only today -- classes arrive with a NEW walk of the live
    // client (scripts/walker-addon) -- and a classless row keeps the
    // guessing-stand-in behaviour to the byte.
    [[nodiscard]] QString classOf(const QString& path) const;

    [[nodiscard]] bool empty() const { return addons_.empty(); }

private:
    std::vector<stock::Addon> addons_;
    // Ordered rather than hashed: QString has no std::hash unless Qt's is
    // included first, and nothing here is hot enough for the difference --
    // both are read a handful of times per addon, not per frame.
    std::map<QString, int> byName_; // index into addons_
    std::map<QString, std::vector<QString>> children_;
    std::map<QString, QString> classes_; // path -> apitype, only where captured
};

} // namespace aoui::emu
