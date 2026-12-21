// The mission and clock face of the world: mission.* (shard, character
// scenes, portraits, the astral-echo mark, logging out), common.* (the
// virtual clock, the seeded RNG, personal events) and soulProgressLib's
// straight-line curve. Split from host_world.cpp; the bodies are verbatim.

#include "emu/host_world_parts.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

#include <QString>

#include <lua.hpp>
#include "base/narrow_number.h"

#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_world.h"
#include "emu/layer_textures.h"
#include "emu/lua_vm.h"
#include "emu/personal_events.h"
#include "emu/resource_ids.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

#include <QDate>
#include <QDateTime>
#include <QTime>
#include <QTimeZone>

namespace aoui::emu {
namespace {

int soulGetCurrentExperience(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(hostOf(L).settings().soulExperience));
    return 1;
}

// NB the local `emptyTable` / `nothing` aliases are gone: their last users were
// the fifteen options.* registrations, and host_options.cpp answers for those
// now. What honest emptiness is left in this file is spelled answerEmptyTable /
// answerNothing outright -- the shared no-ops from host_common.h, which must
// stay shared and never be copied, because isPlaceholder recognises a no-op by
// its ADDRESS and a private body here would score as a real implementation.

// ---- the clock and the frame rate ------------------------------------------
// Neither is simulated, and both are answered from the run's own clock rather
// than the host's: an addon that measures elapsed time must measure virtual
// time, or two runs of the same journal would disagree.

int commonGetFPSData(lua_State* L) {
    const double fps = hostOf(L).settings().fps;
    lua_newtable(L);
    for (const char* const key : {"min", "max", "avg", "instant"}) {
        lua_pushnumber(L, fps);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// mission.GetGlobalDateTime() -- "Является серверным временем пересчитанным в
// часовой пояс клиента", reported as LuaFullDateTime. The fixture names the
// epoch the run starts at; virtual time is added to it, so the calendar fields
// move as the run does.
int missionGetGlobalDateTime(lua_State* L) {
    const WorldHost& host = hostOf(L);
    pushFullDateTime(L, host.settings().epochMs + host.nowMs());
    return 1;
}

// common.GetLocalDateTime() -- the CLIENT's clock, same LuaFullDateTime shape
// as the server's. The run has one clock, so both read it: a fixture that says
// what time the run starts at plus the virtual time it has advanced.
int commonGetLocalDateTime(lua_State* L) { return missionGetGlobalDateTime(L); }

// One end of a range an addon named: saturated rather than wrapped, so a bound
// wider than an int answers with the widest range this function can roll over.
[[nodiscard]] int boundArgument(lua_State* L, int at) {
    return intArgument(L, at);
}

// common.GetRandInt( min, max ) -- "целое псевдо-случайное число в диапазоне
// [min..max]". The world owns the sequence so that a replay rolls the same
// numbers; see WorldHost::randomBetween.
int commonGetRandInt(lua_State* L) {
    // Both arguments are read BEFORE the call that pushes, as everywhere on
    // this boundary.
    const int low = boundArgument(L, 1);
    const int high = boundArgument(L, 2);
    lua_pushinteger(L, hostOf(L).randomBetween(low, high));
    return 1;
}

// common.GetRandFloat( min, max ) -- "число (float)" from the same generator
// GetRandInt draws from, for the reason WorldHost::randomBetween(double) gives.
// A range with no real width (a NaN or infinite end) answers nil: there is no
// number to draw from it, and inventing one would hide the addon's bug.
int commonGetRandFloat(lua_State* L) {
    const double low = luaL_checknumber(L, 1);
    const double high = luaL_checknumber(L, 2);
    if (const std::optional<double> drawn = hostOf(L).randomBetween(low, high))
        lua_pushnumber(L, *drawn);
    else
        lua_pushnil(L);
    return 1;
}

// common.GetDateTimeFromMs( timeMs ) -- the same table for a timestamp the
// script names instead of the one the clock is at. Addons format a saved
// stamp with it (BagList prints when a bag was last seen).
int commonGetDateTimeFromMs(lua_State* L) {
    pushFullDateTime(L, int64Argument(L, 1));
    return 1;
}

// common.GetMsFromDateTime( timeTable ) -- the inverse. h/min/s/ms are
// "необязательный параметр, по умолчанию 0"; y/m/d are not, and a table that
// does not describe a real date answers nil rather than a number nobody can
// use.
int commonGetMsFromDateTime(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const auto field = [L](const char* key, int fallback) {
        lua_getfield(L, 1, key);
        const int value = lua_isnumber(L, -1) != 0 ? intFromStack(L, -1) : fallback;
        lua_pop(L, 1);
        return value;
    };
    const QDate date(field("y", 0), field("m", 0), field("d", 0));
    const QTime time(field("h", 0), field("min", 0), field("s", 0), field("ms", 0));
    if (!date.isValid() || !time.isValid())
        return 0;
    lua_pushnumber(L, static_cast<lua_Number>(
                          QDateTime(date, time, QTimeZone::UTC).toMSecsSinceEpoch()));
    return 1;
}

// common.GetLocalDateTimeMs() -- "клиентскую дату и время в формате Unix time",
// which the docs type as an integer of milliseconds.
//
// Addons subtract two of these and compare the difference against a window
// (UniverseMeter keeps a one-minute cache of everyone's rage this way), so what
// matters is that it moves with the run's own clock. Answering nil cost six
// handler errors per damage event in the meter.
int commonGetLocalDateTimeMs(lua_State* L) {
    const WorldHost& host = hostOf(L);
    lua_pushnumber(L, static_cast<lua_Number>(host.settings().epochMs + host.nowMs()));
    return 1;
}

// mission.GetGlobalDateTimeMs() -- "Unix time ... в миллисекундах". The same
// instant common.GetLocalDateTimeMs reports: this world has one clock, and a
// second one that disagreed would be a timezone the fixture never described.
int missionGetGlobalDateTimeMs(lua_State* L) { return commonGetLocalDateTimeMs(L); }

// common.GetApiVersion() -- "number (int) - номер версии". Addons compare it
// against the version they were written for and warn when it moved. The docs
// name no number, so this one is ours; it is declared beside the API list it
// describes, and it rises when that list is regenerated against a newer client.
int commonGetApiVersion(lua_State* L) {
    // The client build resources/apidocs/api.json was extracted from.
    constexpr lua_Integer kApiVersion = 1;
    lua_pushinteger(L, kApiVersion);
    return 1;
}

// common.GetMks() -- "количество микросекунд с момента старта системы, для
// точного таймера при профилировании производительности". Measured from the
// start of the run, because that is what this process's "system start" is, and
// on the virtual clock, because a profiler that read the wall clock would make
// a replay disagree with its own recording.
int commonGetMks(lua_State* L) {
    constexpr double kMicrosecondsPerMillisecond = 1000.0;
    lua_pushnumber(L,
                   static_cast<lua_Number>(hostOf(L).nowMs()) * kMicrosecondsPerMillisecond);
    return 1;
}

// mission.GetShardName() -- "локализованное имя шарда". The same one the
// roster reports for every player in it: a run happens on one shard.
int missionGetShardName(lua_State* L) {
    pushWString(L, hostOf(L).settings().shardName);
    return 1;
}

// common.EnablePersonalEvent( sysEventName, object ) / DisablePersonalEvent.
// Outside the closed set of ten this RAISES, as the engine does -- AceEvent
// wraps every call in pcall for exactly that reason, and an emulator that
// shrugged instead would let an addon claim a broadcast event forever and never
// find out.
// Enable and Disable differ by one word at the call site, and `<true>` there
// would be that word gone.
enum class Claiming : std::uint8_t { Take, GiveBack };

template <Claiming Which>
int commonPersonalEvent(lua_State* L) {
    const char* const event = luaL_checkstring(L, 1);
    if (!PersonalEvents::isPersonal(event))
        return luaL_error(L, "%s is not a personal event", event);
    const int id = intFromStack(L, 2);
    if (lua_type(L, 2) != LUA_TNUMBER || lua_tonumber(L, 2) != id)
        return luaL_error(L, "%s needs an object id", Which == Claiming::Take
                                                          ? "EnablePersonalEvent"
                                                          : "DisablePersonalEvent");
    PersonalEvents& personal = hostOf(L).personalEvents();
    if constexpr (Which == Claiming::Take) {
        EventBus& bus = EventBus::fromLua(L);
        const auto result = personal.claim(bus, event, id);
        if (result != PersonalEvents::ClaimResult::Ok)
            bus.noteClaimOverflow(event, id, result);
    } else {
        personal.release(EventBus::fromLua(L), event, id);
    }
    return 0;
}

int commonGetResourceFromIntId(lua_State* L) {
    const int id = intFromStack(L, 1);
    if (lua_type(L, 1) != LUA_TNUMBER || lua_tonumber(L, 1) != id || id <= 0 ||
        !hostOf(L).resources().pushByIntId(L, id))
        lua_pushnil(L);
    return 1;
}

// How many character scenes portraits can be rendered into. A number the
// client answers from its own configuration; the fixture carries it so an
// addon that sizes a row of portraits by it can be tested at other sizes.
int missionMaxCharacterSceneCount(lua_State* L) {
    lua_pushinteger(L, hostOf(L).settings().maxCharacterScenes);
    return 1;
}

// The size argument these two share, as the docs name it.
[[nodiscard]] WorldHost::PortraitSize portraitSize(lua_State* L, int index) {
    return lua_toboolean(L, index) != 0 ? WorldHost::PortraitSize::Small
                                        : WorldHost::PortraitSize::Normal;
}

// SetPortraitBackgroundTexture( slotIndex, isSmall, wtPortrait, unitId ) --
// "сгенерировать портрет юнита и поместить его текстуру в фоновый слой".
//
// The emulator has no renderer for a character scene, so there is no picture to
// put anywhere; what it does model is the bookkeeping an addon actually depends
// on -- which slot holds whose portrait, and that taking an occupied slot
// evicts its previous owner. The widget's background layer is cleared and the
// run says once that it drew no portrait, exactly as SetBackgroundTexture does
// for a texture id it cannot resolve.
int missionSetPortraitBackgroundTexture(lua_State* L) {
    const int slotIndex = indexArgument(L, 1);
    const WorldHost::PortraitSize size = portraitSize(L, 2);
    const model::Widget& widget = WidgetBinding::check(L, 3);
    // "unitId: ObjectId (not nil)" -- the docs say so, and a portrait of nobody
    // would book a scarce slot for nothing.
    const std::optional<SlotId> unit = objectIdUnitAt(L, 4);
    if (!unit.has_value())
        return luaL_error(L, "mission.SetPortraitBackgroundTexture: unitId must be an ObjectId");
    WorldHost& host = hostOf(L);
    if (!host.setPortrait(slotIndex, size, *unit))
        return luaL_error(L, "mission.SetPortraitBackgroundTexture: slot %d is outside 0..%d",
                          slotIndex, WorldHost::portraitSlotCount(size) - 1);
    const WidgetBinding& binding = bindingFor(L);
    binding.textures().clear(widget);
    binding.registry().touch();
    if (firstSighting(L, QStringLiteral("mission.SetPortraitBackgroundTexture")))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = QStringLiteral("mission.SetPortraitBackgroundTexture"),
                           .text = QStringLiteral(
                               "the emulator renders no character scenes, so the slot is booked "
                               "and the widget is drawn without a portrait")});
    return 0;
}

// The scene index all four character-scene calls share, checked the same way.
[[nodiscard]] int checkSceneIndex(lua_State* L, const WorldHost& host) {
    const int index = indexArgument(L, 1);
    if (index < 0 || index >= host.characterSceneCount()) {
        luaL_error(L, "mission character scene %d is outside 0..%d", index,
                   host.characterSceneCount() - 1);
        std::unreachable(); // luaL_error does not return
    }
    return index;
}

// SetCharacterScene( index, wtCharacterControl3D, unitId ) -- who stands in a
// 3D control. Nothing is rendered (there is no character model here and no
// scene to put one in), but the scene's contents, offset and scale are what an
// addon reads back and what it can get wrong, so they are kept.
int missionSetCharacterScene(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    // "wtCharacterControl3D: Control3DSafe": the argument is checked so a
    // mistyped call fails here rather than silently doing nothing. The widget
    // itself is not wanted -- nothing is drawn into it.
    static_cast<void>(WidgetBinding::check(L, 2));
    const std::optional<SlotId> unit = objectIdUnitAt(L, 3); // nil clears
    static_cast<void>(host.setCharacterSceneFigure(
        index, unit.has_value() ? WorldHost::SceneFigure{*unit}
                                : WorldHost::SceneFigure{WorldHost::EmptyScene{}}));
    if (firstSighting(L, QStringLiteral("mission.SetCharacterScene")))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = QStringLiteral("mission.SetCharacterScene"),
                           .text = QStringLiteral(
                               "the emulator renders no character models, so the scene is "
                               "remembered and the 3D control stays empty")});
    return 0;
}

