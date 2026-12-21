#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QStringList>

#include "emu/indexing.h"
#include "emu/world_sheet.h"
#include "reflect/enum_count.h"

// The things the avatar owns: what is in its bags and what it is wearing.
//
// Items are the biggest hole an addon falls into that the world never had -- a
// bag list, an artifact swapper and a loot log all start by asking what is in
// a container and stop there. The shape here is the client's, not a
// convenience: a container is a map from SLOT NUMBER to item, WITH HOLES (the
// docs forbid both ipairs over it and taking its size), the container's size is
// a separate fact, and an item's identity is a slot that is never reused, for
// the same reason a creature's is (see world_roster.h).
namespace aoui::emu {

// An item's identity for the length of a run. Opaque: the only operations are
// comparison and lookup. Distinct from SlotId so that a creature's slot can
// never be handed to something expecting an item.
enum class ItemId : std::uint32_t {};

[[nodiscard]] constexpr std::uint32_t index(ItemId id) {
    return std::to_underlying(id);
}

// ---- the enum families this world reports -----------------------------------
//
// Their numeric values are the engine's and are in no document we have, so they
// are OURS -- which is exactly why each family is declared by the code that
// reports it (see installItemLibraries). The names and their order come from
// the docs; the order is what an addon doing arithmetic on quality relies on,
// and nothing else about the numbers is promised.

// The bag and the Lua inventory API use the same pocket size.
inline constexpr int kInventoryPocketSize = 15;

[[nodiscard]] constexpr int inventoryPocketCount(int size) {
    return size / kInventoryPocketSize + (size % kInventoryPocketSize != 0 ? 1 : 0);
}

// What arranging a container does with the slots the moves leave empty: keeps
// them where they fall, or closes the gaps ("в начало контейнера").
enum class Packing : std::uint8_t { AsGiven, Compact };

// ITEM_CONT_..., in the order the docs list them.
enum class ItemContainer : std::uint8_t {
    Equipment,
    EquipmentRitual,
    EquipmentRitual1,
    EquipmentRitual2,
    EquipmentRitual3,
    Inventory,
    Deposite,
    InventoryOverflow,
    Bestiary,
    Checkroom,
    DeviceBag,
    PoweredLsWeapon,
    Gems,
    GuildStorage,
};

inline constexpr std::array<const char*, 14> kItemContainerNames{
    "ITEM_CONT_EQUIPMENT",        "ITEM_CONT_EQUIPMENT_RITUAL",
    "ITEM_CONT_EQUIPMENT_RITUAL_1", "ITEM_CONT_EQUIPMENT_RITUAL_2",
    "ITEM_CONT_EQUIPMENT_RITUAL_3", "ITEM_CONT_INVENTORY",
    "ITEM_CONT_DEPOSITE",         "ITEM_CONT_INVENTORY_OVERFLOW",
    "ITEM_CONT_BESTIARY",         "ITEM_CONT_CHECKROOM",
    "ITEM_CONT_DEVICE_BAG",       "ITEM_CONT_POWEREDLSWEAPON",
    "ITEM_CONT_GEMS", "ITEM_CONT_GUILD_STORAGE"};
static_assert(reflect::namesCoverEnum<ItemContainer>(kItemContainerNames), "one name per enumerator");

// DRESS_SLOT_..., wearable slots first.
//
// The order matters here in a way it does not elsewhere: the docs describe the
// slot argument as "индекс слота (0..DRESS_SLOT_UNDRESSABLE - 1)", so
// UNDRESSABLE has to be the COUNT of the real slots and everything after it is
// an aggregate or an alias rather than a place something is worn. The
// documented list also repeats three names (LIFESTYLESHOULDER, POWEREDLSWEAPON
// and LIFESTYLEPET appear twice); a repeat is one slot, not two.
enum class DressSlot : std::uint8_t {
    Helm, Armor, Pants, Boots, Mantle, Gloves, Bracers, Belt,
    Ring1, Ring2, Earring1, Earring2, Necklace, Cloak, Shirt,
    MainHand, OffHand, Ranged, Ammo, Tabard, Trinket, Bag,
    DeathInsurance,
    LifestyleHead, LifestyleBack, LifestyleSuit, LifestyleUnderwear,
    LifestyleShoulder, LifestylePet,
    PoweredLsWeapon, DepositBox,
    OffensiveRune1, OffensiveRune2, OffensiveRune3,
    DefensiveRune1, DefensiveRune2, DefensiveRune3,
    HiddenPower, Hat,
    Artifact1, Artifact2, Artifact3,
    // The boundary: everything below is worn somewhere, everything at or after
    // it is not a place at all.
    Undressable,
};

inline constexpr std::array<const char*, 42> kDressSlotNames{
    "DRESS_SLOT_HELM",       "DRESS_SLOT_ARMOR",      "DRESS_SLOT_PANTS",
    "DRESS_SLOT_BOOTS",      "DRESS_SLOT_MANTLE",     "DRESS_SLOT_GLOVES",
    "DRESS_SLOT_BRACERS",    "DRESS_SLOT_BELT",       "DRESS_SLOT_RING1",
    "DRESS_SLOT_RING2",      "DRESS_SLOT_EARRING1",   "DRESS_SLOT_EARRING2",
    "DRESS_SLOT_NECKLACE",   "DRESS_SLOT_CLOAK",      "DRESS_SLOT_SHIRT",
    "DRESS_SLOT_MAINHAND",   "DRESS_SLOT_OFFHAND",    "DRESS_SLOT_RANGED",
    "DRESS_SLOT_AMMO",       "DRESS_SLOT_TABARD",     "DRESS_SLOT_TRINKET",
    "DRESS_SLOT_BAG",        "DRESS_SLOT_DEATHINSURANCE",
    "DRESS_SLOT_LIFESTYLEHEAD", "DRESS_SLOT_LIFESTYLEBACK",
    "DRESS_SLOT_LIFESTYLESUIT", "DRESS_SLOT_LIFESTYLEUNDERWEAR",
    "DRESS_SLOT_LIFESTYLESHOULDER", "DRESS_SLOT_LIFESTYLEPET",
    "DRESS_SLOT_POWEREDLSWEAPON", "DRESS_SLOT_DEPOSITBOX",
    "DRESS_SLOT_OFFENSIVERUNE1", "DRESS_SLOT_OFFENSIVERUNE2",
    "DRESS_SLOT_OFFENSIVERUNE3", "DRESS_SLOT_DEFENSIVERUNE1",
    "DRESS_SLOT_DEFENSIVERUNE2", "DRESS_SLOT_DEFENSIVERUNE3",
    "DRESS_SLOT_HIDDENPOWER", "DRESS_SLOT_HAT",
    "DRESS_SLOT_ARTIFACT1",  "DRESS_SLOT_ARTIFACT2",  "DRESS_SLOT_ARTIFACT3"};
// All but the last: Undressable is the boundary the enum ends with, not a slot.
static_assert(reflect::namesCoverEnum<DressSlot>(kDressSlotNames, reflect::UnnamedTail{1}),
              "one name per slot");

// The names the docs list past UNDRESSABLE: groups of slots and aliases, not
// places. They are declared so that a script naming one gets a number instead
// of the wall's, and they all sit above the boundary so that no loop over the
// real slots ever reaches them.
inline constexpr std::array<const char*, 7> kDressSlotAggregateNames{
    "DRESS_SLOT_TWOHANDED", "DRESS_SLOT_DUALWIELD", "DRESS_SLOT_RING",
    "DRESS_SLOT_EARRINGS",  "DRESS_SLOT_RUNE",      "DRESS_SLOT_ARTIFACT",
    "DRESS_SLOT_NONPREVIEW"};

// ITEM_QUALITY_..., in the docs' order (SYSTEM first: "служебное значение, не
// означающее никакого качества").
enum class ItemQuality : std::uint8_t {
    System, Junk, Goods, Common, Uncommon, Rare, Epic, Legendary, Relic, Dragon,
};

inline constexpr std::array<const char*, 10> kItemQualityNames{
    "ITEM_QUALITY_SYSTEM",   "ITEM_QUALITY_JUNK",   "ITEM_QUALITY_GOODS",
    "ITEM_QUALITY_COMMON",   "ITEM_QUALITY_UNCOMMON", "ITEM_QUALITY_RARE",
    "ITEM_QUALITY_EPIC",     "ITEM_QUALITY_LEGENDARY", "ITEM_QUALITY_RELIC",
    "ITEM_QUALITY_DRAGON"};
static_assert(reflect::namesCoverEnum<ItemQuality>(kItemQualityNames), "one name per enumerator");

// ITEM_BINDING_...
enum class ItemBinding : std::uint8_t { None, OnPickup, OnEquip, OnUse };

inline constexpr std::array<const char*, 4> kItemBindingNames{
    "ITEM_BINDING_BIND_NONE", "ITEM_BINDING_BIND_ON_PICKUP",
    "ITEM_BINDING_BIND_ON_EQUIP", "ITEM_BINDING_BIND_ON_USE"};
static_assert(reflect::namesCoverEnum<ItemBinding>(kItemBindingNames), "one name per enumerator");

// "ENUM_FloatingBudgetType_..." -- the three stat budgets a reforge moves.
//
// Declared here because itemLib.GetBudgets keys its answer by one of them and
// nothing else in the API mentions the family: the wall never saw the name, so
// without this a script comparing against the constant would be comparing
// against nil. Same rule every other reported family in this file follows.
enum class FloatingBudget : std::uint8_t { Main, Defence, Offence };

// "ENUM_ToolProperty_..." -- a STRING enum, which is why these are only ever
// compared and never numbered: a craft tool lists the properties it has and an
// improver lists the ones it adds, both as the docs' own strings.
inline constexpr std::array<const char*, 4> kToolPropertyNames{
    "ENUM_ToolProperty_Quality", "ENUM_ToolProperty_Stable", "ENUM_ToolProperty_Handy",
    "ENUM_ToolProperty_Optimized"};

inline constexpr std::array<const char*, 3> kFloatingBudgetNames{
    "ENUM_FloatingBudgetType_MainBudget", "ENUM_FloatingBudgetType_DefenceBudget",
    "ENUM_FloatingBudgetType_OffenceBudget"};
static_assert(reflect::namesCoverEnum<FloatingBudget>(kFloatingBudgetNames), "one name per enumerator");

// ENUM_EnchantSlot_..., a STRING enum in the docs and a NUMERIC one in the same
// card ("ENUM_EnchantSlot_Offence" and ENUM_EnchantSlot_Offence are both
// listed). Both forms are reported, so both are declared: enchant.GetItemSlots
// keys its answer by the number, and CanInsertEnchant names the string.
//
// Here rather than in world_enchant.h because it describes an ITEM -- which
// slot a gem fits, and which slots a piece of armour has -- and a fixture has
// to be able to read the name without knowing the workbench exists.
enum class EnchantSlot : std::uint8_t { Offence, Defence, Special };

inline constexpr std::array<const char*, 3> kEnchantSlotNames{
    "ENUM_EnchantSlot_Offence", "ENUM_EnchantSlot_Defence", "ENUM_EnchantSlot_Special"};
static_assert(reflect::namesCoverEnum<EnchantSlot>(kEnchantSlotNames), "one name per enumerator");

// The member of a family a name stands for, or nothing when the name is not one
// of them. A fixture writes names, never numbers -- the numbers are ours, and a
// fixture spelling one out would be writing down something it cannot check.
//
// T.10: a member is a scoped enum, or plain `int` for a family the client names
// but this code keeps no enum for (ENUM_MobWorld_OvertipCustomView answers its
// position). Anything else -- an unscoped enum, a bool, the unsigned index type
// -- would take the position through a cast that says nothing about it.
template <typename M>
concept FamilyMember = NamedEnum<M> || std::same_as<M, int>;

static_assert(FamilyMember<ItemContainer> && FamilyMember<int>);
static_assert(!FamilyMember<bool>, "a flag is not a family member");
static_assert(!FamilyMember<std::size_t>, "nor is the index the table is read by");

template <FamilyMember Member, std::size_t Count>
[[nodiscard]] constexpr std::optional<Member> memberFromName(
    const std::array<const char*, Count>& names, QStringView name) {
    for (const auto& [at, member] : std::views::enumerate(names))
        if (name == QLatin1StringView(member))
            return static_cast<Member>(at);
    return std::nullopt;
}

// ---- the catalogue every item is filed under --------------------------------

// One node of the item category tree.
//
// A tree and not a flat list, because the client's is: GetRootCategories walks
// the top level, GetChildCategories walks one root's terminal categories, and
// GetCategoryInfo reports both `root` (this one has children) and `rootId` (its
// parent), so a caller can place a category without walking either.
//
// The sysNames are the CLIENT'S and not ours. The stock GenericSlot script
// branches on 'Recipes', 'Fortified' and 'Reforgable', and ScriptCommonUtility
// looks for '<EnchantSlot>Unlockers' -- four branches that stay dead for a
// fixture that invents its own names.
struct FixtureItemCategory {
    QString sysName;
    QString name;
    // The root this one hangs under; empty for a root category. A category
    // naming a parent that does not exist is a root, which is what the client
    // reports for one whose parent it was never told about.
    QString parent;
    bool showAuction = false;
};

// One set bonus, as the game-wide catalogue lists it.
//
// Game-wide and not per-item on purpose: GetSetBonusRoot answers "все доступные
// в игре сетовые бонусы" and GetSetBonusInfo answers the one THIS item belongs
// to, out of that same list. Two records would be two chances for the same
// bonus to read differently depending on which call asked.
struct FixtureSetBonus {
    QString sysName; // how an item names the set it belongs to
    QString name;
    QString description; // ValuedText
    QString loreDescription;
    QString sourceGlossary; // GlossaryId -- "описание источника получения"
};

// ---- what one item gives ----------------------------------------------------

// What an item adds to whoever wears it.
//
// Four tables and not one, because the client keeps four apart and the corpus
// reads all four out of a single call: ModernUI's inspect panel walks
// innateStats, specStats, miscStats and resistances and sums them
// (Scripts/Inspect.lua). And the answer is never nil for an item that exists --
// the client's own CoreScripts wrapper (ScriptInnateStatsGroups) reaches
// straight into `miscStats.power` without checking it is there, so an item
// answering nothing would take the wrapper down, and with it every addon that
// asked afterwards.
//
// The stat record is FixtureStat, the same one the character sheet answers
// with, because the card says so: "поля аналогичны таковым из
// avatar.GetInnateStats()". An item fills only `base` and `enchants`, which is
// what makes `effective` come out as the card's "сумма только base и enchants"
// without a second rule for it.
struct FixtureItemBonus {
    // Keyed by the stat's own enum NAME; the host resolves it to the number the
    // API wall declared for that name. Same bargain avatar.GetActionGroupStatBonus
    // makes, and for the same reason: a fixture can check a name and cannot
    // check a number that is ours.
    std::vector<std::pair<QString, FixtureStat>> innate;      // ENUM_InnateStats_...
    std::vector<std::pair<QString, FixtureStat>> resistances; // RESISTANCE_...
    // Keyed by sysName in fixtures, exported to Lua as a one-based list.
    std::vector<std::pair<QString, FixtureStat>> special;
    // "miscStats" -- the docs name these one by one, so they are FIELDS and not
    // a map: an addon reads `miscStats.power`, never a key of it.
    FixtureStat power;
    FixtureStat stamina;
    FixtureStat wisdom;
    FixtureStat minDamage;
    FixtureStat maxDamage;
    FixtureStat spellPower;
    FixtureStat minSpellPower;
    FixtureStat maxSpellPower;
    // The three that are NOT records, sitting in the same table beside them.
    // A reader that walks miscStats skips them by type, which is what the
    // corpus does.
    double weaponSpeed = 0.0;
    bool summonedDps = false;
    bool hideDps = false;
};

// One entry of "бонусы, даваемые предметом к группам заклинаний".
//
// The group may be UNNAMED, and that is not a missing field: the stock
// GetRelicItemBonus looks for exactly the entry whose actionGroupId is nil and
// reads its statBonuses as the item's own relic bonus. An entry that always
// named a group would leave that path dead.
struct FixtureItemActionGroup {
    QString actionGroup;                                 // ActionGroupId; empty = the relic bonus
    std::vector<std::pair<QString, double>> statBonuses; // ENUM_InnateStats_... -> float
};

// One number an extra description line is written in terms of.
//
// `name` is not for the player: "имя переменной, откуда взят соответствующий
// рейтинг ... может быть использовано для подстановки в ValuedText как имя
// поля" -- it is the field name of the line beside it.
struct FixtureItemRating {
    QString name;
    double value = 0.0;
    QString textValue; // ValuedText, and the half that IS for the player
};

// One extra line of an item's description, with the ratings it quotes.
//
// One record and not two lists, because the docs pair them by position --
// "список рейтингов, СООТВЕТСТВУЮЩИХ дополнительным строкам описания" -- and a
// fixture that wrote the two apart could put them out of step.
struct FixtureItemExtraDesc {
    QString text; // ValuedText
    std::vector<FixtureItemRating> ratings;
};

// One zodiac sign, as the game-wide catalogue lists it. A rune names one, and
// the sign is a resource: the same sign belongs to every rune that has it.
struct FixtureZodiacSign {
    QString sysName;
    QString name;
    QString description;
    QString imageSysName;
};

// ---- the machinery an item takes part in ------------------------------------

// One activator an item can be activated with.
//
// A description and a picture rather than an item id, which is what the card
// gives: "имя активатора (локализованное)". The client is telling the player
// what to go and find, not handing over the thing.
struct FixtureItemActivator {
    QString name;
    QString description;
    QString imageSysName;
};

// "Информация об активации созданных предметов."
struct FixtureItemActivation {
    // Whether this item needs activating at all. `isInactive` is this AND not
    // yet activated -- the run's activation set decides the second half, so
    // avatar.ActivateItem is visible in what this reports rather than being a
    // second flag free to disagree with it.
    bool required = false;
    // "nil если предмет не требует активации или активация бесплатна".
    int cost = 0;
    // "этот предмет - инструмент для активации других предметов".
    bool isActivator = false;
    std::vector<FixtureItemActivator> activators;
    // "альтернативные валюты, которыми можно заплатить за активацию", by
    // CurrencyId sysName.
    QStringList alternativeCurrencies;
};

// A rune, if the item is one.
//
// The two bonuses are separate fields and not one signed number because the
// client keeps them apart and a published gear-score library reads whichever
// one the SLOT calls for -- `info[runeBonusField[t]]` in LibGS, where t is
// offensive or defensive by dress slot.
struct FixtureItemRune {
    int level = 0;
    QString zodiacSign; // ZodiacSignId
    double offensiveBonus = 0.0;
    double defensiveBonus = 0.0;
    // "идентификатор предмета руны следующего уровня, ЕСЛИ такая есть", by
    // sysName; empty for the top of a line.
    QString upgradedItem;
};

// One crafting skill this item is a component for.
struct FixtureCraftSkillUse {
    QString skill; // SkillId
    bool learned = false;
    // "минимальный/максимальный уровень рецепта ... or nil": a component with
    // no stated range is used at every level, which is not the same as one
    // pinned to level zero.
    std::optional<int> minLevel;
    std::optional<int> maxLevel;
};

// What the workshop makes of this item.
struct FixtureItemCraft {
    std::vector<FixtureCraftSkillUse> skills;
    QStringList components; // ComponentPropertyId
    // "информация об инструменте или предмете фуражирования" -- absent for an
    // item foraging knows nothing about, which is why the flag is here rather
    // than inferred from an empty skill list: a foraged ITEM is not an
    // instrument and still has a record.
    bool foraging = false;
    bool foragingInstrument = false;
    QStringList foragingSkills; // SkillId
    // "инструмент для дизассемблинга, если предмет таковым является".
    bool disassembler = false;
    QStringList disassembleSlots;   // DRESS_SLOT_*
    QStringList disassembleClasses; // what the player reads
    bool alchemyJoker = false;
};

// One item that can add properties to a craft tool.
struct FixtureToolImprover {
    QString item;           // sysName
    QStringList properties; // ENUM_ToolProperty_...
};

// A craft tool, if the item is one.
struct FixtureItemCraftTool {
    QStringList properties; // the ones it already has
    std::vector<FixtureToolImprover> improvers;
};

// One usage an item offers.
//
// ONE record for the three kinds the client keeps apart -- plain, on an item,
// on a mount -- because the fields overlap almost entirely and the kind decides
// which are reported: `consumeTargetItem` is meaningless without a target, and
// `sysName`/`warning` only a mount usage carries.
//
// The singular calls (GetUsageItemInfo and friends) answer the FIRST of the
// list and the plural ones the whole of it, which is what keeps them from
// disagreeing: one usage list, two ways of asking.
struct FixtureItemUsage {
    int consumeItems = 1;      // plain and on-item: what running it spends
    int consumeTargetItem = 0; // on-item only
    QString description;       // usageDesc
    QString imageSysName;      // usageImage
    // What it gives back. Each is "or nil" on the card, and a usage gives at
    // most one of the three.
    QString givenCurrency; // CurrencyId
    QString givenItem;     // by sysName
    QString givenUnlock;   // UnlockId
    int givenCount = 0;
    // "если предмет может использоваться стеком, то максимальный размер стека
    // (0 означает, что ограничения нет)" -- so absent and zero are different
    // answers, and only the first means "not by the stack".
    std::optional<int> maxStack;
    // Mount usages only.
    QString sysName; // "служебное название действия"
    QString warning;
};

// "ENUM_BeastType_..." -- what a creature in a personal adventure is.
//
// Reported as BOTH a number and a string, which is why the family is declared
// here: the card lists the numeric values as well as the strings, unlike
// ENUM_CreatureRace_* beside it.
enum class BeastType : std::uint8_t { AreaEffect, Pack, Solo, Boss, Endboss };

inline constexpr std::array<const char*, 5> kBeastTypeNames{
    "ENUM_BeastType_AE", "ENUM_BeastType_Pack", "ENUM_BeastType_Solo", "ENUM_BeastType_Boss",
    "ENUM_BeastType_Endboss"};
static_assert(reflect::namesCoverEnum<BeastType>(kBeastTypeNames), "one name per enumerator");

// The creature a bestiary item lets out on the personal island.
//
// A DESCRIPTION and not a roster name: what the card reports is a name, a
// title, a blurb and a race of something that is not in the world yet. Putting
// it in the roster would mean the island's monster is standing next to the
// avatar before the box is opened.
struct FixtureIncludedMob {
    QString beastType; // ENUM_BeastType_...
    QString name;
    QString title;
    QString description;
    QString race; // ENUM_CreatureRace_...
};

// One price in something other than money.
struct FixtureAlternativePrice {
    QString currency; // CurrencyId
    int value = 0;
};

// ---- the data ---------------------------------------------------------------

// One item INSTANCE, as a fixture describes it.
//
// Every field is one an addon in the corpus actually reads back. `resourceId`
// is what two stacks of the same thing SHARE -- itemLib.GetResourceId hands it
// out as an ItemId, and comparing two of those is how an addon decides "the
// same item", as opposed to "the same object".
// The thirty documented yes/no questions itemLib answers about one item.
//
// Grouped rather than spread across FixtureItem because they ARE one thing --
// "what kind of item is this" -- and thirty loose booleans would bury the four
// fields that carry an item's identity. Every one is `(itemId) -> boolean` in
// the docs, which is what lets one template bind all of them (host_items.cpp).
//
// All default false: the ordinary item in a bag is not a gem, not a rune tool,
// not a quest operator and not somebody's guild charter. A fixture turns on the
// ones it means, and an addon's "is this special" branch is reachable because of
// it rather than dead.
struct FixtureItemKinds {
    bool weapon = false;
    bool gem = false;
    bool beast = false;      // a creature in a box (a pet, a mount probe)
    bool probe = false;      // a trial copy that expires
    bool copied = false;
    bool convertible = false;
    bool pointed = false;    // carries stat points the player assigns
    bool userChoice = false; // a box whose contents the player picks
    bool multipleUse = false;
    bool unpackOnPickup = false;
    bool questRelated = false;
    bool questOperator = false;
    bool guildItem = false;
    bool ritual = false;
    bool needCheckPredicates = false;
    bool iconOnlyInLink = false;
    bool guildCreator = false;
    bool guildComponent = false;
    bool sosMessageSender = false;
    bool metaEnhancerConvertor = false;
    bool hideLifestyleWhileNotEquipped = false;
    // Usable at all, and the three "use it ON something" variants the client
    // keeps apart: an item, a mount, or nothing in particular.
    bool usable = false;
    bool useOnItem = false;
    bool useOnMount = false;
    bool useItemTakesActions = false;
    bool useOnItemTakesActions = false;
    bool useOnMountTakesActions = false;
    bool canActivateForUse = false;
    bool canActivateForUseOnItem = false;
    bool canActivateForUseOnMount = false;
    // What the player is allowed to do with it. These three default TRUE: an
    // ordinary item can be thrown away, mailed and auctioned, and it is the
    // bound or cursed one that cannot.
    bool canDrop = true;
    bool canSendByMail = true;
    bool canCreateAuction = true;
};

struct FixtureItem {
    QString sysName;
    // Distinguishes authored stacks whose resource and name agree but whose
    // properties do not. Kept at creation; spending or moving a stack is not a new identity.
    QByteArray fixtureFingerprint{};
    QString name;
    QString description;
    QString shortDescription;
    bool enabled = true;
    std::int64_t useDelayMs = 0;
    bool locked = false;
    int chargesCount = 0;
    std::int64_t cooldownMs = 0;
    std::int64_t durationMs = 0;
    bool prepared = false;
    bool autocast = false;
    bool autocastEffect = false;
    QString sysTLIcon;
    QString sysBRIcon;
    // The icon, as an in-game href ("/Interface/Icons/..."). An item card has
    // no symbolic image name to fall back on: without this there is no icon.
    QString imageRef;
    // What kind of thing it is; see FixtureItemKinds.
    FixtureItemKinds kinds;
    // Which resource this instance is of. Defaults to the sysName, because two
    // instances of one thing are usually written with the same sysName and it
    // would be a surprise for them to compare unequal.
    QString resourceId;
    int resourceIntId = 0;
    // The item's class ("оружие", "броня"), reported as an ItemClassId.
    QString itemClassSysName;
    QString itemClassName;
    ItemQuality quality = ItemQuality::Common;
    ItemBinding binding = ItemBinding::None;
    // Where it is worn, when it is wearable at all. Nothing means "не
    // надевается", which is what dressSlot = DRESS_SLOT_UNDRESSABLE says in the
    // client.
    std::optional<DressSlot> dressSlot;
    int level = 1;
    int requiredLevel = 1;
    bool forceShowLevel = false;
    int count = 1;
    int stackLimit = 1;
    // What a vendor pays for it, and what it contributes to the character's
    // gear rating. Both are per-item numbers a shop or an inspect panel shows.
    int sellPrice = 0;
    int gearScore = 0;
    // "приоритетный уровень предмета при продаже на аукционе". Zero means the
    // hall sorts it by its own level, which is what most things are sorted by.
    int foregroundLevel = 0;
    bool bound = false;
    bool cursed = false;
    bool tradable = true;
    bool needVisualizeQuality = true;
    bool hasSetBonus = false;
    // A temporary item disappears from the bag after a while. Zero duration
    // means it is not temporary, which is what "если предмет таковым является"
    // asks about.
    std::int64_t temporaryDurationMs = 0;
    std::int64_t temporaryRemainingMs = 0;
    // The workbench's view of this item, and the reason enchant.IsEnchant and
    // enchant.CanInsertEnchants are two questions rather than one flag: an item
    // is an enchant when it FITS a slot, and a carrier when it HAS slots, and
    // nothing stops a thing from being neither.
    //
    // Names, not numbers: a fixture writes ENUM_EnchantSlot_Offence and
    // ITEM_QUALITY_RARE, which it can check, rather than our numbering, which it
    // cannot.
    QString enchantSlot;          // non-empty => this item IS an enchant
    QStringList enchantQualities; // ITEM_QUALITY_* it may be pressed into
    QStringList enchantSlots;     // non-empty => this item CARRIES enchants
    // "таблица, проиндексированная ... InnateStats" -- which stats each of this
    // item's slots can improve. An empty list for a slot is the documented nil.
    std::map<QString, std::vector<int>> slotStats;
    // Which category of the catalogue it is filed under, by sysName. Empty for
    // an item the client files nowhere, which is most of a bag.
    QString category;
    // "Возвращает список слотов в которые можно одеть предмет. Если предмет
    // одеть нельзя - список пуст." Stated and not derived from `dressSlot`: a
    // ring fits BOTH ring slots and a two-handed weapon fits only one, and a
    // rule that guessed which is which would be inventing the client's.
    QStringList compatibleSlots;
    // Which set bonus it belongs to, by sysName. Naming one is what makes
    // `hasSetBonus` true -- the parser forces the flag -- so the two cannot
    // disagree about an item.
    QString setBonus;
    // What it gives, what it is worth, and what it says beyond its own card.
    FixtureItemBonus bonus;
    // Extra contributions while the wearer carries each named buff.
    std::map<QString, FixtureItemBonus> buffBonuses{};
    std::vector<FixtureItemActionGroup> actionGroups;
    // "основные бюджеты статов предмета подверженных рефорджу", keyed by
    // ENUM_FloatingBudgetType_...
    std::vector<std::pair<QString, double>> budgets;
    std::vector<FixtureItemExtraDesc> extraDescs;
    // The machinery it takes part in. The three optionals are the client's own
    // "если предмет таковым является": an item that is not a rune has no rune
    // record at all, which is what makes GetRuneInfo answer nil rather than a
    // rune of level zero.
    FixtureItemActivation activation;
    // "улучшенность состояния предмета на данный момент. От 0.0 до 99.9."
    //
    double metaImprovement = 0.0;
    // Conversion removes this instance from its resource's enhancer role.
    // Other copies of the same item retain that role.
    bool metaConverted = false;
    std::optional<FixtureItemRune> rune;
    // "информация об инструменте, если предмет является инструментом ...
    // isCombiner". One flag, so the record IS the flag being there.
    std::optional<bool> runeCombiner;
    FixtureItemCraft craft;
    std::optional<FixtureItemCraftTool> craftTool;
    // ---- what using it does ----
    //
    // Three lists rather than one with a kind, because the client asks about
    // them with three different pairs of calls and two of the three take a
    // TARGET: an item cannot be used on a mount and on an item by the same
    // usage.
    std::vector<FixtureItemUsage> usages;
    std::vector<FixtureItemUsage> usagesOnItem;
    std::vector<FixtureItemUsage> usagesOnMount;
    // "текст с предупреждением об использовании", and how much of a stack the
    // client suggests spending. "-1 (использовать все)" is the documented
    // default, so zero is a real answer and not an unset one.
    QString warningUseText;
    bool useStack = false;
    int useAmount = -1;
    // "алиас курсора" for each of the two use-on modes.
    QString useOnItemCursor;
    QString useOnMountCursor;
    // ---- what it is worth, and where it came from ----
    std::vector<FixtureAlternativePrice> alternativePrices;
    bool onRewardsExchange = false;
    bool canExchange = false;
    QString source;      // ENUM_ItemSource_...
    QString dropWarning; // "специальный вопрос, задаваемый перед выбрасыванием"
    // "сколько максимум таких предметов может находиться на руках", 0 = no limit.
    int ownershipLimit = 0;
    // A coupon and what it lets its holder buy, by item sysName.
    bool coupon = false;
    QStringList couponItems;
    // ---- what is inside it ----
    QStringList bundle; // by sysName; non-empty makes it a bundle
    // "информация о сундучке, если предмет таковым является ... canUseStack".
    std::optional<bool> boxUsesStack;
    // What using it lets out: a creature for the personal island, or a mount
    // skin. Named the way the rest of the world names those -- a roster name
    // and a "mount/skin" pair.
    std::optional<FixtureIncludedMob> includedMob;
    QString includedMountSkin;
    // ---- what it does ----
    QString spell; // SpellId attached to the item
    // "специальный суточный кулдаун ... длится до начала какого-либо дня".
    std::int64_t stateCooldownMs = 0;
    [[nodiscard]] bool canUse() const {
        return enabled && !locked && kinds.usable && count > 0 && stateCooldownMs <= 0;
    }
    // "причина невыполненного предиката", and whether the predicate was
    // negated. The cause is a string enum the caller feeds straight to
    // GetTextFrom, so it travels as one.
    QString blockingCause;
    bool blockingInNotPredicate = false;
};

// One container's contents as a fixture states them: how big it is, and what
// sits in which slot. The two are separate on purpose -- "Категорически
// запрещается вычислять размер контейнера как размер таблицы" -- and the slots
// may leave gaps, because a half-empty bag is the normal case and an addon that
// walks it with ipairs is the bug this shape exposes.
struct FixtureContainer {
    ItemContainer slotType = ItemContainer::Inventory;
    int size = 0;
    // NB not named `slots`: Qt defines that as a keyword macro, and a member
    // called it silently disappears.
    std::vector<std::pair<int, FixtureItem>> filled{};
};

// What a creature is wearing, per equipment container.
struct FixtureEquipment {
    ItemContainer slotType = ItemContainer::Equipment;
    std::vector<std::pair<DressSlot, FixtureItem>> worn{};
    QString owner{}; // Empty for the avatar, roster name for an inspection target.
};

// The items a run has, and where each one is.
//
// Items get their ids here and keep them: moving an item between containers
// does not change what it is, which is what lets an addon hold an id across the
// equip it just asked for.
// One entry of the powered-weapon container: a fake item that may end up in it,
// and the greyed-out version of the same thing.
//
// "фейковые предметы" is the docs' own word: these are not items the avatar
// owns, they are the catalogue of what the container CAN hold. They are still
// items -- the example feeds one straight to itemLib.GetItemInfo -- so they are
// items of the world like any other, and the list is what makes them fake.
struct FixturePoweredWeapon {
    QString item;
    QString inactiveItem; // "or nil" -- an entry with no deactivated version
};

// What GetItemToReplace answers: for one power item and one item class, the
// item that stands in for it. A triple and not a map, because the same power
// item answers differently per class -- that is the whole question it is asked.
struct FixturePoweredReplacement {
    QString powerItem;
    QString itemClass;
    QString replacement;
};

// The powered-weapon container, as its own library reports it.
struct FixturePoweredWeapons {
    // "ruleId ... В случае отсутствия возможности получить идентификатор (не в
    // миссии) вернётся nil" -- so an empty event is a run outside a mission,
    // and the whole library answers nil through it.
    QString event;
    std::vector<FixturePoweredWeapon> items;
    QStringList equipped; // by sysName: "этот ИЛИ ТАКОЙ ЖЕ предмет надет"
    std::vector<FixturePoweredReplacement> replacements;
};

// What is lying in the loot bag: money, and a slot list WITH HOLES ("для
// пустых слотов возвращается nil"). Its own record and not a container,
// because the money in it is not a slot -- the card says so outright -- and
// nothing in it is owned until it is taken.
struct FixtureLootBag {
    QString source{};
    bool open = false;
    std::int64_t money = 0;
    int slotCount = 0;
    // Slot -> item, with the holes intact, exactly as a bag is.
    std::map<int, FixtureItem> filled;
};

class WorldRoster;
enum class SlotId : std::uint32_t;
enum class LootChoice : std::uint8_t { Pass, Greed, Need };

// "CHOICE_GREED_NEED_..." in the order the docs' value list gives them. Declared
// beside the roll because whoever REPORTS a constant declares it, and
// EVENT_GREED_NEED_SELECTED reports this one back as a number.
//
// A function and not a namespace-scope constant: building the QStrings
// allocates, and an exception thrown while a static is being initialised has
// nobody to catch it. Built on first use, and it lives for the whole run.
[[nodiscard]] inline const QStringList& greedNeedChoiceNames() {
    static const QStringList names{QStringLiteral("CHOICE_GREED_NEED_PASS"),
                                   QStringLiteral("CHOICE_GREED_NEED_GREED"),
                                   QStringLiteral("CHOICE_GREED_NEED_NEED")};
    return names;
}

// One item a group is dividing, as a fixture writes it. Looters are NAMES, the
// way every other fixture cross-reference into the roster is: names are what a
// file can write, and the roster is what turns one into an identity.
struct FixtureLootRoll {
    FixtureItem item;
    int count = 1;
    // Which scheme this one is being decided under. A master roll can be turned
    // into a greed/need one (loot.SwitchToGreedNeed) and never the other way,
    // which is why this is a flag on the roll rather than the party's setting.
    bool greedNeed = false;
    std::int64_t remainingMs = 0;
    QStringList looters;
    // What each looter has already chosen, parallel to `looters` and shorter or
    // padded with "" for the ones who have not. Named as the client's own
    // constants ("CHOICE_GREED_NEED_NEED"), because that is what an addon reads
    // back out of the event.
    QStringList choices;
};

// Everything about dividing loot that is not the bag on the floor: the rolls in
// flight, how long the client gives one, and the astral islands' loot variants.
struct FixtureLootRolls {
    // "время в миллисекундах, через которое будет произведен автоматический
    // Greed/Need ролл" -- one number for the client, not per roll.
    std::int64_t greedNeedTimeMs = 60'000;
    std::vector<FixtureLootRoll> rolls;
    // "варианты выпадения лута на астральных островах" and the one in use.
    QStringList groups;
    QString group;
};

class ItemWorld {
public:
    // Takes the fixture's containers and wardrobe. Called once, when the world
    // is built; ids are handed out in the order the fixture lists them so that
    // two runs of one fixture agree about every id.
    void load(const std::vector<FixtureContainer>& containers,
              const std::vector<FixtureEquipment>& equipment);

