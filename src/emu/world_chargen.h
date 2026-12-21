#pragma once

// The character-creation scene, and the alternate characters it makes.
//
// remortCreation is a 3D scene the client drives, and this emulator has no
// renderer -- but almost none of the library is about DRAWING. It is about
// state a panel reads back: which zoom the camera is at, which figures stand on
// the scene, how each is turned and scaled, which template was picked. All of
// that is answerable, and answering it is what separates these thirty writers
// from thirty no-ops wearing writers' names.
//
// What is genuinely absent is the picture. SetScene records the name of a scene
// nothing paints; SetCameraPath records a route nothing walks. Both still keep
// what they were given, because an addon reads them back.

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>

#include "reflect/enum_count.h"

// NOT world_ids.h: that header reaches world_roster.h and so back to
// world_fixture.h, which includes this one. SceneRole is declared there and
// only NAMED here, which a fixed underlying type makes legal.
namespace aoui::emu {
enum class SceneRole : std::uint8_t;

// Who stands in the character scene: the primary figure with its pet, or the
// same plus the two companions a trio template asks for.
enum class SceneCast : std::uint8_t { Single, Trio };
}

namespace aoui::emu {

// CHARGEN_EQUIP_TYPE_..., the two the card names.
enum class ChargenEquipType : std::uint8_t { None, HighLevel };
enum class RemortVisibility : std::uint8_t { Named, Anonymous };

inline constexpr std::array<const char*, 2> kChargenEquipTypeNames{
    "CHARGEN_EQUIP_TYPE_NONE", "CHARGEN_EQUIP_TYPE_HIGH_LEVEL"};
static_assert(reflect::namesCoverEnum<ChargenEquipType>(kChargenEquipTypeNames), "one name per enumerator");

// Where the camera is. Three states rather than a boolean pair, because
// IsZoomOnFace and IsZoomOnFar are two questions about one thing and a pair of
// bools could answer true to both.
enum class ChargenZoom : std::uint8_t { Far, Middle, Face };

// One race+class pair a faction offers. Flattened rather than nested because
// GetAvatarTemplatesRaceClassInfo asks by (faction, race, class) index and a
// tree would make that three lookups to answer one question.
struct FixtureRaceClass {
    QString name;
    QString description;
    QString sysName;
    QString classId; // CharacterClassId resource
};

struct FixtureChargenRace {
    QString name;
    QString sysName;
    // "true, если персонаж представляет собой троицу (например, гибберлинги)".
    // A property of the RACE, which is why it is here and not on the scene: it
    // decides how many figures a template puts on one.
    bool trio = false;
    bool pet = false; // whether this race brings a customizable companion
    std::vector<FixtureRaceClass> classes;
};

struct FixtureChargenFaction {
    QString name;
    QString sysName;
    std::vector<FixtureChargenRace> races;
};

// One alternate character the account holds, as remort.GetRemortsList reports.
struct FixtureRemort {
    QString name;
    std::int64_t avatarServerId = 0;
    int level = 1;
    QString sysClassName;
    QString sysRaceName;
    bool active = false;  // the one being played
    bool primary = false; // the account's main
    // "имя основного персонажа игрока, если игрок является неанонимным
    // альтернативным персонажем" -- so an anonymous alt has an empty one, and
    // GetMainName answers nil rather than a name it was told to hide.
    bool anonymous = false;
};

// One node of the soul talent graph. The graph is data rather than a formula
// because GetTalentGraph reports coordinates: a panel draws it, and made-up
// positions would draw a different tree every run.
struct FixtureSoulNode {
    int id = 0;
    int x = 0;
    int y = 0;
    bool start = false;
    QString quality = QStringLiteral("ITEM_QUALITY_COMMON");
    QString socketSysName; // empty = no gem socket
    int gemSlot = 0;       // numeric ENUM_GemSlot from the fixture
};

struct FixtureSoulEdge {
    int first = 0;
    int second = 0;
};

// How one character of the player's own party LOOKS: the variation indexes the
// hairdresser edits, and the name and sex they belong to. The client reports the
// same record for the primary character, the two trio companions and the pet.
struct FixtureAppearance {
    QString name;
    int sex = 1; // SEX_..., as unit.GetSex reports it
    // Keyed by the card's own names (skin, skinColor, hair, hairColor, face,
    // facial, additional, body) rather than by eight fields, because
    // SetSceneCharacterVariation takes a table with the SAME keys and the two
    // would drift apart as separate structs.
    std::map<QString, int> variations;
};

// What the hairdresser charges, in the alternative currency it takes.
struct FixtureChangeRoomCosts {
    QString ticketCurrency; // sysName of the CurrencyId, empty for none
    int sexChange = 0;
    int petChange = 0;
    int petNameChange = 0;
    int petFacialChange = 0;
    // "whiteList ... обычные" and "greyList ... уникальные": the same nine
    // prices twice over, keyed as VariationsTable names them.
    std::map<QString, int> whiteList;
    std::map<QString, int> greyList;
};

class ChargenWorld {
public:
    ChargenWorld(std::vector<FixtureChargenFaction> factions, std::vector<FixtureRemort> remorts,
                 std::vector<FixtureSoulNode> soulNodes, std::vector<FixtureSoulEdge> soulEdges,
                 std::vector<int> selectedSoulTalents, std::map<QString, int> variationCounts,
                 int growthCount, int soulGraphVersion, int soulMaxLevel, int soulMinLevel,
                 std::int64_t soulRerollPrice);