int missionClearCharacterScene(lua_State* L) {
    WorldHost& host = hostOf(L);
    // The index is checked first, so the setter cannot refuse.
    static_cast<void>(host.setCharacterSceneFigure(checkSceneIndex(L, host),
                                                   WorldHost::EmptyScene{}));
    return 0;
}

int missionSetCharacterScenePosition(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    luaL_checktype(L, 2, LUA_TTABLE);
    const auto field = [L](const char* name) {
        lua_getfield(L, 2, name);
        const double value = lua_isnumber(L, -1) != 0 ? lua_tonumber(L, -1) : 0.0;
        lua_pop(L, 1);
        return value;
    };
    static_cast<void>(
        host.setCharacterScenePosition(index, field("posX"), field("posY"), field("posZ")));
    return 0;
}

int missionSetCharacterSceneScaleFactor(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    static_cast<void>(host.setCharacterSceneScale(index, luaL_checknumber(L, 2)));
    return 0;
}


// SetMountScene( index, wtControl3D, mountSkinId ) and SetGuildBossScene and
// SetVisObjectScene: the other three ways a 3D control gets filled. Each takes
// the same scene index and the same control, and each puts a different KIND of
// figure in it -- which is exactly why the scene holds a sum.
int missionSetMountScene(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    static_cast<void>(WidgetBinding::check(L, 2));
    // "mountSkinId: ObjectId (not nil)" -- and a skin of a mount, not a mount:
    // the stable hands out both and they are different ids.
    const std::optional<MountSkinRef> skin = objectIdMountSkinAt(L, 3);
    if (!skin.has_value())
        return luaL_error(L, "mission.SetMountScene: mountSkinId must be a mount skin id");
    static_cast<void>(host.setCharacterSceneFigure(index, *skin));
    return 0;
}