    // The powered-weapon container. Loaded separately from the bags because it
    // is not one: nothing in it is owned, and the list is a catalogue.
    void loadPowered(FixturePoweredWeapons powered) { powered_ = std::move(powered); }
    [[nodiscard]] const FixturePoweredWeapons& powered() const { return powered_; }

    // Wears or takes off one of the fake items, BY KIND: the docs say "этот или
    // такой-же предмет надет", so two stacks of one thing are worn together.
    // Refused for a kind the container does not hold.
    [[nodiscard]] bool wearPowered(const QString& sysName, bool wear);

    [[nodiscard]] const FixtureItem* find(ItemId id) const;
    [[nodiscard]] FixtureItem* find(ItemId id);
    [[nodiscard]] std::span<const FixtureItem> entries() const { return items_; }

    // The first item of this KIND the world holds, whichever container it is
    // in. Not an identity lookup -- two stacks of the same thing answer the
    // first -- which is exactly what a caller wanting the localized name of a
    // recipe's ingredient is asking for. Null when nothing of the kind is held.
    [[nodiscard]] const FixtureItem* findBySysName(const QString& sysName) const;
    [[nodiscard]] const FixtureItem* findByResourceId(const QString& resourceId) const;
    // Several stacks may share a name; it identifies a resource only if they
    // all denote the same resource.
    [[nodiscard]] const FixtureItem* uniqueResourceBySysName(const QString& sysName) const;

