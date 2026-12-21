#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QStringList>

#include "emu/world_account.h"
#include "emu/world_battle.h"
#include "emu/world_catalogues.h"
#include "emu/world_chargen.h"
#include "emu/world_craft.h"
#include "emu/world_guild.h"
#include "emu/world_items.h"
#include "emu/world_map.h"
#include "emu/world_mentor.h"
#include "emu/world_mounts.h"
#include "emu/world_npc.h"
#include "emu/world_options.h"
#include "emu/world_order.h"
#include "emu/world_progress.h"
#include "emu/world_quests.h"
#include "emu/world_queue.h"
#include "emu/world_rules.h"
#include "emu/world_services.h"
#include "emu/world_sheet.h"
#include "emu/world_ships.h"
#include "emu/world_social.h"
#include "reflect/enum_count.h"

// The slice of the game world a run pretends to be in.
//
// An addon asks the world far more than an emulator can answer: the API has
// 1532 library functions across a dozen subsystems, and a faithful answer to
// most of them would mean simulating the game. What addons actually need to
// start and draw something is much smaller and much flatter -- who the avatar
// is, what it has targeted, which zone it stands in, who is in the group -- so
// that is what a fixture holds, and everything else meets the API wall.
//
// It is data, not behaviour: loaded from JSON, edited by hand, swapped from the
// editor to run the same addon against a different situation.
namespace aoui::emu {

// The PvP rules of the ground a creature is standing on -- what
// unit.GetZonePvPType answers with, in the order the docs list the names.
//
// The names travel with the values because the world both REPORTS one of these
// and declares the ZONE_TYPE_... globals a script compares the answer against;
// splitting them would let the two drift, which is exactly the mistake the
// drag-and-drop constants paid for once.
// MANA_TYPE_..., and one of the very few families whose numbers the docs state
// outright ("MANA_TYPE_MANA ( 0 )"), so these are the game's own rather than
// ours -- which is why they are written down as the values and not just as an
// order.
enum class ManaType : std::uint8_t { Mana = 0, Energy = 1, None = 2 };

// UNIT_QUALITY_..., how elite a creature is. Numbers, not names: the docs type
// unit.GetQuality as "quality: number ( enum UNIT_QUALITY_XXX )", and a
// published loot log compares the answer with `>= 3` -- which a string cannot
// do. The order is the documented one; the numbers are ours, so this world
// declares the globals as well as reporting one of them.
enum class UnitQuality : std::uint8_t {
    Common, Elite, FlavorElite, MiniBoss, Boss, RaidBoss, RaidElite, Critter,
};

inline constexpr std::array<const char*, 8> kUnitQualityNames{
    "UNIT_QUALITY_COMMON",    "UNIT_QUALITY_ELITE", "UNIT_QUALITY_FLAVOR_ELITE",
    "UNIT_QUALITY_MINI_BOSS", "UNIT_QUALITY_BOSS",  "UNIT_QUALITY_RAID_BOSS",
    "UNIT_QUALITY_RAID_ELITE", "UNIT_QUALITY_CRITTER"};
static_assert(reflect::namesCoverEnum<UnitQuality>(kUnitQualityNames), "one name per enumerator");

[[nodiscard]] std::optional<UnitQuality> unitQualityFromName(QStringView name);

// The SEX_* family, in the order the fixture's numbers already used: index 1 is
// male, 2 is female, and 0 is the "unknown" the docs list first. unit.GetSex
// reports one of these as a number, so the world declares them (host_world.cpp)
// rather than letting the API wall mint numbers of its own.
inline constexpr std::array<const char*, 3> kSexNames{"SEX_UNKNOWN", "SEX_MALE", "SEX_FEMALE"};

// How a sex reads when the fixture does not name it. Not a translation table:
// just enough for the documented example, which concatenates the name without
// checking it, to produce a sentence.
[[nodiscard]] QString defaultSexName(int sex);

inline constexpr std::array<const char*, 3> kManaTypeNames{
    "MANA_TYPE_MANA", "MANA_TYPE_ENERGY", "MANA_TYPE_NONE"};
static_assert(reflect::namesCoverEnum<ManaType>(kManaTypeNames), "one name per enumerator");

// The mana type a fixture names, or nothing when the name is not one of them.
[[nodiscard]] std::optional<ManaType> manaTypeFromName(QStringView name);

enum class ZonePvPType : std::uint8_t {
    Astral,
    Arena,
    Contested,
    FreePvP,
    Graveyard,
    GuildBattleground,
    Homeland,
    Sanctuary,
};

// The documented global for each, in enum order. Iterated by the installer that
// declares them, so a new member is a compile-time-visible hole here rather
// than a constant that quietly goes missing.
inline constexpr std::array<const char*, 8> kZonePvPTypeNames{
    "ZONE_TYPE_ASTRAL",   "ZONE_TYPE_ARENA",    "ZONE_TYPE_CONTESTED",
    "ZONE_TYPE_FREE_PVP", "ZONE_TYPE_GRAVEYARD", "ZONE_TYPE_GUILD_BATTLEGROUND",
    "ZONE_TYPE_HOMELAND", "ZONE_TYPE_SANCTUARY"};
static_assert(reflect::namesCoverEnum<ZonePvPType>(kZonePvPTypeNames), "one name per enumerator");

// The zone type a fixture names, or nothing when the name is not one of them.
[[nodiscard]] std::optional<ZonePvPType> zonePvPTypeFromName(QStringView name);

// One effect hanging on a creature, in the shape object.GetBuffInfo and
// object.GetBuffDynamicInfo report it. Buff-watching is the whole point of two
// of the addons in the corpus, and a run with an empty buff list exercises
// their "nothing here" branch and nothing else.
struct FixtureBuff {
    QString description{};
    QString sysName{};   // the internal name addons switch on (sysUIScriptName)
    QString name{};      // what the player reads
    QString imageRef{};  // in-game href of the icon; see FixtureSpell
    bool positive = true;
    // Who put it there, and with what.
    //
    // Four sources and AT MOST ONE of them: the client names the spell, the
    // ability, the buff or the map modifier a buff came from, never two at
    // once, and "or nil" on each of the four is what says so.
    QString producer{};            // the caster, by roster name
    QString producerSpell{};       // SpellId
    QString producerAbility{};     // AbilityId
    QString producerBuff{};        // BuffId
    QString producerMapModifier{}; // MapModifierId
    // "если этот бафф можно снять (прописано в его свойствах)" -- removability
    // is the buff's own property, not the caller's business.
    bool removable = false;
    // Whether the client draws this one on a frame at all. Hidden buffs exist:
    // the engine tags internal bookkeeping auras this way, and
    // object.GetBuffsWithProperties filters on exactly this pair of flags.
    bool needVisualize = true;
    // "interfacePriority: int (ENUM_UIBuffPriority)" -- the rank a frame
    // sorts its icons by. The suffix of the constant ("Low", "High",
    // "Absolute"); empty is "Normal", which the card calls "по умолчанию".
    QString interfacePriority{};
    int stackCount = 1;
    // Milliseconds, in 64 bits like the descriptor's buildTime: a long buff and
    // a hand-written fixture together overflow an int sooner than one expects.
    std::int64_t durationMs = 0;   // 0 = permanent, as the client reports auras
    std::int64_t remainingMs = 0;
    // "groups: table (hash_map<string, true>) - таблица групп бафа". The client
    // tags every buff with the groups its database puts it in, and addons ask
    // by group rather than by name (Universe decides what is "important" and
    // what is food this way, and indexed a nil the moment it was missing).
    // Empty means "in no group", which is a real answer and not a gap.
    QStringList groups{};
    QStringList gainSpells{};
    int stackLimit = 1;
    bool gradual = false;
    std::optional<bool> visualizeDuration{};