int missionSetGuildBossScene(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    static_cast<void>(WidgetBinding::check(L, 2));
    WorldHost::GuildBossFigure boss;
    // Both are optional and they come as a pair: previewing state 2 of nothing
    // in particular is not a thing the client can draw.
    if (lua_isnumber(L, 3) != 0)
        boss.variation = indexArgument(L, 3);
    if (lua_isnumber(L, 4) != 0)
        boss.state = indexArgument(L, 4);
    static_cast<void>(host.setCharacterSceneFigure(index, boss));
    return 0;
}

int missionSetVisObjectScene(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    static_cast<void>(WidgetBinding::check(L, 2));
    // "visObjectId: VisObjectId or AliasVisObjectId". Neither can be minted in
    // a run -- common.GetAddonRelatedVisObject is not in the API database -- so
    // what is kept is that the scene holds an effect rather than a creature.
    if (lua_isnoneornil(L, 3))
        return luaL_error(L, "mission.SetVisObjectScene: visObjectId must not be nil");
    static_cast<void>(host.setCharacterSceneFigure(index, WorldHost::VisObjectFigure{}));
    return 0;
}

// "items: nil or table of ObjectId - индексированный с 0 идентификатор вещей.
// Если nil, то ничего не примериваем." -- indexed from ZERO, which is why this
// walks the table by hand instead of using ipairs' start at 1.
int missionDressCharacterScene(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    std::vector<ItemId> items;
    if (lua_istable(L, 2) != 0)
        for (int at = 0;; ++at) {
            lua_rawgeti(L, 2, at);
            const std::optional<ItemId> item = objectIdItemAt(L, -1);
            const bool present = lua_isnil(L, -1) == 0;
            lua_pop(L, 1);
            if (!present)
                break;
            if (item.has_value())
                items.push_back(*item);
        }
    static_cast<void>(host.dressCharacterScene(index, std::move(items)));
    return 0;
}

