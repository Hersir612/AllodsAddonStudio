#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QString>

struct lua_State;

namespace aoui::model {
class UITexture;
}

// The client's ResourceId family, as one userdata.
//
// The docs describe a GROUP of types -- ItemId, SpellId, FactionId, AbilityId,
// GlossaryId and a dozen more -- that differ only in which resource category
// they name: "Название типа и метатаблицы совпадают", and all of them answer
// the same four methods (GetInfo, GetPath, GetInstanceId, IsEqual). Writing
// them as separate types would be a dozen near-identical files and a dozen
// chances for them to drift apart, so there is one implementation here,
// parameterised by its kind -- and the kind is what apitype() reports, because
// a script that switches on the type name must read the name the client gives.
namespace aoui::emu {

struct FixtureGoal;

// Which resource category an id names. The order is not published anywhere and
// nothing outside this file depends on it: the NAME is the contract.
enum class ResourceKind : std::uint8_t {
    Title,
    Banner,
    Portrait,
    GuildRank,
    Auction,
    Faction,
    Item,
    Socket, // SocketId in the soul talent graph
    ItemClass,
    Spell,
    Ability,
    Unlock,
    Emote,
    MapModifier,
    // The kind of marker an interface map paints an object with. A resource and
    // not an object: "идентификатор ресурса маркера", and the same dungeon
    // entrance is the same marker on every map that shows one.
    MapMarker,
    Quest,
    Currency,
    // The browsable catalogues. Each level of the wardrobe is its own kind
    // because the docs type them separately (CheckRoomCategoryId is not a
    // CheckRoomCollectionId), and mixing them would let a collection id be
    // handed where a category is wanted.
    CheckroomCategory,
    CheckroomCollection,
    Medal,
    Tutorial,
    TutorialCategory,
    PostType,
    // The workshop. Four kinds because the docs type them apart and the calls
    // cross: MakeForge takes a tier AND a recipe, and SetReforgeRecipe takes a
    // reforge resource where a forge recipe would be a different thing
    // entirely. One shared kind would let any of those be passed for another.
    Recipe,          // RecipeId -- the dice-craft and skill recipe book
    ForgeRecipe,     // ForgeRecipeId
    ForgeTier,       // ForgeResourceId, the tier a forge recipe sits under
    ReforgeResource, // ReforgeResourceId
    // The calendar and the account. Four more resources, each typed apart by the
    // docs: a rule is an event's description, an order bonus is the thing its
    // members vote for, and the last two belong to billing rather than to the
    // game world at all.
    Rule,         // RuleId
    OrderBonus,   // OrderBonusId
    BillingBonus, // BillingBonusId
    Wishmaster,   // WishmasterResourceId
    // The queues. An instanced event and an LFG destination are each typed apart
    // from the CATEGORY they sit in, and a battleground mark is the team a
    // participant belongs to.
    InstancedEvent,         // InstancedEventResourceId
    InstancedEventCategory, // InstancedEventCategoryId
    LfgDestination,         // LfgDestinationId
    LfgDestinationCategory, // LfgDestinationCategoryId
    BattlegroundMark,       // BattlegroundMarkId
    // The astral and the shipyard. A hull, a skin and a sector are resources
    // and not objects: "идентификатор его ресурса в базе" says so of all three,
    // and the same hull worn by two ships is one thing.
    VisualShip,   // VisualShipId
    ShipSkin,     // ShipSkinId
    AstralSector, // AstralSectorId
    // A buff as a RESOURCE rather than as the thing sitting on a creature: the
    // premium track grants "buffs: table of BuffId(ResourceId)", which is what
    // a stage gives everyone, not what anybody currently has.
    Buff, // BuffId
    // The character sheet. Each is typed apart by the docs, and the calls
    // cross: GetCategoryCurrencies takes a CATEGORY where GetCurrencyInfo takes
    // a currency, and one shared kind would let either be passed for the other.
    Skill,            // SkillId
    Variable,         // VariableId
    SpecialStat,      // SpecialStatId
    Glossary,         // GlossaryId
    UnlockCategory,   // UnlockCategoryId
    CurrencyCategory, // CurrencyCategoryId
    // What the avatar can DO: a group of spells, and the class a group belongs
    // to. GetActionGroupSpells takes both at once, which is exactly why they
    // are two kinds and not one.
    ActionGroup,    // ActionGroupId
    CharacterClass, // CharacterClassId
    // One property of a crafting component, which the alchemy drum reports and
    // avatar.GetComponentInfo describes.
    ComponentProperty, // ComponentPropertyId
    // A node of the item catalogue. A resource and not an object: the same
    // category files every copy of the same thing, and itemLib.GetCategoryInfo
    // is handed the id rather than an item.
    ItemCategory, // ItemCategoryId
    // The zodiac sign a rune carries. A resource too, and the last kind the
    // item library needs: the sign is one thing however many runes name it.
    ZodiacSign, // ZodiacSignId
    // The class form a character is in -- a bear, a wolf, a spectre. A resource
    // like the class itself, and typed apart from it by the docs.
    CharacterForm, // CharacterFormId
    // One of the avatar's Allods goals, and one set bonus of the game's
    // catalogue. Both are resources: two characters chasing the same goal hold
    // the same id, and one set bonus is one thing however many items wear it.
    Goal,     // GoalId
    SetBonus, // SetBonusId
    // A mount's talent, and one of the groups a talent belongs to or rules out.
    // Two kinds because GetTalentInfo answers BOTH -- the talent it was asked
    // about and the groups around it -- and one shared kind would let a group
    // be passed where a talent is wanted.
    MountTalent,      // MountTalentId
    MountTalentGroup, // MountTalentGroupId
    // One of the ways loot can fall on an astral island. A resource: the same
    // variant is the same variant for everybody on the ship.
    LootGroup, // LootGroupId
    // One rank of an achievement. A resource where the medal itself is an
    // object: the search answers with RANK ids, and one rank is one rank
    // however many characters have reached it.
    MedalRank, // MedalRankId
    Decal,     // DecalObjectId
};

// The type name the client gives this kind (LuaApi/LuaApiTypes.html) -- what
// apitype() and common.GetApiType() answer with.
[[nodiscard]] const char* resourceTypeName(ResourceKind kind) noexcept;

// Everything the group's GetInfo() can answer with, across the kinds this
// emulator knows. Which of these actually reach Lua is decided per kind (see
// pushResourceInfo), because a FactionId that reported an item's `description`
// would be describing a resource the client never describes that way.
struct ResourceInfo {
    QString name{};        // WString -- localized, every kind has one
    QString sysName{};     // the internal name addons switch on
    QString description{}; // WString
    QString shortDescription{}; // optional loading screen text of a GoalId
    // GoalId children borrow nodes of the same run's ResourceTable, not the fixture.
    std::vector<std::reference_wrapper<const ResourceInfo>> goalStages{};
    QString path{};        // GetPath()
    // The picture GetInfo() reports as a TextureId, and the name that id
    // carries. A TextureId borrows its name for the run, which is why the name
    // is stored here rather than made up at the moment it is pushed.
    const model::UITexture* image = nullptr;
    std::string imageSysName{};
    // FactionId only: whether the interface shows the faction at all.
    bool hide = false;
    bool hideNotification = false;
    // VisualShipId only: "cannonVisualType ... тип отображения пушек на
    // интерфейсе". Reported as BOTH a number and a string, so the name is kept
    // and the number is its place in the family -- the same bargain every other
    // reported enum here makes.
    QString sysCannonVisualType{};
    // SocketId metadata. The archive names ENUM_GemSlot without listing its values.
    int gemSlot = 0;
    QString socketQuality{};
    // The lookup key assigned by ResourceTable::intern. An item's sysName can
    // describe one stack while this key identifies the resource shared by all.
    QString key{};
    int intId = 0;
};

// Where the run keeps its resources, so that two questions about the same one
// answer with the same object.
//
// References into it are BORROWED for the whole run: it is node-based on
// purpose, because a ResourceId handle holds a pointer into it and Lua runs no
// destructor over that handle. It outlives the Lua state (the runtime tears the
// state down first), which is the same lifetime contract the texture and text
// group handles keep.
class ResourceTable {
public:
    ResourceTable() = default;
    ResourceTable(const ResourceTable&) = delete ("goal links borrow nodes of this table");
    ResourceTable& operator=(const ResourceTable&) = delete ("resource handles borrow its nodes");
    ResourceTable(ResourceTable&&) = delete ("the run owns its resource table");
    ResourceTable& operator=(ResourceTable&&) = delete ("resource handles borrow its nodes");
    ~ResourceTable() = default;