    [[nodiscard]] bool showsDuration() const { return visualizeDuration.value_or(durationMs > 0); }
};

// The ENUM_UIBuffPriority_* constant a buff's rank is, by NAME -- the four buff
// events and the buff card both answer it, and read the number from the run's
// own globals. One spelling of "empty is Normal" for all of them.
[[nodiscard]] inline QString buffPriorityConstant(const FixtureBuff& buff) {
    return QStringLiteral("ENUM_UIBuffPriority_") +
           (buff.interfacePriority.isEmpty() ? QStringLiteral("Normal") : buff.interfacePriority);
}

// One creature, in the shape the client's own API reports it (unit.GetClass /
// GetRace / GetSex, object.GetHealthInfo).
// "ENUM_MobWorld_OvertipCustomView_..." -- how hard the client is told to draw
// a creature's overtip. A NUMERIC enum, so the family is declared beside the
// world that reports one of them.
// "ENUM_DiminishingGroup_..." -- the six kinds of control a creature's
// resistance wears down against. Declared here because object.GetDiminishingState
// keys its answer by one of them and nothing in the API's constant list does.
inline constexpr std::array<const char*, 6> kDiminishingGroupNames{
    "ENUM_DiminishingGroup_Slow",   "ENUM_DiminishingGroup_Stun",
    "ENUM_DiminishingGroup_Fear",   "ENUM_DiminishingGroup_Silence",
    "ENUM_DiminishingGroup_Blind",  "ENUM_DiminishingGroup_Disable"};

inline constexpr std::array<const char*, 4> kOvertipCustomViewNames{
    "ENUM_MobWorld_OvertipCustomView_NEVER", "ENUM_MobWorld_OvertipCustomView_DEFAULT",
    "ENUM_MobWorld_OvertipCustomView_IMPORTANT", "ENUM_MobWorld_OvertipCustomView_TARGET"};

// Which qualities a player has unlocked one dress slot for.
//
// "isFullyUnlocked" and the list are two different answers and not one: a fully
// unlocked slot needs no list, and an EMPTY list on a slot that is not fully
// unlocked is the documented "слот недоступен" -- which is why the fixture can
// say both.
struct FixtureSlotUnlock {
    QString slot; // DRESS_SLOT_...
    bool fullyUnlocked = false;
    QStringList qualities; // ITEM_QUALITY_...
};

struct FixturePatron {
    QString name{};
    QString description{};
    int rank = 0;
    int level = 0;
    std::int64_t experience = 0;
    std::int64_t levelExperience = 0;
    std::int64_t nextLevelExperience = 0;
    bool hungry = false;
    bool alwaysActive = false;
    std::optional<std::int64_t> remainingMs{};
    std::optional<std::int64_t> currentRankRemainingMs{};
    int dpsBonus = 0;
    int healBonus = 0;
};

struct FixtureUnit {
    QString name{};
    std::map<RatingArena, FixtureRating> ratings{};
    QString primaryTarget{}; // Initial target of a non-avatar unit, by name.
    int level = 1;
    bool player = true;
    bool dead = false;
    bool inCombat = false;
    // The engine's identifiers, which addons switch on, and the localized
    // labels they show.
    //
    // The class name is one of the documented UPPER-CASE ones (WARRIOR, PRIEST,
    // STALKER, MAGE, ...) because addons key tables by it and a lower-case
    // spelling misses every one of them. Empty means the creature has no class
    // -- a construct, a training dummy -- and unit.GetClass answers nil.
    QString className{};  // "WARRIOR"
    QString classLabel{}; // "Воин"
    // unit.GetClass's "greatName" (the Great class) and "raceClassName": the
    // client's own localized strings, which no data this project holds spells
    // out -- answered when a world names them, absent when it does not.
    QString greatClassLabel{};
    QString raceClassLabel{};
    QString raceSysName{};
    QString creatureRace = QStringLiteral("ENUM_CreatureRace_HUMANOID");
    // 1 male, 2 female -- the engine's SEX_* convention, as reported by
    // unit.GetSex().sex. The SEX_* globals are declared beside this convention
    // (host_world.cpp), because a number reported without its constant is a
    // number no script can compare against.
    int sex = 1;
    // The other two fields unit.GetSex() is documented to carry: the localised
    // name of the sex ("Мужчина") and the race-dependent one ("Каниец"). Both
    // are client strings the emulator cannot derive, so a fixture may name them;
    // empty falls back to a plain rendering of `sex`, because the documented
    // example concatenates both without a nil check and an addon written to the
    // documentation must not die on the emulator.
    QString sexName{};
    QString raceSexName{};
    int health = 100;
    int maxHealth = 100;
    int mana = 0;
    int maxMana = 0;
    // The animal this player is riding, as far as anybody ELSE can see it:
    // mount.GetUnitMountHealth reports two numbers and nothing more. The
    // avatar's own mount is not described here -- it is a real animal in the
    // stable, with a level and stats and a name -- which is the client's own
    // asymmetry: you see your stable, you see other people's mount HP.
    // A limit of zero means this one is on foot.
    int mountHealth = 0;
    int mountHealthLimit = 0;
    // Which pool the second bar is (unit.GetClass().manaType). Mana by default,
    // because that is what most classes carry.
    ManaType manaType = ManaType::Mana;
    // Where the creature stands, and which way it faces. Doubles because
    // GamePosition is one; `dir` is an angle in radians, as avatar.GetDir
    // reports it. Distances between two of these are the only real arithmetic
    // the world does, so unlike most fixture fields these are not decoration.
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    double dir = 0.0;
    // The class as an identifier rather than a name (avatar.GetClassId), the
    // rage a warrior has stored, and whether the PvP flag is up.
    QString classId = QStringLiteral("CharacterClassId_Warrior");
    int rage = 0;
    bool pvpFlag = false;
    // Whether this creature is somebody's pet rather than a character of its
    // own (unit.IsPet), and who follows it: pets, mercenaries, a turret. Nested
    // because "следующие за" is a property of the owner, and a flat list would
    // have to name the owner by something -- and names are not identities.
    bool pet = false;
    // How elite this creature is (unit.GetQuality). Players are always COMMON,
    // as the docs say outright; a boss in a fixture says so here, and addons
    // frame their target differently for one. Named in JSON, reported as the
    // number the docs type it as.
    UnitQuality quality = UnitQuality::Common;
    // How badly wounded (unit.GetRuneWoundsComplexity). Nobody is, by default.
    int woundsComplexity = 0;
    // "количество Воли, от 0 до 100" -- the resource the Great characters
    // spend. Clamped at parse, because the range is documented.
    int will = 0;
    // A veteran rank, if the player has earned one. Empty means none, which is
    // the documented nil rather than a rank called "".
    QString veteranRank{};
    QString veteranRankDescription{};
    // The player's chosen title ("Покоритель Тепа"), and the ones unlocked.
    QString title{};
    QStringList titles{};
    QString banner{};
    QStringList banners{};
    QString portrait{};
    QStringList portraits{};
    QString playerShard{};
    // Whether a mob has been tagged for loot, and by whom. Only meaningful for
    // a mob; a player is never tagged.
    bool tagged = false;
    bool taggedByAvatar = false;
    // "true - юнит агрессивен по отношению к главному игроку".
    bool aggressive = false;
    // "true, если указанный игрок является Великим".
    bool great = false;
    // Standing with this creature's faction (unit.GetReputationLevel). Neutral
    // is where everything starts and where a fixture that says nothing sits.
    QString reputationLevel = QStringLiteral("REPUTATION_LEVEL_NEUTRAL");
    // What an inspection of this player reports. Two numbers rather than a
    // wardrobe: the client derives the rating from the items, but no addon in
    // the corpus dresses anybody -- they read the rating and the soul level and
    // put them on a frame, so those are what a fixture has to be able to say.
    int gearScore = 0;
    int soulLevel = 0;
    // Which faction the creature belongs to (unit.GetFactionId). The system
    // name is the identity -- two creatures naming the same one get the SAME
    // FactionId, which is what a script comparing factions with :IsEqual
    // needs -- and the label is what a player reads. Both default to the
    // League, because the default fixture stands in a League capital.
    QString factionSysName = QStringLiteral("League");
    QString factionName = QStringLiteral("Лига");
    // Stepped away from the keyboard. A real state a raid frame greys a row
    // for -- and the one field whose absence made unit.IsAfk a hard-coded no.
    bool afk = false;
    bool farFromParty = false;
    std::vector<FixtureUnit> followers{};
    std::vector<FixtureBuff> buffs{};