// "на сколько радиан повернуть" -- a delta, so the turns add up. That is what
// makes ResetCharacterSceneRotation a separate call rather than Rotate( 0 ).
int missionRotateCharacterScene(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    static_cast<void>(host.rotateCharacterScene(index, luaL_checknumber(L, 2)));
    return 0;
}

int missionResetCharacterSceneRotation(lua_State* L) {
    WorldHost& host = hostOf(L);
    static_cast<void>(host.resetCharacterSceneRotation(checkSceneIndex(L, host)));
    return 0;
}

int missionSetCharacterSceneSmoothRotation(lua_State* L) {
    WorldHost& host = hostOf(L);
    const int index = checkSceneIndex(L, host);
    // "isSmooth: boolean - если true (по умолчанию)" -- an omitted argument is
    // the default rather than false.
    const bool smooth = lua_isnoneornil(L, 2) != 0 || lua_toboolean(L, 2) != 0;
    static_cast<void>(host.setCharacterSceneSmoothRotation(index, smooth));
    return 0;
}

// "величина поворота (yaw) камеры в радианах". The camera does not move in a
// run, so this is the fixture's angle -- an addon that rotates a compass by it
// can still be tested at other angles.
int missionGetCameraDirection(lua_State* L) {
    lua_pushnumber(L, hostOf(L).settings().cameraDirection);
    return 1;
}