    // "размер контейнера главного игрока" -- the authoritative one. A container
    // a fixture never mentioned has none, which is the honest answer for a bank
    // nobody has opened.
    [[nodiscard]] int sizeOf(ItemContainer container) const;

    // Slot -> item, with the holes intact.
    [[nodiscard]] const std::map<int, ItemId>& contentsOf(ItemContainer container) const;

    // Sum the matching stacks in the occupied bag or dress slots of one container.
    [[nodiscard]] int countMatching(ItemContainer container,
                                    std::function_ref<bool(const FixtureItem&)> matches) const;

    [[nodiscard]] std::optional<ItemId> at(ItemContainer container, int slot) const;

    // What is worn in one dress slot of one equipment container.
    [[nodiscard]] std::optional<ItemId> worn(ItemContainer container, DressSlot slot,
                                             const QString& owner = {}) const;

    // Where an item is right now, or nothing when it is nowhere (it was worn
    // and then replaced, say).
    struct Placement {
        ItemContainer container = ItemContainer::Inventory;
        // Exactly one of these: a bag slot number or a dress slot.
        std::optional<int> slot{};
        std::optional<DressSlot> dress{};
    };
    [[nodiscard]] std::optional<Placement> placementOf(ItemId id) const;

    // What avatar.EquipItemByIdToSlot did. Named rather than boolean, because
    // the caller has to tell "there is no such item" from "it does not go
    // there" to send the event the client sends.
    enum class DressOutcome : std::uint8_t {
        Dressed,
        NoSuchItem,
        NotWearableThere,
    };

