#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace aoui::emu {

class LuaVm;

// Links in the emulator's embedded data (the API list and the default world
// fixture). A static library's resource initializer is not referenced by
// anything, so it has to be called by hand before the first read.
void ensureEmuResources();

// The documented API, as names. Parsed from the list rendered out of the API
// docs database (`aas --api-names`, emu/api_names_gen.h) and embedded as
// :/emu/api_names.txt.
struct ApiNames {
    std::vector<std::string> functions; // qualified: "avatar.GetId"
    std::vector<std::string> methods;   // qualified: "ButtonSafe:SetVal"
    std::vector<std::string> constants; // bare: "TOOLTIP_SIMPLEDESC"
    std::vector<std::string> events;    // bare: "EVENT_AVATAR_CREATED"

    // How many of `functions` came from the hand-written extra list rather than
    // from the documentation. Tracked so a coverage report can say "1532
    // documented + 12 undocumented-but-real" instead of quietly moving its own
    // denominator -- the target this milestone was set against is the 1532.
    int undocumentedFunctions = 0;

    // The documented methods of `safeTypeName` and of the WidgetSafe base it
    // inherits from, as bare method names.
    [[nodiscard]] std::vector<std::string> methodsOf(std::string_view safeTypeName) const;

    // Every method the docs give to ANY widget class. For a stand-in that
    // represents a widget of the CLIENT's interface: the emulator does not know
    // what type that one is (Universe's MainScreenControl3D is a Control3D, and
    // nothing in the addon says so), and picking one type would answer "no such
    // method" for the real one. Answering the whole widget surface as stubs is
    // the same bargain the library wall makes, one level down.
    [[nodiscard]] std::vector<std::string> everyWidgetMethod() const;

    // The embedded list, parsed once per process. Empty if the resource is
    // missing, which only happens in a build that dropped it.
    [[nodiscard]] static const ApiNames& builtin();
};

// Installs the wall: every documented library function that nothing else
// provides becomes a stub that announces itself once and returns nil, and every
// documented constant becomes a distinct number.
//
// The point is that an addon meets a working environment shaped like the real
// one instead of dying on "attempt to call nil" the moment it touches a part of
// the game the emulator has no model for -- and that the author gets a list of
// what was missing rather than silence. Anything already installed is left
// alone, so real implementations always win over the wall.
//
// Constants get made-up values: the docs name them but never say what they are
// worth. Scripts compare them against each other, which works as long as the
// values are distinct and stable within a run.
void installApiWall(LuaVm& vm, const ApiNames& names = ApiNames::builtin());

// What a read of something nobody modelled does. The client raises on both
// (reading an undeclared global is an error there, and a missing library
// function is a call on nil), but a run that dies on the first gap tells the
// author far less than one that finishes and lists them -- the same bargain the
// wall already makes. Strict exists for authors who want the client's severity.
enum class ReadGuard : std::uint8_t { Report, Strict };

// Installs the second half of the wall: the gaps that are not documented
// functions and therefore cannot be pre-stubbed.
//
// The wall can only stand in for names the docs know. Two kinds of hole slip
// past it: a global no script declared, and a field of a built-in library the
// client's LuaJIT has and ours does not. The second one cost four load errors
// in UniverseMeter before anyone knew the name -- `table.nkeys`, invisible
// because stripped bytecode reports it as `upvalue ''`. Both now say their name
// once and answer nil.
//
// Install AFTER the wall and the world: both look their own tables up through
// lua_getglobal, which honours __index, so an earlier guard would report the
// emulator to itself.
void installReadGuards(LuaVm& vm, const ApiNames& names = ApiNames::builtin(),
                       ReadGuard mode = ReadGuard::Report);

} // namespace aoui::emu
