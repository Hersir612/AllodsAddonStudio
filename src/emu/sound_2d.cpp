#include "emu/sound_2d.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

#include <lua.hpp>
#include "base/narrow_number.h"

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/lua_vm.h"
#include "emu/world_fixture.h"
#include "model/sounds.h"
#include "model/value_types.h"

namespace aoui::emu {
namespace {

// ---- Sound2DId --------------------------------------------------------------
// "Идентификатор звука... Один из типов группы ResourceId. (В настоящее время
// идентификатор звука - идентификатор его ресурса в базе.)" -- and the resource
// it names is one of the addon's own, so this follows TextureId rather than the
// world's ResourceId family: it carries the resolved resource, not a row in a
// catalogue the fixture wrote.

constexpr const char* kIdMetaKey = "aoui.sound2did.meta";
constexpr const char* kIdTypeName = "Sound2DId";

// Two borrowed pointers into the graph the run copied, which outlives the Lua
// state -- so no copy of the name is needed and no destructor has to run, which
// is what Lua's memory (no __gc here) requires.
struct SoundIdHandle {
    const model::Sound2D* sound = nullptr;
    const char* sysName = nullptr;
};
static_assert(std::is_trivially_destructible_v<SoundIdHandle>);

int idToString(lua_State* L) {
    const auto* const handle = static_cast<const SoundIdHandle*>(luaL_checkudata(L, 1, kIdMetaKey));
    lua_pushfstring(L, "Sound2DId(%s)",
                    handle != nullptr && handle->sysName != nullptr ? handle->sysName : "?");
    return 1;
}

// Two ids for the same resource are the same sound, which is what an addon
// caching them by identity expects -- the same rule TextureId keeps.
int idEquals(lua_State* L) {
    const auto* const a = static_cast<const SoundIdHandle*>(luaL_checkudata(L, 1, kIdMetaKey));
    const auto* const b = static_cast<const SoundIdHandle*>(luaL_checkudata(L, 2, kIdMetaKey));
    lua_pushboolean(L, a != nullptr && b != nullptr && a->sound == b->sound ? 1 : 0);
    return 1;
}

void pushIdMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kIdMetaKey) == 0)
        return; // already built
    lua_pushstring(L, kIdTypeName);
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, idToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, idEquals);
    lua_setfield(L, -2, "__eq");
    // Indexable with nothing in it: apitype() answers from the metatable, and a
    // script probing a field must get nil rather than an error.
    lua_newtable(L);
    lua_setfield(L, -2, "__index");
}

[[nodiscard]] const SoundIdHandle* soundIdAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_getmetatable(L, index) == 0)
        return nullptr;
    luaL_getmetatable(L, kIdMetaKey);
    const bool same = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return same ? static_cast<const SoundIdHandle*>(lua_touserdata(L, index)) : nullptr;
}

// ---- Sound2DLua -------------------------------------------------------------
// The object an addon actually drives. Its state is the client's own
// bookkeeping and nothing else: there is no audio device here, so what a run can
// answer truthfully is what the addon itself asked for.
//
// THE STATE MACHINE, and where each rule comes from:
//  * `started` -- Play sets it, Stop clears it. "Если звук уже играется, то
//    функция ничего не делает" (Play) and "Если звук не играется, то функция
//    ничего не делает" (Stop) are both about this one flag, which is why it is
//    one flag and not a guess per call.
//  * `paused` -- its own axis, because SetPaused's own example pauses a sound
//    that IsPlaying said yes to.
//  * `muted` and `volume` -- neither touches playback: "Воспроизведение не
//    обязательно обозначает слышимость, у звука может быть нулевая громкость".
//
// WHAT IS NOT MODELLED, said out loud rather than faked:
//  * A sound never ends by itself. The length lives in the FMOD event and the
//    descriptor only names the event, so "still playing" here means "nothing
//    stopped it" -- there is no clock that could honestly stop it.
//  * Stop's `immediate` is read and ignored: with no audio, a fade-out and an
//    immediate stop reach the same state, and the difference between them is
//    exactly the part a run has no engine for.
//  * "Корректность данных гарантируется только для тех звуков для которых был
//    вызван Play" -- the client only promises volume/mute readings after Play,
//    because before it there is no channel to read. This answers consistently
//    from before Play, which is a STRICTER client than the real one: an addon
//    that works against the promise works here too, and one that leans on the
//    unpromised case is not told off. That is the safe direction of the two.

constexpr const char* kSoundMetaKey = "aoui.sound2dlua.meta";
constexpr const char* kSoundTypeName = "Sound2DLua";