    // Moves the item into `slot` of the avatar's equipment. Whatever was worn
    // there goes back to the bag slot the item came from, which is the swap the
    // client performs; an item that came from nowhere leaves the old one
    // nowhere too.
    [[nodiscard]] DressOutcome equip(ItemId id, DressSlot slot);

    // Takes an item out of wherever it is. Public because the workbench moves
    // items OUT of the world's containers and into an item -- an enchant that is
    // pressed in is no longer in the bag, and one left in both places would be
    // an item the run counted twice.
    void detach(ItemId id);
    // Puts one back, in the slot named. `firstFreeSlot` finds one within the
    // container's stated size -- a full bag is a real state and not a reason to
    // grow the container -- and is asked BEFORE an item leaves where it is: a
    // move that finds the bag full afterwards has already lost what it carried.
    void place(ItemContainer container, int slot, ItemId id);
    [[nodiscard]] std::optional<int> firstFreeSlot(ItemContainer container) const;

    // The identity of an item this world holds, by kind. The pointer form
    // (findBySysName) answers what it IS; this one answers WHICH it is, which
    // is what a caller handing the id back to Lua needs.
    [[nodiscard]] std::optional<ItemId> idBySysName(const QString& sysName) const;

    // An item NOBODY owns: a vendor's stock, a prize in a catalogue, a thing
    // being previewed. It gets an ItemId like everything else -- the client
    // hands those out for a vendor's wares too, and itemLib answers about them
    // -- but placementOf() finds it nowhere, which is the honest answer for a
    // thing that is in no container.
    //
    // Public, unlike `add` below it, because the domains that own such things
    // are the ones that know they exist: the item world is only where they live.
    [[nodiscard]] ItemId addLoose(FixtureItem item) { return add(std::move(item)); }