// ---- the astral-echo mark --------------------------------------------------

template <double WorldHost::AstralEchoMark::* Field>
int missionSetEchoNumber(lua_State* L) {
    hostOf(L).astralEchoMark().*Field = luaL_checknumber(L, 1);
    return 0;
}

template <bool WorldHost::AstralEchoMark::* Field>
int missionSetEchoHandle(lua_State* L) {
    // "(not nil)" on every one of these cards: a decal that is nothing is not a
    // decal, and the client would have raised.
    if (lua_isnoneornil(L, 1))
        return luaL_error(L, "mission: the astral-echo mark needs a decal or a visual object");
    hostOf(L).astralEchoMark().*Field = true;
    return 0;
}

template <bool WorldHost::AstralEchoMark::* Field>
int missionShowEcho(lua_State* L) {
    hostOf(L).astralEchoMark().*Field = lua_toboolean(L, 1) != 0;
    return 0;
}

int missionSetAESectorProps(lua_State* L) {
    WorldHost::AstralEchoMark& echo = hostOf(L).astralEchoMark();
    echo.sectorRange = luaL_checknumber(L, 1);
    echo.sectorAngle = luaL_checknumber(L, 2);
    return 0;
}

// "fillerObjId, leftObjId, rightObjId, centerObjId: VisObjectId or nil" -- four
// corners, each of which may be left out, so what is kept is how many were
// given: an addon that draws a cone with no filler drew a different cone.
int missionSetAESectorVisObj(lua_State* L) {
    int given = 0;
    for (int at = 1; at <= 4; ++at)
        if (lua_isnoneornil(L, at) == 0)
            ++given;
    hostOf(L).astralEchoMark().sectorVisObjects = given;
    return 0;
}

// "markerId: VisObjectId or nil - модель маркера или nil, если маркер
// удаляется" -- one marker, and the same call takes it away.
int missionSetMarkerObject(lua_State* L) {
    WorldHost& host = hostOf(L);
    if (lua_isnoneornil(L, 1) || lua_istable(L, 2) == 0) {
        host.setMarker(std::nullopt);
        return 0;
    }
    const auto field = [L](const char* name) {
        lua_getfield(L, 2, name);
        const double value = lua_isnumber(L, -1) != 0 ? lua_tonumber(L, -1) : 0.0;
        lua_pop(L, 1);
        return value;
    };
    host.setMarker(WorldHost::MarkerObject{
        .posX = field("posX"), .posY = field("posY"), .posZ = field("posZ")});
    return 0;
}

// ---- leaving, and what the shard says about the losing side ----------------

enum class Logout : std::uint8_t { Begin, Cancel };

template <Logout Which>
int missionLogout(lua_State* L) {
    auto& host = hostOf(L);
    if (host.setLoggingOut(Which == Logout::Begin) && Which == Logout::Cancel)
        host.fireEvent("EVENT_AVATAR_LOGOUT_CANCELLED");
    return 0;
}

