#include "emu/host_talents.h"

#include <initializer_list>
#include <optional>
#include <utility>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/lua_vm.h"
#include "emu/texture_ids.h"
#include "emu/world_progress.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// One rank, in the shape the docs give the entries of `ranks`.
void pushRank(lua_State* L, const FixtureTalentRank& rank, int number) {
    lua_newtable(L);
    lua_pushinteger(L, number);
    lua_setfield(L, -2, "rank");
    pushWString(L, rank.name);
    lua_setfield(L, -2, "name");
    pushWString(L, rank.description);
    lua_setfield(L, -2, "desc");
    if (!rank.imageRef.isEmpty()) {
        pushGameTextureId(L, rank.imageRef.toStdString(), rank.imageRef.toStdString());
        lua_setfield(L, -2, "image");
    }
}

// The talent card both readers answer with -- "как в avatar.GetBaseTalentInfo"
// is what the field reader's whole documentation says, so there is one of it.
void pushTalent(lua_State* L, const FixtureTalentCell& cell) {
    lua_newtable(L);
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, bool>>{{"isEmpty", cell.empty},
                                                             {"isLearned", cell.currentRank > 0},
                                                             {"canUpdate", cell.canUpdate()}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    lua_pushinteger(L, cell.requiredSpentTP);
    lua_setfield(L, -2, "requiredSpentTP");
    // "priorityType: ENUM_PriorityType_*" -- a TEXTUAL enum, like every other
    // ENUM_..._* family the docs spell out by name and never by number. What a
    // fixture describes is a talent grid, not somebody's recommendation of it,
    // so every cell is the ordinary kind: "ENUM_PriorityType_Default - обычный
    // талант". The two starred kinds are a build guide the client ships, and
    // inventing which cells wear a star would be inventing the guide.
    lua_pushstring(L, "ENUM_PriorityType_Default");
    lua_setfield(L, -2, "priorityType");
    // Ranks index the one-based list; zero means not learned.
    lua_pushinteger(L, cell.currentRank);
    lua_setfield(L, -2, "currentRank");
    if (cell.canUpdate()) {
        lua_pushinteger(L, cell.currentRank + 1);
        lua_setfield(L, -2, "nextRank");
    }

    lua_newtable(L);
    int number = 0;
    for (const FixtureTalentRank& rank : cell.ranks) {
        pushRank(L, rank, ++number);
        lua_rawseti(L, -2, number); // "индексированная с 1 таблица"
    }
    lua_setfield(L, -2, "ranks");

    lua_newtable(L);
    lua_pushboolean(L, cell.locked ? 1 : 0);
    lua_setfield(L, -2, "isLocked");
    lua_pushboolean(L, cell.locked ? 1 : 0);
    lua_setfield(L, -2, "isLockable");
    lua_setfield(L, -2, "unlockInfo");
}

// ---- the two tables ---------------------------------------------------------

// "layersCount: number (int) - количество строк; linesCount ... столбцов".
//
// A TABLE, not two returned values. The doc card reads like two, but the
// published build manager writes `local s = avatar.GetBaseTalentTableSize()`
// and then `s.layersCount` -- so the client answers with a table, and the
// shipping addon is the evidence. Getting this wrong kills it on its first
// talent line, which is where it was found.
int avatarGetBaseTalentTableSize(lua_State* L) {
    const TalentWorld& talents = worldOf(L).talents();
    lua_newtable(L);
    lua_pushinteger(L, talents.base().layers);
    lua_setfield(L, -2, "layersCount");
    lua_pushinteger(L, talents.base().lines);
    lua_setfield(L, -2, "linesCount");
    return 1;
}

// The same shape for the fields, with the three names that reader uses.
int avatarGetFieldTalentTableSize(lua_State* L) {
    const TalentWorld& talents = worldOf(L).talents();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"fieldsCount", talents.fields().fields},
             {"rowsCount", talents.fields().rows},
             {"columnsCount", talents.fields().columns}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "nil в случае, если таланта в данной ячейке не существует" -- which here means
// outside the declared grid. Inside it, every cell exists: the published reader
// indexes `GetFieldTalentInfo(field, 4, 3).ranks[1].name` with no check at all,
// and a hole in the middle of a documented range is not a thing the client has.
int avatarGetBaseTalentInfo(lua_State* L) {
    const int layer = indexArgument(L, 1);
    const int line = indexArgument(L, 2);
    const std::optional<FixtureTalentCell> cell = worldOf(L).talents().baseCell(layer, line);
    if (!cell.has_value())
        return 0;
    pushTalent(L, *cell);
    return 1;
}

int avatarGetFieldTalentInfo(lua_State* L) {
    const int field = indexArgument(L, 1);
    const int row = indexArgument(L, 2);
    const int column = indexArgument(L, 3);
    const std::optional<FixtureTalentCell> cell =
        worldOf(L).talents().fieldCell(field, row, column);
    if (!cell.has_value())
        return 0;
    pushTalent(L, *cell);
    return 1;
}

int avatarGetSpentTalentPoints(lua_State* L) {
    lua_pushinteger(L, worldOf(L).talents().spentPoints());
    return 1;
}

// ---- the two-step write -----------------------------------------------------

int avatarStoreBaseTalent(lua_State* L) {
    const int layer = indexArgument(L, 1);
    const int line = indexArgument(L, 2);
    static_cast<void>(worldOf(L).talents().storeBase(layer, line));
    return 0;
}

int avatarStoreFieldTalent(lua_State* L) {
    const int field = indexArgument(L, 1);
    const int row = indexArgument(L, 2);
    const int column = indexArgument(L, 3);
    static_cast<void>(worldOf(L).talents().storeField(field, row, column));
    return 0;
}

int avatarClearStoredTalents(lua_State* L) {
    worldOf(L).talents().clearStored();
    return 0;
}

// The commit, and the only half of the pair that changes anything an addon can
// see -- so it is the half that announces itself.
int avatarApplyStoredTalents(lua_State* L) {
    worldOf(L).applyStoredTalents();
    return 0;
}

// "SetViewedBuild" -- which build the interface is showing, as opposed to the
// one being played (avatar.GetActiveBuild, which keeps answering the active
// one). An index outside the character's builds is refused rather than clamped:
// a build manager that asked for build 9 wants to know it does not exist.
int avatarSetViewedBuild(lua_State* L) {
    const int index = indexArgument(L, 1);
    worldOf(L).talents().setViewedBuild(index);
    return 0;
}

} // namespace

void installTalentLibraries(LuaVm& vm) {
    installLibrary(vm.state(), "avatar",
                   {{"GetBaseTalentTableSize", avatarGetBaseTalentTableSize},
                    {"GetFieldTalentTableSize", avatarGetFieldTalentTableSize},
                    {"GetBaseTalentInfo", avatarGetBaseTalentInfo},
                    {"GetFieldTalentInfo", avatarGetFieldTalentInfo},
                    {"GetSpentTalentPoints", avatarGetSpentTalentPoints},
                    {"StoreBaseTalent", avatarStoreBaseTalent},
                    {"StoreFieldTalent", avatarStoreFieldTalent},
                    {"ClearStoredTalents", avatarClearStoredTalents},
                    {"ApplyStoredTalents", avatarApplyStoredTalents},
                    {"SetViewedBuild", avatarSetViewedBuild}});
}

} // namespace aoui::emu