    // Percentages are computed in 64 bits: the numbers come from a hand-written
    // JSON file, and `value * 100` overflows a signed int above ~21 million --
    // a plausible typo, and signed overflow is undefined rather than merely
    // wrong.
    // ---- what a creature IS, beside its numbers ----
    //
    // The guild it belongs to. Only for a unit that is NOT the avatar: the
    // avatar's answer comes from the guild world, so the roster and the guild
    // roster cannot tell two stories about one character.
    QString guildName{};
    int guildRank = 0;
    int guildLevel = 0;
    int guildId = 0;
    // "Класс тренера может отличаться от класса самого персонажа" -- and naming
    // one is what makes unit.IsTrainer true, so there is no second flag.
    QString trainerClass{};     // "WARRIOR"
    QString trainerClassName{}; // what the player reads
    QString trainerManaType{};  // MANA_TYPE_...
    // A gibberling trio's other two names. Both empty means not a trio, which
    // is the documented nil rather than a trio of one.
    QString trioName2{};
    QString trioName3{};
    // The patron: what its level adds to Power, and the zodiac sign it wears
    // (by sysName, out of the same catalogue a rune names).
    int fairyPowerBonus = 0;
    QString fairyZodiacSign{};
    std::optional<FixturePatron> patron{};
    // The mood the player is showing, by emote sysName.
    QString moodEmote{};
    // The class form it is in, as a CharacterFormId.
    QString characterForm{};
    // How the client is told to draw its overtip, and the badge on it.
    QString overtipCustomView{}; // ENUM_MobWorld_OvertipCustomView_...
    QString overtipTexture{};
    // The anti-heal pool. A limit of zero means there is none at all, which is
    // the documented nil -- not a pool that is empty.
    double healAbsorbValue = 0.0;
    double healAbsorbLimit = 0.0;
    double healAbsorbFactor = 0.0;
    // What it is riding, by ship sysName, and which interface map it stands on,
    // by map sysName.
    QString transport{};
    QString zonesMap{};
    // What the client lets a player do with it. `usable` is "in principle"
    // (unit.IsUsable, "только для лута мертвых мобов"); whether it can be used
    // RIGHT NOW is derived from it and from the creature's state.
    bool usable = false;
    bool bossPlate = false;
    bool fatalityDeath = false;
    bool ritualEnabled = false;
    // "может сейчас иметь врагов" -- true for anything that fights. A vendor
    // does not, which is why this is stated rather than assumed of everyone.
    bool canHaveEnemy = false;
    // ItemClass resources usable by this character class, in client list order.
    // Older fixtures without a list impose no class restriction.
    QStringList itemClasses{};
    std::vector<FixtureSlotUnlock> slotUnlocks{};
    // Which of the client's detectors have found this creature, by
    // CLIENT_DETECTOR_* name. Empty means nothing is looking for it, which is
    // what object.IsDetected answers false to.
    // Which RAID_MEMBER_RIGHT_* this member holds. Empty for almost everybody:
    // the rights are the leader's to hand out, and raid.AddRight is how they
    // get handed out.
    QStringList raidRights{};
    QStringList detectors{};
    // How worn its resistance to each kind of control is (0..3), by
    // ENUM_DiminishingGroup_ name.
    std::vector<std::pair<QString, int>> diminishing{};
    // The world secrets it can finish, by the secret's own quest name. NB
    // object.HasWorldSecret and GetWorldSecrets are NOT the same question: a
    // creature can finish a secret the player has not opened yet, and then the
    // list is empty while the flag is true -- so the flag is stated and the
    // list is filtered.
    bool finishesSecrets = false;
    QStringList worldSecrets{};
    // "является ли интерактивный объект астральным юнитом". Stated, because
    // nothing else about a creature says it.
    bool astralUnit = false;

    [[nodiscard]] int healthPercent() const { return percentOf(health, maxHealth); }
    [[nodiscard]] int manaPercent() const { return percentOf(mana, maxMana); }

    void normalizeMana() {
        maxMana = manaType == ManaType::None ? 0 : std::max(0, maxMana);
        mana = std::clamp(mana, 0, maxMana);
    }