    void loadGoals(std::span<const FixtureGoal> goals);

    // The resource under (kind, key), created from `info` the first time it is
    // asked for. A later call with a different `info` for the same key keeps
    // the first one: within a run a resource is one thing, and two callers
    // disagreeing about its label is a fixture bug, not two resources.
    [[nodiscard]] const ResourceInfo& intern(ResourceKind kind, const QString& key,
                                             ResourceInfo info);

    [[nodiscard]] const ResourceInfo* find(ResourceKind kind, const QString& key) const;
    [[nodiscard]] bool pushByIntId(lua_State* L, int id) const;

private:
    std::map<std::pair<ResourceKind, QString>, ResourceInfo> byKey_;
    std::map<int, std::pair<ResourceKind, const ResourceInfo*>> byIntId_;
};

// Pushes the id for `info`, which must live in a ResourceTable (or anywhere
// else that outlives the Lua state). Interned per (kind, address): an addon
// keeps resources in tables keyed by id, and Lua compares userdata keys by
// address, so a fresh handle per call would make every one of those lookups
// answer nil.
void pushResourceId(lua_State* L, ResourceKind kind, const ResourceInfo& info);
int resourceIntId(lua_State* L);
[[nodiscard]] bool copyResourceId(lua_State* from, int at, lua_State* to);

// Whether the value at `index` is a ResourceId of `kind` (of any kind when the
// caller does not say).
[[nodiscard]] bool isResourceId(lua_State* L, int index,
                                std::optional<ResourceKind> kind = std::nullopt);

// The resource the id at `index` names, or null when the value is not one --
// or is one of another kind than the caller asked for.
[[nodiscard]] const ResourceInfo* resourceIdAt(lua_State* L, int index,
                                               std::optional<ResourceKind> kind = std::nullopt);

} // namespace aoui::emu