struct SoundState {
    const model::Sound2D* sound = nullptr;
    const char* sysName = nullptr;
    // "диапазон 0.0f (нет звука) - 1.0f (максимальная громкость)" -- a fresh
    // sound is at full volume; nothing has turned it down yet.
    float volume = 1.0F;
    bool started = false;
    bool paused = false;
    bool muted = false;
};
static_assert(std::is_trivially_destructible_v<SoundState>);

[[nodiscard]] SoundState& checkSound(lua_State* L) {
    auto* const state = static_cast<SoundState*>(luaL_checkudata(L, 1, kSoundMetaKey));
    if (state == nullptr) {
        luaL_error(L, "Sound2DLua expected");
        std::unreachable();
    }
    return *state;
}

int soundPlay(lua_State* L) {
    SoundState& state = checkSound(L);
    if (state.started)
        return 0; // "Если звук уже играется, то функция ничего не делает"
    state.started = true;
    // A sound that was paused and then stopped and then played again starts
    // unpaused: pause is a property of a running channel, and this is a new one.
    state.paused = false;
    return 0;
}

int soundStop(lua_State* L) {
    SoundState& state = checkSound(L);
    if (!state.started)
        return 0; // "Если звук не играется, то функция ничего не делает"
    // `immediate` (argument 2) decides how long the fade takes, which is a
    // question for the audio engine; the state it ends in is the same either way.
    state.started = false;
    state.paused = false;
    return 0;
}

int soundIsPlaying(lua_State* L) {
    const SoundState& state = checkSound(L);
    // "Возвращает true если данный звук воспроизводится в момент вызова" -- a
    // paused sound is not being played at the moment of the call, so pause
    // shows here. Volume and mute do not: the card's own note says playback is
    // not the same as audibility.
    lua_pushboolean(L, state.started && !state.paused ? 1 : 0);
    return 1;
}

int soundSetPaused(lua_State* L) {
    checkSound(L).paused = lua_toboolean(L, 2) != 0;
    return 0;
}

int soundIsPaused(lua_State* L) {
    lua_pushboolean(L, checkSound(L).paused ? 1 : 0);
    return 1;
}

int soundSetMuted(lua_State* L) {
    checkSound(L).muted = lua_toboolean(L, 2) != 0;
    return 0;
}

int soundIsMuted(lua_State* L) {
    lua_pushboolean(L, checkSound(L).muted ? 1 : 0);
    return 1;
}

int soundSetVolume(lua_State* L) {
    // Clamped rather than stored as given: the card words 0.0 and 1.0 as what
    // the number MEANS (no sound / full volume), and GetVolume promises to
    // answer inside that range. Keeping a 1.5 would break the other card.
    // A NaN is no volume at all -- and std::clamp would hand it straight
    // through into GetVolume -- so it leaves the volume where it was.
    // The sound first: a call on something that is no sound raises whatever
    // the number is.
    auto& sound = checkSound(L);
    const float asked = base::saturateToFloat(luaL_checknumber(L, 2));
    if (!std::isnan(asked))
        sound.volume = std::clamp(asked, 0.0F, 1.0F);
    return 0;
}

int soundGetVolume(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(checkSound(L).volume));
    return 1;
}

int soundToString(lua_State* L) {
    const SoundState& state = checkSound(L);
    lua_pushfstring(L, "Sound2DLua(%s)", state.sysName != nullptr ? state.sysName : "?");
    return 1;
}

void pushSoundMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kSoundMetaKey) == 0)
        return;
    lua_pushstring(L, kSoundTypeName);
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, soundToString);
    lua_setfield(L, -2, "__tostring");
    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"Play", soundPlay},
             {"Stop", soundStop},
             {"IsPlaying", soundIsPlaying},
             {"SetPaused", soundSetPaused},
             {"IsPaused", soundIsPaused},
             {"SetMuted", soundSetMuted},
             {"IsMuted", soundIsMuted},
             {"SetVolume", soundSetVolume},
             {"GetVolume", soundGetVolume}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "__index");
}

// ---- the two constructors ---------------------------------------------------

// Whether this run has sound at all. A fixture field and not a constant, so
// that both halves of "При отключенном звуке API связанные со звуком... могут
// иметь неожиданное поведение (возврат nil без выполнения действий)" can be
// tried on an addon.
[[nodiscard]] bool soundEnabled(lua_State* L) {
    return worldOf(L).settings().soundEnabled;
}

