#pragma once

#include <string>

struct lua_State;

namespace aoui::model {
struct Sound2D;
}

// The client's two-dimensional sound, as a run can honestly hand one out.
//
// The chain the docs draw is three links long, and each one lives in a
// different place: an addon's descriptor declares a group of sound resources,
// `common.GetAddonRelatedSoundGroup( ... ):GetSound( name )` hands over a
// Sound2DId, and `common.CreateSound( id )` turns that id into a Sound2DLua --
// the object with Play/Stop and the three switches. The group end is beside the
// other resource groups (text_groups.cpp); the id and the object are here,
// because they are what travels between them.
//
// WHAT A RUN WITHOUT AUDIO CAN SAY. There is no sound card behind this and
// there never will be. What Sound2DLua models is the client-side BOOKKEEPING an
// addon can observe -- is it playing, is it paused, is it muted, how loud -- and
// that half is entirely knowable: it is the state the addon itself set. What is
// not knowable is the half that depends on the audio engine, and the comments in
// the .cpp say so at each point rather than inventing an answer: a sound plays
// until something stops it, because the FMOD event carries the length and the
// descriptor only names the event.
//
// WHEN SOUND IS OFF. "При отключенном звуке API связанные со звуком (кроме
// данной) могут иметь неожиданное поведение (возврат nil без выполнения
// действий)" -- so the client itself documents a mode in which CreateSound
// answers nil, and `common.IsSoundEnabled` is how an addon finds out which mode
// it is in. That flag is a fixture field (WorldFixture::soundEnabled), which
// makes BOTH documented branches reachable: on by default, off for a fixture
// that wants to see what its addon does on a silent client.
namespace aoui::emu {

class LuaVm;

// Installs the Sound2DLua type, the two constructors that hand one out
// (common.CreateSound, common.CreateProlongedStateSound) and the flag they
// answer to (common.IsSoundEnabled).
void installSoundLibraries(LuaVm& vm);

// Pushes a Sound2DId naming `sound` under `sysName`.
//
// Both arguments are BORROWED for the whole run, exactly as pushTextureId's
// are: the value keeps pointers into the graph the runtime copied, which
// outlives the Lua state. That is what lets the handle stay trivially
// destructible -- Lua owns its memory and runs no __gc over it.
//
// `sound` may be null: a group can declare a name whose resource the descriptor
// does not carry, and the client still answers an id for it. Whether such an id
// can be played is a question for the audio engine, not for the lookup.
void pushSound2DId(lua_State* L, const model::Sound2D* sound, const std::string& sysName);

} // namespace aoui::emu