    [[nodiscard]] const std::vector<FixtureChargenFaction>& factions() const { return factions_; }
    [[nodiscard]] const std::vector<FixtureRemort>& remorts() const { return remorts_; }
    [[nodiscard]] const std::vector<FixtureSoulNode>& soulNodes() const { return soulNodes_; }
    [[nodiscard]] const std::vector<FixtureSoulEdge>& soulEdges() const { return soulEdges_; }
    [[nodiscard]] const std::vector<int>& selectedSoulTalents() const { return selected_; }
    // How many of each variation a template offers. One map for the whole
    // catalogue rather than one per race: the counts are the CLIENT's art
    // budget, and a fixture that gave two races different ones would be
    // describing a game where one of them has fewer faces than it has.
    [[nodiscard]] const std::map<QString, int>& variationCounts() const {
        return variationCounts_;
    }
    [[nodiscard]] const FixtureChargenRace* race(int faction, int race) const;
    [[nodiscard]] int growthCount() const { return growthCount_; }
    [[nodiscard]] int soulGraphVersion() const { return soulGraphVersion_; }
    [[nodiscard]] int soulMaxLevel() const { return soulMaxLevel_; }
    [[nodiscard]] int soulMinLevel() const { return soulMinLevel_; }
    [[nodiscard]] std::int64_t soulRerollPrice() const { return soulRerollPrice_; }

    // The race-class at three indices, or null when any of them is past the end.
    [[nodiscard]] const FixtureRaceClass* raceClass(int faction, int race, int classAt) const;

    // ---- the alternate characters ------------------------------------------

    [[nodiscard]] const FixtureRemort* activeRemort() const;
    [[nodiscard]] const FixtureRemort* remortNamed(const QString& name) const;
    // LuaJIT numbers represent every integer in this interval exactly.
    static constexpr std::int64_t kMaxRemortSwitchId = 9'007'199'254'740'992;
    [[nodiscard]] std::int64_t remortSwitchId(std::size_t at) const { return remortSwitchIds_.at(at); }
    [[nodiscard]] bool switchTo(std::int64_t id, RemortVisibility visibility);

    [[nodiscard]] bool saveRemort(FixtureRemort character,
                                  std::map<SceneRole, FixtureAppearance> appearance, int petIndex,
                                  std::optional<std::int64_t> resetId);
    [[nodiscard]] const QStringList& sharedSpells() const { return sharedSpells_; }
    void selectSharedSpells(const QStringList& spells) { sharedSpells_ = spells; }

    // ---- the soul talents ---------------------------------------------------

    // Both are writers over the same list, and both answer whether it changed:
    // neither returns anything to Lua, so the only way an addon learns is to
    // read the selection back.
    [[nodiscard]] bool selectSoulTalents(const std::vector<int>& talents);
    [[nodiscard]] bool rerollSoulTalents();

    // ---- the scene ----------------------------------------------------------

    struct SceneFigure {
        double rotation = 0.0;
        double scale = 1.0;
        double posX = 0.0;
        double posY = 0.0;
        double posZ = 0.0;
        bool mouseRotated = false;
        std::map<QString, int> variation;
    };