    [[nodiscard]] static int percentOf(int value, int limit) {
        constexpr std::int64_t kPercent = 100;
        if (limit <= 0)
            return 0;
        return static_cast<int>(std::int64_t{value} * kPercent / std::int64_t{limit});
    }
};

// One faction's standing, as avatar.GetReputationsList reports an entry.
struct FixtureReputation {
    QString factionId;
    int rep = 0;
    int level = 0;
    int nextLevel = 0;
};

// One alternative currency in the purse: crystals, marks, tokens. A resource,
// so two characters holding the same currency hold the same CurrencyId.
struct FixtureCurrency {
    QString sysName;
    QString name;
    QString description;
    int value = 0;
    // 0 means no ceiling, which the docs spell "maxValue: number or nil".
    int maxValue = 0;
    // Which CurrencyCategoryId it sits under. Empty means a currency the
    // client shows outside every category, which is a real state: the two
    // category readers only ever answer about the ones that have one.
    QString category;
};

// One spell in the book. A resource, so two characters who know it hold the
// same SpellId -- which is what a rotation addon compares.
// How far along a FAMILY spell is. A spell that is not one carries none of
// this, which is exactly the "если данное заклинание действительно семейное"
// branch family.GetSpellInfo answers nil to.
struct FixtureFamilySpell {
    std::int64_t experience = 0;
    int level = 1;
    std::int64_t levelExperience = 0;
    std::int64_t nextLevelExperience = 0;
};

enum class SpellbookPage : std::uint8_t { Normal, Halo, Family, Other };
inline constexpr std::array<const char*, 4> kSpellbookPageNames{"normal", "halo", "family",
                                                                "other"};
static_assert(reflect::namesCoverEnum<SpellbookPage>(kSpellbookPageNames),
              "one name per enumerator");

struct FixtureSpell {
    QStringList linkedTalents{};
    QString sysName;
    QString name;
    QString description;
    int manaCost = 0;
    int prepareDurationMs = 0;
    double range = 0.0;
    double minRange = 0.0;
    double radius = 0.0; // 0 for anything that is not an area spell
    std::int64_t cooldownMs = 0;
    std::int64_t cooldownRemainingMs = 0;
    bool ignoreGlobalCooldown = false;
    bool enabled = true;
    bool autocast = false;
    bool active = false;
    // ---- what the client knows about the spell RESOURCE ----
    //
    // Everything below describes the spell in the game's database rather than
    // the state of this character's copy of it: two characters who know the
    // same spell see all of it identically, which is what makes SpellId a
    // resource in the first place.
    QString imageSysName;
    // The picture itself, as an in-game href
    // ("/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb").
    // A fixture has to NAME it: the client's link from a spell to its icon
    // lives in a binary database nobody has decoded (BaseLocall's pack.bin),
    // and the icons' file names follow the art, not the spell, so neither can
    // be derived. Empty, or no game resources configured, leaves the TextureId
    // without a picture -- the historical behaviour.
    QString imageRef;
    // "launchWhenReady: заклинание посылается в цель сразу после каста" versus
    // one that can be held ready.
    bool launchWhenReady = true;
    // "targetType: SPELL_TYPE_..." and "sysSubElement: ENUM_SubElement_...".
    QString targetType = QStringLiteral("SPELL_TYPE_CURRENT_TARGET");
    QString subElement;
    int level = 1;
    int rank = 1;
    bool helpful = false;
    // "расход маны в процентах от полной" -- a different number from manaCost,
    // which is the flat one.
    double manaCostPercent = 0.0;
    // The groups it belongs to, by ActionGroupId sysName, and the extra line
    // each group adds to its description. Paired by position, like an item's
    // extra descriptions and their ratings.
    QStringList actionGroups;
    QStringList actionGroupDescriptions;
    // "подстановочные значения для описания умения" -- the tags a spell's
    // description text is written around.
    std::vector<std::pair<QString, QString>> descriptionParams;
    // "durationBuff спелла" -- the buff it leaves behind, by sysName. Empty
    // means the spell has none, which HasDurationBuff answers false to.
    QString durationBuff;
    // What it needs before it can be cast: buffs on the caster (with how many
    // stacks), and items in the bag.
    std::vector<std::pair<QString, int>> requiredBuffs;
    QStringList requiredItems;
    // "список условий" on the caster and on the target, as the client words
    // them. Three lists rather than one, because the client shows them in
    // three places and a caller asks for the one it is drawing.
    QStringList casterConditions;
    QStringList casterResources;
    QStringList targetConditions;
    // "AEMark типа AEMarkSector" -- the cone an area spell paints. Zero angle
    // means the spell has no sector at all, which is the documented nil.
    double sectorAngle = 0.0;
    // Present only for a family spell: see FixtureFamilySpell.
    std::optional<FixtureFamilySpell> familyProgress;
    std::optional<SpellbookPage> spellbookPage{};
    QString classVariable{};
    int classDelta = 0;
    QString changeForm{};
    bool needsTarget = false;
};

// One passive ability. A resource, like a spell, and reported apart from the
// spell book on purpose: "список активных умений и заклинаний можно получить,
// используя avatar.GetSpellBook()".
struct FixtureAbility {
    QStringList linkedTalents{};
    QString sysName;
    QString name;
    QString description; // ValuedText
    int level = 1;
    int rank = 1;
    QString sysInfo;
    QString imageSysName;
    QString imageRef; // in-game href of the picture; see FixtureSpell
    // "hasReplacementSpell: boolean - true если есть подменяющее заклинание".
    // Derived from this list rather than stored beside it, because a flag that
    // disagreed with the list would be a record the client cannot send.
    QStringList replacementSpells;
};

// A group of spells, and what casting one out of it is worth.
struct FixtureActionGroup {
    QString sysName;
    QString characterClass; // CharacterClassId
    QStringList spells;
    // "ключ: number (ENUM_InnateStats) ... значение: прибавка к стату" -- keyed
    // by the stat's own number, so the pair travels rather than a list.
    std::vector<std::pair<QString, double>> statBonus;
};

// One context action: what the client offers to do with whatever is under the
// cursor right now.
struct FixtureContextAction {
    QString sysName;
    QString name;
    QString description; // ValuedText
    QString imageSysName;
    QString imageRef; // in-game href of the picture; see FixtureSpell
    QString sysType;  // ENUM_CONTEXT_ACTION_TYPE_...
    int priority = 0;
    bool enabled = true;
    // What it is applied to and what it runs. Each is optional in the card, and
    // each is a different kind of thing: a creature, a spell resource, an item.
    QString subject; // a roster name
    QString spell;
    QString item; // an item sysName
    int cooldownMs = 0;
    int cooldownRemainingMs = 0;
    // "true добавлять контекстные действия маунта" -- whether GetContextActions
    // lists it when the caller asks without the mount's.
    bool fromMount = false;
};

// One channel of the current zone.
struct FixtureChannel {
    double busyness = 0.0;
    // Who of the avatar's party and raid is on it, by roster name.
    QStringList groupMembers;
    QStringList raidMembers;
};

// One psionic contact: which kind, with whom, and for how long.
struct FixturePsionicContact {
    QString type; // PSIONIC_CONTACT_...
    QString subject;
    int durationMs = 0;
    int remainingMs = 0;
};

// One kind of arrow in a Stalker's quiver.
struct FixtureStalkerArrow {
    QString enchantSpell;
    QString shotSpell;
    int count = 0;
    int maxCount = 0;
};

// One of a Stalker's damage barriers.
struct FixtureStalkerBarrier {
    std::int64_t damage = 0;
    std::int64_t resolveTimeMs = 0;
    int internalId = 0;
};

// One group of spells the patron moves, and by how much at each rank.
struct FixtureFairyEntry {
    int rank = 0;
    int immunityTimeMs = 0;
    double durationMod = 1.0;
};

struct FixtureFairyGroup {
    QStringList spells;
    std::vector<FixtureFairyEntry> entries;
};

// "DUMMY_TYPE_..." -- which set of ritual gear is worn. A NUMERIC enum, and the
// bare DUMMY_TYPE the docs list beside the four is the family's own name rather
// than a fifth member.
inline constexpr std::array<const char*, 4> kDummyTypeNames{
    "DUMMY_TYPE_PRIMARY", "DUMMY_TYPE_SECONDARY", "DUMMY_TYPE_TERTIARY",
    "DUMMY_TYPE_QUATERNARY"};

// One slot of the alchemy drum: what was put in it, and how far it has been
// turned since the reaction.
struct FixtureAlchemyDrum {
    QString item; // by item sysName; empty means the slot is still free
    QStringList components;
    int maxCorrectionsPerColumn = -1; // "-1 - не определено"
    int position = 0;
    int correction = 0;
};

// What the current arrangement would make in one result row.
struct FixtureAlchemyMatch {
    int line = 0;
    QString recipe;
    bool perfect = false;
};

// One crafting component, by resource.
struct FixtureComponent {
    QString sysName;
    QString name;
    QString description;
    QString imageSysName;
};

struct FixtureAlchemyRecipe {
    QString sysName{};
    QString name{};
    QString description{};
    QStringList components{}; // ComponentPropertyId in the order of the ideal reaction
    QString result{};         // item sysName in the workshop catalogue
    int score = 0;
};

// The alchemy bench: the skill, the recipes it knows, the drum and the rows.
struct FixtureAlchemy {
    QString skill; // SkillId; empty means the avatar has no alchemy at all
    QStringList recipes;
    int correctionCount = 0;
    int drumsCount = 0;
    int drumSize = 0;
    int perfectBonus = 0;
    int perComponentBonus = 0;
    double unusedRollsBonus = 0.0;
    int defaultResultCount = 0;
    // The three facts about where in the reaction the bench is. Separate flags
    // and not one state, because the card names them separately and an addon
    // gates a different button on each.
    bool active = false;
    bool reactionInited = false;
    bool finished = false;
    // "строка результата (-1, 0, 1)" -- which of the three rows may be used.
    QStringList availableLines;
    std::vector<FixtureAlchemyDrum> drums;
    std::vector<FixtureAlchemyMatch> matches;
    std::vector<FixtureAlchemyRecipe> recipeDetails{};
    std::vector<FixtureComponent> components;
    // Which item hands out the flash of insight for a recipe.
    std::vector<std::pair<QString, QString>> afflatus;
};

// "ENUM_UpgradeChanceBehavior_..." -- what happens when the meta-upgrade's
// chance fires. A TEXT AND NUMERIC enum, which the card says outright, so both
// forms are reported and the family is declared.
inline constexpr std::array<const char*, 2> kUpgradeChanceBehaviorNames{
    "ENUM_UpgradeChanceBehavior_MaximizeImprovement",
    "ENUM_UpgradeChanceBehavior_DoubleImprovement"};

// Each offer consists of one or more parts. Choose a single candidate
// from each part and a replacement for every gem of the chosen candidate.
struct FixtureClassCandidate {
    QString item{};
    bool removed = false;
    std::map<QString, QStringList> enchants{}; // source gem -> alternatives
};
using FixtureClassOffer = std::vector<std::vector<FixtureClassCandidate>>;

struct FixtureClassChange {
    QString item{};
    std::vector<FixtureClassOffer> options{};
};

// The meta-upgrade bench. The four piles are what may go in each slot, by item
// sysName, and nothing else may.
// One universal enhancer, and what it may be spent on.
//
// A pair and not a flag, because itemLib.GetUniversalMetaEnchancerItems asks
// for the LIST: "предметы, которые может улучшить ЭТОТ улучшитель". The stock
// highlight helper walks it and asks enchant.IsEnchant of the first entry.
struct FixtureUniversalEnhancer {
    QString item;
    QStringList targets;
};

struct FixtureMetaUpgrade {
    QStringList sources;
    QStringList enhancers;
    QStringList agents;
    // "агент ... который можно использовать не более, чем одну штуку за раз".
    // A subset of `agents`, because a single-use agent is still an agent.
    QStringList singleAgents;
    std::vector<FixtureUniversalEnhancer> universalEnhancers;
    QStringList duplicators;
    QStringList convertors;
    int costPerAgent = 0;
    double upgradeChance = 0.0;
    QString chanceBehavior;
    // "sysUpgradeVector: int (enum META_UPGRADE_...) - что улучшается", and the
    // card puts no "or nil" on it: a prediction that cannot say what it would
    // improve is not a prediction. The three the docs name are META_UPGRADE_
    // ITEM / LEVEL / QUALITY, and which one a bench does is a property of the
    // bench, so it is written down rather than assumed.
    QString upgradeVector = QStringLiteral("META_UPGRADE_QUALITY");
};

// "Таблица рангов бафа. Ключ - номер ранга, значение - ресурс бафа" -- and
// "если у бафа нет рангов, то считается бафом 1 ранга", so a buff nobody wrote
// a chain for still answers a chain of one.
struct FixtureBuffRanks {
    QString sysName;
    QStringList ranks; // rank 1 first
};

// The invitation the avatar is holding, if any.
//
// One record for the group and one for the raid, because the two are separate
// invitations in the client and a player can hold both at once. An empty name
// means there is none, which is what makes group.Accept "ошибка" -- and what
// GetInviteInfo reports as `invited = false` with two empty strings rather than
// with nothing at all.
struct FixturePartyInvite {
    QString inviterName;
    QString inviterShard;
};

// Raid placement can change before the server's roster update is delivered.
struct FixtureRaidTiming {
    std::int64_t applyDelayMs = 0;
    std::int64_t notifyDelayMs = 0;
    bool dropNotification = false;
};

enum class GoalLevel : std::uint8_t { Goal, Stage };

// One of the avatar's Allods goals, and the sub-goals under it.
//
// One record for both levels, because the card gives them the same three
// fields: a goal and a stage differ only in that a stage has no stages of its
// own. Nesting one deep and no further is what the docs describe.
struct FixtureGoal {
    QString sysName;
    QString title{};
    QString description{};
    QString shortDescription{};
    // Fixtures can specify the result of the client's display predicates.
    // Without a result, the loading screen shows active goals.
    std::optional<bool> showOnLoadingScreen{};
    // "1 - активна, 2 - выполнена". Named rather than numbered in the fixture.
    bool done = false;
    // "локатор для автобега" -- which interface map and where on it. Empty map
    // means the goal has no locator, which is the documented nil.
    QString zonesMap;
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    std::vector<FixtureGoal> stages;
};

// One office of the credits roll, and the groups and people under it.
//
// Three levels, as the card describes them, and each level is a list: an
// office has groups, a group has people. Flattening any of it would lose the
// headings the roll is drawn around.
struct FixtureCreditsItem {
    QString name;
    QString type;
    QString special;
};

struct FixtureCreditsGroup {
    QString header;
    QString subHeader;
    std::vector<FixtureCreditsItem> items;
};

struct FixtureCreditsOffice {
    QString info;
    std::vector<FixtureCreditsGroup> groups;
};

// One step of the first-payment offer: pay this much, get that many crystals
// and these things.
struct FixturePaymentBonus {
    int minPayment = 0;
    int bonus = 0;
    QString backgroundSysName;
    QStringList items; // by item sysName
};

// One command the chat line completes to.
struct FixtureSlashCommand {
    QString alias;
    QString sysId;
};

struct FixtureZone {
    QString zoneName;
    QString subZoneName;
    // The names the CLIENT knows a place by, as opposed to the ones a player
    // reads. An addon that has anything to do in one zone and not another gates
    // on these -- ModernBossMod picks which boss module to arm from the zones
    // map's sysName, falling back to sysZoneName -- so a fixture without them
    // is a world an addon cannot recognise, whatever its label says.
    QString sysZoneName;
    QString sysSubZoneName;
    QString allodName;
    QString mapSysName; // cartographer.GetZonesMapInfo( ... ).sysName
    QString mapName;
    // "таблица, со значениями true по индексам имеющихся строковых аттрибутов":
    // what the zone's resources say about it ("Goblinoball"), collected from the
    // zone and its parents. A list here, a set of keys in Lua.
    QStringList zoneAttributes;
    // Which PvP rules the zone runs under. A sanctuary by default, because the
    // default fixture stands in a capital's market square and because it is the
    // answer that turns nothing on: an addon that hides its PvP panel outside
    // contested ground should hide it in the default world.
    ZonePvPType zonePvPType = ZonePvPType::Sanctuary;
    // What kind of ground the zone is drawn on (cartographer.GetCurrentMapInfo).
    // A capital's market square is terrain and not an astral island, which is
    // the answer that turns nothing on -- and an addon that only works over the
    // Astral (DOLog gates its whole item log on isAstralIsland) needs a fixture
    // that can say otherwise.
    bool mapIsTerrain = true;
    bool mapIsAstralIsland = false;
    bool mapIsStartInstance = false;
    // The side of the map in metres, as the docs measure it.
    double mapSize = 1000.0;
    QString mapDescription;
};

struct RespawnPoint {
    double x{};
    double y{};
    double z{};
};

struct WorldFixture : FixtureZone {
    QString localization = QStringLiteral("ru");
    std::optional<RespawnPoint> respawnPoint;
    FixtureUnit avatar;
    std::optional<FixtureUnit> target;
    // The avatar's party. In a raid the avatar's own subgroup takes this role
    // instead -- the client has no third state where a raider is in a party
    // that is not one of the raid's groups -- so a fixture that fills `raid`
    // says nothing here and `group.GetMembers` answers from raid[0].
    std::vector<FixtureUnit> group;
    // The raid, as the client reports it: a list of groups, each a list of
    // players, the avatar's own first. Empty means the avatar is not in one.
    std::vector<std::vector<FixtureUnit>> raid;
    // Everything else standing nearby: the boss, its adds, a training dummy.
    // They are what avatar.GetUnitList walks and what a fight happens to.
    std::vector<FixtureUnit> mobs;