// "SpellId or nil - если возможность вытаскивания есть". A character that is
// not stuck has no way out to offer.
int missionGetUnstuckSpell(lua_State* L) {
    const QString& spell = hostOf(L).settings().unstuckSpell;
    if (spell.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Spell,
                   hostOf(L).resources().intern(
                       ResourceKind::Spell, spell,
                       ResourceInfo{.name = spell, .sysName = spell}));
    return 1;
}

// "FactionId or nil - если есть на сервере информация о более слабой фракции".
int missionGetWeakFactionId(lua_State* L) {
    const QString& faction = hostOf(L).settings().weakFaction;
    if (faction.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Faction,
                   hostOf(L).resources().intern(
                       ResourceKind::Faction, faction,
                       ResourceInfo{.name = faction, .sysName = faction}));
    return 1;
}

// "experienceFactor: number - во сколько раз приходит больше опыта". Absent
// together with the faction: a shard with no weaker side has no bonus for one.
int missionGetWeakFactionBonus(lua_State* L) {
    const WorldFixture& settings = hostOf(L).settings();
    if (settings.weakFaction.isEmpty())
        return 0;
    lua_newtable(L);
    lua_pushnumber(L, settings.weakFactionExperienceFactor);
    lua_setfield(L, -2, "experienceFactor");
    return 1;
}

// Flashing the taskbar icon: there is no taskbar entry for a run, and no
// window of its own to flash. Accepted and counted rather than refused -- an
// addon calls this to get attention, and losing the call is the whole of what
// happens.
int commonSetIconFlash(lua_State* L) {
    static_cast<void>(luaL_checknumber(L, 1)); // the type check is the whole of the read
    if (firstSighting(L, QStringLiteral("common.SetIconFlash")))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = QStringLiteral("common.SetIconFlash"),
                           .text = QStringLiteral(
                               "a run has no taskbar icon of its own, so nothing flashes")});
    return 0;
}

int commonIsOnPayToPlayShard(lua_State* L) {
    lua_pushboolean(L, hostOf(L).settings().payToPlayShard ? 1 : 0);
    return 1;
}

// FreePortrait( slotIndex, isSmall ) -- the script giving a slot back. Out of
// range is an error rather than a shrug: the docs give both ranges, and a slot
// number nobody can hold is a bug in the addon worth showing its author.
int missionFreePortrait(lua_State* L) {
    const int slotIndex = indexArgument(L, 1);
    const WorldHost::PortraitSize size = portraitSize(L, 2);
    if (slotIndex < 0 || slotIndex >= WorldHost::portraitSlotCount(size))
        return luaL_error(L, "mission.FreePortrait: slot %d is outside 0..%d", slotIndex,
                          WorldHost::portraitSlotCount(size) - 1);
    hostOf(L).freePortrait(slotIndex, size);
    return 0;
}

// soulProgressLib.GetSoulLevelForExperience( value ) -- the level a given
// amount of soul experience buys. The client's curve is not published; a
// thousand per level is a curve, and what an addon does with the answer is
// print it next to a bar.
int soulLevelForExperience(lua_State* L) {
    constexpr lua_Number kPerLevel = 1000.0;
    const lua_Number experience = luaL_optnumber(L, 1, 0);
    // Saturated, not cast: `1e300 / 1000` is still past any integer, and
    // std::max hands a NaN straight through.
    lua_pushinteger(L, base::saturateToInteger<lua_Integer>(std::max(experience, 0.0) / kPerLevel));
    return 1;
}

// The inverse of the same straight line, and the cap the client puts on it.
int soulExperienceByLevel(lua_State* L) {
    constexpr lua_Number kPerLevel = 1000.0;
    lua_pushnumber(L, std::max(luaL_optnumber(L, 1, 0), 0.0) * kPerLevel);
    return 1;
}

} // namespace

void installWorldMissionLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    // Only the two the spell book has no model for. The rest of spellLib is
    // answered from the book itself (host_spells.cpp).
    // spellLib is answered in full by host_spells.cpp -- the book, the state,
    // and everything the client knows about the spell RESOURCE.
    installLibrary(L, "soulProgressLib",
                   {{"GetCurrentExperience", soulGetCurrentExperience},
                    {"GetSoulLevelForExperience", soulLevelForExperience},
                    {"GetExperienceBySoulLevel", soulExperienceByLevel}});
    installLibrary(L, "mission",
                   {{"GetGlobalDateTime", missionGetGlobalDateTime},
                    {"GetGlobalDateTimeMs", missionGetGlobalDateTimeMs},
                    {"GetShardName", missionGetShardName},
                    {"GetMaxCharacterSceneCount", missionMaxCharacterSceneCount},
                    {"SetPortraitBackgroundTexture", missionSetPortraitBackgroundTexture},
                    {"FreePortrait", missionFreePortrait},
                    {"SetCharacterScene", missionSetCharacterScene},
                    {"ClearCharacterScene", missionClearCharacterScene},
                    {"SetCharacterScenePosition", missionSetCharacterScenePosition},
                    {"SetCharacterSceneScaleFactor", missionSetCharacterSceneScaleFactor},
                    {"SetMountScene", missionSetMountScene},
                    {"SetGuildBossScene", missionSetGuildBossScene},
                    {"SetVisObjectScene", missionSetVisObjectScene},
                    {"DressCharacterScene", missionDressCharacterScene},
                    {"RotateCharacterScene", missionRotateCharacterScene},
                    {"ResetCharacterSceneRotation", missionResetCharacterSceneRotation},
                    {"SetCharacterSceneSmoothRotation",
                     missionSetCharacterSceneSmoothRotation},
                    {"GetCameraDirection", missionGetCameraDirection},
                    {"SetAEMarkRadius",
                     missionSetEchoNumber<&WorldHost::AstralEchoMark::radius>},
                    {"SetAEMarkRange", missionSetEchoNumber<&WorldHost::AstralEchoMark::range>},
                    {"SetAEMarkMinRange",
                     missionSetEchoNumber<&WorldHost::AstralEchoMark::minRange>},
                    {"SetAEMarkDecal",
                     missionSetEchoHandle<&WorldHost::AstralEchoMark::hasDecal>},
                    {"SetAEMarkOutOfRangeDecal",
                     missionSetEchoHandle<&WorldHost::AstralEchoMark::hasOutOfRangeDecal>},
                    {"SetAEMarkVisObj",
                     missionSetEchoHandle<&WorldHost::AstralEchoMark::hasVisObject>},
                    {"SetAESectorProps", missionSetAESectorProps},
                    {"SetAESectorVisObj", missionSetAESectorVisObj},
                    {"ShowAEMark", missionShowEcho<&WorldHost::AstralEchoMark::markShown>},
                    {"ShowAESector", missionShowEcho<&WorldHost::AstralEchoMark::sectorShown>},
                    {"SetMarkerObject", missionSetMarkerObject},
                    {"Logout", missionLogout<Logout::Begin>},
                    {"CancelLogout", missionLogout<Logout::Cancel>},
                    {"GetUnstuckSpell", missionGetUnstuckSpell},
                    {"GetWeakFactionId", missionGetWeakFactionId},
                    {"GetWeakFactionBonus", missionGetWeakFactionBonus}});
    installLibrary(L, "common", {{"GetFPSData", commonGetFPSData},
                                {"GetLocalDateTime", commonGetLocalDateTime},
                                {"GetDateTimeFromMs", commonGetDateTimeFromMs},
                                {"GetMsFromDateTime", commonGetMsFromDateTime},
                                {"GetRandInt", commonGetRandInt},
                                {"GetRandFloat", commonGetRandFloat},
                                {"GetLocalDateTimeMs", commonGetLocalDateTimeMs},
                                {"GetApiVersion", commonGetApiVersion},
                                {"GetMks", commonGetMks},
                                {"SetIconFlash", commonSetIconFlash},
                                {"IsOnPayToPlayShard", commonIsOnPayToPlayShard},
                                {"GetResourceFromIntId", commonGetResourceFromIntId},
                    {"GetIntIdFromResource", resourceIntId},
                    {"EnablePersonalEvent", commonPersonalEvent<Claiming::Take>},
                                {"DisablePersonalEvent",
                                 commonPersonalEvent<Claiming::GiveBack>}});
}

} // namespace aoui::emu