    [[nodiscard]] const QString& sceneName() const { return sceneName_; }
    [[nodiscard]] bool hasScene() const { return !sceneName_.isEmpty(); }
    [[nodiscard]] bool hasFigures() const { return !figures_.empty(); }
    [[nodiscard]] const std::map<SceneRole, SceneFigure>& figures() const { return figures_; }
    [[nodiscard]] const SceneFigure* figure(SceneRole role) const;
    [[nodiscard]] SceneFigure* figure(SceneRole role);

    [[nodiscard]] ChargenZoom zoom() const { return zoom_; }
    // "true, если можно назумиться на лицо" -- there is nobody to zoom in on
    // without a figure on the scene, which is what makes this a question rather
    // than a constant.
    [[nodiscard]] bool zoomEnabled() const { return hasScene() && hasFigures(); }
    void toggleZoom();

    [[nodiscard]] ChargenEquipType equipType() const { return equipType_; }
    void setEquipType(ChargenEquipType type) { equipType_ = type; }
    [[nodiscard]] bool helmShown() const { return showHelm_; }
    void setHelmShown(bool shown) { showHelm_ = shown; }
    [[nodiscard]] const QString& cameraPath() const { return cameraPath_; }
    [[nodiscard]] const QString& cameraTargetPath() const { return cameraTargetPath_; }
    [[nodiscard]] double cameraDelay() const { return cameraDelay_; }
    void setCameraPath(QString path, QString target, double delaySeconds);

    void setScene(QString name);
    void removeScene();
    // Puts the standard cast on the scene: a primary and a pet, plus the two
    // extra figures when the template asks for a trio.
    void setSceneAvatar(std::optional<int> avatarServerId, SceneCast cast);
    void removeSceneAvatar();
    [[nodiscard]] std::optional<int> sceneAvatarServerId() const { return sceneAvatar_; }

    // "isActual / isInProgress". A request completes at once, because there is
    // no server to wait for -- and saying it is still in progress would leave an
    // addon spinning on a poll that never resolves.
    // ---- the hairdresser ---------------------------------------------------
    // The same scene, seen from the other screen: changeRoom edits how the
    // PLAYER's own characters look, where remortCreation builds a new one.
    [[nodiscard]] const std::map<SceneRole, FixtureAppearance>& appearance() const {
        return appearance_;
    }
    [[nodiscard]] const FixtureAppearance* appearanceOf(SceneRole role) const;
    [[nodiscard]] int petIndex() const { return petIndex_; }
    [[nodiscard]] const FixtureChangeRoomCosts& costs() const { return costs_; }
    void loadAppearance(std::map<SceneRole, FixtureAppearance> appearance, int petIndex,
                        FixtureChangeRoomCosts costs);

    // Applies what the hairdresser was asked for. Refuses a role the player does
    // not have -- a trio companion for somebody who is not a trio -- rather than
    // inventing one, and answers whether anything actually changed so the caller
    // announces only a real change.
    [[nodiscard]] bool applyAppearance(SceneRole role, const std::map<QString, int>& variations,
                                       std::optional<int> sex);

    [[nodiscard]] bool variationsActual() const { return variationsActual_; }
    void requestAllVariations() { variationsActual_ = true; }

private:
    std::map<SceneRole, FixtureAppearance> appearance_;
    int petIndex_ = 0;
    FixtureChangeRoomCosts costs_;
    std::vector<FixtureChargenFaction> factions_;
    std::vector<FixtureRemort> remorts_;
    std::vector<std::int64_t> remortSwitchIds_;
    QStringList sharedSpells_;
    struct Look {
        std::map<SceneRole, FixtureAppearance> characters{};
        int petIndex = 0;
    };
    std::map<std::int64_t, Look> remortLooks_;
    std::vector<FixtureSoulNode> soulNodes_;
    std::vector<FixtureSoulEdge> soulEdges_;
    std::vector<int> selected_;
    std::map<QString, int> variationCounts_;
    int growthCount_ = 1;
    int soulGraphVersion_ = 1;
    int soulMaxLevel_ = 0;
    int soulMinLevel_ = 0;
    std::int64_t soulRerollPrice_ = 0;

    QString sceneName_;
    std::map<SceneRole, SceneFigure> figures_;
    std::optional<int> sceneAvatar_;
    ChargenZoom zoom_ = ChargenZoom::Middle;
    ChargenEquipType equipType_ = ChargenEquipType::None;
    bool showHelm_ = true;
    bool variationsActual_ = false;
    QString cameraPath_;
    QString cameraTargetPath_;
    double cameraDelay_ = 0.0;
};

} // namespace aoui::emu