    // The avatar's progression, which only the avatar has. Fields named as the
    // docs name them, because they are what the addon reads back.
    std::int64_t currentExp = 0;
    std::int64_t currentLevelExp = 0;
    std::int64_t nextLevelExp = 0;
    std::int64_t extraExp = 0;
    std::int64_t extraExpCap = 0;
    // "bonus: number (float) - множитель получаемого опыта (1.0 - опыт по
    // умолчанию)" -- so 1, not 0, for a world that says nothing.
    double expBonus = 1.0;
    std::int64_t pvpExp = 0;
    std::int64_t soulExperience = 0;
    // The stable, its animals and their skins. Absent by default: a character
    // who never bought one has none, and mount.IsStableExist says so.
    FixtureStable stable;
    // The guild, its members and their ranks. Absent by default: a character
    // who never joined one has none, and guild.IsExist says so.
    FixtureGuild guildRoster;
    // The quest book. Empty by default: a fresh character has taken none, and
    // avatar.GetQuestBook says so with an empty list.
    std::vector<FixtureQuest> quests;
    // Unspent points from levelling, which a character sheet offers to place.
    // avatar.GetFreeStatPointsToDistribute reports what is left after whatever
    // the run has earmarked.
    int freeStatPoints = 0;
    std::vector<FixtureCurrency> currencies;
    std::vector<FixtureSpell> spells;
    int pvpKills = 0;
    // The hangar, its ships and where they are flying. Absent by default: a
    // character who never bought a ship has no hangar to open.
    FixtureHangar hangar;
    // The friend and ignore lists. Empty by default, which is what a fresh
    // character has -- and the branch an addon draws for "nobody yet".
    std::vector<FixtureSocialEntry> friends;
    std::vector<FixtureSocialEntry> ignored;
    // The four small per-character services. All empty by default: a fresh
    // character has no letters, and the client's default bindings are its own
    // rather than something a fixture has to spell out.
    // The five browsable catalogues. Empty by default for the same reason as
    // the rest: a fresh character has bid on nothing, kept no outfits, earned
    // no medals and posted nothing.
    std::vector<FixtureAuctionLot> lots;
    int auctionPropertiesFailures = 0;
    std::vector<FixtureCheckroomCategory> wardrobe;
    std::vector<FixtureMedal> medals;
    std::vector<FixtureTutorial> tutorials;
    std::vector<FixtureTutorialCategory> tutorialCategories;
    std::vector<FixtureBulletinSection> boardSections;
    std::vector<FixtureBulletinPost> boardPosts;
    // The board's rules, which no documented call can change: how many posts a
    // character may keep in one section, what a paid one costs, and whether an
    // operation is running right now. See CatalogueWorld::BoardRules.
    int boardPostLimit = 0;
    QString boardPostCurrency;
    int boardPostPrice = 0;
    bool boardOperation = false;
    // The workshop. The dice mini-game's board is described by numbers rather
    // than by a list, because they are the RULES of the game -- a fixture that
    // could disagree with itself about how many dice a slot has would be
    // describing a different one. Crafting mode is on exactly when there are
    // dice recipes: a character who has never opened the workshop has none.
    // Which dress slot the player is configuring at the workbench, by name, or
    // empty for nobody at one. Nothing in the documented library opens a
    // customization session -- the client does when the player walks up -- so a
    // fixture is the only thing that can put a run inside one.
    QString customizingSlot;
    // Character creation, the alternate bodies and the soul graph. The graph is
    // DATA rather than a formula because GetTalentGraph reports coordinates: a
    // panel draws it, and made-up positions would draw a different tree in
    // every run.
    std::vector<FixtureChargenFaction> chargenFactions;
    std::vector<FixtureRemort> remorts;
    std::vector<FixtureSoulNode> soulNodes;
    std::vector<FixtureSoulEdge> soulEdges;
    std::vector<int> selectedSoulTalents;
    std::map<QString, int> chargenVariationCounts;
    int chargenGrowthCount = 1;
    int soulGraphVersion = 1;
    int soulMaxLevel = 0;
    int soulMinLevel = 0;
    std::int64_t soulRerollPrice = 0;
    std::vector<FixtureForgeRecipe> forgeRecipes;
    std::vector<FixtureDiceRecipe> diceRecipes;
    QStringList forgeTierOrder;
    std::vector<int> diceValues;
    QString craftSkill{};
    QString craftTool{};
    QString alchemyTool{};
    std::vector<FixtureItem> craftSamples{};
    int craftQualification = 0;
    int diceSlots = 0;
    int diceRerolls = 0;
    int maxLockedDices = 0;
    int maxRecipeLevel = 0;
    // The map catalogue: the blocks, the interface maps under them, the marker
    // types and modifiers they are painted with, the calls for help planted on
    // them and what is being followed through the zone. Empty by default only
    // in the sense that a fixture may leave it out -- the shipped one describes
    // a real catalogue, because eight addons of the corpus read it on their
    // first frame to work out what language the client speaks.
    std::vector<FixtureMapBlock> mapBlocks;
    std::vector<FixtureZonesMap> zonesMaps;
    std::vector<FixtureMapMarker> mapMarkers;
    std::vector<FixtureMapModifier> mapModifiers;
    std::vector<FixtureSos> sosObjects;
    std::vector<FixtureTrack> tracks;
    // The settings screen, FLATTENED: three lists of collections that point at
    // their children by index, and the options themselves. The fixture writes it
    // nested, because that is how a settings screen reads; the parser flattens
    // it, because that is what makes an id one index rather than a path.
    std::vector<FixtureOptionCollection> optionPages;
    std::vector<FixtureOptionCollection> optionGroups;
    std::vector<FixtureOptionCollection> optionBlocks;
    std::vector<FixtureOption> options;
    // The calendar, the Order and mentorship. Three domains that arrive from the
    // server rather than from the world around the avatar, which is why they are
    // lists a fixture writes rather than state a run derives.
    std::vector<FixtureRuleEvent> ruleEvents;
    std::vector<FixtureWishmaster> wishmasters;
    std::vector<FixtureBillingBonus> billingBonuses;
    std::vector<FixtureOrder> orders;
    std::vector<FixtureOrderBonus> orderBonuses;
    std::vector<FixtureOrderSection> orderPrestige;
    std::vector<FixtureOrderSection> orderRating;
    // Which order the avatar is in, by ORDINAL -- the client identifies them
    // that way and SetMainPlayerOrder takes the same number back.
    std::optional<int> joinedOrder;
    int orderVoteWeight = 0;
    int orderMaxVotes = 0;
    int orderBonusDurationDays = 0;
    int orderScore = 0;
    int orderTopPosition = 0;
    QString orderActiveBonus;
    QString orderTrainingEvent;
    QString orderRatingEvent;
    std::vector<int> orderSeasonStart;
    // How the player's own characters look, and what the hairdresser charges to
    // change it. Keyed by the scene role, because that is what the client's own
    // record is keyed by (primary, trio2, trio3, pet).
    std::map<SceneRole, FixtureAppearance> appearance;
    int appearancePetIndex = 0;
    FixtureChangeRoomCosts changeRoomCosts;
    // Where a queue has sent the avatar: the control points of a battleground,
    // the Domination objectives, the procedural dungeon's scenarios and goals,
    // the personal adventures on offer, and the Dominion's ladder.
    std::vector<FixtureCheckpoint> checkpoints;
    std::vector<FixtureDominationObjective> dominationObjectives;
    std::vector<FixtureDungeonScenario> dungeonScenarios;
    std::vector<FixtureDungeonGoal> dungeonGoals;
    std::vector<FixtureAdventure> adventures;
    std::vector<FixtureWarGuild> warGuilds;
    std::vector<FixtureWarCombat> warCombats;
    std::vector<FixtureWarStake> warStakes;
    QString avatarBattleMark;
    QString warQueueEvent;
    QString warQueueTarget;
    bool warQueueRaid = false;
    int adventureTimeoutMs = 0;
    int adventureRemainingMs = 0;
    bool adventureActive = false;
    bool inProceduralDungeon = false;
    // The Dominion's own numbers, which mwar.GetCommonInfo reports as one record.
    int warServiceIncreaseMax = 0;
    int warServiceExchangeCost = 0;
    int warRegionProgressIncome = 0;
    int warMapProgressCap = 0;
    int warMaxInitialSectors = 0;
    double warServiceIncomeIncrease = 0.0;
    double warServiceCostIncrease = 0.0;
    double warServiceExchangeFactor = 0.0;
    double warMinEffectiveness = 0.0;
    QString warServiceResource;
    QString warPvpResource;
    QString warPveResource;
    QString warRaidEvent;
    QString warGroupEvent;
    // The queues: the instanced events, the LFG destinations, and where the
    // avatar stands among them. The battle is described whole, because an addon
    // that draws a scoreboard reads all of it at once.
    std::vector<FixtureInstancedEvent> instancedEvents;
    std::vector<FixtureLfgDestination> lfgDestinations;
    FixtureBattleProgress battleProgress;
    QString currentBattle;      // sysName of the event the avatar is in
    QString currentDestination; // sysName of the destination being searched for
    QStringList joinedQueues;   // sysNames of the events queued for
    QStringList lfgRoles;       // ENUM_LFGRole_... the avatar signed up as
    std::map<QString, std::vector<int>> lfgRoleBuilds;
    std::map<QString, std::vector<QStringList>> lfgRoleRequiredSpells;
    std::vector<FixtureRatingSeason> ratingSeasons;
    QString ratingUrl;
    QString matchMakingFailCause = QStringLiteral("ENUM_ActionFailCause_NoFail");
    bool canUseMatchMaking = true;
    bool lfgAvailable = true;
    std::vector<FixtureMentorPlayer> mentorPlayers;
    FixtureMentorCooldowns mentorCooldowns;
    FixtureMentorCooldowns mentorPredictedCooldowns;
    QString mentorMessage;
    bool mentorFlag = false;
    bool apprenticeFlag = false;
    bool canBeMentor = false;
    bool canBeApprentice = false;
    std::optional<std::size_t> avatarAsMentor;
    std::optional<std::size_t> avatarAsApprentice;
    std::vector<FixtureMail> mail;
    std::vector<FixtureBindSection> bindings;
    std::vector<FixtureEmote> emotes;
    std::vector<FixtureAction> actions;
    // Whether the avatar carries a hearth stone, which avatar.HasHearthStone
    // reports and every teleport addon checks before offering to use it.
    bool hasHearthStone = true;
    // What avatar.GetMoney reports, in the smallest coin. int64 because the
    // docs type it that way and a rich character overflows 32 bits.
    std::int64_t money = 0;
    std::vector<FixtureReputation> reputations;
    // Thresholds by REPUTATION_LEVEL_* belong to a realm and are independent
    // of the current standings with individual factions.
    std::map<QString, int> reputationThresholds{};