    // Only the chosen preview joins the permanent catalogue. Preview ids
    // descend from the other end of the id space and are never recycled.
    [[nodiscard]] std::optional<ItemId> previewReforge(FixtureItem item);
    void endReforge(std::optional<ItemId> selected);

    // ---- the loot bag ----
    // Loaded like the powered container: nothing in it is the avatar's until it
    // is taken, so it is not one of the containers above.
    void loadLoot(const FixtureLootBag& loot);
    [[nodiscard]] bool lootBagOpen() const { return lootOpen_; }
    [[nodiscard]] std::int64_t lootMoney() const { return lootMoney_; }
    [[nodiscard]] int lootSlotCount() const { return lootSlots_; }
    [[nodiscard]] const std::map<int, ItemId>& lootContents() const { return loot_; }
    [[nodiscard]] bool hasLoot() const { return lootMoney_ > 0 || !loot_.empty(); }
    [[nodiscard]] bool openLootBag();
    [[nodiscard]] bool addFreeLoot(ItemId item);
    void removeLootItem(int slot) { loot_.erase(slot); }
    void clearLootMoney() { lootMoney_ = 0; }
    // "Закрывает сумку с лутом" -- refused when it is already shut, because the
    // client sends nothing then.
    [[nodiscard]] bool closeLootBag();