// Whether the resource this id names is something the client could load.
//
// The check is only made when it CAN be made: the group's Sound2D names an FMOD
// event ("mbm/Alarm") and the project it points at lists the events its banks
// carry ("/mbm/Alarm") -- so when the project is in the graph, a name it does
// not list is a sound the audio engine has nothing to build, which is the
// documented "nil в случае ошибки". When the project reference is dangling
// there is nothing to check against, and a run that cannot verify does not
// reject: refusing there would fail addons over a descriptor the EDITOR did not
// load rather than over anything the addon did.
[[nodiscard]] bool eventExists(const model::Sound2D& sound) {
    const auto* const project = dynamic_cast<const model::FMODProject*>(sound.project.target);
    if (project == nullptr || project->eventsInfo.empty())
        return true;
    // The project spells its events with a leading slash and the resource
    // without one; both spellings are accepted so that a descriptor written
    // either way resolves.
    const std::string slashed = "/" + sound.name;
    return std::ranges::any_of(project->eventsInfo, [&](const model::EventInfo& event) {
        return event.eventName == sound.name || event.eventName == slashed;
    });
}

// The Sound2DLua for `handle`, or nothing at all when this run cannot make one.
[[nodiscard]] bool pushSound(lua_State* L, const SoundIdHandle& handle) {
    if (handle.sound == nullptr || !eventExists(*handle.sound))
        return false;
    auto* const storage = static_cast<SoundState*>(lua_newuserdata(L, sizeof(SoundState)));
    std::construct_at(storage, SoundState{.sound = handle.sound, .sysName = handle.sysName});
    pushSoundMetatable(L);
    lua_setmetatable(L, -2);
    return true;
}

// common.CreateSound( soundId ) -- "Sound2DLua or nil в случае ошибки/режима
// без звука". Both of those nils are here: a value that is not a Sound2DId (or
// names a resource nothing can play) is the error, and a fixture with the sound
// turned off is the mode.
int hostCreateSound(lua_State* L) {
    const SoundIdHandle* const handle = soundIdAt(L, 1);
    if (handle == nullptr || !soundEnabled(L))
        return 0;
    return pushSound(L, *handle) ? 1 : 0;
}

// The slots the prolonged-state sounds live in: "Доступны слоты 0 - 20", and
// "Новый звук для уже имеющегося слота заменяет предыдущий".
constexpr int kMinProlongedSlot = 0;
constexpr int kMaxProlongedSlot = 20;
constexpr const char* kSlotsKey = "aoui.sound.slots";

// The slot table, created on first use, left on the stack.
void pushSlotTable(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kSlotsKey);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kSlotsKey);
}

// common.CreateProlongedStateSound( soundId, slot ).
//
// The slot table holds a STRONG reference on purpose: "Звук продолжается
// некоторое время после завершения текущего состояния" is the whole point of
// this call -- the client keeps the sound alive after the script that made it
// has let go, so a run that let it be collected would be modelling the other
// function.
int hostCreateProlongedStateSound(lua_State* L) {
    const SoundIdHandle* const handle = soundIdAt(L, 1);
    const int slot = indexArgument(L, 2);
    if (handle == nullptr || slot < kMinProlongedSlot || slot > kMaxProlongedSlot ||
        !soundEnabled(L))
        return 0;
    if (!pushSound(L, *handle))
        return 0;
    pushSlotTable(L);
    // What was in the slot stops, because it is being replaced rather than
    // left to play under the new one.
    lua_rawgeti(L, -1, slot);
    if (auto* const previous = static_cast<SoundState*>(lua_touserdata(L, -1));
        previous != nullptr) {
        previous->started = false;
        previous->paused = false;
    }
    lua_pop(L, 1);
    lua_pushvalue(L, -2); // the new sound
    lua_rawseti(L, -2, slot);
    lua_pop(L, 1); // the slot table; the sound stays as the return value
    return 1;
}

// "Позволяет узнать, включен или выключен звук." Answered from the fixture
// rather than hard-coded, which is what makes the sound family's other branch
// reachable at all. "Состояние является константным в рамках одного запуска
// игры" -- and a fixture is exactly a run's worth of constants.
int hostIsSoundEnabled(lua_State* L) {
    lua_pushboolean(L, soundEnabled(L) ? 1 : 0);
    return 1;
}

} // namespace

void installSoundLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installLibrary(L, "common",
                   {{"CreateSound", hostCreateSound},
                    {"CreateProlongedStateSound", hostCreateProlongedStateSound},
                    {"IsSoundEnabled", hostIsSoundEnabled}});
}

void pushSound2DId(lua_State* L, const model::Sound2D* sound, const std::string& sysName) {
    auto* const storage = static_cast<SoundIdHandle*>(lua_newuserdata(L, sizeof(SoundIdHandle)));
    std::construct_at(storage, SoundIdHandle{.sound = sound, .sysName = sysName.c_str()});
    pushIdMetatable(L);
    lua_setmetatable(L, -2);
}

} // namespace aoui::emu