    // What the client answers for things the emulator has no simulation
    // behind: the frame rate it reports, and the server clock a script counts
    // deltas from. The clock is a starting point only -- the run's own virtual
    // milliseconds are added to it, so an addon that measures elapsed time
    // measures the emulator's clock and not the host's.
    double fps = 60.0;
    std::int64_t epochMs = 0;

    // Inspecting another player is allowed by default (it is in the open world,
    // and ModernUI's Inspect.lua hides its whole panel when it is not).
    bool inspectAllowed = true;
    // ContextPlayerTrade has five plates on each side in client build 630.
    static constexpr int kExchangeSlots = 5;
    bool inExchange = false; // legacy fixture starts with an open table
    std::map<int, QString> exchangeItems{}; // avatar's starting bag stacks by sysName
    QString exchangePartner{};
    bool exchangeIncoming = false;
    bool exchangeAutoAccept = true;
    std::int64_t exchangePartnerMoney = 0;
    std::map<int, FixtureItem> exchangePartnerItems{};
    // Whether this shard charges a subscription. False by default: the
    // free-to-play shard is the one an addon is written against.
    bool payToPlayShard = false;
    // Whether this run has sound. TRUE by default, and that default is the
    // whole reason this field exists: the client documents a silent mode in
    // which "API связанные со звуком (кроме данной) могут иметь неожиданное
    // поведение (возврат nil без выполнения действий)", so a run that always
    // said no would leave every addon's sound path untried while looking like
    // an honest answer. On by default exercises the path; a fixture that says
    // false gets the other branch, which an addon also has to survive.
    // "Состояние является константным в рамках одного запуска игры" -- a
    // fixture is exactly a run's worth of constants, which is why it lives here
    // and not among the settings a script can move.
    bool soundEnabled = true;
    // What this shard is called. One world, one shard: everybody in a fixture
    // answers the same name, which is what a roster shows for locals -- the
    // name only becomes interesting next to somebody from another one.
    QString shardName = QStringLiteral("Тенсес");
    // How many character scenes the client will render portraits into. Seven in
    // the live client, which is what ModernUI's Portrait.lua assumes.
    int maxCharacterScenes = 7;
    // How long a ready check runs before the server ends it. The docs describe
    // the countdown but never say what it starts at; half a minute is the
    // client's feel, and a fixture can shorten it to test the timeout without
    // stepping half a minute of virtual time.
    std::int64_t readyCheckWindowMs = 30'000;
    // Whether the avatar is in a guild, and what it is called. False by
    // default and consistent with itself: no guild means no name and no
    // emblem, which is exactly what the client answers for a guildless
    // character -- a state, not a missing subsystem.
    // The old, flat spelling of "this character is in a guild called X". Kept
    // as a shorthand rather than removed: a fixture that says only this much
    // still describes a guild, and fromJson turns it into a one-member roster.
    bool inGuild = false;
    QString guildName;
    // Whether this shard runs the currency-exchange service. A shard without
    // it is a real shard, and it is the branch an addon guards its button with.
    bool currencyExchangeActive = false;
    // "строка длиной 32 символа... в верхнем регистре" -- the account's private
    // id. Addons key per-account settings by it, so it has to be stable within
    // a run and settable by a fixture that wants to test two accounts.
    QString accountUniqueId = QStringLiteral("5C976713F32D4D60B51F5281E35CBA6B");