    // ---- the rolls ----
    // Who is being offered what, and what they have said. Kept here because a
    // roll names an ITEM and this is where item identities are minted; the
    // party decides who rolls, but nobody else can hand out an ItemId.
    struct LootRoll {
        ItemId item{};
        int count = 1;
        bool greedNeed = false;
        std::int64_t remainingMs = 0;
        // Decided, one way or the other. The roll STAYS in the list: its index
        // is its ObjectId, and an id that stopped naming anything would break
        // every addon holding one.
        bool resolved = false;
        enum class Notice : std::uint8_t { None, Observer, Master, GreedNeed };
        Notice notice = Notice::None;
        struct Looter {
            SlotId unit{};
            QString name{};
            // Empty until this looter has chosen. One of the client's own
            // CHOICE_GREED_NEED_* names once they have.
            QString choice{};
            // What the dice gave, filled in when the roll resolves.
            int roll = 0;
        };
        std::vector<Looter> looters{};
        QString winner{};
        // Only the avatar has an inventory with a capacity in this world.
        bool pendingDelivery = false;
    };

    void loadRolls(const FixtureLootRolls& rolls, const WorldRoster& roster);
    [[nodiscard]] std::int64_t greedNeedTimeMs() const { return greedNeedTimeMs_; }
    [[nodiscard]] const std::vector<LootRoll>& rolls() const { return rolls_; }
    [[nodiscard]] const LootRoll* rollAt(std::size_t index) const {
        return atOrNull(rolls_, index);
    }
    [[nodiscard]] LootRoll* rollAt(std::size_t index) {
        return atOrNull(rolls_, index);
    }
    [[nodiscard]] const QStringList& lootGroups() const { return lootGroups_; }
    [[nodiscard]] const QString& lootGroup() const { return lootGroup_; }
    // Refused for a variant the catalogue does not list: it names one that does
    // not exist, and the client offers only what GetCommonInfo().allLoot holds.
    [[nodiscard]] bool selectLootGroup(const QString& sysName);