    // What the avatar carries and what it wears. Containers a fixture never
    // mentions have no size and no contents, which is the honest answer for a
    // bank nobody has walked up to: the client answers the same for a container
    // the server has not sent.
    // ---- the talent builds, the class changer and the two benches ----
    //
    // "Может быть больше числа ДОСТУПНЫХ специализаций в случае если их число
    // когда-либо было временно увеличено" -- so the two counts are separate
    // facts and the first can exceed the second.
    int buildsCount = 3;
    int buildsUnlocked = 2;
    int activeBuild = 0;
    [[nodiscard]] bool canActivateBuild(int build) const {
        return build >= 0 && build < buildsCount && build < buildsUnlocked &&
               build < ServiceWorld::kStoredBuilds;
    }
    int viewedBuild = 0;
    int viewedFreeRubyPoints = 0;
    int viewedFreeStatPoints = 0;
    int viewedFreeTalentPoints = 0;
    QString ritualPreset = QStringLiteral("DUMMY_TYPE_PRIMARY");
    // The name and the icon of each talent FIELD, numbered from 1.
    std::vector<std::pair<QString, QString>> fieldTalentNames;
    // The class change, if one is under way at all.
    QString classChangerTo; // CharacterClassId; empty means no change is running
    QString freeClassChangeSpell;
    std::vector<FixtureClassChange> classChanges;
    FixtureMetaUpgrade metaUpgrade;
    FixtureAlchemy alchemy;
    // ---- the pet, and the machinery one class each runs on ----
    //
    // Every one of these is "nil unless the avatar is that class", and the
    // fixture is what decides: a Druid has command points, a Necromancer a
    // blood pool, a Stalker a quiver. A world that answered all of them at once
    // would be describing a character the game cannot make.
    QStringList petSpells;   // switchable spells, by resource name
    int petActiveSpell = -1; // "-1 в случае ошибки", and no pet is an error
    QString petAggroMode = QStringLiteral("PET_AGGRO_DEFENSIVE");
    QString petMoveMode = QStringLiteral("PET_MOVE_FOLLOW");
    bool petInCombat = false;
    QStringList engineerPetCommands;
    // A range with a current value in it, which three class mechanics share.
    // Present only when the fixture writes a maximum: a pool with no ceiling is
    // a pool the class does not have.
    int druidCommandPoints = 0;
    int druidCommandPointsMax = 0;
    int necromancerBloodPool = 0;
    int necromancerBloodPoolMax = 0;
    // The Stalker's quiver and its barriers.
    std::vector<FixtureStalkerArrow> stalkerArrows;
    std::vector<FixtureStalkerBarrier> stalkerBarriers;
    std::vector<FixtureStalkerBarrier> paladinBarriers{};
    QStringList formSpells{};
    int stalkerDamagePoolMs = 0;
    // The spark: what it costs to call early, and how long it takes on its own.
    int sparkCost = 0;
    int sparkReturnDelayMs = 0;
    // The patron's own machinery: a description and the spell groups it moves.
    QString fairyDescription;
    std::vector<FixtureFairyGroup> fairyGroups;
    // How close "melee range" is, in metres. Squared against the distance the
    // roster's own positions give, so nothing here can disagree with where the
    // creatures actually stand.
    double meleeRange = 5.0;
    // Whether the avatar is riding behind somebody rather than driving.
    bool passenger = false;
    int barriersDelayMs = 0;
    // The designer-written conditions an addon asks about by ALIAS.
    std::vector<std::pair<QString, bool>> conditions;
    // The instance's own clock. An empty cause is an instance nobody is being
    // thrown out of, which is the documented nil.
    QString instanceKickCause;
    int instanceKickDurationMs = 0;
    int instanceKickRemainingMs = 0;
    // What the client's detectors have found, by roster name.
    QStringList detectedObjects;
    // Which device of the ship in the sky the avatar is at, and what its
    // navigator is zoomed in on.
    int activeUsableDevice = -1;
    QString observedTransport;
    QString observedAstralUnit;
    // What the ship's navigator is WATCHING, by the name of a ship or an astral
    // unit. A different fact from the two above, which are what its camera is
    // zoomed on: "влияет только на камеру, не затрагивая цель".
    QString navigatorTarget;
    // The chests the navigator's visor can make out in the hold of whatever it
    // is looking at, by name. Empty is the documented nil rather than an empty
    // list.
    QStringList navigatorTargetChests;
    // "преследуется ли корабль главного игрока" -- and nil when the ship has no
    // way of telling, which is a third answer and not a false.
    std::optional<bool> shipFollowed;
    // The invitations other players sent, and the world secrets. Both live
    // beside the book rather than in it: an invitation is not a quest, and a
    // secret is the book a whole LINE of quests is written in.
    std::vector<FixtureQuestShare> questShares;
    std::vector<FixtureSecret> secrets;
    // The passive abilities, the spell groups, the context actions, the zone's
    // channels and the mystic's own machinery. All part of what the avatar can
    // DO, which is why they sit beside the spell book rather than in the sheet.
    std::vector<FixtureAbility> abilities;
    std::vector<FixtureActionGroup> actionGroups;
    std::vector<FixtureContextAction> contextActions;
    std::vector<FixtureChannel> channels;
    int currentChannel = 0;
    std::vector<FixturePsionicContact> psionicContacts;
    QStringList psionicOrders;
    bool hasPsionicChannel = false;
    // "duration ... если нет текущего - прогнозируемая следующего" -- so the
    // duration is always there and only the remainder says whether one is
    // running.
    int globalCooldownMs = 1500;
    int globalCooldownRemainingMs = 0;
    // The spells the avatar's own machinery reports for its own acts.
    QString hearthStoneSpell;
    QString buildSwitchSpell;
    // Seed layouts of this avatar's class. A data label marks an explicitly
    // stored layout even when no slots are occupied.
    std::vector<FixturePanel> actionPanels;
    // What each inventory pocket accepts, by item class. Entry N is the class
    // pocket N takes -- "в определенный карман можно класть только определенные
    // предметы" -- and an item of no listed class belongs in the base bag.
    QStringList pocketItemClasses;
    // The minimum level each DRESS_SLOT_* becomes available at, in the family's
    // order. A short list is a character whose later slots are all open from
    // the start, which is what a fresh one has.
    std::vector<int> dressSlotLevels;
    // What is lying in the loot bag right now.
    FixtureLootBag loot;
    // The rolls in flight and the astral variants. Read from the SAME "loot"
    // object a fixture writes -- one place for everything about loot is what a
    // fixture author expects -- but a struct of its own, because none of it is
    // in the bag on the floor.
    FixtureLootRolls lootRolls;
    // The character sheet: the stats, the skills, the unlocks and the rates.
    FixtureSheet sheet;
    // The NPCs: what each interactive object offers, what it says, what it
    // sells and where it can send the avatar.
    FixtureNpc npc;
    // The premium track, the polls, the wheels of loot and the lottery. One
    // field because they are one thing: what the ACCOUNT knows, as opposed to
    // what the mission does.
    FixtureAccount account;
    // One slash command the chat line can complete to. "alias: WString -
    // (локализованный) алиас команды, sysId: string - системный идентификатор".
    // A fixture writes them because the client's own list comes from its
    // resources, and an addon that offers completion is tested against it.
    std::vector<FixtureSlashCommand> slashCommands;
    // "величина поворота (yaw) камеры в радианах" -- the camera does not move
    // in a run, so an addon that turns a compass by it is tested by changing
    // this.
    double cameraDirection = 0.0;
    // The way out for a character that is stuck, by spell resource name; empty
    // when there is none to offer.
    QString unstuckSpell;
    // The shard's weaker faction and what it is paid for being one. Empty means
    // a shard with no imbalance to report.
    QString weakFaction;
    double weakFactionExperienceFactor = 1.0;
    std::vector<FixtureContainer> containers;
    // The powered-weapon container's catalogue. Not one of the containers
    // above: nothing in it is owned, and the library that reports it answers
    // nil for everything while the avatar is outside a mission.
    FixturePoweredWeapons poweredWeapons;
    std::vector<FixtureEquipment> equipment;
    // The two game-wide item catalogues: what an item can be filed under, and
    // every set bonus that exists. Beside the containers rather than inside
    // them, because neither belongs to the avatar -- an empty bag does not make
    // the categories go away.
    std::vector<FixtureItemCategory> itemCategories;
    std::vector<FixtureSetBonus> setBonuses;
    // The zodiac signs a rune can carry. Game-wide for the same reason: the
    // same sign belongs to every rune that names it.
    std::vector<FixtureZodiacSign> zodiacSigns;
    // The rank chains buffs come in. Game-wide, because a rank chain belongs to
    // the buff RESOURCE and not to whoever happens to be carrying one.
    std::vector<FixtureBuffRanks> buffRanks;
    // Who leads the group and who leads the raid, by roster name. Empty means
    // the avatar, which is what a fixture with no word on it describes.
    QString groupLeader;
    QString raidLeader;
    FixtureRaidTiming raidTiming{};
    // "Такой рейд нельзя распускать и из него нельзя исключать" -- whether the
    // matchmaker put the party together rather than a player.
    bool groupAutomatic = false;
    bool raidAutomatic = false;
    FixturePartyInvite groupInvite;
    FixturePartyInvite raidInvite;
    // Whether the avatar is standing at a postbox's owner. "Только в этом
    // режиме можно открыть почтовый ящик", so this is what turns the whole
    // library on -- and a fixture with letters in the box but nobody standing
    // at one is a real state an addon has to draw.
    bool atMailBox = false;
    // The client's own config file, as script_var lines. Values travel as
    // STRINGS and are typed by what they look like, because that is what the
    // file holds: "поддерживаются типы boolean, number, string".
    std::vector<std::pair<QString, QString>> scriptCfgVars;
    std::vector<FixtureGoal> allodsGoals;
    std::vector<FixtureCreditsOffice> credits;
    std::vector<FixturePaymentBonus> paymentBonuses;
    // The spell social.GetTeleportSpell hands out. "Запускать его нельзя, можно
    // проверять кулдаун" -- so it is a resource and nothing else.
    QString bestFriendTeleportSpell;
    // "maxActiveRolls: максимальное количество активных заявок" of the
    // come-back-to-the-game invitations.
    int revivalMaxActiveRolls = 3;

    // The talent grids and what has been spent on them. Cells the fixture does
    // not name still exist -- see world_progress.h for why a documented range
    // has no holes in it.
    FixtureTalents talents;

    // The warrior's two class pools, which only a warrior avatar has. Zero
    // limit means the damage pool is not active, which is what the docs' "если
    // они есть и активны" asks about -- and then GetWarriorDamagePoolInfo
    // answers nil rather than a pool of nothing.
    int warriorCombatAdvantage = 0;
    std::int64_t warriorDamagePool = 0;
    std::int64_t warriorDamagePoolLimit = 0;

    // Parses a fixture file. Unknown keys are ignored (a fixture written for a
    // later version still loads) and missing ones keep their defaults, so the
    // smallest useful fixture is `{"avatar": {"name": "..."}}`.
    [[nodiscard]] static std::expected<WorldFixture, QString> fromJson(const QByteArray& json);

    // The fixture shipped with the editor (:/emu/world_default.json), parsed
    // once per process.
    [[nodiscard]] static const WorldFixture& builtin();
};

} // namespace aoui::emu