    // ---- what a player does to an item ----

    // Takes a worn item off and puts it in the bag. `slot` names where; without
    // one the first free slot takes it. Refused for an item that is not worn
    // and for a bag with no room, which is a real state and not a reason to
    // grow the container.
    [[nodiscard]] bool unequip(ItemId id, std::optional<int> slot);

    // Uses `count` of a stack. Refused for an item the client would not let the
    // player use at all; a stack used up leaves the bag. Answers how many were
    // really used, which is 0 for a refusal.
    [[nodiscard]] int useItem(ItemId id, int count);

    // "Активировать предмет" -- a one-way flag: an activated item stays
    // activated, which is what its tooltip reads back.
    [[nodiscard]] bool activate(ItemId id);
    [[nodiscard]] bool isActivated(ItemId id) const;

    // "переместить несколько предметов ... в начало контейнера в заданном
    // порядке" -- `moves` maps a destination slot to the source slot it takes
    // from. Refused for a container the client does not let the player arrange.
    [[nodiscard]] bool arrange(ItemContainer container, const std::map<int, int>& moves,
                               Packing packing);

    // Stop at the next roll deadline so callbacks cannot answer a late offer.
    // Temporary items remain in their slot at zero. WorldHost settles the rolls.
    [[nodiscard]] std::int64_t rollInterval(std::int64_t interval) const;
    void tickTimers(std::int64_t deltaMs);

private:
    FixturePoweredWeapons powered_;
    std::map<int, ItemId> loot_;
    std::set<ItemId> activated_;
    std::int64_t lootMoney_ = 0;
    int lootSlots_ = 0;
    bool lootOpen_ = false;
    std::int64_t greedNeedTimeMs_ = 60'000;
    std::vector<LootRoll> rolls_;
    QStringList lootGroups_;
    QString lootGroup_;

    [[nodiscard]] ItemId add(FixtureItem item);

    std::vector<FixtureItem> items_;
    std::uint32_t nextPreview_ = std::numeric_limits<std::uint32_t>::max();
    std::map<ItemId, FixtureItem> previews_{};
    std::map<ItemId, std::size_t> promoted_{};
    std::map<ItemContainer, int> sizes_;
    std::map<ItemContainer, std::map<int, ItemId>> contents_;
    using Wardrobe = std::map<ItemContainer, std::map<DressSlot, ItemId>>;
    Wardrobe wardrobe_;
    std::map<QString, Wardrobe> inspectedWardrobes_;
};

} // namespace aoui::emu
