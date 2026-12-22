// The client's OWN interface, as the emulator now answers questions about it:
// which stock addons exist, what their forms hold, and what happens to an ask
// the map cannot speak to.
//
// The evidence behind the map is the client's own (scripts/build-stock-
// interface.py); what these cases hold is that the emulator reads it, and that
// each of the three policies means what it says.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest/QtTest>

#include "app/play_keys.h"
#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/class_action_presets.h"
#include "emu/combat_script.h"
#include "emu/dnd.h"
#include "emu/effects.h"
#include "emu/global_constants.h"
#include "emu/graph_snapshot.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/journal_setup.h"
#include "emu/reaction_bus.h"
#include "emu/stock_interface.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_catalogues.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "emu/world_options.h"
#include "emu/world_quests.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "emu/world_rules.h"
#include "emu/world_services.h"
#include "emu/world_social.h"
#include "io/archive_write.h"
#include "io/client_interface.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/widget_enums.h"
#include "model/widget_layer_animated.h" // IWYU pragma: keep (emu_barriers.inc)
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/layout.h"
#include "render/text.h"
#include "render/texture_image.h"
#include "render/turn.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;

namespace {

class TestEmuStock : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        if (!qEnvironmentVariableIsSet("AOUI_TEST_CLIENT_ROOT") &&
            qEnvironmentVariableIsSet("AOUI_DEFAULT_TEST_CLIENT_ROOT"))
            qputenv("AOUI_TEST_CLIENT_ROOT", qgetenv("AOUI_DEFAULT_TEST_CLIENT_ROOT"));
    }
    void init();
    void activityShortcutsNeedClientForms();
    void clientLfgAndReplay();
    void clientLfgVotePreservesTheQueueCard();
    void clientBattleGroundsAndReplay();
    void clientBattleGroundsBoundaryCases();
    void clientScoreBoardAndReplay();
    void clientScoreBoardResults();
    void clientScoreBoardPartialData();
    void clientCalendarAndReplay();
    void clientCraftAndReplay();
    void clientAlchemyAndReplay();
    void clientWorkshopToolsAndCancellation();
    void clientActivitiesScrollRebindAndReload();

    void theRegistryIsTheClientsOwnList();
    void aStockFormCarriesTheClientsPriority();
    void aStockFormIsAStandInWithTheWholeWall();
    void theClassColumnIsOptionalAndMapsTheModel();
    void theRegistryAgreesWithWhatWasSeenInTheGame();
    void aFormHoldsWhatTheClientsFormHolds();
    void strictRefusesAChildTheClientHasNot();
    void offGoesBackToMintingAnything();
    void anUnwalkedFormIsUnknownRatherThanEmpty();
    void managedAddonsLoadAndUnload();
    void importsClientWidgetsIntoTheScreen();
    void discoversChangedClientLayout();
    void rejectsInvalidClientLayout();
    void refreshesClientCache();
    void validatesExternalTextures();
    void clientFormFallbackIsLocal();
    void installedClientHasTheGameplayForms();
    void clientTradeAndReplay();
    void clientLootAndReplay();
    void clientRaidLootAndReplay();
    void clientContextBindings();
    void clientRollQueue();
    void clientServicesReloadDuringInteraction();
    void clientWindowsUseKeyboardAndReplay();
    void clientStableAndReplay();
    void clientStablePagesAndEmptyStable();
    void clientTalentsAndReplay();
    void clientEmotionsAndReplay();
    void clientNpcVendorAndReplay();
    void clientStackSplitAndReplay();
    void clientVendorQuantityAndReplay();
    void clientGuildAndReplay();
    void clientGuildScrollAndReload();
    void clientSocialListsAndReplay();
    void clientMailAuctionAndReplay();
    void clientSocialPaging();
    void clientOptionsRespectAddonRebind();
    void clientQuestTrackerAndMapReplay();
    void clientRaidTracksTheRoster();
    void clientMemberMenusAndRaidMovesReplay();
    void clientBossPlateFollowsCombatAndReplays();
    void clientReadyCheckAndReplay();
    void clientPartyTracksRosterOptionsAndClicks();
    void clientTargetOfTargetReplays();
    void clientCastBarsTrackTheFightAndReplay();
    void clientMenusAnimateAndAcceptInput();
    void clientBuffsTrackOwnersAndLifetime();
    void clientBuffLayoutAndRemovalReplay();
    void clientCharacterShowsTheWorld();
    void clientEquipmentMovesBetweenCharacterAndBag();
    void clientSpellbookPagesAndReplays();
    void clientActionBarAcceptsDragsAndReplays();
    void clientActionBarUsesImportedHotkeysAndCooldowns();
    void actionBindAliasesExistWithoutStockWindows();
    void clientActionBarKeepsTheSelectedSpellAndIndependentOverlays();
    void clientLuaDndClaimsStockGesture();
    void spellbookPageIsOptionalInFixtures();
    void classPresetsRespectExplicitActions();
    void clientClassSpellsHaveIconsAndCast();
    void classBarrierEvents();
    void clientBarrierPanels();
    void clientCasters();
    void clientPetCommands();
    void clientProcPanels();
    void classEffectsAndEvents();
    void clientDeath();
    void resurrection();
    void clientCombatText();
    void deathRealm();
    void clientClassLifecycle();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    model::UIAddon* m_addon = nullptr;
    QString m_error;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source,
                                                      emu::stock::Policy policy
                                                      = emu::stock::Policy::Lenient) {
        emu::RunOptions options;
        options.stockPolicy = policy;
        return testsupport::startAddon(*m_addon, options, source, m_error);
    }

    [[nodiscard]] static QStringList saidBy(const AddonRuntime& runtime) {
        return testsupport::saidByTheAddon(runtime);
    }
};

void TestEmuStock::init() {
    m_keep.clear();
    auto addon = std::make_unique<model::UIAddon>();
    addon->Name = "StockProbe";
    auto form = std::make_unique<model::WidgetForm>();
    form->Name = "Main";
    addon->Form.target = form.get();
    m_addon = addon.get();
    m_keep.push_back(std::move(form));
    m_keep.push_back(std::move(addon));
    m_error.clear();
}

// The numbers are the client's, not ours: 179 state-managed addons and 27 of
// the login flow, with the priority the prelude computes. If a re-decompile
// ever changes them this fails, which is the point -- the map is evidence, and
// evidence that silently changed would be worse than none.
void TestEmuStock::theRegistryIsTheClientsOwnList() {
    const emu::StockInterface& map = emu::StockInterface::builtin();
    QVERIFY(!map.empty());
    const auto ofKind = [&map](emu::stock::Kind kind) {
        return std::ranges::count_if(map.addons(), [kind](const emu::stock::Addon& addon) {
            return addon.kind == kind;
        });
    };
    QCOMPARE(ofKind(emu::stock::Kind::State), 179);
    QCOMPARE(ofKind(emu::stock::Kind::Wrap), 27);
    // First in the prelude's list is highest: (N - i + 1) * 100.
    const emu::stock::Addon* const first = map.addon(QStringLiteral("AddonReloader"));
    QVERIFY(first != nullptr);
    QCOMPARE(first->priority, 17900);
    // The one form the prelude does NOT rename to its addon's name.
    const emu::stock::Addon* const main = map.addon(QStringLiteral("Main"));
    QVERIFY(main != nullptr);
    QCOMPARE(main->formName, QStringLiteral("MainAddonMainForm"));
    QCOMPARE(map.addon(QStringLiteral("Plates"))->formName, QStringLiteral("Plates"));
}

// ...and the form carries it, because an addon that wants to sit above or below
// a stock frame asks the frame.
void TestEmuStock::aStockFormCarriesTheClientsPriority() {
    const auto runtime = start(QStringLiteral(
        "LogInfo(tostring(common.GetAddonMainForm('Plates'):GetPriority()))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const emu::stock::Addon* const plates =
        emu::StockInterface::builtin().addon(QStringLiteral("Plates"));
    QVERIFY(plates != nullptr);
    QCOMPARE(saidBy(*runtime), QStringList({QString::number(plates->priority)}));
}

// The client's form answers MORE than a FormSafe's documented surface (its
// class system builds on the widgets), so the stock form is a stand-in with
// the whole wall behind its real form methods: a method we do not model is a
// stub that says so, never "attempt to call a nil value". The addon's OWN
// form keeps the honest nil -- that is how a typo in one's own code stays
// visible. And the form's class is no guess, so apitype names it.
void TestEmuStock::aStockFormIsAStandInWithTheWholeWall() {
    const auto runtime = start(QStringLiteral(
        "local plates = common.GetAddonMainForm('Plates')\n"
        "assert(apitype(plates) == 'FormSafe', 'the class of a main form is certain')\n"
        "assert(type(plates.GetElementCount) == 'function', 'the wall answers')\n"
        "plates:GetElementCount()\n" // a stub call: logged, not fatal
        "assert(type(mainForm.GetElementCount) ~= 'function',"
        " 'our own form must NOT get the wall')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    bool noted = false;
    for (const emu::LogLine& line : runtime->transcript())
        noted = noted || (line.kind == emu::LogLine::Kind::Unimplemented &&
                          line.subject == QStringLiteral("stock interface:GetElementCount"));
    QVERIFY2(noted, "the stub call went unremarked");
}

// The map's second column: a class beside a name, where a walk recorded one.
// Optional BY ROW -- the shipped map has none until the user walks the live
// client with scripts/walker-addon -- and a classless row must read exactly
// as it always has, or shipping the format would change behaviour on its own.
void TestEmuStock::theClassColumnIsOptionalAndMapsTheModel() {
    const emu::StockInterface map = emu::StockInterface::fromRows(
        {QByteArray("Probe\tstate\t100\tProbe\ttree")},
        {QByteArray("Probe"), QByteArray("Probe/List\tScrollableContainerSafe"),
         QByteArray("Probe/Plain")});
    QCOMPARE(map.classOf(QStringLiteral("Probe/List")),
             QStringLiteral("ScrollableContainerSafe"));
    QCOMPARE(map.classOf(QStringLiteral("Probe/Plain")), QString());
    QVERIFY(map.hasChild(QStringLiteral("Probe"), QStringLiteral("List")));
    QVERIFY(map.hasChild(QStringLiteral("Probe"), QStringLiteral("Plain")));

    // apitype in, model type out: a mapped class constructs the real thing,
    // which is what puts the real container methods on the stand-in...
    const auto container =
        emu::WidgetBinding::standInModelFor(QStringLiteral("ScrollableContainerSafe"));
    QVERIFY(dynamic_cast<model::WidgetScrollableContainer*>(container.get()) != nullptr);
    // ...and everything unspellable stays a guess rather than an invention.
    QVERIFY(emu::WidgetBinding::standInModelFor(QString()) == nullptr);
    QVERIFY(emu::WidgetBinding::standInModelFor(QStringLiteral("WidgetSafe")) == nullptr);
    QVERIFY(emu::WidgetBinding::standInModelFor(QStringLiteral("NoSuchSafe")) == nullptr);
    QVERIFY(emu::WidgetBinding::standInModelFor(QStringLiteral("Safe")) == nullptr);
}

// The registry is a decompiled list, so it is worth one independent check. This
// is one: calling common.GetStateManagedAddons() in the running game came back
// with Castbar, Buffs, TargetSelection, Minimap and Raid, and WITHOUT Group,
// Party, Player, PlayerFrame or WorldMap -- the stock party panel and player
// frame are core UI and cannot be unloaded. The prelude's list says the same.
void TestEmuStock::theRegistryAgreesWithWhatWasSeenInTheGame() {
    const emu::StockInterface& map = emu::StockInterface::builtin();
    for (const char* managed : {"Castbar", "Buffs", "TargetSelection", "Minimap", "Raid"}) {
        const emu::stock::Addon* const addon = map.addon(QString::fromUtf8(managed));
        QVERIFY2(addon != nullptr, managed);
        QCOMPARE(addon->kind, emu::stock::Kind::State);
    }
    for (const char* core : {"Group", "Party", "Player", "PlayerFrame", "WorldMap"})
        QVERIFY2(map.addon(QString::fromUtf8(core)) == nullptr, core);
}

void TestEmuStock::aFormHoldsWhatTheClientsFormHolds() {
    const auto runtime = start(QStringLiteral(
        "local plates = common.GetAddonMainForm('Plates')\n"
        "local names = {}\n"
        "for _, child in ipairs(plates:GetNamedChildren()) do\n"
        "  table.insert(names, child:GetName())\n"
        "end\n"
        "table.sort(names)\n"
        "LogInfo(table.concat(names, ','))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidBy(*runtime),
             QStringList({QStringLiteral("Avatar,Mount,Party,Pet,Target,TargetsTarget")}));
}

// Strict takes the map as complete: a child it does not list raises, exactly as
// a missing child of the addon's own form does. It is not the default, because
// the map is a walk of one client at one moment -- but a run that wants to know
// whether an addon reaches for things the client has not got can ask.
void TestEmuStock::strictRefusesAChildTheClientHasNot() {
    const auto runtime = start(QStringLiteral(
        "local plates = common.GetAddonMainForm('Plates')\n"
        "LogInfo(tostring(pcall(function() plates:GetChildChecked('Avatar') end)))\n"
        "LogInfo(tostring(pcall(function() plates:GetChildChecked('NoSuchFrame') end)))\n"),
        emu::stock::Policy::Strict);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidBy(*runtime), QStringList({QStringLiteral("true"), QStringLiteral("false")}));
}

// Off is what the emulator did before the map existed, kept so a run can be
// compared against that behaviour rather than only argued about: every name is
// an addon and every child is minted.
void TestEmuStock::offGoesBackToMintingAnything() {
    const auto runtime =
        start(QStringLiteral("local made = common.GetAddonMainForm('NoSuchAddonAnywhere')\n"
                             "made:GetChildChecked('AnythingAtAll'):SetBackgroundColor{a = 0}\n"
                             "LogInfo(tostring(made ~= nil))\n"
                             "LogInfo(made:GetChildChecked('AnythingAtAll'):GetName())\n"),
              emu::stock::Policy::Off);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidBy(*runtime),
             QStringList({QStringLiteral("true"), QStringLiteral("AnythingAtAll")}));
    // ...and under the default it is nil, which is what the card says.
    const auto strictly = start(QStringLiteral(
        "LogInfo(tostring(common.GetAddonMainForm('NoSuchAddonAnywhere')))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidBy(*strictly), QStringList({QStringLiteral("nil")}));
}

// Seven of the client's forms are named in the prelude and were never walked --
// Main is one, and its form certainly does hold widgets. An ask about those is
// unknown, not refused: our gap must not be reported as the client's.
void TestEmuStock::anUnwalkedFormIsUnknownRatherThanEmpty() {
    const auto runtime = start(QStringLiteral(
        "local main = common.GetAddonMainForm('Main')\n"
        "LogInfo(main:GetName())\n"
        "LogInfo(main:GetChildChecked('MainScreenControl3D'):GetName())\n"),
        emu::stock::Policy::Strict);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidBy(*runtime), QStringList({QStringLiteral("MainAddonMainForm"),
                                            QStringLiteral("MainScreenControl3D")}));
    // And it says which of the two it is doing.
    QVERIFY(std::ranges::any_of(runtime->transcript(), [](const emu::LogLine& line) {
        return line.kind == emu::LogLine::Kind::StandIn
               && line.text.contains(QStringLiteral("no map of the client's"));
    }));
}

void TestEmuStock::managedAddonsLoadAndUnload() {
    const auto runtime = start(QStringLiteral(
        "local listed = common.GetStateManagedAddons()\n"
        "local byName = {}\n"
        "for _, addon in ipairs(listed) do byName[addon.name] = addon.state end\n"
        "LogInfo(tostring(#listed))\n"
        "LogInfo(tostring(byName['Castbar'] == ADDON_STATE_LOADED))\n"
        // The core-UI names are not in the list at all, so nothing can unload
        // them -- which is exactly what the game answers.
        "LogInfo(tostring(byName['Player'] == nil))\n"
        // Main is a wrap addon, not a managed one: it is not listed either.
        "LogInfo(tostring(byName['Main'] == nil))\n"
        "common.StateUnloadManagedAddon('Castbar')\n"
        "local after = common.GetStateManagedAddons()\n"
        "for _, addon in ipairs(after) do\n"
        "  if addon.name == 'Castbar' then\n"
        "    LogInfo(tostring(addon.state == ADDON_STATE_NOT_LOADED))\n"
        "  end\n"
        "end\n"
        "LogInfo(tostring(common.GetAddonMainForm('Castbar')))\n"
        "common.StateReloadManagedAddon('Castbar')\n" // refused: it is not loaded
        "LogInfo(tostring(common.GetAddonMainForm('Castbar')))\n"
        "common.StateLoadManagedAddon('Castbar')\n"
        "LogInfo(tostring(common.GetAddonMainForm('Castbar') ~= false))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidBy(*runtime),
             QStringList({QStringLiteral("179"), QStringLiteral("true"), QStringLiteral("true"),
                          QStringLiteral("true"), QStringLiteral("true"),
                          QStringLiteral("false"), QStringLiteral("false"),
                          QStringLiteral("true")}));
}

// Keep the fixture's wire layout independent of the importer. Moving a field
// in the reader must not move the bytes that test it.
enum class LayoutCase : std::uint8_t {
    Original,
    Shifted,
    Ambiguous,
    Cycle,
    BadSize,
    BadReference,
    BadFile,
    BadTexture,
    BadStates,
    AmbiguousSteps,
    AmbiguousCursor,
    TruncatedSlider,
    ExternalTexture,
    BadTable,
    Renamed,
    Localized,
    Foreign
};

namespace fixtureDb {
constexpr int word = sizeof(qint64), field = sizeof(qint32);
constexpr int fixBytes = 2 * word;
constexpr int compressionHeader = sizeof(quint32);
constexpr float bagX = 100.0F, bagY = 50.0F, bagWidth = 160.0F, bagHeight = 100.0F;
constexpr float scrollInterval = 3.0F;
constexpr int variantStride = 432;
constexpr int texture = 5776, textureFile = 80;
constexpr int blinkMs = 650, cursorWidth = 3, steps = 42;
enum class Chunk : std::uint8_t { Metadata = 2, Data, Fixes, Files, Packs };
enum class Fix : std::uint8_t { Local = 0, Data = 3, Object = 4 };

void set32(QByteArray& bytes, qsizetype at, qint32 value) {
    qToLittleEndian(value,
                    std::span{bytes}.subspan(static_cast<std::size_t>(at), sizeof(value)).data());
}

void set64(QByteArray& bytes, qsizetype at, qint64 value) {
    qToLittleEndian(value,
                    std::span{bytes}.subspan(static_cast<std::size_t>(at), sizeof(value)).data());
}

QByteArray pack(LayoutCase layout, const QByteArray& metadata, const QByteArray& data,
                const QByteArray& fixes) {
    const bool changed = layout != LayoutCase::Original;
    QByteArray database =
        QByteArray::fromHex(changed ? "deadbeef0011223312345678" : "070142ac7e0400008f3a5b83");
    constexpr qint32 foreignStamp = 123;
    if (layout == LayoutCase::Foreign)
        set32(database, word, foreignStamp);
    const auto append = [&](Chunk id, const QByteArray& payload, qsizetype count) {
        const auto start = database.size();
        database.resize(start + field + word);
        set32(database, start, std::to_underlying(id));
        set64(database, start + field, count);
        database.append(payload);
    };
    append(Chunk::Metadata, metadata, metadata.size());
    append(Chunk::Data, data, data.size());
    append(Chunk::Fixes, fixes, fixes.size() / fixBytes);
    if (layout == LayoutCase::BadFile) {
        QByteArray file(word, '\0');
        set64(file, 0, std::numeric_limits<qint64>::max());
        append(Chunk::Files, file, 1);
    }
    if (layout == LayoutCase::ExternalTexture || layout == LayoutCase::BadTexture) {
        QByteArray file(word, '\0');
        set64(file, 0, (texture + textureFile) / word);
        append(Chunk::Files, file, 1);
    }
    const auto packName = [](char initial) {
        QByteArray entry(word, '\0');
        set64(entry, 0, sizeof(char16_t));
        entry.append(initial);
        entry.append(char{});
        return entry;
    };
    const auto archive = packName('I');
    if (changed)
        append(Chunk::Packs, packName('Z') + archive, 2);
    else
        append(Chunk::Packs, archive, 1);
    return qCompress(database).sliced(compressionHeader);
}
} // namespace fixtureDb

QByteArray compiledForm(LayoutCase layout = LayoutCase::Original) {
    using namespace fixtureDb;
    constexpr int addon = 8, form = 640, bag = 1200, children = 1840, name = 1880;
    constexpr int variants = 2016, layer = 2920, scroll = 3000, controls = 3504;
    constexpr int controlsName = 4128, root = 4160, localized = 4288, cycle = 4400;
    constexpr int dataBytes = 6000, typeDirectory = 8, firstType = 32, typeBytes = 16;
    constexpr int badLength = 9000, badAddress = 8000;
    const bool changed = layout != LayoutCase::Original;
    const int prefix = changed ? 2 * word : 0;
    const int placement = changed ? 3 * word : 0;
    const int flags = changed ? 4 * word : 0;
    const int childPointer = changed ? word : 0;
    const int childStride = word + childPointer;
    auto types =
        std::to_array<QByteArray>({"UIAddon", "WidgetForm", "WidgetPanel", "WidgetButton",
                                   "WidgetLayer", "LocalizedResources", "WidgetScrollableContainer",
                                   "WidgetEditLine", "WidgetDiscreteSlider", "UITexture"});
    if (changed)
        std::ranges::reverse(types);
    QByteArray data(dataBytes, '\0');
    QByteArray metadata(firstType + typeBytes * std::ssize(types), '\0');
    QByteArray fixes;
    const auto fix = [&](int at, Fix kind, int value) {
        const auto start = fixes.size();
        fixes.resize(start + fixBytes);
        set64(fixes, start, at + std::to_underlying(kind));
        set64(fixes, start + word, value);
    };
    const auto array = [&](int at, int offset, qsizetype length) {
        fix(at, Fix::Data, offset);
        set64(data, at + word, length);
    };
    const auto string = [&](int at, int offset, QByteArrayView value) {
        data.replace(offset, value.size(), value);
        array(at, offset, value.size());
    };
    const auto scalar = [&](int at, float value) { set32(data, at, std::bit_cast<qint32>(value)); };
    set32(metadata, typeDirectory, firstType - typeDirectory);
    set32(metadata, typeDirectory + field, static_cast<qint32>(types.size()));
    const auto object = [&](int at, const char* type) {
        fix(at, Fix::Object,
            static_cast<int>(std::ranges::find(types, QByteArray(type)) - types.begin()));
    };
    qsizetype record = firstType;
    for (const auto& type : types) {
        set32(metadata, record, static_cast<qint32>(metadata.size() - record));
        set32(metadata, record + field, static_cast<qint32>(type.size()));
        metadata.append(type);
        record += typeBytes;
    }
    const int addonForm = 40 + prefix, addonName = addonForm + word;
    const int childList = 48 + prefix, widgetName = 88 + prefix;
    const int enabled = 384 + flags, visible = enabled + field;
    const int axisX = 120 + placement, axisY = 152 + placement;
    constexpr int pos = 16, size = 20, stretch = 3;
    constexpr int duplicateName = 120, duplicateString = name + 48;
    constexpr int bagName = name + 16, press = name + 24, release = name + 32;
    object(addon, "UIAddon");
    fix(addon + addonForm, Fix::Local, form);
    string(addon + addonName, name, "ContextBag");
    if (layout == LayoutCase::Ambiguous)
        string(addon + duplicateName, duplicateString, "ContextBag");
    object(form, "WidgetForm");
    const int childBytes = changed ? 2 * childStride : childStride;
    array(form + childList, children, layout == LayoutCase::BadSize ? badLength : childBytes);
    fix(children + childPointer, Fix::Local, layout == LayoutCase::BadReference ? badAddress : bag);
    set32(data, form + enabled, 1);
    set32(data, form + visible, 1);
    set32(data, form + axisX, stretch);
    set32(data, form + axisY, stretch);
    object(bag, changed ? "WidgetButton" : "WidgetPanel");
    string(bag + widgetName, bagName, layout == LayoutCase::Renamed ? "Locked" : "Bag");
    set32(data, bag + enabled, 1);
    scalar(bag + axisX + pos, bagX);
    scalar(bag + axisX + size, bagWidth);
    scalar(bag + axisY + pos, bagY);
    scalar(bag + axisY + size, bagHeight);
    if (changed) {
        const int interval = 412 + flags, arrangement = 432 + flags, variantList = 448 + flags;
        constexpr int bottomToTop = 2, reaction = 24, localizedObjects = 64;
        constexpr std::array stateLayers{8, 120, 168, 216, 264, 312};
        constexpr int sizing = 4432, sizingField = 224, sizingPointer = 16, sizingStride = 24;
        constexpr int edit = 4512, slider = 5152;
        array(form + sizingField, sizing, qsizetype{2} * sizingStride);
        fix(sizing + sizingPointer, Fix::Local, edit);
        fix(sizing + sizingStride + sizingPointer, Fix::Local, slider);
        object(edit, "WidgetEditLine");
        constexpr int cursor = 448, blink = 472;
        fix(edit + cursor, Fix::Local, layer);
        fix(edit + cursor + word, Fix::Local, layer);
        set32(data, edit + blink, blinkMs);
        set32(data, edit + blink + field, cursorWidth);
        if (layout == LayoutCase::AmbiguousCursor) {
            set32(data, edit + blink + word, blinkMs);
            set32(data, edit + blink + word + field, cursorWidth);
        }
        object(slider, "WidgetDiscreteSlider");
        constexpr int thumb = 464, stepField = 484;
        fix(slider + thumb, Fix::Local, bag);
        set32(data, slider + stepField, steps);
        if (layout == LayoutCase::AmbiguousSteps)
            set32(data, slider + stepField + field, steps);
        if (layout == LayoutCase::TruncatedSlider)
            object(slider + stepField - field, "WidgetLayer");
        if (layout == LayoutCase::ExternalTexture || layout == LayoutCase::BadTexture) {
            object(texture, "UITexture");
            constexpr int height = 120, width = 148, pixels = 64;
            set32(data, texture + height, pixels);
            set32(data, texture + width, pixels);
            set64(data, texture + textureFile + word, layout == LayoutCase::BadTexture ? 1 : 0);
        }
        fix(children + childStride + childPointer, Fix::Local, scroll);
        object(scroll, "WidgetScrollableContainer");
        scalar(scroll + interval, scrollInterval);
        set32(data, scroll + arrangement, bottomToTop);
        object(layer, "WidgetLayer");
        array(bag + variantList, variants, qsizetype{2} * variantStride);
        for (const int row : {variants, variants + variantStride})
            for (const int member : stateLayers)
                if (layout != LayoutCase::BadStates || member != stateLayers.back())
                    fix(row + member, Fix::Local, layer);
        string(variants + reaction, press, "Press");
        string(variants + variantStride + reaction, release, "Release");
        if (layout == LayoutCase::Cycle) {
            array(bag + childList, cycle, childStride);
            fix(cycle + childPointer, Fix::Local, form);
        }
        // The same tree with a Locked button is valid for ActionbarControls.
        object(controls, "UIAddon");
        fix(controls + addonForm, Fix::Local, form);
        string(controls + addonName, controlsName, "ActionbarControls");
        if (layout == LayoutCase::Localized || layout == LayoutCase::Foreign ||
            layout == LayoutCase::ExternalTexture || layout == LayoutCase::BadTexture) {
            object(root, "LocalizedResources");
            array(root + localizedObjects, localized, word);
            fix(localized, Fix::Local, layer);
        }
    }
    return pack(layout, metadata, data, fixes);
}

void installClient(const QTemporaryDir& directory, LayoutCase layout,
                   std::optional<LayoutCase> language = std::nullopt) {
    QVERIFY(directory.isValid());
    const auto root = io::toPath(directory.path());
    const auto packs = root / "Packs";
    const auto written = compiledForm(layout);
    QFile packed(directory.filePath(QStringLiteral("database.zlib")));
    QVERIFY(packed.open(QIODevice::WriteOnly));
    QCOMPARE(packed.write(written), written.size());
    packed.close();
    std::vector database{
        io::ZipEntry{.source = io::toPath(packed.fileName()), .entryName = "Bin/pack.bin"}};
    if (language) {
        QFile localized(directory.filePath(QStringLiteral("localized.zlib")));
        QVERIFY(localized.open(QIODevice::WriteOnly));
        const auto bytes = compiledForm(*language);
        QCOMPARE(localized.write(bytes), bytes.size());
        localized.close();
        database.push_back(
            {.source = io::toPath(localized.fileName()), .entryName = "Bin/pack.rus.bin"});
    }
    const std::array assets{io::ZipEntry{.source = io::toPath(packed.fileName()),
                                         .entryName = "synthetic.(UITexture).bin"}};
    QVERIFY(io::writeZipArchive(packs / "BaseLocall.pak", database));
    QVERIFY(io::writeZipArchive(packs / "Interface.Mini.pak", assets));
    QVERIFY(io::writeZipArchive(packs / "Z", assets));
    if (layout == LayoutCase::BadTable) {
        constexpr int headerBytes = 28, poolOffset = 16;
        QByteArray emptyTable(headerBytes, '\0');
        fixtureDb::set32(emptyTable, poolOffset, 1); // valid empty pool, foreign build stamp
        const auto table = qCompress(emptyTable).sliced(fixtureDb::compressionHeader);
        QVERIFY(packed.open(QIODevice::WriteOnly));
        QCOMPARE(packed.write(table), table.size());
        packed.close();
        const std::array texts{
            io::ZipEntry{.source = io::toPath(packed.fileName()), .entryName = "Bin/pack.rus.loc"}};
        QVERIFY(io::writeZipArchive(packs / "Texts.pak", texts));
    }
}

void TestEmuStock::discoversChangedClientLayout() {
    const QTemporaryDir directory;
    installClient(directory, LayoutCase::Shifted, LayoutCase::Localized);
    const auto root = io::toPath(directory.path());
    const auto source = io::ClientInterface::open(root);
    QVERIFY2(source, source ? "" : qPrintable(source.error()));
    const auto* form = (*source)->form("ContextBag");
    QVERIFY(form);
    const auto children = emu::WidgetRegistry::childrenOf(*form);
    QCOMPARE(children.size(), 2U);
    const auto* button = dynamic_cast<const model::WidgetButton*>(children.front());
    QVERIFY(button);
    QCOMPARE(button->Name, std::string("Bag"));
    QCOMPARE(button->Placement.X.Size.value_or(0), fixtureDb::bagWidth);
    QCOMPARE(button->Placement.Y.Pos.value_or(0), fixtureDb::bagY);
    QVERIFY(button->Enabled.value_or(false));
    QVERIFY(!button->Visible.value_or(true));
    QCOMPARE(button->Variants.size(), 2U);
    QVERIFY(button->Variants.front().StateNormal.LayerMain.target);
    const auto& sizing = form->Placement.sizingWidgets;
    QCOMPARE(sizing.size(), 2U);
    const auto* edit = dynamic_cast<const model::WidgetEditLine*>(sizing.front().target);
    QVERIFY(edit && edit->Cursor1Layer.target && edit->Cursor2Layer.target);
    QCOMPARE(edit->CursorChangeTimeMs.value_or(0), fixtureDb::blinkMs);
    QCOMPARE(edit->CursorWidth.value_or(0), fixtureDb::cursorWidth);
    const auto* slider = dynamic_cast<const model::WidgetDiscreteSlider*>(sizing.back().target);
    QVERIFY(slider && slider->sliderButton.target == button);
    QCOMPARE(slider->stepsCount.value_or(0), fixtureDb::steps);
    QCOMPARE(button->Variants.back().Reaction, std::string("Release"));
    const auto* scroll = dynamic_cast<const model::WidgetScrollableContainer*>(children.back());
    QVERIFY(scroll);
    QCOMPARE(scroll->elementsInterval.value_or(0), 3);
    QVERIFY(scroll->widgetsArrangement == model::WidgetsArrangement::WIDGETS_ARRANGEMENT_B2T);

    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                          QStringLiteral("/stock-interface/") + (*source)->fingerprint() +
                          QStringLiteral("/profile.json");
    QFile profile(cache);
    const QTemporaryDir other;
    installClient(other, LayoutCase::Shifted, LayoutCase::Localized);
    for (const auto& corrupt : {QByteArray("broken"), QByteArray(R"({"version":-1})")}) {
        QVERIFY(profile.open(QIODevice::WriteOnly));
        QCOMPARE(profile.write(corrupt), corrupt.size());
        profile.close();
        const auto reopened = io::ClientInterface::open(io::toPath(other.path()));
        QVERIFY(reopened && (*reopened)->form("ContextBag"));
        QVERIFY(profile.open(QIODevice::ReadOnly));
        const auto saved = QJsonDocument::fromJson(profile.readAll()).object();
        profile.close();
        QCOMPARE(saved.value(u"fingerprint").toString(), (*source)->fingerprint());
        QCOMPARE(saved.value(u"fields").toObject().value(u"button.stride").toInt(),
                 fixtureDb::variantStride);
        QVERIFY(io::ClientInterface::open(root));
    }
}

void TestEmuStock::rejectsInvalidClientLayout() {
    for (const auto layout :
         {LayoutCase::Ambiguous, LayoutCase::BadSize, LayoutCase::BadReference, LayoutCase::BadFile,
          LayoutCase::BadStates, LayoutCase::TruncatedSlider, LayoutCase::AmbiguousSteps,
          LayoutCase::AmbiguousCursor, LayoutCase::BadTable, LayoutCase::Cycle,
          LayoutCase::Foreign}) {
        const QTemporaryDir directory;
        if (layout == LayoutCase::Foreign)
            installClient(directory, LayoutCase::Shifted, layout);
        else
            installClient(directory, layout);
        const auto result = io::ClientInterface::open(io::toPath(directory.path()));
        if (layout == LayoutCase::Cycle) {
            QVERIFY(result && !(*result)->form("ContextBag"));
        } else {
            QVERIFY(!result);
            if (layout == LayoutCase::Ambiguous)
                QVERIFY(result.error().contains(QStringLiteral("ambiguous")));
            if (layout == LayoutCase::Foreign || layout == LayoutCase::BadTable)
                QVERIFY(result.error().contains(QStringLiteral("mismatch")));
        }
    }
}

void TestEmuStock::refreshesClientCache() {
    const QTemporaryDir directory;
    const auto root = io::toPath(directory.path());
    installClient(directory, LayoutCase::Original);
    const auto old = io::ClientInterface::open(root);
    QVERIFY(old);
    installClient(directory, LayoutCase::Shifted, LayoutCase::Localized);
    const auto updated = io::ClientInterface::open(root);
    QVERIFY(updated);
    QVERIFY((*updated)->fingerprint() != (*old)->fingerprint());
    QCOMPARE((*old)->form("ContextBag")->Children.size(), 1U);
    QCOMPARE((*updated)->form("ContextBag")->Children.size(), 2U);
    const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                       QStringLiteral("/stock-interface/") + (*updated)->fingerprint();
    for (const auto& file : {QStringLiteral("/pack.bin"), QStringLiteral("/pack.rus.bin"),
                             QStringLiteral("/profile.json")}) {
        QFile original(cache + file);
        QVERIFY(original.open(QIODevice::ReadOnly));
        const auto bytes = original.readAll();
        original.close();
        // Atomic replacement leaves existing runs' memory mappings intact.
        // A modified schema is still parseable, but no longer belongs to this client.
        QSaveFile changed(cache + file);
        QVERIFY(changed.open(QIODevice::WriteOnly));
        const auto corrupt = QByteArray("!") + bytes.sliced(1);
        QCOMPARE(changed.write(corrupt), corrupt.size());
        QVERIFY(changed.commit());
        const auto reopened = io::ClientInterface::open(root);
        QVERIFY2(reopened, reopened ? "" : qPrintable(reopened.error()));
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), bytes);
    }
    const QTemporaryDir other;
    installClient(other, LayoutCase::Original);
    const auto switched = io::ClientInterface::open(io::toPath(other.path()));
    QVERIFY(switched && (*switched)->fingerprint() == (*old)->fingerprint());
    QCOMPARE((*switched)->form("ContextBag")->Children.size(), 1U);
}

void TestEmuStock::validatesExternalTextures() {
    for (bool localized : {false, true}) {
        const QTemporaryDir directory;
        const auto root = io::toPath(directory.path());
        const auto install = [&](LayoutCase layout) {
            if (localized)
                installClient(directory, LayoutCase::Shifted, layout);
            else
                installClient(directory, layout);
        };
        install(LayoutCase::BadTexture);
        const auto invalid = io::ClientInterface::open(root);
        QVERIFY(!invalid);
        QVERIFY2(invalid.error().contains(QStringLiteral("Z entry 1")),
                 qPrintable(invalid.error()));
        install(LayoutCase::ExternalTexture);
        const auto valid = io::ClientInterface::open(root);
        QVERIFY2(valid, valid ? "" : qPrintable(valid.error()));
        const auto replace = [&](const char* entry) {
            const std::array assets{
                io::ZipEntry{.source = root / "database.zlib", .entryName = entry}};
            QVERIFY(io::writeZipArchive(root / "Packs" / "Z", assets));
        };
        replace("replacement.(UITexture).bin");
        const auto changed = io::ClientInterface::open(root);
        QVERIFY(changed);
        QCOMPARE((*changed)->fingerprint(), (*valid)->fingerprint());
        QVERIFY((*changed)->journalFingerprint() != (*valid)->journalFingerprint());
        emu::RunOptions options;
        options.gameRoot = root;
        options.expectedStockUi = (*valid)->journalFingerprint();
        const auto run = emu::AddonRuntime::create({});
        QVERIFY(run);
        QVERIFY(
            (*run)->loadAddon(*m_addon, options).setupError.contains(QStringLiteral("different")));
        options.expectedStockUi = (*valid)->fingerprint();
        const auto legacy = emu::AddonRuntime::create({});
        QVERIFY(legacy);
        QVERIFY((*legacy)->loadAddon(*m_addon, options).setupError.isEmpty());
        replace("wrong.bin");
        const auto rejected = io::ClientInterface::open(root);
        QVERIFY(!rejected && rejected.error().contains(QStringLiteral("wrong.bin")));
        options.expectedStockUi.clear();
        const auto fallback = emu::AddonRuntime::create({});
        QVERIFY(fallback);
        QVERIFY((*fallback)->loadAddon(*m_addon, options).setupError.isEmpty());
        QVERIFY(!(*fallback)->hasClientHud());
        QVERIFY(std::ranges::any_of((*fallback)->transcript(), [](const emu::LogLine& line) {
            return line.level == emu::LogLine::Level::Warning &&
                   line.text.contains(QStringLiteral("wrong.bin"));
        }));
    }
}

void TestEmuStock::clientFormFallbackIsLocal() {
    const QTemporaryDir directory;
    installClient(directory, LayoutCase::Renamed);
    for (const auto mode :
         {io::StockUiSource::Auto, io::StockUiSource::Map, io::StockUiSource::Client}) {
        emu::RunOptions options;
        options.gameRoot = io::toPath(directory.path());
        options.stockUi = mode;
        const auto run = emu::AddonRuntime::create({});
        QVERIFY(run);
        const auto report = (*run)->loadAddon(*m_addon, options);
        if (mode == io::StockUiSource::Client) {
            QVERIFY(report.setupError.contains(QStringLiteral("ContextBag")));
            QVERIFY(report.setupError.contains(QStringLiteral("'Bag'")));
        } else {
            QVERIFY2(report.setupError.isEmpty(), qPrintable(report.setupError));
            QCOMPARE((*run)->hasClientHud(), mode == io::StockUiSource::Auto);
            if (mode == io::StockUiSource::Auto) {
                const auto& binding = (*run)->binding();
                const auto* bag = binding.stockForm("ContextBag");
                QVERIFY(bag && binding.clientOwner(*bag).isEmpty());
                const auto* controls = binding.stockForm("ActionbarControls");
                QVERIFY(controls && !binding.clientOwner(*controls).isEmpty());
            }
        }
    }
}

void TestEmuStock::importsClientWidgetsIntoTheScreen() {
    const QTemporaryDir directory;
    installClient(directory, LayoutCase::Original);
    const auto root = io::toPath(directory.path());
    emu::RunOptions options;
    options.gameRoot = root;
    const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
        Global("saved", assert(common.GetAddonMainForm("ContextBag")))
        Global("bag", saved:GetChildChecked("Bag", false))
        assert(bag:GetAddonName() == "ContextBag")
        assert(bag:GetAddonType() == ENUM_ADDON_TYPE_PROTECTED)
        assert(saved:GetParent() == nil and bag:GetParent() == saved)
        assert(bag:GetPlacementPlain().sizeX == 160)
        assert(not bag:IsVisible())
    )lua"),
                                             m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run != nullptr);
    QVERIFY(run->hasClientHud());
    QVERIFY(run->screenRoot() != run->sandboxForm());
    QVERIFY(run->pressBind("ToggleBag"));
    const model::Widget* picked = run->layout().pickAt(120.0F, 60.0F);
    QVERIFY(picked != nullptr);
    QCOMPARE(picked->Name, std::string("Bag"));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(bag:IsVisibleEx())
        common.StateUnloadManagedAddon("ContextBag")
        assert(common.GetAddonMainForm("ContextBag") == false)
        assert(bag.IsVisible == nil)
        common.StateLoadManagedAddon("ContextBag")
        assert(common.GetAddonMainForm("ContextBag") ~= saved)
    )lua")));

    const auto& header = run->journal().header();
    QVERIFY(!header.stockUiFingerprint.isEmpty());
    emu::RunOptions replayOptions;
    replayOptions.gameRoot = root;
    QVERIFY(emu::applyJournalHeader(header, replayOptions).has_value());
    const auto replay = emu::AddonRuntime::create({});
    QVERIFY(replay.has_value());
    QVERIFY((*replay)->loadAddon(*m_addon, replayOptions).setupError.isEmpty());
    QVERIFY((*replay)->hasClientHud());
    QVERIFY((*replay)->pressBind("ToggleBag"));

    const auto withoutClient = emu::AddonRuntime::create({});
    QVERIFY(withoutClient.has_value());
    replayOptions.gameRoot.clear();
    QVERIFY(!(*withoutClient)->loadAddon(*m_addon, replayOptions).setupError.isEmpty());

    const auto strict = emu::AddonRuntime::create({});
    QVERIFY(strict.has_value());
    options.stockUi = io::StockUiSource::Client;
    const auto refused = (*strict)->loadAddon(*m_addon, options);
    QVERIFY(refused.setupError.contains(QStringLiteral("ContextDepositeBox")));
}

void TestEmuStock::installedClientHasTheGameplayForms() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    const auto source = io::ClientInterface::open(io::toPath(root));
    QVERIFY2(source.has_value(), source ? "" : qPrintable(source.error()));
    for (const auto name : io::ClientInterface::gameplayForms()) {
        const auto* form = (*source)->form(name);
        QVERIFY2(form != nullptr, name.data());
        QVERIFY(!form->Children.empty());
    }
    QVERIFY((*source)->relatedWidget("ContextDepositeBox", "DepositeBoxPlate") != nullptr);
    QVERIFY((*source)->relatedWidget("ContextDepositeBox", "DepositeBoxSlot") != nullptr);
    QVERIFY((*source)->relatedWidget("LFG", "BottomTab") != nullptr);
    QVERIFY((*source)->relatedWidget("LFG", "RolePlate") != nullptr);
    QVERIFY((*source)->mapTexture("ZoneLeague1") != nullptr);
    const auto sideKey = (*source)->actionBinding(24);
    QVERIFY(sideKey);
    QVERIFY(!sideKey->name.isEmpty());
    QCOMPARE(sideKey->keys, QStringList{QStringLiteral("Ctrl+1")});
    const auto unsetKey = (*source)->actionBinding(47);
    QVERIFY(unsetKey);
    QVERIFY(unsetKey->keys.isEmpty());
    const auto bankChildren = emu::WidgetRegistry::childrenOf(*(*source)->form("ContextDepositeBox"));
    const auto panel = std::ranges::find_if(bankChildren, [](const model::Widget* widget) {
        return widget->Name == "MainPanel";
    });
    QVERIFY(panel != bankChildren.end());
    const auto* frame = dynamic_cast<const model::WidgetLayerTiledTexture*>((*panel)->BackLayer.target);
    QVERIFY(frame != nullptr);
    QCOMPARE(frame->Layout.LeftX + frame->Layout.MiddleX + frame->Layout.RightX, 416);
    QCOMPARE(frame->Layout.TopY + frame->Layout.MiddleY + frame->Layout.BottomY, 286);
    const auto controls = emu::WidgetRegistry::childrenOf(*(*source)->form("ActionbarControls"));
    const auto lock = std::ranges::find_if(
        controls, [](const model::Widget* widget) { return widget->Name == "Locked"; });
    QVERIFY(lock != controls.end());
    const auto* lockButton = dynamic_cast<const model::WidgetButton*>(*lock);
    QVERIFY(lockButton != nullptr);
    QVERIFY(!lockButton->Variants.empty());
    const auto& face = lockButton->Variants.front();
    QVERIFY(!face.LayerHighlight.empty());
    QVERIFY(!face.StateNormal.LayerMain.empty());
    QVERIFY(face.LayerHighlight.target != face.StateNormal.LayerMain.target);
    QVERIFY(!face.StatePushed.LayerMain.empty());
    const auto bankButtons = emu::WidgetRegistry::childrenOf(**panel);
    const auto close = std::ranges::find_if(
        bankButtons, [](const model::Widget* widget) { return widget->Name == "Close"; });
    QVERIFY(close != bankButtons.end());
    const auto* closeButton = dynamic_cast<const model::WidgetButton*>(*close);
    QVERIFY(closeButton != nullptr);
    QVERIFY(!closeButton->Variants.empty());
    const auto& closeFace = closeButton->Variants.front();
    QVERIFY(!closeFace.StateNormal.FormatFileRef.empty());
    QVERIFY(!closeFace.StateDisabled.FormatFileRef.empty());
    QVERIFY(closeFace.StateNormal.FormatFileRef.file != closeFace.StateDisabled.FormatFileRef.file);
    QVERIFY(!closeFace.TextFileRef.empty());

    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.containers.push_back({.slotType = emu::ItemContainer::Deposite,
                                       .size = std::numeric_limits<int>::max()});
    const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
        Global("bag", common.GetAddonMainForm("ContextBag"):GetChildChecked("Bag", false))
        Global("bank", common.GetAddonMainForm("ContextDepositeBox"):GetChildChecked("MainPanel", false))
        Global("plates", common.GetAddonMainForm("Plates"))
        local player = plates:GetChildChecked("Avatar", false)
        local target = plates:GetChildChecked("Target", false)
        local bars = player:GetChildChecked("Bars", false)
        assert(player:IsVisibleEx() and target:IsVisibleEx())
        assert(bars:GetChildChecked("Rage", false):IsVisibleEx())
        assert(not bars:GetChildChecked("WarlockRage", false):IsVisibleEx())
        assert(not player:GetChildChecked("Frame", false)
            :GetChildChecked("Portrait", false):GetChildChecked("Combat", false):IsVisibleEx())
        assert(not plates:GetChildChecked("TargetsTarget", false):IsVisibleEx())
        local minimap = common.GetAddonMainForm("Minimap")
        local title = minimap:GetChildChecked("Title", false)
        assert(not title:GetChildChecked("Timer", false):IsVisibleEx())
        local map = minimap:GetChildChecked("Circle", false):GetChildChecked("Map", false)
        local engine = map:GetChildChecked("MapEngine", false)
        local mapRect, engineRect = map:GetRealRect(), engine:GetRealRect()
        assert(mapRect.x > 0 and mapRect.y > 0)
        for _, edge in ipairs({"x1", "y1", "x2", "y2"}) do
            assert(math.abs(engineRect[edge] - mapRect[edge]) < 0.5)
        end
        local actions = common.GetAddonMainForm("ContextActionbar")
        local right = actions:GetChildChecked("AddSide01", false)
        local left = actions:GetChildChecked("AddSide02", false)
        local first = right:GetChildChecked("Action25", false)
        local last = left:GetChildChecked("Action48", false)
        assert(first:IsVisibleEx() and last:IsVisibleEx())
        assert(first:GetRealRect().x1 >= last:GetRealRect().x2)
        assert(first:GetRealRect().y2 < last:GetRealRect().y1)
        assert(not actions:GetChildChecked("Custom01", false):IsVisibleEx())
        assert(not first:GetChildChecked("ProcsReady", false):IsVisibleEx())
        assert(not first:GetChildChecked("Frame", false)
            :GetChildChecked("Cooldown", false):IsVisibleEx())
        assert(avatar.GetActionInfo(0).type == ACTION_TYPE_SPELL)
        assert(avatar.GetActionInfo(24).type == ACTION_TYPE_ITEM)
        assert(not bag:IsVisibleEx() and not bank:IsVisibleEx())
        assert(containerLib.GetSize(ITEM_CONT_DEPOSITE) == 0)
        assert(next(containerLib.GetItems(ITEM_CONT_DEPOSITE)) == nil)
        assert(not containerLib.CheckMoveSlotItem(ITEM_CONT_INVENTORY, 0, ITEM_CONT_DEPOSITE, 1))
    )lua"),
                                             m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run != nullptr);
    const auto findChild = [](const model::Widget& parent, std::string_view name) {
        const auto children = emu::WidgetRegistry::childrenOf(parent);
        const auto found = std::ranges::find_if(
            children, [name](const model::Widget* widget) { return widget->Name == name; });
        return found == children.end() ? nullptr : *found;
    };
    const auto* minimap = run->binding().stockForm("Minimap");
    QVERIFY(minimap != nullptr);
    const auto* circle = findChild(*minimap, "Circle");
    QVERIFY(circle != nullptr);
    const auto* map = findChild(*circle, "Map");
    QVERIFY(map != nullptr);
    QVERIFY(!map->pickMask.empty() && !map->textureMask.empty());
    QVERIFY(map->pickMask.target != map->textureMask.target);
    const auto* engine = findChild(*map, "MapEngine");
    QVERIFY(engine != nullptr);
    const auto* canvas = findChild(*engine, "Canvas");
    QVERIFY(canvas != nullptr);
    for (const auto* widget : {map, canvas}) {
        const auto texture = run->textureHook()(*widget);
        QVERIFY(texture && *texture != nullptr);
        const auto image = render::loadTextureImage(**texture);
        QVERIFY(image);
        QCOMPARE(image->pixelColor(0, 0).alpha(), 0);
        QVERIFY(image->pixelColor(image->width() / 2, image->height() / 2).alpha() > 0);
    }
    QVERIFY(run->pressBind("ToggleBag"));
    QVERIFY(run->pressBind("ToggleDeposit"));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(bag:IsVisibleEx() and bank:IsVisibleEx())
        assert(not bag:GetChildChecked("Sorting", false):IsVisibleEx())
        assert(not bank:GetChildChecked("Sorting", false):IsVisibleEx())
        local area = bag:GetChildChecked("Area", false)
        local cell = area:GetChildChecked("SlotLine01", false):GetChildChecked("Item01", false)
        local original = cell:GetPlacementPlain()
        original.sizeX = 25
        cell:SetPlacementPlain(original)
        assert(cell:GetPlacementPlain().sizeX == 25)
        local box = bank:GetChildChecked("DepositeBoxContainer", false)
        local inner = box:GetChildChecked("__Border", false):GetChildChecked("__Content", false)
            :GetChildChecked("DepositeBoxContentInner", false)
        assert(inner:GetChildChecked("SlotsPlate03", false):GetChildChecked("Slot12", false))
        assert(inner:GetChildChecked("SlotsPlate40", false):GetChildChecked("Slot12", false))
        assert(containerLib.IsOpen(ITEM_CONT_DEPOSITE))
        assert(containerLib.GetSize(ITEM_CONT_DEPOSITE) > 0)
        assert(plates:GetChildChecked("Avatar", false):IsVisibleEx())
        containerLib.Close(ITEM_CONT_DEPOSITE)
        assert(not containerLib.IsOpen(ITEM_CONT_DEPOSITE))
        assert(containerLib.IsInteracting(ITEM_CONT_DEPOSITE) and bank:IsVisibleEx())
        assert(containerLib.GetSize(ITEM_CONT_DEPOSITE) == 0)
        assert(not containerLib.IsItemSlotEnabled(ITEM_CONT_DEPOSITE, 0))
        containerLib.Open(ITEM_CONT_DEPOSITE)
        assert(containerLib.IsOpen(ITEM_CONT_DEPOSITE))
    )lua")));
    QVERIFY(run->pressBind("ToggleDeposit"));
    QVERIFY(!run->evaluate(QStringLiteral("assert(not bank:IsVisibleEx())")));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        common.RegisterEventHandler(function() avatar.StopInteract() end, "EVENT_TALK_STARTED")
    )lua")));
    QVERIFY(run->pressBind("ToggleDeposit"));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(not containerLib.IsOpen(ITEM_CONT_DEPOSITE))
        assert(not containerLib.IsInteracting(ITEM_CONT_DEPOSITE))
        assert(not bank:IsVisibleEx())
    )lua")));
}

[[nodiscard]] model::Widget* childOf(const model::Widget* root, std::string_view name) {
    if (root == nullptr)
        return nullptr;
    for (auto* child : emu::WidgetRegistry::childrenOf(*root))
        if (child->Name == name)
            return child;
    return nullptr;
}

[[nodiscard]] std::optional<render::Point> centreOf(AddonRuntime& run,
                                                    const model::Widget* widget) {
    const auto rect = widget == nullptr ? std::nullopt : run.layout().rectOf(*widget);
    if (!rect || rect->w <= 0.0F || rect->h <= 0.0F)
        return std::nullopt;
    return render::centreOf(*rect);
}

[[nodiscard]] bool clickIn(AddonRuntime& run, const model::Widget* widget,
                           AddonRuntime::MouseButton button = AddonRuntime::MouseButton::Left) {
    const auto centre = centreOf(run, widget);
    return centre && run.click(centre->x, centre->y, button);
}

[[nodiscard]] emu::TooltipRequest hoverIn(AddonRuntime& run, const model::Widget* widget) {
    const auto centre = centreOf(run, widget);
    if (!centre)
        return {};
    run.moveCursor(centre->x, centre->y);
    return run.tooltip();
}

[[nodiscard]] QString stockLabel(AddonRuntime& run, const model::Widget* widget) {
    const auto* label = dynamic_cast<const model::WidgetTextView*>(widget);
    if (label == nullptr)
        return {};
    render::TextContext context;
    context.runtimeValue = run.textHook();
    context.runtimeFormat = run.formatHook();
    return render::resolveText(*label, context).text;
}

[[nodiscard]] model::Widget* stockPath(AddonRuntime& run, std::string_view addon,
                                       std::initializer_list<std::string_view> names) {
    auto* widget = run.binding().stockForm(addon);
    for (const auto name : names)
        widget = childOf(widget, name);
    return widget;
}

void TestEmuStock::clientLootAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    run->step(16);
    const auto& items = run->world()->items();
    const auto& rolls = items.rolls();
    QCOMPARE(rolls.size(), 3U);
    const auto* bag = stockPath(*run, "ContextLootBag", {"LootBag"});
    QVERIFY(bag && run->layout().isShown(*bag));
    const auto* first = childOf(childOf(bag, "Page"), "Plate01");
    const auto* selector = childOf(bag, "Selector");
    QCOMPARE(hoverIn(*run, childOf(first, "Slot")).name, QStringLiteral("Клык волка"));
    QVERIFY(clickIn(*run, childOf(selector, "Next")));
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Кольцо из кургана"));
    QVERIFY(clickIn(*run, childOf(selector, "Previous")));
    const auto fang = items.lootContents().at(0);
    QVERIFY(clickIn(*run, childOf(first, "Slot")));
    QVERIFY(items.placementOf(fang));
    QVERIFY(!items.lootContents().contains(0));
    const auto balance = run->world()->settings().money;
    QVERIFY(clickIn(*run, childOf(bag, "Money")));
    QCOMPARE(run->world()->settings().money, balance + 34500);
    QVERIFY(clickIn(*run, childOf(bag, "Close")));
    QVERIFY(!items.lootBagOpen());

    const auto* common = stockPath(*run, "RollGreedNeed", {"MainPanel", "RGNPanel01"});
    QVERIFY(clickIn(*run, childOf(common, "ButtonNeed01")));
    QVERIFY(rolls.at(1).resolved && items.placementOf(rolls.at(1).item));
    const auto* main = stockPath(*run, "LootMaster", {"MainPanel"});
    const auto* master = childOf(main, "MLPanel01");
    QVERIFY(clickIn(*run, childOf(childOf(master, "DropdownWinner"), "Button")));
    QVERIFY(clickIn(*run, childOf(childOf(main, "Recipients"), "Recipient01")));
    QVERIFY(clickIn(*run, childOf(master, "ButtonAward")));
    QVERIFY(rolls.front().resolved && items.placementOf(rolls.front().item));
    const auto remaining = rolls.back().remainingMs;
    QVERIFY(clickIn(*run, childOf(master, "ButtonNgp")));
    QVERIFY(rolls.back().greedNeed);
    QCOMPARE(rolls.back().remainingMs, remaining);
    QVERIFY(clickIn(*run, childOf(common, "ButtonGreed01")));
    run->step(20000);
    QVERIFY(rolls.back().resolved);
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay, qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    const auto& second = replay->world()->items();
    QCOMPARE(second.lootContents(), items.lootContents());
    QCOMPARE(second.contentsOf(emu::ItemContainer::Inventory),
             items.contentsOf(emu::ItemContainer::Inventory));
    QCOMPARE(replay->world()->settings().money, run->world()->settings().money);
    QCOMPARE(second.rolls().size(), rolls.size());
    for (const auto& [original, played] : std::views::zip(rolls, second.rolls())) {
        QCOMPARE(played.winner, original.winner);
        QCOMPARE(played.looters.size(), original.looters.size());
        for (const auto& [voter, repeated] : std::views::zip(original.looters, played.looters))
            QCOMPARE(repeated.roll, voter.roll);
    }
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientRaidLootAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QFile raid(QStringLiteral(":/emu/world_raid.json"));
    QVERIFY(raid.open(QIODevice::ReadOnly));
    options.fixtureJson = QString::fromUtf8(raid.readAll());
    const auto fixture = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(fixture);
    options.world = *fixture;
    QFile fight(QStringLiteral(":/emu/scenario_raidboss.json"));
    QVERIFY(fight.open(QIODevice::ReadOnly));
    const auto scenario = emu::CombatScript::fromJson(fight.readAll());
    QVERIFY(scenario);
    const auto script = QStringLiteral(R"lua(
        Global("received", 0)
        Global("seenBag", nil)
        common.RegisterEventHandler(function(p)
            assert(p.lootBagId and not seenBag)
            seenBag = p.lootBagId
        end, "EVENT_LOOT_BAG_APPEARED")
        common.RegisterEventHandler(function(p)
            assert(p.lootBagId == seenBag)
            seenBag = nil
        end, "EVENT_LOOT_BAG_DISAPPEARED")
        common.RegisterEventHandler(function() received = received + 1 end, "EVENT_AVATAR_ITEM_TAKEN")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    auto& world = *run->world();
    const auto& items = world.items();
    QVERIFY(!world.lootAvailable() && items.rolls().empty());
    QVERIFY(run->playScenario(*scenario));
    run->step(63000);
    QCOMPARE(items.rolls().size(), 1U);
    const auto& roll = items.rolls().front();
    QCOMPARE(roll.remainingMs, 30000);
    QVERIFY(clickIn(*run,
                    stockPath(*run, "RollGreedNeed", {"MainPanel", "RGNPanel01", "ButtonPass01"})));
    QVERIFY(roll.resolved && roll.winner.isEmpty());
    QCOMPARE(items.lootContents().at(0), roll.item);
    QCOMPARE(items.find(roll.item)->count, 2);
    const auto* action = stockPath(*run, "ContextActions", {"Actions", "Action01"});
    QCOMPARE(hoverIn(*run, action).name, QStringLiteral("Собрать добычу"));
    QVERIFY(clickIn(*run, childOf(action, "Button")));
    QVERIFY(items.lootBagOpen());
    run->pressKeyStroke(QStringLiteral("Esc"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!items.lootBagOpen() && world.lootAvailable());
    run->pressKeyStroke(QStringLiteral("Z"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(items.lootBagOpen());
    QVERIFY(clickIn(*run, stockPath(*run, "ContextLootBag", {"LootBag", "Money"})));
    QVERIFY(
        clickIn(*run, stockPath(*run, "ContextLootBag", {"LootBag", "Page", "Plate01", "Slot"})));
    QVERIFY(!items.lootBagOpen() && !world.lootAvailable());
    QVERIFY(!run->layout().isShown(*action));
    QVERIFY(!world.openLootBag() && !world.takeLootItem(0));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay, qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    for (auto* check : {run.get(), replay.get()}) {
        QVERIFY(!check->evaluate(QStringLiteral(
            "assert(received == 1 and not seenBag and #avatar.GetContextActions() == 0)")));
        QCOMPARE(check->world()->items().at(emu::ItemContainer::Inventory, 0),
                 std::optional{roll.item});
        QVERIFY(check->handlerErrors().empty());
    }
}

void TestEmuStock::clientContextBindings() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.loot = {};
    options.world.lootRolls = {};
    auto& actions = options.world.contextActions;
    QVERIFY(!actions.empty());
    const auto talk = actions.front();
    actions.assign(9, talk);
    for (auto&& [i, action] : std::views::enumerate(actions)) {
        action.priority = static_cast<int>(i);
        action.name = QStringLiteral("Talk %1").arg(i);
    }
    const auto script = QStringLiteral(R"lua(
        Global("talks", 0)
        common.RegisterEventHandler(function() talks = talks + 1 end, "EVENT_TALK_STARTED")
        local ids = avatar.GetContextActions()
        assert(#ids == 9 and userMods.FromWString(avatar.GetContextActionInfo(ids[1]).name) == "Talk 0")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && run->hasClientHud() && m_error.isEmpty(), qPrintable(m_error));
    const auto* panel = stockPath(*run, "ContextActions", {"Actions"});
    const auto* first = childOf(panel, "Action01");
    const auto* last = childOf(panel, "Action08");
    QCOMPARE(hoverIn(*run, first).name, QStringLiteral("Talk 8"));
    QCOMPARE(hoverIn(*run, last).name, QStringLiteral("Talk 1"));
    QCOMPARE(stockLabel(*run, childOf(first, "Shortcut")), QStringLiteral("Z"));
    QCOMPARE(stockLabel(*run, childOf(last, "Shortcut")), QStringLiteral("Ctrl+V"));
    const auto key = [&](const char* text) {
        run->pressKeyStroke(QString::fromLatin1(text), {}, emu::InputEntry::KeyRepeat::First);
    };
    key("Z");
    QVERIFY(
        !run->evaluate(QStringLiteral("assert(talks == 1); avatar.StopInteract(); "
                                      "binding.StartRebind('mission_actions','context_01',0)")));
    key("F8");
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        binding.ApplyRebind()
        assert(userMods.FromWString(binding.GetBind("Interface","Interact").keys[0][0]) == "F8")
    )lua")));
    QCOMPARE(stockLabel(*run, childOf(first, "Shortcut")), QStringLiteral("F8"));
    key("Z");
    QVERIFY(!run->evaluate(QStringLiteral("assert(talks == 1)")));
    key("F8");
    QVERIFY(!run->evaluate(QStringLiteral("assert(talks == 2); avatar.StopInteract()")));
    key("Ctrl+V");
    QVERIFY(!run->evaluate(QStringLiteral("assert(talks == 3)")));
    QVERIFY(run->handlerErrors().empty());

    actions.resize(8);
    options.world.loot.money = 1;
    options.world.loot.open = true;
    const auto full = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(full && full->hasClientHud(), qPrintable(m_error));
    const auto* eighth = stockPath(*full, "ContextActions", {"Actions", "Action08"});
    QCOMPARE(hoverIn(*full, eighth).name, QStringLiteral("Talk 0"));
    full->pressKeyStroke(QStringLiteral("Esc"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!full->world()->items().lootBagOpen());
    full->pressKeyStroke(QStringLiteral("Z"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(full->world()->items().lootBagOpen());
    QCOMPARE(hoverIn(*full, eighth).name, QStringLiteral("Talk 0"));
}

void TestEmuStock::clientRollQueue() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    auto& rolls = options.world.lootRolls.rolls;
    QCOMPARE(rolls.size(), 3U);
    const auto common = rolls.at(1);
    const auto master = rolls.front();
    rolls.clear();
    for (int i = 1; i <= 4; ++i) {
        for (auto roll : {common, master}) {
            roll.item.name = QStringLiteral("Lot %1").arg(i);
            rolls.push_back(std::move(roll));
        }
    }
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    run->step(1000);
    QVERIFY(clickIn(*run, stockPath(*run, "ContextLootBag", {"LootBag", "Selector", "Next"})));
    QVERIFY(clickIn(*run, stockPath(*run, "LootMaster",
                                    {"MainPanel", "MLPanel01", "DropdownWinner", "Button"})));
    QVERIFY(
        clickIn(*run, stockPath(*run, "LootMaster", {"MainPanel", "Recipients", "Recipient01"})));
    for (const auto* addon : {"ContextLootBag", "RollGreedNeed", "LootMaster", "ContextActions"}) {
        const auto* old = run->binding().stockForm(addon);
        QVERIFY(old);
        const auto name = QString::fromLatin1(addon);
        QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('%1')").arg(name)));
        run->step(1);
        QVERIFY(!run->binding().registry().alive(*old));
        QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('%1')").arg(name)));
        QVERIFY(run->binding().stockForm(addon) != old);
    }
    QCOMPARE(run->world()->items().rolls().front().remainingMs, 10996);
    QCOMPARE(
        stockLabel(*run, stockPath(*run, "ContextLootBag", {"LootBag", "Page", "Plate01", "Name"})),
        QStringLiteral("Кольцо из кургана"));
    QCOMPARE(stockLabel(*run, stockPath(*run, "LootMaster",
                                        {"MainPanel", "MLPanel01", "DropdownWinner", "TextLine"})),
             options.world.avatar.name);
    const auto* bag = stockPath(*run, "ContextLootBag", {"LootBag"});
    QVERIFY(bag && run->layout().isShown(*bag));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.CloseLootBag()")));
    QVERIFY(!run->layout().isShown(*bag));
    const auto* commonThird =
        stockPath(*run, "RollGreedNeed", {"MainPanel", "RGNPanel03", "ItemName03"});
    const auto* masterThird = stockPath(*run, "LootMaster", {"MainPanel", "MLPanel03", "ItemName"});
    for (const auto* label : {commonThird, masterThird})
        QCOMPARE(stockLabel(*run, label), QStringLiteral("Lot 3"));
    QVERIFY(clickIn(*run,
                    stockPath(*run, "RollGreedNeed", {"MainPanel", "RGNPanel01", "ButtonPass01"})));
    QCOMPARE(stockLabel(*run, commonThird), QStringLiteral("Lot 4"));
    QVERIFY(clickIn(*run, stockPath(*run, "LootMaster", {"MainPanel", "MLPanel01", "ButtonNgp"})));
    QCOMPARE(stockLabel(*run, masterThird), QStringLiteral("Lot 4"));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientServicesReloadDuringInteraction() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto reload = [&](const char* addon) {
        const auto* old = run->binding().stockForm(addon);
        QVERIFY(old);
        const auto name = QString::fromLatin1(addon);
        QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('%1')").arg(name)));
        QVERIFY(!run->binding().registry().alive(*old));
        QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('%1')").arg(name)));
        const auto* fresh = run->binding().stockForm(addon);
        QVERIFY(fresh && fresh != old && run->binding().registry().alive(*fresh));
    };
    const auto shown = [&](const char* addon, const char* name) {
        const auto* panel = childOf(run->binding().stockForm(addon), name);
        return panel && run->layout().isShown(*panel);
    };
    reload("ContextTalents");
    QVERIFY(run->pressBind("ToggleTalents"));
    QVERIFY(shown("ContextTalents", "Parent"));
    QVERIFY(run->pressBind("ToggleTalents"));
    QVERIFY(run->pressBind("Interact"));
    reload("NpcTalk");
    QVERIFY(shown("NpcTalk", "TalkPanel"));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.RequestVendor()")));
    reload("ContextVendorTrade");
    QVERIFY(shown("ContextVendorTrade", "ParentForm"));
    auto& world = *run->world();
    const auto* bag = childOf(run->binding().stockForm("ContextBag"), "Bag");
    const auto* potion = childOf(childOf(childOf(bag, "Area"), "SlotLine01"), "Item01");
    const auto original = world.items().at(emu::ItemContainer::Inventory, 0);
    QVERIFY(original);
    const auto balance = world.settings().money;
    // Another VM can change a stack between rendering it and the sale.
    --world.items().find(*original)->count;
    QVERIFY(clickIn(*run, potion, AddonRuntime::MouseButton::Right));
    QCOMPARE(world.settings().money, balance);
    QCOMPARE(world.items().at(emu::ItemContainer::Inventory, 0), original);
    QVERIFY(!run->evaluate(QStringLiteral("mailBox.Open()")));
    reload("MailBox");
    QVERIFY(shown("MailBox", "MailBox"));
    QVERIFY(!shown("ContextVendorTrade", "ParentForm"));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        Global("searches", 0)
        common.RegisterEventHandler(function() searches = searches + 1 end, "EVENT_AUCTION_SEARCH_RESULT")
        auction.Open(avatar.GetInteractorInfo().auctions[1])
        auction.Search({name = userMods.ToWString("зелье")}, AUCTION_ORDERFIELD_NONE, true, 1)
    )lua")));
    const auto* auction = childOf(run->binding().stockForm("ContextAuction"), "Main");
    const auto* name = childOf(childOf(childOf(auction, "Search"), "Name"), "EditLine");
    QVERIFY(clickIn(*run, name));
    QCOMPARE(run->focusedWidget(), name);
    reload("ContextAuction");
    QVERIFY(!run->focusedWidget());
    QVERIFY(shown("ContextAuction", "Main"));
    QVERIFY(!shown("MailBox", "MailBox"));
    run->step(16);
    run->step(16);
    QVERIFY(!run->evaluate(
        QStringLiteral("assert(searches == 1 and auction.GetAuctionsCount() == 1)")));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.StopInteract()")));
    QVERIFY(!shown("ContextAuction", "Main"));
    QVERIFY(!shown("NpcTalk", "TalkPanel"));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientWindowsUseKeyboardAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    options.world.loot.open = false; // Esc goes directly to the menu.
    const QString qualityPreset = QStringLiteral("VideoQualityPreset");
    const auto preset = std::ranges::find(options.world.options, qualityPreset,
                                         &emu::FixtureOption::sysCustomId);
    QVERIFY(preset != options.world.options.end());
    preset->baseIndex = std::numeric_limits<int>::max();
    const QString script = QStringLiteral(R"lua(
        Global("received", 0)
        common.RegisterEventHandler(function(p)
            assert(userMods.FromWString(p.text) == "/probe тест")
            received = received + 1
        end, "EVENT_UNKNOWN_SLASH_COMMAND")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run);
    using enum emu::InputEntry::KeyRepeat;
    const auto press = [&](const char* key) { run->pressKeyStroke(QString::fromLatin1(key), {}, First); };
    const auto panel = [&](std::string_view addon) {
        return childOf(run->binding().stockForm(addon), "MainPanel");
    };
    auto* const map = panel("Map");
    auto* const journal = panel("QuestLog");
    auto* const character = panel("ContextCharacter2");
    auto* const menu = panel("EscMenu");
    auto* const settings = panel("Options");
    for (const auto* form : {map, journal, character, menu, settings}) {
        QVERIFY(form);
        QVERIFY(!run->layout().isShown(*form));
    }

    const QKeyEvent russian(QEvent::KeyPress, u'Ь', Qt::NoModifier, QStringLiteral("ь"));
    QCOMPARE(app::playKeyOf(russian), QStringLiteral("M"));
    const QKeyEvent shiftEnter(QEvent::KeyPress, Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(app::playKeyOf(shiftEnter), QStringLiteral("Return"));
    const QKeyEvent ctrlTab(QEvent::KeyPress, Qt::Key_Tab, Qt::ControlModifier);
    QCOMPARE(app::playKeyOf(ctrlTab), QStringLiteral("Tab"));
    run->pressKeyStroke(app::playKeyOf(russian), russian.text(), First);
    QVERIFY(run->layout().isShown(*map));
    run->pressKeyStroke(QStringLiteral("M"), russian.text(), Repeat);
    QVERIFY(run->layout().isShown(*map));
    press("L");
    press("I");
    QVERIFY(run->layout().isShown(*journal) && run->layout().isShown(*character));
    press("Esc");
    QVERIFY(!run->layout().isShown(*character) && run->layout().isShown(*journal));
    press("Esc");
    press("Esc");
    QVERIFY(!run->layout().isShown(*map) && !run->layout().isShown(*journal));

    press("/");
    QVERIFY(run->focusedWidget());
    run->pressKeyStroke(QStringLiteral("P"), QStringLiteral("probe тест"), First);
    press("M");
    QVERIFY(!run->layout().isShown(*map));
    press("Return");
    QVERIFY(!run->focusedWidget());
    QVERIFY2(run->handlerErrors().empty(),
             run->handlerErrors().empty() ? "" : qPrintable(run->handlerErrors().front().message));
    QVERIFY(!run->evaluate(QStringLiteral("assert(received == 1)")));
    press("Return");
    press("Up");
    QCOMPARE(run->binding().textValues().value(*run->focusedWidget(), {}).value_or(QString{}),
             QStringLiteral("/probe тест"));
    press("Esc");
    QVERIFY(!run->layout().isShown(*menu));
    press("Esc");
    QVERIFY(run->layout().isShown(*menu));

    const auto click = [&run](const model::Widget* widget) { return clickIn(*run, widget); };
    const auto* const buttons = childOf(childOf(menu, "MainFrame"), "PanelButtons");
    QVERIFY(click(childOf(buttons, "ButtonShortcuts")));
    QVERIFY(run->layout().isShown(*settings));
    const auto* const mapRow = childOf(childOf(settings, "PageOptions"), "ToggleMap");
    QVERIFY(click(childOf(mapRow, "HotkeyPanelButtonLeft")));
    press("B");
    QVERIFY(run->world()->services().waitingRebind());
    press("F6");
    QVERIFY(click(childOf(settings, "ButtonAccept")));
    QVERIFY(run->layout().isShown(*menu));
    press("Esc");
    press("M");
    QVERIFY(!run->layout().isShown(*map));
    press("F6");
    QVERIFY(run->layout().isShown(*map));
    press("Esc");
    press("Esc");
    QVERIFY(click(childOf(buttons, "ButtonShortcuts")));
    QVERIFY(click(childOf(mapRow, "HotkeyPanelButtonLeft")));
    press("F7");
    press("Esc");
    QVERIFY(run->layout().isShown(*menu));
    press("Esc");
    press("F7");
    QVERIFY(!run->layout().isShown(*map));
    press("F6");
    QVERIFY(run->layout().isShown(*map));

    const auto recorded = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(recorded);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(replay);
    replay->replay(*recorded);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!replay->evaluate(QStringLiteral(
        "assert(received == 1 and common.GetAddonMainForm('Map'):GetChildChecked('MainPanel', false):IsVisibleEx())")));

    press("Esc");
    press("Esc");
    QVERIFY(click(childOf(buttons, "ButtonVideo")));
    const auto& optionWorld = run->world()->options();
    const auto qualityId = optionWorld.byCustomId(qualityPreset);
    QVERIFY(qualityId);
    QCOMPARE(optionWorld.state(*qualityId)->currentIndex, std::numeric_limits<int>::max());
    const model::Widget* qualityRow = nullptr;
    for (const auto* page : emu::WidgetRegistry::childrenOf(*settings))
        if (const auto* row = childOf(page, "VideoQualityPreset"); row != nullptr)
            qualityRow = row;
    QVERIFY(click(childOf(qualityRow, "ListPanelButtonRight")));
    QCOMPARE(optionWorld.state(*qualityId)->currentIndex, emu::OptionWorld::rangeOf(*preset) - 1);
}

void TestEmuStock::clientQuestTrackerAndMapReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    const auto run = testsupport::startAddon(*m_addon, options, QString{}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto path = [](model::Widget* widget, std::initializer_list<std::string_view> names) {
        for (const auto name : names)
            widget = childOf(widget, name);
        return widget;
    };
    const auto tracker = [&](AddonRuntime& r) {
        return childOf(r.binding().stockForm("QuestTracker"), "MainPanel");
    };
    const auto entries = [&](model::Widget* panel) {
        return path(panel, {"PanelContainer", "Quests"});
    };
    const auto wolf = [&](model::Widget* panel) -> model::Widget* {
        const auto* list = entries(panel);
        if (!list)
            return nullptr;
        for (auto* row : emu::WidgetRegistry::childrenOf(*list)) {
            const auto* label = path(row, {"QuestTaskPanel", "QuestTask"});
            if (run->layout().isShown(*row) &&
                stockLabel(*run, label).startsWith(QStringLiteral("Волки")))
                return row;
        }
        return nullptr;
    };
    auto* screen = tracker(*run);
    auto* row = wolf(screen);
    QVERIFY(row);
    QVERIFY(clickIn(*run, childOf(row, "ButtonToggleSubTask")));
    const auto* counter = path(row, {"CounterContainer", "Objective1", "CounterText"});
    QVERIFY(counter && run->layout().isShown(*counter));
    QVERIFY(stockLabel(*run, counter).contains(QStringLiteral("7/12")));
    QVERIFY(!path(row, {"CounterContainer", "Objective3"}));
    const auto* collapse = path(screen, {"ToolbarPanel", "ButtonToggleHide"});
    QVERIFY(clickIn(*run, collapse));
    QVERIFY(!run->layout().isShown(*counter));
    QVERIFY(clickIn(*run, collapse));
    QVERIFY(run->layout().isShown(*counter));
    const auto* filter = path(screen, {"ToolbarPanel", "ButtonToggleMode"});
    QVERIFY(clickIn(*run, filter));
    QVERIFY(clickIn(*run, filter));
    QVERIFY(!wolf(screen));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.SetCurrentQuest(avatar.GetQuestBook()[1])")));
    QVERIFY(wolf(screen));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.SetCurrentQuest(nil)")));
    QVERIFY(!wolf(screen));
    QVERIFY(clickIn(*run, filter));
    row = wolf(screen);
    QVERIFY(row);
    const auto popup = [&](std::string_view name) {
        return path(run->binding().stockForm("ContextPopup"), {"Popup", "Container", name});
    };
    const auto* title = path(row, {"QuestTaskPanel", "QuestTaskButton"});
    QVERIFY(clickIn(*run, title, AddonRuntime::MouseButton::Right));
    QVERIFY(clickIn(*run, popup("LinePanel01")));
    QCOMPARE(run->world()->quests().current(), std::optional<std::size_t>{0});
    row = wolf(screen);
    QVERIFY(row);
    QVERIFY(clickIn(*run, path(row, {"QuestTaskPanel", "QuestTaskButton"}),
                    AddonRuntime::MouseButton::Right));
    QVERIFY(clickIn(*run, popup("LinePanel02")));
    auto* log = childOf(run->binding().stockForm("QuestLog"), "MainPanel");
    QVERIFY(log && run->layout().isShown(*log));
    QVERIFY(clickIn(*run, path(log, {"BottomPanel", "ShowOnMap"})));
    auto* map = childOf(run->binding().stockForm("Map"), "MainPanel");
    QVERIFY(map && run->layout().isShown(*map));
    const auto right = [&](AddonRuntime& r) {
        return path(r.binding().stockForm("Map"),
                    {"MainPanel", "LayoutMain", "LayoutFrameRight", "QuestTrackerPanel"});
    };
    auto* const horizontal = path(map, {"LayoutMain", "LayoutFrameLeft", "LayoutFrameLeftHor"});
    auto* const markers = path(horizontal, {"LayoutFrameLeftVert", "MapEnginePanel", "Markers"});
    const auto mark = [&](const char* name) { return childOf(markers, name); };
    const auto visible = [&](const model::Widget* widget) {
        return widget && run->layout().isShown(*widget);
    };
    QVERIFY(wolf(right(*run)));
    QVERIFY(visible(mark("MarkQuestObjective1")));
    QVERIFY(visible(mark("MarkQuestObjective2")));
    QVERIFY(!visible(mark("MarkQuestObjective3")));
    QVERIFY(visible(mark("MarkQuestZone1")));
    QVERIFY(run->binding().textures().value(*mark("MarkQuestObjective1")).value_or(nullptr));
    QVERIFY(clickIn(*run, mark("MarkQuestObjective2")));
    QVERIFY(visible(path(wolf(right(*run)), {"CounterContainer", "Objective1", "CounterText"})));

    // Wolves at (980, 1010) on the default map (700, 300, 1000, 1000).
    // The map's north points up, including immediately after resizing.
    const auto objectiveOnMap = [&] {
        const auto bounds = run->layout().rectOf(*markers);
        const auto point = centreOf(*run, mark("MarkQuestObjective1"));
        return bounds && point && qAbs(point->x - (bounds->x + 0.28F * bounds->w)) <= 1.0F &&
               qAbs(point->y - (bounds->y + 0.29F * bounds->h)) <= 1.0F;
    };
    QVERIFY(objectiveOnMap());
    run->resizeScreen(1450, 900);
    QVERIFY(objectiveOnMap());
    const auto selectZone = [&](const char* name) {
        return clickIn(*run,
                       path(horizontal, {"ToolbarPanel", "DropdownBarL2", "DropdownBarButton"})) &&
               clickIn(*run, path(map, {"ZoneMenu", "DropdownContainer", name}));
    };
    QVERIFY(selectZone("Zone3"));
    QVERIFY(!wolf(right(*run)));
    QVERIFY(!visible(mark("MarkQuestObjective1")));
    QVERIFY(selectZone("Zone2"));
    QVERIFY(wolf(right(*run)));
    QVERIFY(visible(mark("MarkQuestObjective1")) && !visible(mark("MarkQuestObjective2")));
    QVERIFY(!visible(mark("MarkQuestZone1")));
    QVERIFY(run->pressBind("ToggleMap"));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateReloadManagedAddon('QuestTracker')")));
    screen = tracker(*run);
    QVERIFY(screen && wolf(screen));
    const auto recorded = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(recorded);
    const auto replay = testsupport::startAddon(*m_addon, options, QString{}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*recorded);
    QCOMPARE(replay->world()->quests().current(), run->world()->quests().current());
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(replay->handlerErrors().empty());

    // A counter may be hidden in the list yet independently request a map marker.
    auto& quest = *run->world()->quests().at(0);
    auto& goal = quest.objectives.front();
    goal.internal = true;
    goal.alwaysShowMarker = false;
    QVERIFY(run->pressBind("ToggleMap"));
    run->step(16);
    QVERIFY(!visible(mark("MarkQuestObjective1")));
    goal.alwaysShowMarker = true;
    run->step(16);
    QVERIFY(visible(mark("MarkQuestObjective1")));
    goal.progress = goal.required;
    run->step(16);
    QVERIFY(!visible(mark("MarkQuestObjective1")));
    quest.state = emu::QuestState::ReadyToReturn;
    run->step(16);
    QVERIFY(visible(mark("MarkQuestReturn1")));
    QVERIFY(!visible(mark("MarkQuestZone1")));
    QVERIFY(clickIn(*run, mark("MarkQuestReturn1")));
    QVERIFY(clickIn(*run, path(right(*run), {"ToolbarPanel", "ButtonMakeCurrent"})));
    QVERIFY(!run->world()->quests().current());
    // The destination may be on another map even when the quest has no home zone.
    quest.zonesMap.clear();
    quest.returnLocation = goal.locations.back();
    QVERIFY(clickIn(*run, path(right(*run), {"ToolbarPanel", "ButtonQuestLog"})));
    QVERIFY(visible(log));
    QVERIFY(clickIn(*run, path(log, {"BottomPanel", "ShowOnMap"})));
    QCOMPARE(stockLabel(*run, path(horizontal, {"ToolbarPanel", "DropdownBarL2", "DropdownBarText"})),
             QStringLiteral("Светлолесье"));
    QVERIFY(visible(mark("MarkQuestReturn1")));
}

void TestEmuStock::clientStableAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto shown = [&](const model::Widget* widget) {
        return widget && run->layout().isShown(*widget);
    };
    const auto* main = childOf(run->binding().stockForm("ContextStable"), "MainPanel");
    const auto* stable = childOf(main, "StableTab");
    const auto* exo = childOf(main, "ExoTab");
    const auto* tabs = childOf(main, "TabsPanel");
    const auto* plate = childOf(run->binding().stockForm("Plates"), "Mount");
    const auto* health = childOf(childOf(plate, "Bar"), "Health");
    const auto* bar = childOf(run->binding().stockForm("ContextActionbar"), "ActionBar");
    const auto* cast = childOf(run->binding().stockForm("Castbar"), "MainPanel");
    const auto* first = childOf(bar, "Action01");
    const auto* second = childOf(bar, "Action02");
    const auto* mounts = childOf(childOf(stable, "MountSelect"), "Slots");
    const auto* skins = childOf(childOf(stable, "SkinSelect"), "Slots");
    const auto* horse = childOf(mounts, "MountSlot01");
    const auto* bay = childOf(skins, "SkinSlot01");
    const auto& world = *run->world();
    QVERIFY(shown(plate) && !shown(main));
    QCOMPARE(stockLabel(*run, childOf(health, "Text")), QStringLiteral("940 / 1200"));
    QVERIFY(shown(childOf(health, "Gauge")) && !shown(childOf(plate, "Hungry")));
    key("J");
    QVERIFY(shown(stable) && !shown(exo));
    QVERIFY(shown(childOf(horse, "Selected")) && shown(childOf(horse, "Star")));
    QCOMPARE(stockLabel(*run, childOf(stable, "Name")), QStringLiteral("Боевой конь"));
    QVERIFY(clickIn(*run, bay));
    QCOMPARE(world.mounts().activeSkin()->skin, 0U);
    QVERIFY(clickIn(*run, childOf(mounts, "MountSlot03")));
    QCOMPARE(world.mounts().active(), 0U);
    const auto* stats = childOf(childOf(stable, "MountStats"), "Bottom");
    QVERIFY(clickIn(*run, childOf(childOf(stats, "FeedSpinner"), "BtnRight")));
    QVERIFY(clickIn(*run, childOf(stable, "ButtonFeed")));
    QCOMPARE(world.mounts().stable().foodCount, 10);
    QCOMPARE(world.mounts().at(2)->satiationMs, 3'600'000);
    QVERIFY(clickIn(*run, horse));
    const auto drag = [&](const model::Widget* from, const model::Widget* to) {
        const auto start = centreOf(*run, from);
        const auto end = centreOf(*run, to);
        if (!start || !end || !run->press(start->x, start->y))
            return false;
        run->moveCursor(end->x, end->y);
        const bool preview = run->canvasHooks().dragPreview().has_value();
        run->release(end->x, end->y);
        return preview;
    };
    QVERIFY(drag(horse, first));
    QVERIFY(drag(bay, second));
    QVERIFY(drag(childOf(childOf(stable, "MetamorphPanel"), "Slot"), childOf(bar, "Action03")));
    QVERIFY(clickIn(*run, childOf(tabs, "Exo")));
    QVERIFY(shown(exo) && !shown(stable));
    QVERIFY(drag(childOf(main, "Preview"), childOf(bar, "Action04")));
    const auto check = QStringLiteral(R"lua(
        assert(apitype(mount.GetInfo(mount.GetExoMount()).image) == "TextureId")
        assert(apitype(mount.GetSkinInfo(mount.GetMountSkins(mount.GetExoMount())[0]).image) == "TextureId")
        assert(avatar.GetActionInfo(0).id == mount.GetMounts()[0])
        assert(avatar.GetActionInfo(1).id == mount.GetMountSkins(mount.GetMounts()[0])[0])
        assert(avatar.GetActionInfo(2).type == ACTION_TYPE_MOUNT_METAMORPH)
        assert(avatar.GetActionInfo(3).id == mount.GetExoMount())
    )lua");
    QVERIFY(!run->evaluate(check));
    QVERIFY(hoverIn(*run, second).name.contains(QStringLiteral("Гнедой")));
    QVERIFY(clickIn(*run, childOf(exo, "ButtonMount")));
    const auto* icon = childOf(cast, "Icon");
    QVERIFY(shown(icon) && run->binding().textures().value(*icon).value_or(nullptr));
    QCOMPARE(stockLabel(*run, childOf(cast, "CastName")), QStringLiteral("Экзоскелет"));
    QVERIFY(shown(cast));
    run->step(1499);
    QCOMPARE(world.mounts().active(), 0U);
    run->step(1);
    QVERIFY(!shown(cast) && shown(plate));
    QCOMPARE(world.mounts().active(), 1U);
    QCOMPARE(stockLabel(*run, childOf(health, "Text")), QStringLiteral("800 / 800"));
    QVERIFY(clickIn(*run, childOf(childOf(exo, "GoldenCorner"), "CornerCross")));
    QVERIFY(!shown(main));
    key("1");
    QVERIFY(shown(cast));
    run->step(3000);
    QCOMPARE(world.mounts().active(), 0U);
    QVERIFY(clickIn(*run, second));
    QVERIFY(!shown(plate) && !world.mounts().active());
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!replay->evaluate(check));
    QCOMPARE(replay->world()->mounts().stable().foodCount, 10);
    QVERIFY(!replay->world()->mounts().active());

    QVERIFY(!run->evaluate(QStringLiteral("avatar.SetActiveBuild(1)")));
    QCOMPARE(world.activeBuildIndex(), 1);
    QVERIFY(!run->evaluate(QStringLiteral("avatar.SetActiveBuild(0)")));
    QVERIFY(!run->evaluate(check));

    QVERIFY(run->pressBind("ToggleStable"));
    QVERIFY(clickIn(*run, childOf(tabs, "Stable")));
    const auto* lock = childOf(run->binding().stockForm("ActionbarControls"), "Locked");
    QVERIFY(clickIn(*run, lock));
    QVERIFY(!drag(horse, second));
    QVERIFY(clickIn(*run, lock));
    run->world()->setCombat(emu::WorldHost::CombatState::Fighting);
    QVERIFY(!drag(horse, second));
    run->world()->setCombat(emu::WorldHost::CombatState::Idle);
    const auto from = centreOf(*run, horse);
    const auto to = centreOf(*run, second);
    QVERIFY(from && to && run->press(from->x, from->y));
    run->moveCursor(to->x, to->y);
    QVERIFY(run->canvasHooks().dragPreview());
    key("Esc");
    run->release(to->x, to->y);
    QVERIFY(shown(main) && !run->evaluate(check));
    key("Esc");
    QVERIFY(!shown(main));

    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        common.GetAddonMainForm("Plates"):GetChildChecked("Mount", false):Show(false)
        mount.Ride(mount.GetMountSkins(mount.GetMounts()[0])[0])
    )lua")));
    run->step(3000);
    QVERIFY(world.mounts().active() && !shown(plate));
    QVERIFY(!run->evaluate(QStringLiteral("binding.StartRebind('Interface','ToggleStable',0)")));
    key("F8");
    QVERIFY(!run->evaluate(QStringLiteral("binding.ApplyRebind()")));
    key("J");
    QVERIFY(!shown(main));
    key("F8");
    QVERIFY(shown(main));
    key("Esc");
    QVERIFY(!shown(main));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('ContextStable')")));
    QVERIFY(!run->pressBind("ToggleStable"));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('ContextStable')")));
    QVERIFY(run->pressBind("ToggleStable"));
    QVERIFY(shown(childOf(run->binding().stockForm("ContextStable"), "MainPanel")));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientStablePagesAndEmptyStable() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    auto& data = options.world.stable;
    const auto horse = data.mounts.front();
    data.mounts.resize(15, horse);
    data.mounts.back().name = QStringLiteral("Last horse");
    data.mounts.back().skins.resize(10, horse.skins.front());
    data.mounts.back().skins.back().name = QStringLiteral("Last look");
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->pressBind("ToggleStable"));
    const auto* main = childOf(run->binding().stockForm("ContextStable"), "MainPanel");
    const auto* tab = childOf(main, "StableTab");
    const auto* mounts = childOf(tab, "MountSelect");
    const auto* skins = childOf(tab, "SkinSelect");
    QVERIFY(clickIn(*run, childOf(mounts, "Next")));
    QVERIFY(clickIn(*run, childOf(childOf(mounts, "Slots"), "MountSlot01")));
    QCOMPARE(stockLabel(*run, childOf(tab, "Name")), QStringLiteral("Last horse"));
    QVERIFY(clickIn(*run, childOf(skins, "Next")));
    QVERIFY(clickIn(*run, childOf(childOf(skins, "Slots"), "SkinSlot01")));
    QCOMPARE(stockLabel(*run, childOf(main, "SkinName")), QStringLiteral("Last look"));
    QVERIFY(clickIn(*run, childOf(tab, "ButtonMount")));
    run->step(3000);
    QCOMPARE(run->world()->mounts().active(), 14U);
    QCOMPARE(run->world()->mounts().activeSkin()->skin, 9U);
    const auto* plate = childOf(run->binding().stockForm("Plates"), "Mount");
    const auto* hungry = childOf(plate, "Hungry");
    QVERIFY(hungry && !run->layout().isShown(*hungry));
    QVERIFY(
        !run->evaluate(QStringLiteral("mount.Ride(mount.GetMountSkins(mount.GetMounts()[2])[0])")));
    run->step(3000);
    QVERIFY(run->layout().isShown(*hungry));
    QVERIFY(!run->evaluate(QStringLiteral("mount.Feed(mount.GetActive())")));
    QVERIFY(!run->layout().isShown(*hungry));
    data = {};
    const auto empty = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(empty && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(empty->pressBind("ToggleStable"));
    const auto* panel = childOf(empty->binding().stockForm("ContextStable"), "MainPanel");
    const auto* animals = childOf(panel, "StableTab");
    QVERIFY(animals && empty->layout().isShown(*animals));
    QVERIFY(!empty->layout().isShown(*childOf(animals, "ButtonMount")));
    QVERIFY(clickIn(*empty, childOf(childOf(panel, "TabsPanel"), "Exo")));
    QVERIFY(!empty->layout().isShown(*childOf(panel, "Preview")));
}

void TestEmuStock::clientStackSplitAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    auto& contents = options.world.containers.front().filled;
    std::erase_if(contents, [](const auto& pair) { return pair.first > 0 && pair.first < 6; });
    using enum emu::ItemContainer;
    using enum emu::KeyboardFlag;
    options.world.containers.push_back({.slotType = Deposite, .size = 12});
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    QVERIFY(run->pressBind("ToggleBag"));
    const auto* row = stockPath(*run, "ContextBag", {"Bag", "Area", "SlotLine01"});
    const auto* potion = childOf(row, "Item01");
    const auto& items = run->world()->items();
    const auto original = items.at(Inventory, 0);
    QVERIFY(original && items.find(*original));
    const auto move = [&](const model::Widget* from, const model::Widget* to,
                          emu::KeyboardFlag flag) {
        const auto start = centreOf(*run, from);
        const auto end = centreOf(*run, to);
        QVERIFY(start && end && run->press(start->x, start->y));
        run->moveCursor(end->x, end->y);
        run->release(end->x, end->y, AddonRuntime::MouseButton::Left, std::to_underlying(flag));
    };
    const auto count = [&items](emu::ItemContainer container, int slot) {
        const auto item = items.at(container, slot);
        return item && items.find(*item) ? items.find(*item)->count : 0;
    };
    move(potion, childOf(row, "Item02"), Shift);
    QCOMPARE(count(Inventory, 1), 1);
    QCOMPARE(count(Inventory, 0), 11);
    QVERIFY(items.at(Inventory, 1) != original);
    move(potion, childOf(row, "Item03"), Ctrl);
    QCOMPARE(count(Inventory, 2), 5);
    QCOMPARE(count(Inventory, 0), 6);
    move(potion, childOf(row, "Item04"), Alt);
    const auto* panel = stockPath(*run, "ContextDragNDrop", {"Split"});
    QVERIFY(panel && run->layout().isShown(*panel));
    QCOMPARE(run->focusedWidget(), childOf(childOf(panel, "Spinner"), "Edit"));
    QCOMPARE(stockLabel(*run, childOf(childOf(panel, "Icon"), "Count")), QStringLiteral("3"));
    run->pressControlKey(emu::InputEntry::ControlKey::Escape);
    QVERIFY(!run->focusedWidget() && !run->layout().isShown(*panel));
    QVERIFY(!items.at(Inventory, 3));
    move(potion, childOf(row, "Item04"), Alt);
    QVERIFY(clickIn(*run, childOf(childOf(panel, "Spinner"), "BtnLeft")));
    QVERIFY(clickIn(*run, childOf(panel, "BtnAssept")));
    QCOMPARE(count(Inventory, 3), 2);
    QCOMPARE(count(Inventory, 0), 4);
    QCOMPARE(items.at(Inventory, 0), original);
    // A changed stack cannot satisfy an earlier request for a different count.
    move(potion, childOf(row, "Item05"), Alt);
    QVERIFY(run->layout().isShown(*panel));
    QVERIFY(!run->evaluate(QStringLiteral(
        "containerLib.MoveSlotItem(ITEM_CONT_INVENTORY, 0, ITEM_CONT_INVENTORY, 5, 1)")));
    QVERIFY(!run->focusedWidget() && !run->layout().isShown(*panel));
    QVERIFY(!items.at(Inventory, 4));
    move(potion, childOf(row, "Item05"), Alt);
    QVERIFY(!run->evaluate(QStringLiteral("common.StateReloadManagedAddon('ContextDragNDrop')")));
    QVERIFY(!run->focusedWidget() && !run->binding().registry().alive(*panel));
    panel = stockPath(*run, "ContextDragNDrop", {"Split"});
    QVERIFY(panel && !run->layout().isShown(*panel));
    QVERIFY(run->pressBind("ToggleDeposit"));
    const auto* plate = stockPath(*run, "ContextDepositeBox",
                                  {"MainPanel", "DepositeBoxContainer", "__Border", "__Content",
                                   "DepositeBoxContentInner", "SlotsPlate01"});
    const auto* first = childOf(plate, "Slot01");
    move(potion, first, Shift);
    QCOMPARE(items.at(Deposite, 0), original);
    QCOMPARE(count(Deposite, 0), 3);
    move(first, childOf(plate, "Slot02"), Ctrl);
    QCOMPARE(count(Deposite, 0), 2);
    QCOMPARE(count(Deposite, 1), 1);
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    for (const auto container : {Inventory, Deposite}) {
        const auto& replayed = replay->world()->items();
        QCOMPARE(replayed.contentsOf(container), items.contentsOf(container));
        for (const auto& [slot, id] : replayed.contentsOf(container)) {
            QVERIFY(replayed.find(id));
            QCOMPARE(replayed.find(id)->count, count(container, slot));
        }
    }
}

void TestEmuStock::clientVendorQuantityAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    QVERIFY(run->pressBind("Interact"));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.RequestVendor()")));
    const auto* frame = stockPath(*run, "ContextVendorTrade", {"ParentForm", "BackFrame"});
    const auto* first = childOf(frame, "Plate01");
    const auto* second = childOf(frame, "Plate02");
    const auto& world = *run->world();
    const auto money = world.settings().money;
    const auto shifted = [&](const model::Widget* widget, AddonRuntime::MouseButton button) {
        const auto point = centreOf(*run, widget);
        QVERIFY(point && run->click(point->x, point->y, button, AddonRuntime::ClickKind::Single,
                                    std::to_underlying(emu::KeyboardFlag::Shift)));
    };
    const auto* panel = stockPath(*run, "ContextSplitstack", {"BuyItemsStack"});
    QVERIFY(panel && !run->layout().isShown(*panel));
    using enum AddonRuntime::MouseButton;
    shifted(first, Left);
    QCOMPARE(world.settings().money, money);
    shifted(first, Right);
    QVERIFY(run->layout().isShown(*panel));
    const auto* edit = childOf(panel, "Edit");
    QCOMPARE(run->focusedWidget(), childOf(childOf(edit, "EditLineBack"), "EditLine"));
    const auto* accept = childOf(panel, "Accept");
    QVERIFY(accept && !accept->Enabled.value_or(true));
    run->typeText(QStringLiteral("6"));
    run->pressControlKey(emu::InputEntry::ControlKey::Enter);
    QVERIFY(run->layout().isShown(*panel) && !accept->Enabled.value_or(true));
    QVERIFY(clickIn(*run, first)); // Modal, no purchase through the panel.
    QCOMPARE(world.settings().money, money);
    run->pressKeyStroke(QStringLiteral("Esc"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!run->focusedWidget() && !run->layout().isShown(*panel));
    shifted(first, Right);
    QVERIFY(clickIn(*run, childOf(edit, "Increment")));
    QVERIFY(clickIn(*run, childOf(edit, "Increment")));
    QVERIFY(accept->Enabled.value_or(true));
    QVERIFY(clickIn(*run, accept));
    QCOMPARE(world.settings().money, money - 600);
    QCOMPARE(world.npc().interactors().front().stock.front().quantity, 3);
    shifted(second, Right);
    run->typeText(QStringLiteral("23"));
    run->pressKeyStroke(QStringLiteral("Enter"), {}, emu::InputEntry::KeyRepeat::First);
    QCOMPARE(world.settings().money, money - 600 - 23LL * 150);
    QVERIFY(!run->focusedWidget() && !run->layout().isShown(*panel));
    shifted(first, Right);
    QVERIFY(!run->evaluate(QStringLiteral("avatar.Buy(avatar.GetVendorList()[0].id, 1)")));
    QVERIFY(!run->focusedWidget() && !run->layout().isShown(*panel));
    shifted(first, Right);
    QVERIFY(!run->evaluate(QStringLiteral("common.StateReloadManagedAddon('ContextSplitstack')")));
    QVERIFY(!run->focusedWidget() && !run->binding().registry().alive(*panel));
    shifted(first, Right);
    QVERIFY(run->focusedWidget());
    QVERIFY(!run->evaluate(QStringLiteral("avatar.StopInteract()")));
    QVERIFY(!run->focusedWidget());
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QCOMPARE(replay->world()->settings().money, money - 900 - 23LL * 150);
    QCOMPARE(replay->world()->npc().interactors().front().stock.front().quantity, 2);
    QCOMPARE(replay->world()->items().contentsOf(emu::ItemContainer::Inventory),
             world.items().contentsOf(emu::ItemContainer::Inventory));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientNpcVendorAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto* talk = childOf(run->binding().stockForm("NpcTalk"), "TalkPanel");
    const auto* choices = childOf(talk, "TalkListPanel");
    const auto* vendor = childOf(run->binding().stockForm("ContextVendorTrade"), "ParentForm");
    const auto* stock = childOf(vendor, "BackFrame");
    const auto* tabs = childOf(vendor, "TabPanel");
    const auto* bag = childOf(run->binding().stockForm("ContextBag"), "Bag");
    const auto* potion = childOf(childOf(childOf(bag, "Area"), "SlotLine01"), "Item01");
    const auto& world = *run->world();
    using enum emu::ItemContainer;
    using enum emu::NpcService;
    key("Z");
    QVERIFY(talk && run->layout().isShown(*talk));
    QVERIFY(!world.containerInteracting(Deposite));
    QCOMPARE(stockLabel(*run, childOf(talk, "CueText")), QStringLiteral("Чего надо?"));
    QVERIFY(clickIn(*run, childOf(choices, "TalkEntry02")));
    QCOMPARE(world.npc().cueIndex(), 2U);
    QVERIFY(clickIn(*run, childOf(childOf(talk, "ButtonsPanel"), "Back")));
    QCOMPARE(world.npc().cueIndex(), 0U);
    QVERIFY(clickIn(*run, childOf(choices, "TalkEntry03")));
    QCOMPARE(world.npc().service(), Vendor);
    QVERIFY(vendor && run->layout().isShown(*vendor) && !run->layout().isShown(*talk));
    const auto* first = childOf(stock, "Plate01");
    QCOMPARE(hoverIn(*run, first).name, QStringLiteral("Факел"));
    const auto original = world.items().at(Inventory, 0);
    const auto balance = world.settings().money;
    QVERIFY(original && clickIn(*run, potion, AddonRuntime::MouseButton::Right));
    QVERIFY(!world.items().at(Inventory, 0));
    QCOMPARE(world.settings().money, balance + 1800);
    QVERIFY(clickIn(*run, childOf(tabs, "TabBuyback")));
    QVERIFY(clickIn(*run, first));
    QCOMPARE(world.items().at(Inventory, 0), original);
    QCOMPARE(world.items().find(*original)->count, 12);
    QCOMPARE(world.settings().money, balance);
    const auto from = centreOf(*run, potion);
    const auto to = centreOf(*run, first);
    QVERIFY(from && to && run->press(from->x, from->y));
    run->moveCursor(to->x, to->y);
    run->release(to->x, to->y);
    QCOMPARE(world.settings().money, balance + 1800);
    QVERIFY(clickIn(*run, first));
    QCOMPARE(world.settings().money, balance);
    QVERIFY(clickIn(*run, childOf(tabs, "TabPlayerTrade")));
    QCOMPARE(hoverIn(*run, first).name, QStringLiteral("Потёртый клинок"));
    QVERIFY(clickIn(*run, childOf(tabs, "TabTrade")));
    QVERIFY(clickIn(*run, first));
    QCOMPARE(world.settings().money, balance - 300);
    key("Esc");
    QCOMPARE(world.npc().service(), Dialogue);
    QVERIFY(run->layout().isShown(*talk));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QCOMPARE(replay->world()->settings().money, balance - 300);
    QCOMPARE(replay->world()->items().at(Inventory, 0), original);
    QCOMPARE(replay->world()->items().find(*original)->count, 12);
    QCOMPARE(replay->world()->npc().interactors().front().stock.front().quantity, 4);
    QVERIFY(clickIn(*run, childOf(choices, "TalkEntry04")));
    QVERIFY(world.containerOpen(Deposite));
    key("Esc");
    QCOMPARE(world.npc().service(), Dialogue);
    QVERIFY(!world.containerOpen(Deposite) && run->layout().isShown(*talk));
    QVERIFY(clickIn(*run, childOf(choices, "TalkEntry04")));
    QVERIFY(world.containerOpen(Deposite));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.StopInteract()")));
    QVERIFY(!world.containerOpen(Deposite) && !world.npc().interlocutor());
    const auto merchant = world.roster().uniqueUnitNamed(u"Торговец Ждан");
    QVERIFY(merchant);
    run->world()->setTargetSlot(merchant, emu::WorldHost::TargetInput::AlreadyRecorded);
    run->step(16);
    const auto* target = childOf(run->binding().stockForm("Plates"), "Target");
    QVERIFY(clickIn(*run, childOf(childOf(target, "Frame"), "Portrait"),
                    AddonRuntime::MouseButton::Right));
    const auto* menu = childOf(run->binding().stockForm("ContextPopup"), "Popup");
    const auto* row = childOf(childOf(menu, "Container"), "LinePanel01");
    QVERIFY(clickIn(*run, childOf(row, "LineButton")));
    QVERIFY(run->layout().isShown(*talk));
    key("Esc");
    QVERIFY(!world.npc().interlocutor());
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        common.RegisterEventHandler(function() avatar.StopInteract() end, 'EVENT_TALK_STARTED')
    )lua")));
    key("Z");
    QVERIFY(!world.npc().interlocutor() && !run->layout().isShown(*talk));
}

void TestEmuStock::clientTalentsAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto script = QStringLiteral(R"lua(
        Global("commits", 0)
        common.RegisterEventHandler(function()
            assert(avatar.GetViewedBuildFreeTalentPoints() == 11)
            assert(avatar.GetViewedBuildFreeRubyPoints() == 3)
            commits = commits + 1
        end, "EVENT_TALENTS_CHANGED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto* main = childOf(run->binding().stockForm("ContextTalents"), "Parent");
    const auto* base = childOf(main, "BaseWindow");
    const auto* first = childOf(base, "BasePanel11");
    const auto* last = childOf(base, "BasePanel46");
    const auto* fields = childOf(main, "TalentWindow");
    const auto* tabs = childOf(main, "Tabs");
    const auto& tree = run->world()->talents();
    QVERIFY(main && !run->layout().isShown(*main));
    key("N");
    QVERIFY(run->layout().isShown(*main));
    QVERIFY(hoverIn(*run, first).active);
    QVERIFY(clickIn(*run, first)); // Already learned.
    QCOMPARE(tree.storedCount(), 0U);
    QVERIFY(clickIn(*run, childOf(base, "BasePanel13")));
    QCOMPARE(tree.storedCount(), 1U);
    QVERIFY(clickIn(*run, childOf(main, "ResetButton")));
    QCOMPARE(tree.storedCount(), 0U);
    QVERIFY(clickIn(*run, last));
    QVERIFY(tree.storedBase(3, 5));
    QVERIFY(clickIn(*run, childOf(main, "ChooseField03")));
    const auto* ruby = childOf(fields, "FieldButton54");
    QVERIFY(hoverIn(*run, ruby).active);
    QVERIFY(clickIn(*run, ruby));
    QVERIFY(tree.storedField(2, 4, 3));
    QVERIFY(clickIn(*run, childOf(childOf(main, "CommitButtonHolder"), "CommitButton")));
    const auto learned = QStringLiteral(R"lua(
        assert(commits == 1)
        assert(avatar.GetBaseTalentInfo(3, 5).currentRank == 1)
        assert(avatar.GetFieldTalentInfo(2, 4, 3).currentRank == 1)
        assert(avatar.GetViewedBuildFreeTalentPoints() == 11)
        assert(avatar.GetViewedBuildFreeRubyPoints() == 3)
    )lua");
    QVERIFY(!run->evaluate(learned));
    QVERIFY(clickIn(*run, childOf(tabs, "Tab03")));
    QCOMPARE(tree.viewedBuild(), 2);
    QCOMPARE(tree.freeTalentPoints(), 12);
    QVERIFY(clickIn(*run, childOf(tabs, "Tab02")));
    QVERIFY(clickIn(*run, childOf(main, "Activate")));
    QCOMPARE(run->world()->activeBuildIndex(), 1);
    QVERIFY(!run->evaluate(QStringLiteral("avatar.SetActiveBuild(0)")));
    key("Esc");
    QVERIFY(!run->layout().isShown(*main));
    QVERIFY(!run->evaluate(QStringLiteral("binding.StartRebind('Interface','ToggleTalents',0)")));
    key("F8");
    QVERIFY(!run->evaluate(QStringLiteral("binding.ApplyRebind()")));
    key("N");
    QVERIFY(!run->layout().isShown(*main));
    key("F8");
    QVERIFY(run->layout().isShown(*main));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!replay->evaluate(learned));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());

    options.world.talents.base.lines = 7;
    options.world.talents.base.layers = 11;
    const auto extra = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(extra && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(extra->pressBind("ToggleTalents"));
    const auto* panel = childOf(extra->binding().stockForm("ContextTalents"), "Parent");
    for (int page = 1; page <= 3; ++page)
        QVERIFY(clickIn(*extra, childOf(panel, "Next")));
    QVERIFY(clickIn(*extra, childOf(childOf(panel, "BaseWindow"), "BasePanel11")));
    QVERIFY(extra->world()->talents().storedBase(10, 6));
}

void TestEmuStock::clientEmotionsAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto* chat = run->binding().stockForm("ChatLog");
    const auto* buttons = childOf(childOf(chat, "Dock"), "Emotes");
    const auto* panel = childOf(childOf(chat, "Area"), "Panel01");
    const auto* log = childOf(childOf(panel, "Container"), "ChatMessages");
    const auto* form = run->binding().stockForm("ContextEmotions");
    const auto* emotes = childOf(form, "PanelEmote");
    const auto* mood = childOf(form, "PanelMood");
    const auto* wave = childOf(emotes, "Emote01");
    const auto* bar = childOf(run->binding().stockForm("ContextActionbar"), "ActionBar");
    const auto* first = childOf(bar, "Action01");
    QVERIFY(clickIn(*run, childOf(buttons, "Emotes")));
    QVERIFY(emotes && run->layout().isShown(*emotes));
    QVERIFY(hoverIn(*run, wave).description.contains(QStringLiteral("/wave")));
    QVERIFY(clickIn(*run, wave));
    run->sendChatLine(QStringLiteral("/wave"));
    run->sendChatLine(QStringLiteral("/привет"));
    const auto from = centreOf(*run, wave);
    const auto to = centreOf(*run, first);
    QVERIFY(from && to && run->press(from->x, from->y));
    run->moveCursor(to->x, to->y);
    QVERIFY(run->canvasHooks().dragPreview());
    run->release(to->x, to->y);
    QCOMPARE(hoverIn(*run, first).name, QStringLiteral("Помахать"));
    QVERIFY(clickIn(*run, first));
    run->pressKeyStroke(QStringLiteral("1"), {}, emu::InputEntry::KeyRepeat::First);
    QCOMPARE(stockLabel(*run, log).count(QStringLiteral("Помахать")), 5);
    QVERIFY(clickIn(*run, childOf(buttons, "Moods")));
    QVERIFY(mood && run->layout().isShown(*mood) && !run->layout().isShown(*emotes));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.ClearMood()")));
    QVERIFY(clickIn(*run, childOf(mood, "Emote01")));
    QCOMPARE(run->world()->avatar().moodEmote, QStringLiteral("Emote_Sit"));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.ClearMood()")));
    run->sendChatLine(QStringLiteral("/sit"));
    const auto check = QStringLiteral(R"lua(
        local list = avatar.GetEmotes()
        assert(avatar.GetActionInfo(0).id == list[1])
        assert(apitype(avatar.GetEmoteInfo(list[1]).image) == "TextureId")
        assert(unit.GetMoodEmoteId(avatar.GetId()) == list[2])
    )lua");
    QVERIFY(!run->evaluate(check));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!replay->evaluate(check));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('ContextEmotions')")));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('ContextEmotions')")));
    QVERIFY(clickIn(*run, childOf(buttons, "Emotes")));
    const auto* fresh = childOf(run->binding().stockForm("ContextEmotions"), "PanelEmote");
    QVERIFY(fresh && run->layout().isShown(*fresh));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientGuildAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto press = [&](const char* key) {
        run->pressKeyStroke(QString::fromLatin1(key), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto shown = [&](const model::Widget* widget) {
        return widget && run->layout().isShown(*widget);
    };
    const auto* form = run->binding().stockForm("ContextGuild");
    const auto* main = childOf(form, "MainPanel");
    const auto* info = childOf(main, "GuildInfo");
    const auto* list = childOf(main, "GuildMembers");
    const auto* tabs = childOf(main, "Tabs");
    const auto* plate = childOf(info, "MainPlate");
    const auto* articles = childOf(childOf(plate, "MessagesPlate"), "Content");
    const auto* news = childOf(articles, "MOTD");
    const auto* overview = childOf(articles, "Overview");
    QVERIFY(!shown(main));
    press("G");
    QVERIFY(shown(info) && !shown(list) && !shown(childOf(main, "GuildFinder")));
    QCOMPARE(stockLabel(*run, childOf(childOf(plate, "CommonInfoPlate"), "Name")),
             QStringLiteral("Стальные Клыки"));
    const auto article = [&](const model::Widget* panel) {
        return stockLabel(
            *run, childOf(childOf(childOf(childOf(panel, "Body"), "Label"), "Content"), "Text"));
    };
    QVERIFY(!run->evaluate(QStringLiteral("guild.SetMessage(userMods.ToWString('Рейд'))")));
    QCOMPARE(article(news), QStringLiteral("Рейд"));
    QVERIFY(clickIn(*run, childOf(childOf(news, "Header"), "ButtonEdit")));
    QVERIFY(run->focusedWidget() == childOf(childOf(news, "Body"), "Edit"));
    press("Return");
    run->typeText(QStringLiteral("Сбор"));
    QVERIFY(clickIn(*run, childOf(childOf(news, "Header"), "ButtonSave")));
    QCOMPARE(article(news), QStringLiteral("Рейд\nСбор"));
    const auto description = article(overview);
    QVERIFY(clickIn(*run, childOf(childOf(overview, "Header"), "ButtonEdit")));
    run->typeText(QStringLiteral("X"));
    press("Esc");
    QVERIFY(!run->focusedWidget() && shown(info));
    QCOMPARE(article(overview), description);
    QVERIFY(clickIn(*run, childOf(childOf(overview, "Header"), "ButtonEdit")));
    run->typeText(QStringLiteral("!"));
    QVERIFY(clickIn(*run, childOf(childOf(overview, "Header"), "ButtonSave")));
    QCOMPARE(article(overview), description + u'!');
    QVERIFY(clickIn(*run, childOf(tabs, "TabMembers")));
    QVERIFY(shown(list) && !shown(info));
    const auto* container = childOf(list, "Container");
    const auto* first = childOf(container, "MemberPlate01");
    const auto* last = childOf(container, "MemberPlate04");
    QVERIFY(shown(last));
    QVERIFY(clickIn(*run, childOf(list, "ShowOfflineCheckbox")));
    QVERIFY(!shown(last));
    QVERIFY(clickIn(*run, childOf(list, "ShowOfflineCheckbox")));
    QVERIFY(clickIn(*run, childOf(last, "Button")));
    const auto* level = childOf(childOf(childOf(list, "SortPanel"), "Level"), "SortButton");
    QVERIFY(clickIn(*run, level));
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Тихомир"));
    QCOMPARE(stockLabel(*run, childOf(first, "Loyalty")), QStringLiteral("15%"));
    QCOMPARE(run->binding().registry().variantOf(*childOf(first, "Button")), 1);
    const auto choose = [&](const model::Widget* row, const char* line) {
        if (!clickIn(*run, childOf(row, "Button"), AddonRuntime::MouseButton::Right))
            return false;
        const auto* popup = childOf(run->binding().stockForm("ContextPopup"), "Popup");
        return shown(popup) &&
               clickIn(*run, childOf(childOf(childOf(popup, "Container"), line), "LineButton"));
    };
    QVERIFY(choose(first, "LinePanel01"));
    QVERIFY(run->focusedWidget());
    QCOMPARE(run->binding().textValues().value(*run->focusedWidget(), {}).value_or(QString{}),
             QStringLiteral("/w Тихомир "));
    press("Esc");
    QVERIFY(choose(first, "LinePanel02"));
    const auto* dialog = childOf(form, "MemberDescriptionPanel");
    QVERIFY(shown(dialog) && run->focusedWidget());
    run->typeText(QStringLiteral("X"));
    press("Esc");
    QVERIFY(!shown(dialog) && !run->focusedWidget());
    QVERIFY(choose(first, "LinePanel02"));
    press("Enter");
    run->typeText(QStringLiteral("Танк"));
    QVERIFY(clickIn(*run, childOf(dialog, "Confirm")));
    QVERIFY(!shown(dialog) && !run->focusedWidget());
    QVERIFY(clickIn(*run, level));
    QCOMPARE(stockLabel(*run, childOf(last, "Name")), QStringLiteral("Тихомир"));
    QVERIFY(choose(last, "LinePanel03"));
    QCOMPARE(stockLabel(*run, childOf(last, "Rank")), QStringLiteral("Ветеран"));
    const auto check = QStringLiteral(R"lua(
        local id = guild.GetMember(userMods.ToWString("Тихомир"))
        local rank, resource = guild.GetRank(id)
        assert(rank == 2 and userMods.FromWString(guild.GetRankInfo(resource).name) == "Ветеран")
        assert(userMods.FromWString(guild.GetMessage()) == "Рейд\nСбор")
        assert(userMods.FromWString(guild.GetMemberDescription(id)) == "Новичок.\nТанк")
    )lua");
    QVERIFY(!run->evaluate(check));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!replay->evaluate(check));
    QVERIFY(choose(last, "LinePanel03"));
    QCOMPARE(stockLabel(*run, childOf(last, "Rank")), QStringLiteral("Новобранец"));
    QVERIFY(!run->evaluate(
        QStringLiteral("guild.ChangeRank(guild.GetMember(userMods.ToWString('Тихомир')), 2)")));
    QCOMPARE(stockLabel(*run, childOf(last, "Rank")), QStringLiteral("Ветеран"));
    QVERIFY(clickIn(*run, childOf(tabs, "TabInfo")));
    QVERIFY(shown(info) && !shown(list));
    press("G");
    QVERIFY(!shown(main));
    QVERIFY(!run->evaluate(QStringLiteral("binding.StartRebind('Interface','ToggleGuild',0)")));
    press("F8");
    QVERIFY(!run->evaluate(QStringLiteral("binding.ApplyRebind()")));
    press("G");
    QVERIFY(!shown(main));
    press("F8");
    QVERIFY(shown(main));
    QVERIFY(clickIn(*run, childOf(childOf(main, "GoldenCorner"), "CornerCross")));
    QVERIFY(!shown(main));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientGuildScrollAndReload() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    auto& guild = options.world.guildRoster;
    for (int i = 1; i <= 25; ++i) {
        auto recruit = guild.members.back();
        recruit.name = QString::number(i);
        guild.members.push_back(recruit);
    }
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->pressBind("ToggleGuild"));
    const auto* main = childOf(run->binding().stockForm("ContextGuild"), "MainPanel");
    QVERIFY(clickIn(*run, childOf(childOf(main, "Tabs"), "TabMembers")));
    const auto* members = childOf(main, "GuildMembers");
    const auto* list = childOf(members, "Container");
    const auto point = centreOf(*run, list);
    QVERIFY(point);
    QVERIFY(run->wheel(point->x, point->y, AddonRuntime::WheelDirection::Down));
    const auto geometry = run->layout().containerGeometry(*list);
    QVERIFY(geometry && geometry->offset > 0);
    QVERIFY(clickIn(*run, childOf(members, "ShowOfflineCheckbox")));
    QCOMPARE(run->binding().registry().elementCount(*list), 2U);
    QVERIFY(clickIn(*run, childOf(childOf(main, "Tabs"), "TabInfo")));
    const auto* plate = childOf(childOf(main, "GuildInfo"), "MainPlate");
    const auto* news = childOf(childOf(childOf(plate, "MessagesPlate"), "Content"), "MOTD");
    QVERIFY(clickIn(*run, childOf(childOf(news, "Header"), "ButtonEdit")));
    QVERIFY(run->focusedWidget());
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('ContextGuild')")));
    QVERIFY(!run->focusedWidget() && !run->pressBind("ToggleGuild"));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('ContextGuild')")));
    QVERIFY(run->pressBind("ToggleGuild"));
    const auto* restored = childOf(run->binding().stockForm("ContextGuild"), "MainPanel");
    QVERIFY(restored && restored != main && run->layout().isShown(*restored));
    run->pressKeyStroke(QStringLiteral("Esc"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!run->layout().isShown(*restored));
    guild = {};
    const auto empty = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(empty && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(empty->pressBind("ToggleGuild"));
    const auto* panel = childOf(empty->binding().stockForm("ContextGuild"), "MainPanel");
    const auto* none = childOf(panel, "GuildInfoNoGuild");
    QVERIFY(none && empty->layout().isShown(*none));
    QVERIFY(!empty->layout().isShown(*childOf(panel, "Tabs")));
}

void TestEmuStock::clientSocialListsAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto script = QStringLiteral(R"lua(
        Global("changed", 0)
        common.RegisterEventHandler(function() changed = changed + 1 end,
                                    "EVENT_AVATAR_FRIEND_LIST_CHANGED")
        common.RegisterEventHandler(function() changed = changed + 1 end,
                                    "EVENT_AVATAR_IGNORE_LIST_CHANGED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto press = [&](const char* key) {
        run->pressKeyStroke(QString::fromLatin1(key), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto shown = [&](const model::Widget* widget) {
        return widget && run->layout().isShown(*widget);
    };
    const auto* form = run->binding().stockForm("ContextSocial");
    const auto* main = childOf(form, "MainPanel");
    const auto* friends = childOf(main, "FriendsPanel");
    const auto* ignored = childOf(main, "IgnorPanel");
    const auto* tabs = childOf(main, "TabsPanel");
    const auto* dialog = childOf(form, "AddRemovePanel");
    const auto* first = childOf(childOf(friends, "Plates"), "FriendPlate01");
    const auto* second = childOf(childOf(friends, "Plates"), "FriendPlate02");
    const auto* filter = childOf(childOf(friends, "ShowOfflinePanel"), "Checkbox");
    QVERIFY(!shown(main));
    press("O");
    QVERIFY(shown(main) && shown(first) && shown(second) && !shown(ignored));
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Милана"));
    QVERIFY(shown(childOf(first, "Star")) && !shown(childOf(second, "Star")));
    QVERIFY(clickIn(*run, filter));
    QVERIFY(!shown(second));
    QVERIFY(clickIn(*run, filter));
    const auto* level = childOf(childOf(childOf(friends, "SortPanel"), "Level"), "SortButton");
    QVERIFY(clickIn(*run, level));
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Тихомир"));
    QVERIFY(clickIn(*run, level));
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Милана"));
    QVERIFY(clickIn(*run, childOf(first, "Button")));
    QVERIFY(clickIn(*run, childOf(friends, "Teleport")));
    QVERIFY(run->world()->social().awayAtBestFriend());
    QVERIFY(clickIn(*run, childOf(friends, "Return")));
    QVERIFY(!run->world()->social().awayAtBestFriend());
    QVERIFY(clickIn(*run, childOf(first, "SendMessage")));
    QVERIFY(run->focusedWidget());
    QCOMPARE(run->binding().textValues().value(*run->focusedWidget(), {}).value_or(QString{}),
             QStringLiteral("/w Милана "));
    press("Esc");
    QVERIFY(shown(main));
    QVERIFY(clickIn(*run, childOf(friends, "AddFriend")));
    QVERIFY(shown(dialog) && run->focusedWidget());
    run->pressKeyStroke(QStringLiteral("O"), QStringLiteral("Олег"),
                        emu::InputEntry::KeyRepeat::First);
    press("Return");
    QVERIFY(!shown(dialog) && !run->focusedWidget());
    const auto* third = childOf(childOf(friends, "Plates"), "FriendPlate03");
    QCOMPARE(stockLabel(*run, childOf(third, "Name")), QStringLiteral("Олег"));
    QVERIFY(clickIn(*run, childOf(friends, "AddFriend")));
    run->typeText(QStringLiteral("Олег"));
    press("Return");
    QVERIFY(shown(dialog));
    press("Esc");
    QVERIFY(!shown(dialog) && shown(main) && !run->focusedWidget());
    QVERIFY(clickIn(*run, childOf(third, "Button")));
    QVERIFY(clickIn(*run, childOf(friends, "RemoveFriend")));
    QVERIFY(shown(dialog));
    // Deleting another row renumbers the list while confirmation is open.
    QVERIFY(!run->evaluate(QStringLiteral("social.RemoveFriend(userMods.ToWString('Тихомир'))")));
    QVERIFY(clickIn(*run, childOf(dialog, "Confirm")));
    QVERIFY(!shown(dialog) && !shown(second));
    QVERIFY(!run->evaluate(QStringLiteral(
        "assert(changed == 3 and not social.GetFriend(userMods.ToWString('Олег')))")));

    QVERIFY(clickIn(*run, childOf(tabs, "TabIgnor")));
    QVERIFY(shown(ignored) && !shown(friends));
    const auto* spam = childOf(childOf(ignored, "Plates"), "IgnorPlate01");
    QCOMPARE(stockLabel(*run, childOf(spam, "Comment")), QStringLiteral("Реклама в чате."));
    QVERIFY(clickIn(*run, childOf(ignored, "AddIrnor")));
    run->typeText(QStringLiteral("Флуд"));
    QVERIFY(clickIn(*run, childOf(dialog, "Confirm")));
    QVERIFY(clickIn(*run, childOf(spam, "Button")));
    QVERIFY(clickIn(*run, childOf(ignored, "RemoveIgnor")));
    QVERIFY(shown(dialog));
    QVERIFY(!run->evaluate(QStringLiteral("social.RemoveIgnore(userMods.ToWString('Спамер'))")));
    QVERIFY(!shown(dialog));
    QCOMPARE(stockLabel(*run, childOf(spam, "Name")), QStringLiteral("Флуд"));
    press("Esc");
    QVERIFY(!shown(main));
    QVERIFY(run->pressBind("ToggleSocial"));
    QVERIFY(shown(ignored));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!replay->evaluate(QStringLiteral(R"lua(
        assert(changed == 5 and social.IsIgnored(userMods.ToWString("Флуд")))
        assert(not social.IsIgnored(userMods.ToWString("Спамер")))
        assert(social.GetFriendList()[1] == nil and not social.CanReturn())
    )lua")));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientMailAuctionAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    for (int i = 2; i < 12; ++i) {
        auto extra = options.world.lots.back();
        extra.itemName = QStringLiteral("Lot %1").arg(i);
        options.world.lots.push_back(std::move(extra));
    }
    options.world.auctionPropertiesFailures = 1;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto& world = *run->world();
    const auto& box = world.services();
    const auto& hall = world.catalogues();
    const auto* talk = childOf(run->binding().stockForm("NpcTalk"), "TalkPanel");
    const auto* choices = childOf(talk, "TalkListPanel");
    const auto* mail = childOf(run->binding().stockForm("MailBox"), "MailBox");
    const auto* inbox = childOf(mail, "InBox");
    const auto* current = childOf(mail, "CurrentMessage");
    const auto* controls = childOf(inbox, "Controls");
    key("Z");
    QVERIFY(clickIn(*run, childOf(choices, "TalkEntry05")));
    QVERIFY(box.mailBoxOpen() && box.mailRequested());
    QVERIFY(clickIn(*run, childOf(inbox, "Mail01")));
    QCOMPARE(box.unread(), 0);
    QVERIFY(clickIn(*run, childOf(current, "Money")));
    QCOMPARE(world.settings().money, 1'379'250);
    QVERIFY(box.letter(0) && box.letter(0)->attachments.contains(0));
    const auto reward = box.letter(0)->attachments.at(0);
    QVERIFY(clickIn(*run, childOf(current, "Attachment01")));
    QVERIFY(world.items().placementOf(reward));
    QVERIFY(clickIn(*run, childOf(childOf(current, "Controls"), "Delete")));
    QCOMPARE(box.mail().size(), 2U);
    QVERIFY(clickIn(*run, childOf(controls, "Delete"))); // cancel
    QCOMPARE(box.mail().size(), 2U);
    QVERIFY(clickIn(*run, childOf(childOf(current, "Controls"), "Delete")));
    QVERIFY(clickIn(*run, childOf(controls, "Action"))); // confirm
    QCOMPARE(box.mail().size(), 1U);
    QVERIFY(!box.letter(0) && box.letter(1));
    key("Esc");
    QVERIFY(!box.mailBoxOpen());
    QVERIFY(clickIn(*run, childOf(choices, "TalkEntry06")));
    const auto* main = childOf(run->binding().stockForm("ContextAuction"), "Main");
    const auto* list = childOf(main, "List");
    const auto* first = childOf(childOf(list, "SlotFrame01"), "Line");
    const auto* second = childOf(childOf(list, "SlotFrame02"), "Line");
    const auto* selection = childOf(main, "Selection");
    const auto* pages = childOf(list, "PageSelect");
    QVERIFY(main && run->layout().isShown(*main));
    run->step(16);
    QCOMPARE(hall.searchMatches().size(), 12U);
    QVERIFY(!hall.auctionPropertiesReady());
    run->step(10'000);
    run->step(16); // The HUD now sees the elapsed retry interval.
    QVERIFY(hall.auctionPending({emu::CatalogueWorld::AuctionOperation::Properties, 0}));
    run->step(16);
    QVERIFY(hall.auctionPropertiesReady());
    const auto point = centreOf(*run, first);
    QVERIFY(point);
    for (int i = 0; i < 2; ++i)
        QVERIFY(run->wheel(point->x, point->y, AddonRuntime::WheelDirection::Down));
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Lot 2"));
    QCOMPARE(hall.searchPage(), 1);
    QVERIFY(clickIn(*run, childOf(pages, "Next")));
    run->step(16);
    QCOMPARE(hall.searchPage(), 2);
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Lot 10"));
    QVERIFY(clickIn(*run, childOf(pages, "Home")));
    run->step(16);
    QVERIFY(clickIn(*run, first));
    QVERIFY(clickIn(*run, childOf(selection, "ButtonBid")));
    run->step(16);
    QCOMPARE(hall.lot(0)->bidderName, world.avatar().name);
    QVERIFY(clickIn(*run, second));
    QVERIFY(clickIn(*run, childOf(selection, "ButtonBuyOut")));
    run->step(16);
    QVERIFY(hall.lotDiscarded(1));
    const auto* bag = childOf(run->binding().stockForm("ContextBag"), "Bag");
    if (!run->layout().isShown(*bag))
        QVERIFY(run->pressBind("ToggleBag"));
    const auto* potion = childOf(childOf(childOf(bag, "Area"), "SlotLine01"), "Item01");
    QVERIFY(clickIn(*run, potion, AddonRuntime::MouseButton::Right));
    run->step(16);
    const auto* slot = childOf(selection, "Slot");
    const auto* price = childOf(childOf(slot, "MoneyEditBid"), "Gold");
    QVERIFY(clickIn(*run, price));
    QCOMPARE(run->focusedWidget(), price);
    QVERIFY(clickIn(*run, childOf(slot, "Icon")));
    QVERIFY(!run->focusedWidget());
    key("B");
    QVERIFY(!run->layout().isShown(*bag));
    key("B");
    QVERIFY(clickIn(*run, potion, AddonRuntime::MouseButton::Right));
    run->step(16);
    QVERIFY(clickIn(*run, childOf(selection, "ButtonCreate")));
    run->step(16);
    QCOMPARE(hall.lots().size(), 13U);
    QCOMPARE(hall.searchMatches().size(), 1U);
    QVERIFY(clickIn(*run, first));
    QVERIFY(clickIn(*run, childOf(selection, "ButtonCancel")));
    run->step(16);
    QVERIFY(hall.lotDiscarded(12));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QCOMPARE(replay->world()->settings().money, 1'379'250);
    QCOMPARE(replay->world()->services().mail().size(), 1U);
    QVERIFY(replay->world()->items().placementOf(reward));
    QVERIFY(replay->world()->catalogues().lotDiscarded(1));
    QVERIFY(replay->world()->catalogues().lotDiscarded(12));
}

void TestEmuStock::clientSocialPaging() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.ignored.clear();
    for (int i = 1; i <= 31; ++i)
        options.world.ignored.push_back({.name = QString::number(i)});
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->pressBind("ToggleSocial"));
    const auto* main = childOf(run->binding().stockForm("ContextSocial"), "MainPanel");
    QVERIFY(clickIn(*run, childOf(childOf(main, "TabsPanel"), "TabIgnor")));
    const auto* ignored = childOf(main, "IgnorPanel");
    const auto* pages = childOf(ignored, "PageSelectionPanel");
    const auto* row = childOf(childOf(ignored, "Plates"), "IgnorPlate01");
    const auto* name = childOf(row, "Name");
    QVERIFY(clickIn(*run, childOf(pages, "ButtonScrollRight")));
    QCOMPARE(stockLabel(*run, name), QStringLiteral("16"));
    QVERIFY(clickIn(*run, childOf(pages, "ButtonScrollRightDouble")));
    QCOMPARE(stockLabel(*run, name), QStringLiteral("31"));
    QVERIFY(clickIn(*run, childOf(row, "Button")));
    QVERIFY(clickIn(*run, childOf(ignored, "RemoveIgnor")));
    run->pressKeyStroke(QStringLiteral("Return"), {}, emu::InputEntry::KeyRepeat::First);
    QCOMPARE(stockLabel(*run, name), QStringLiteral("16"));
    QVERIFY(clickIn(*run, childOf(pages, "ButtonScrollLeftDouble")));
    QCOMPARE(stockLabel(*run, name), QStringLiteral("1"));

    QVERIFY(clickIn(*run, childOf(ignored, "AddIrnor")));
    QVERIFY(run->focusedWidget());
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('ContextSocial')")));
    QVERIFY(!run->focusedWidget());
    QVERIFY(!run->pressBind("ToggleSocial"));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('ContextSocial')")));
    QVERIFY(run->pressBind("ToggleSocial"));
    const auto* restored = childOf(run->binding().stockForm("ContextSocial"), "MainPanel");
    QVERIFY(restored && restored != main && run->layout().isShown(*restored));
    QVERIFY(clickIn(*run, childOf(childOf(restored, "GoldenCorner"), "CornerCross")));
    QVERIFY(!run->layout().isShown(*restored));
}

void TestEmuStock::clientOptionsRespectAddonRebind() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    options.world.loot.open = false; // Esc goes directly to the menu.
    const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
        local redirect = true
        Global("unloadSettings", false)
        common.RegisterEventHandler(function()
            if redirect and binding.IsWaitingRebind() then
                redirect = false
                binding.StartRebind("Movement", "MoveBack", 0)
            elseif unloadSettings and not binding.IsWaitingRebind() then
                common.StateUnloadManagedAddon("Options")
            end
        end, "EVENT_BINDING_CHANGED")
    )lua"), m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run);
    const auto press = [&run](const char* key) {
        run->pressKeyStroke(QString::fromLatin1(key), {}, emu::InputEntry::KeyRepeat::First);
    };
    press("Esc");
    const auto* const menu = childOf(run->binding().stockForm("EscMenu"), "MainPanel");
    const auto* const settings = childOf(run->binding().stockForm("Options"), "MainPanel");
    const auto* const shortcuts =
        childOf(childOf(childOf(menu, "MainFrame"), "PanelButtons"), "ButtonShortcuts");
    QVERIFY(clickIn(*run, shortcuts));
    const auto* const map = childOf(childOf(settings, "PageOptions"), "ToggleMap");
    const auto* const mapKey = childOf(map, "HotkeyPanelButtonLeft");
    QVERIFY(clickIn(*run, mapKey));
    press("F8");
    QVERIFY(!run->evaluate(QStringLiteral(
        "assert(binding.HasRebind() and binding.GetRebindKey() == 'F8')")));
    QVERIFY(clickIn(*run, childOf(settings, "TabVideoOptions")));
    QVERIFY(clickIn(*run, childOf(settings, "ButtonCancel")));
    QVERIFY(!run->evaluate(QStringLiteral(
        "assert(binding.HasRebind() and binding.GetRebindKey() == 'F8')")));

    press("Esc");
    QVERIFY(clickIn(*run, shortcuts));
    QVERIFY(clickIn(*run, mapKey));
    QVERIFY(!run->evaluate(QStringLiteral("unloadSettings = true")));
    QVERIFY(clickIn(*run, childOf(settings, "TabVideoOptions")));
    QVERIFY(run->binding().stockForm("Options") == nullptr);
    // Retired widgets remain in the snapshot, but no new row may be attached to them.
    const auto& registry = run->binding().registry();
    QVERIFY(std::ranges::none_of(emu::WidgetRegistry::childrenOf(*settings),
                                 [&registry](const auto* widget) { return registry.alive(*widget); }));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientBossPlateFollowsCombatAndReplays() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QFile raid(QStringLiteral(":/emu/world_raid.json"));
    QVERIFY(raid.open(QIODevice::ReadOnly));
    options.fixtureJson = QString::fromUtf8(raid.readAll());
    const auto fixture = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(fixture);
    options.world = *fixture;
    QFile fight(QStringLiteral(":/emu/scenario_raidboss.json"));
    QVERIFY(fight.open(QIODevice::ReadOnly));
    const auto source = fight.readAll();
    const auto scenario = emu::CombatScript::fromJson(source);
    QVERIFY(scenario);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    const auto panelOf = [](AddonRuntime& runtime) {
        return childOf(runtime.binding().stockForm("BossPlate"), "BossPanel");
    };
    const auto* panel = panelOf(*run);
    const auto* list = childOf(panel, "BossContainer");
    QVERIFY(list);
    QVERIFY(run->playScenario(*scenario, QString::fromUtf8(source)));
    run->step(2199);
    QVERIFY(!run->layout().isShown(*panel));
    run->step(1);
    const auto* first = childOf(list, "BossItem01");
    QVERIFY(first && run->layout().isShown(*first));
    QCOMPARE(stockLabel(*run, childOf(first, "Name")), QStringLiteral("Бартош"));
    const auto* health = childOf(first, "Health");
    QCOMPARE(stockLabel(*run, health), QStringLiteral("100 %"));
    const auto* gauge = childOf(childOf(first, "Bar"), "Gauge");
    QVERIFY(gauge);
    const auto width = run->layout().rectOf(*gauge).value_or(render::Rect{}).w;
    QVERIFY(width > 0.0F);
    const auto boss = run->world()->targetSlot();
    QVERIFY(boss);
    QVERIFY(!run->evaluate(QStringLiteral("assert(unit.HasBossPlate(avatar.GetTarget()))")));
    run->step(500);
    QCOMPARE(stockLabel(*run, health), QStringLiteral("99 %"));
    QVERIFY(run->layout().rectOf(*gauge).value_or(render::Rect{}).w < width);
    run->world()->setTargetSlot(std::nullopt);
    run->step(1);
    const auto grip = centreOf(*run, childOf(panel, "DND"));
    QVERIFY(grip && run->press(grip->x, grip->y));
    run->moveCursor(700.0F, 410.0F);
    run->release(700.0F, 410.0F);
    QVERIFY(clickIn(*run, first));
    QCOMPARE(run->world()->targetSlot(), boss);
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY(replay);
    replay->replay(*journal);
    QCOMPARE(replay->world()->targetSlot(), boss);
    const auto moved = centreOf(*replay, childOf(panelOf(*replay), "DND"));
    QVERIFY(moved);
    QCOMPARE(moved->x, 700.0F);
    QCOMPARE(moved->y, 410.0F);
    replay->step(63000 - 2701);
    QVERIFY(!replay->layout().isShown(*panelOf(*replay)));

    auto& host = *run->world();
    host.heal(host.roster().avatarId(), *boss, 8200, QStringLiteral("Heal"));
    auto other = host.roster().find(*boss)->unit;
    other.name = QStringLiteral("Second");
    const auto second = host.spawn(other, emu::Role::Mob);
    run->step(1);
    QCOMPARE(stockLabel(*run, health), QStringLiteral("100 %"));
    const auto* next = childOf(list, "BossItem02");
    QVERIFY(next && clickIn(*run, next));
    QCOMPARE(host.targetSlot(), std::optional{second});
    host.despawn(second);
    run->step(1);
    QVERIFY(!run->layout().isShown(*next));
    QVERIFY(!run->evaluate(QStringLiteral(
        "common.GetAddonMainForm('BossPlate'):GetChildChecked('BossPanel',false):Show(false)")));
    run->step(1);
    QVERIFY(!run->layout().isShown(*panel));
    host.setCombatOf(*boss, emu::WorldHost::CombatState::Idle);
    run->step(1);
    QVERIFY(!first->Visible.value_or(true));
}

void TestEmuStock::clientReadyCheckAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    const auto* plates = run->binding().stockForm("Plates");
    const auto* avatar = childOf(plates, "Avatar");
    const auto* portrait = childOf(childOf(avatar, "Frame"), "Portrait");
    const auto* mate = childOf(childOf(plates, "Party"), "Member01");
    const auto* area = childOf(run->binding().stockForm("ChatLog"), "Area");
    const auto* chat = childOf(childOf(childOf(area, "Panel01"), "Container"), "ChatMessages");
    QVERIFY(mate && chat);
    QVERIFY(clickIn(*run, portrait, AddonRuntime::MouseButton::Right));
    const auto* menu = childOf(run->binding().stockForm("ContextPopup"), "Popup");
    const auto* row = childOf(childOf(menu, "Container"), "LinePanel03");
    QCOMPARE(stockLabel(*run, childOf(row, "Line")), QStringLiteral("Проверка готовности"));
    QVERIFY(clickIn(*run, childOf(row, "LineButton")));
    const auto* box = childOf(run->binding().stockForm("ContextUniMessageBox"), "MessageBox");
    QVERIFY(box && run->layout().isShown(*box));
    QVERIFY(stockLabel(*run, childOf(box, "Text")).contains(run->world()->avatar().name));
    QVERIFY(stockLabel(*run, chat).contains(QStringLiteral("Начата проверка")));
    const auto* timer = childOf(box, "ReadyCountdown");
    QCOMPARE(stockLabel(*run, timer), QStringLiteral("30"));
    const auto* mark = childOf(mate, "ReadyCheck");
    QCOMPARE(stockLabel(*run, mark), QStringLiteral("?"));
    run->step(1000);
    QCOMPARE(stockLabel(*run, timer), QStringLiteral("29"));
    QCOMPARE(stockLabel(*run, mark), QStringLiteral("✓"));
    QVERIFY(clickIn(*run, childOf(box, "ButtonDecline")));
    QVERIFY(!run->layout().isShown(*box));
    QVERIFY(!run->layout().isShown(*mark));
    const auto results = stockLabel(*run, chat);
    QVERIFY(results.contains(run->world()->avatar().name) &&
            results.contains(QStringLiteral("не готов")));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY(replay);
    replay->replay(*journal);
    const auto& poll = replay->world()->readyCheck();
    QVERIFY(poll && !poll->inProgress);
    QCOMPARE(poll->members.front().second, emu::WorldHost::Ready::No);
    QVERIFY(!run->evaluate(QStringLiteral("group.StartReadyCheck()")));
    QVERIFY(clickIn(*run, childOf(box, "ButtonAccept")));
    QCOMPARE(stockLabel(*run, childOf(avatar, "ReadyCheck")), QStringLiteral("✓"));
    run->step(1000);
    QVERIFY(stockLabel(*run, chat).contains(QStringLiteral("Все готовы")));
    QVERIFY(!run->evaluate(QStringLiteral("group.StartReadyCheck()")));
    run->step(30000);
    QVERIFY(!run->layout().isShown(*box));
    QVERIFY(stockLabel(*run, chat).contains(QStringLiteral("не голосовал")));
    QVERIFY(!run->evaluate(QStringLiteral("group.SetLeader(group.GetMembers()[2].uniqueId)")));
    QVERIFY(clickIn(*run, portrait, AddonRuntime::MouseButton::Right));
    QCOMPARE(stockLabel(*run, childOf(row, "Line")), QStringLiteral("Закрыть"));
}

[[nodiscard]] const model::Widget* popupChoice(AddonRuntime& run, const QString& caption) {
    const auto* popup = childOf(run.binding().stockForm("ContextPopup"), "Popup");
    const auto* rows = childOf(popup, "Container");
    if (rows && run.layout().isShown(*rows))
        for (const auto* row : emu::WidgetRegistry::childrenOf(*rows))
            if (run.layout().isShown(*row) && stockLabel(run, childOf(row, "Line")) == caption)
                return childOf(row, "LineButton");
    return nullptr;
}

void TestEmuStock::clientTradeAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    run->step(16);
    auto& world = *run->world();
    const auto members = world.roster().withRole(emu::Role::Group);
    QVERIFY(!members.empty());
    const auto healer = members.front()->id;
    const auto* main = stockPath(*run, "ContextPlayerTrade", {"ParentForm"});
    const auto* mine = childOf(main, "UserFrame");
    QVERIFY(main && mine && !run->layout().isShown(*main));
    const auto invite = [&] {
        run->poke(emu::InputEntry::PokeKind::ExchangeInvite, healer,
                  QStringLiteral("Trade invite"));
        return stockPath(*run, "ContextUniMessageBox", {"MessageBox"});
    };
    QVERIFY(clickIn(*run, childOf(invite(), "ButtonDecline")));
    QVERIFY(!world.exchange());
    const auto* member = stockPath(*run, "Plates", {"Party", "Member01", "Button"});
    QVERIFY(clickIn(*run, member, AddonRuntime::MouseButton::Right));
    QVERIFY(clickIn(*run, popupChoice(*run, QStringLiteral("Trade with player"))));
    QVERIFY(world.exchange() && world.exchange()->invited && !world.exchange()->incoming);
    run->step(16);
    QVERIFY(run->layout().isShown(*main));
    run->pressControlKey(emu::InputEntry::ControlKey::Escape);
    QVERIFY(!world.exchange());
    QVERIFY(clickIn(*run, childOf(invite(), "ButtonAccept")));
    QVERIFY(world.exchange() && world.exchange()->incoming && !world.exchange()->invited);
    QVERIFY(run->layout().isShown(*main));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(common.GetAddonMainForm("ContextPlayerTrade"):GetChildChecked("ParentForm", false):IsVisibleEx())
        assert(not interaction.IsAvatarExchangeInviter() and interaction.GetExchangeSlotCount() == 5)
    )lua")));
    const auto original = world.settings().money;
    const auto& items = world.items();
    constexpr auto bag = emu::ItemContainer::Inventory;
    const auto potion = items.at(bag, 0);
    const auto incoming = world.exchange()->theirs.items.at(1);
    QVERIFY(potion && incoming && !items.placementOf(*incoming));
    if (world.exchange()->mine.items.at(0))
        QVERIFY(clickIn(*run, childOf(mine, "Plate01")));
    QVERIFY(!world.exchange()->mine.items.at(0));
    const auto from =
        centreOf(*run, stockPath(*run, "ContextBag", {"Bag", "Area", "SlotLine01", "Item01"}));
    const auto* count =
        stockPath(*run, "ContextPlayerTrade",
                  {"ParentForm", "UserFrame", "Plate02", "ItemIcon", "Frame", "Count"});
    QVERIFY(count && !run->layout().isShown(*count));
    const auto to = centreOf(*run, childOf(mine, "Plate02"));
    QVERIFY(from && to && run->press(from->x, from->y));
    run->moveCursor(to->x, to->y);
    run->release(to->x, to->y);
    QCOMPARE(world.exchange()->mine.items.at(1), potion);
    QVERIFY(run->layout().isShown(*count));
    QCOMPARE(stockLabel(*run, count), QStringLiteral("12"));
    QVERIFY(clickIn(*run, childOf(mine, "SilverEditLine")));
    run->typeText(QStringLiteral("25"));
    QCOMPARE(world.exchange()->mine.money, 2500);
    QVERIFY(clickIn(*run, childOf(mine, "ButtonAgree")));
    QVERIFY(world.exchange()->mine.primaryConfirmed);
    run->step(16);
    QVERIFY(clickIn(*run, childOf(childOf(main, "TradeConfirmation"), "ButtonFinalAgree")));
    run->step(16);
    QVERIFY(!world.exchange() && !run->layout().isShown(*main));
    QCOMPARE(world.settings().money, original + 10000);
    QVERIFY(!items.placementOf(*potion) && items.placementOf(*incoming));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay, qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QCOMPARE(replay->world()->settings().money, world.settings().money);
    QCOMPARE(replay->world()->items().contentsOf(bag), items.contentsOf(bag));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientMemberMenusAndRaidMovesReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.fixtureJson = QStringLiteral(R"json({
        "avatar":{"name":"Captain"}, "target":{"name":"Boss"},
        "raid":[[{"name":"Tank"},{"name":"Healer","raidRights":["RAID_MEMBER_RIGHT_LOOT_MASTER"]}],
                [{"name":"Mage"},{"name":"Bard"}],[]]
    })json");
    const auto fixture = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(fixture);
    options.world = *fixture;
    const auto script = QStringLiteral(R"lua(
        Global("rosterChanges", 0)
        Global("helpers", {})
        Global("loot", {})
        Global("leaders", 0)
        common.RegisterEventHandler(function() rosterChanges = rosterChanges + 1 end,
                                    "EVENT_RAID_CHANGED")
        common.RegisterEventHandler(function(p) table.insert(helpers, p) end,
                                    "EVENT_RAID_LEADER_HELPER_CHANGED")
        common.RegisterEventHandler(function(p) table.insert(loot, p) end,
                                    "EVENT_RAID_LOOT_MASTER_CHANGED")
        common.RegisterEventHandler(function() leaders = leaders + 1 end, "EVENT_RAID_LEADER_CHANGED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    const auto* form = run->binding().stockForm("Raid");
    const auto* plates = childOf(childOf(form, "Raid"), "Plates");
    const auto* first = childOf(plates, "Group01");
    const auto* second = childOf(plates, "Group02");
    const auto* third = childOf(plates, "Group03");
    const auto* tank = childOf(first, "Member02");
    const auto* bard = childOf(second, "Member02");
    const auto* ghost = childOf(form, "DnDPlate");
    const auto* empty = childOf(third, "Empty");
    QVERIFY(tank && bard && ghost && empty);
    const auto target = run->world()->targetSlot();
    QVERIFY(target);
    const auto choose = [&](const model::Widget* frame, const QString& caption) {
        return clickIn(*run, childOf(frame, "Button"), AddonRuntime::MouseButton::Right) &&
               clickIn(*run, popupChoice(*run, caption));
    };
    QVERIFY(choose(tank, QStringLiteral("Назначить помощником лидера")));
    QVERIFY(choose(tank, QStringLiteral("Снять статус помощника")));
    QVERIFY(choose(tank, QStringLiteral("Назначить заведующим добычей")));
    QCOMPARE(run->world()->targetSlot(), target);

    const auto from = centreOf(*run, childOf(tank, "Button"));
    const auto to = centreOf(*run, childOf(bard, "Button"));
    QVERIFY(from && to);
    QVERIFY(run->press(from->x, from->y));
    run->moveCursor(to->x, to->y);
    QVERIFY(run->layout().isShown(*ghost));
    const auto preview = centreOf(*run, ghost);
    QVERIFY(preview);
    QCOMPARE(preview->x, to->x);
    QCOMPARE(preview->y, to->y);
    QCOMPARE(stockLabel(*run, childOf(ghost, "Name")), QStringLiteral("Tank"));
    QCOMPARE(stockLabel(*run, childOf(ghost, "Info")), stockLabel(*run, childOf(tank, "Info")));
    QVERIFY(!run->layout().isShown(*childOf(ghost, "Icon")));
    QVERIFY(run->layout().isShown(*empty));
    QVERIFY(!run->layout().isShown(*childOf(first, "Empty")));
    run->cancelPointerGesture();
    QVERIFY(!run->layout().isShown(*ghost));
    QVERIFY(!run->layout().isShown(*empty));
    QCOMPARE(stockLabel(*run, childOf(tank, "Name")), QStringLiteral("Tank"));

    QVERIFY(run->press(from->x, from->y));
    run->moveCursor(to->x, to->y);
    run->release(to->x, to->y);
    QCOMPARE(stockLabel(*run, childOf(tank, "Name")), QStringLiteral("Bard"));
    QCOMPARE(stockLabel(*run, childOf(bard, "Name")), QStringLiteral("Tank"));
    QVERIFY(run->press(to->x, to->y));
    run->moveCursor(from->x, from->y);
    const auto freeSeat = centreOf(*run, empty);
    QVERIFY(freeSeat);
    run->moveCursor(freeSeat->x, freeSeat->y);
    run->release(freeSeat->x, freeSeat->y);
    const auto* moved = childOf(third, "Member01");
    QCOMPARE(stockLabel(*run, childOf(moved, "Name")), QStringLiteral("Tank"));
    QVERIFY(choose(moved, QStringLiteral("Передать лидерство")));
    QCOMPARE(run->world()->targetSlot(), target);
    const auto check = QStringLiteral(R"lua(
        local groups = raid.GetMembers()
        local tank, healer = groups[3][1].uniqueId, groups[1][3].uniqueId
        assert(userMods.FromWString(groups[1][2].name) == "Bard" and #groups[2] == 1)
        assert(raid.GetLeader() == tank and raid.GetLootMaster() == tank)
        assert(#helpers == 2 and not helpers[1].oldLeaderHelper and helpers[1].newLeaderHelper == tank)
        assert(helpers[2].oldLeaderHelper == tank and not helpers[2].newLeaderHelper)
        assert(#loot == 1 and loot[1].oldLootMaster == healer and loot[1].newLootMaster == tank)
        assert(leaders == 1 and rosterChanges == 6)
    )lua");
    QVERIFY(!run->evaluate(check));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY(replay);
    replay->replay(*journal);
    QCOMPARE(replay->world()->targetSlot(), target);
    QVERIFY(!replay->evaluate(check));
    QVERIFY(clickIn(*run, childOf(moved, "Button"), AddonRuntime::MouseButton::Right));
    QVERIFY(popupChoice(*run, QStringLiteral("Шепнуть")));
    QVERIFY(!popupChoice(*run, QStringLiteral("Передать лидерство")));
    QVERIFY(!popupChoice(*run, QStringLiteral("Назначить помощником лидера")));

    // A row can change owner while the menu is up or while the pointer is grabbed.
    auto& world = *run->world();
    world.setLeader(emu::WorldHost::Party::Raid, world.roster().avatarId());
    world.despawn(world.roster().raidGroup(2).front()->id);
    run->step(16);
    QVERIFY(!popupChoice(*run, QStringLiteral("Шепнуть")));
    QVERIFY(clickIn(*run, childOf(tank, "Button"), AddonRuntime::MouseButton::Right));
    const auto oldId = world.roster().raidGroup(0).front()->id;
    const auto other = world.roster().raidGroup(1).front()->id;
    world.swapRaidMembers(oldId, other);
    run->step(16);
    QVERIFY(!popupChoice(*run, QStringLiteral("Передать лидерство")));
    QVERIFY(run->press(from->x, from->y));
    run->moveCursor(to->x, to->y);
    QVERIFY(run->layout().isShown(*ghost));
    world.changeLeader(emu::WorldHost::Party::Raid, oldId);
    run->step(16);
    QVERIFY(!run->layout().isShown(*ghost));
    run->release(to->x, to->y);
    QCOMPARE(world.roster().raidGroup(0).front()->id, other);
}

void TestEmuStock::clientRaidTracksTheRoster() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    QFile fixture(QStringLiteral(":/emu/world_raid.json"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto world = emu::WorldFixture::fromJson(fixture.readAll());
    QVERIFY(world);
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    options.world = *world;
    const auto run = testsupport::startAddon(*m_addon, options, QString{}, m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run);
    const auto* const raid = childOf(run->binding().stockForm("Raid"), "Raid");
    const auto* const plates = childOf(raid, "Plates");
    QVERIFY(plates);
    const auto shownCount = [&](const model::Widget& parent) {
        return std::ranges::count_if(emu::WidgetRegistry::childrenOf(parent),
                                     [&](const auto* widget) { return run->layout().isShown(*widget); });
    };
    QCOMPARE(shownCount(*plates), 5);
    auto members = 0;
    for (const auto* group : emu::WidgetRegistry::childrenOf(*plates))
        if (run->layout().isShown(*group))
            members += static_cast<int>(shownCount(*group));
    QCOMPARE(members, 25);

    const auto* const tank = childOf(childOf(plates, "Group01"), "Member02");
    const auto* const button = childOf(tank, "Button");
    QVERIFY(button);
    const auto rect = run->layout().rectOf(*button);
    QVERIFY(rect && rect->w > 0.0F && rect->h > 0.0F);
    const float x = rect->x + rect->w / 2.0F;
    const float y = rect->y + rect->h / 2.0F;
    const auto* picked = run->layout().pickAt(x, y);
    const QString pickedName = picked == nullptr ? QString{} : QString::fromStdString(picked->Name);
    QVERIFY2(run->click(x, y, AddonRuntime::MouseButton::Left), qPrintable(pickedName));
    QVERIFY(run->world()->targetSlot());
    const auto target = *run->world()->targetSlot();
    QCOMPARE(run->world()->roster().find(target)->unit.name, QStringLiteral("Танк"));
    run->poke(emu::InputEntry::PokeKind::Hit, target, QStringLiteral("test"));
    run->step(16);
    QVERIFY(childOf(tank, "Health")->Placement.X.Size.value_or(80.0F) < 75.0F);
    QVERIFY(!run->evaluate(QStringLiteral(
        "common.GetAddonMainForm('Raid'):GetChildChecked('Raid', false):Show(false)")));
    run->step(16);
    QVERIFY(!run->layout().isShown(*raid));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        raid.AddRight(avatar.GetUniqueId(), RAID_MEMBER_RIGHT_LEADER_HELPER)
        raid.ChangeLeader(raid.GetMembers()[1][2].uniqueId)
        raid.StartReadyCheck()
        assert(raid.GetReadyCheckInfo().isInProgress)
    )lua")));
    run->step(1000);
    QVERIFY(!run->layout().isShown(*raid));
    QCOMPARE(stockLabel(*run, childOf(tank, "ReadyCheck")), QStringLiteral("✓"));
    QVERIFY(!run->evaluate(QStringLiteral("raid.ReportReadyCheck(true)")));
    QVERIFY(!run->world()->readyCheck()->inProgress);
    run->world()->disbandRaid();
    run->step(16);
    QVERIFY(!run->layout().isShown(*raid));
}

void TestEmuStock::clientPartyTracksRosterOptionsAndClicks() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    options.world.group.clear();
    for (int i = 1; i <= 6; ++i)
        options.world.group.push_back({.name = QStringLiteral("Участник %1").arg(i),
                                       .level = 40 + i, .health = 50});
    const auto run = testsupport::startAddon(*m_addon, options, QString{}, m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run);

    const auto* party = childOf(run->binding().stockForm("Plates"), "Party");
    const auto* raid = childOf(run->binding().stockForm("Raid"), "Raid");
    const auto* first = childOf(party, "Member01");
    const auto* second = childOf(party, "Member02");
    const auto* health = childOf(childOf(first, "Bars"), "Health");
    const auto* gauge = childOf(health, "Gauge");
    const auto* crown = childOf(first, "Crown");
    QVERIFY(party && raid && first && second && health && gauge && crown);
    QVERIFY(run->layout().isShown(*party));
    QVERIFY(!run->layout().isShown(*raid));
    QCOMPARE(std::ranges::count_if(emu::WidgetRegistry::childrenOf(*party),
                                   [&](const auto* widget) { return run->layout().isShown(*widget); }),
             5);
    QCOMPARE(stockLabel(*run, childOf(childOf(first, "LabelFrame"), "Label")),
             QStringLiteral("Участник 1"));
    QCOMPARE(stockLabel(*run, childOf(childOf(first, "Level"), "Label")), QStringLiteral("41"));
    QCOMPARE(stockLabel(*run, childOf(health, "Text")), QStringLiteral("50%"));
    const auto half = run->layout().rectOf(*gauge);
    QVERIFY(half && half->w > 0.0F);

    auto& world = *run->world();
    const auto members = world.roster().withRole(emu::Role::Group);
    QCOMPARE(members.size(), std::size_t{6});
    const auto leader = members.front()->id;
    const auto before = world.targetSlot();
    QVERIFY(clickIn(*run, childOf(first, "Button"), AddonRuntime::MouseButton::Right));
    QVERIFY(clickIn(*run, popupChoice(*run, QStringLiteral("Передать лидерство"))));
    QCOMPARE(world.targetSlot(), before);
    QCOMPARE(world.leaderOf(emu::WorldHost::Party::Group), leader);
    world.setHealthOf(leader, 100);
    run->step(16);
    QVERIFY(run->layout().isShown(*crown));
    const auto full = run->layout().rectOf(*gauge);
    QVERIFY(full && full->w > half->w);
    world.setVitality(leader, emu::WorldHost::Vitality::Dead);
    run->step(16);
    QCOMPARE(stockLabel(*run, childOf(health, "Text")), QStringLiteral("0%"));
    QVERIFY(clickIn(*run, childOf(second, "Button")));
    QCOMPARE(world.targetSlot(), std::optional{members.at(1)->id});

    QVERIFY(!run->evaluate(QStringLiteral(
        "options.SetOptionEnabled('InterfacePartyGUIToRaidGUI', true, true)")));
    run->step(16);
    QVERIFY(!run->layout().isShown(*party));
    QVERIFY(run->layout().isShown(*raid));
    QVERIFY(!run->evaluate(QStringLiteral(
        "options.SetOptionEnabled('InterfaceShowPartyFrames', false, true)")));
    run->step(16);
    QVERIFY(!run->layout().isShown(*party));
    QVERIFY(!run->layout().isShown(*raid));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        options.SetOptionEnabled('InterfaceShowPartyFrames', true, true)
        options.SetOptionEnabled('InterfacePartyGUIToRaidGUI', false, true)
    )lua")));
    run->step(16);
    QVERIFY(run->layout().isShown(*party));
    QVERIFY(!run->layout().isShown(*raid));
    QVERIFY(!run->evaluate(QStringLiteral(
        "common.GetAddonMainForm('Plates'):GetChildChecked('Party', false):Show(false)")));
    run->step(16);
    QVERIFY(!run->layout().isShown(*party));
    for (const auto* member : members)
        world.despawn(member->id);
    run->step(16);
    QVERIFY(!run->layout().isShown(*party));
    static_cast<void>(world.spawn(emu::FixtureUnit{.name = QStringLiteral("Новый участник")},
                                  emu::Role::Group));
    run->step(16);
    QVERIFY(run->layout().isShown(*first));
    QVERIFY(!run->layout().isShown(*second));
    QCOMPARE(stockLabel(*run, childOf(childOf(first, "LabelFrame"), "Label")),
             QStringLiteral("Новый участник"));
}

void TestEmuStock::clientTargetOfTargetReplays() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    const QString fixture = QStringLiteral(R"json({
        "avatar": {"name": "Avatar"},
        "target": {"name": "Boss", "primaryTarget": "Tank"},
        "group": [{"name": "Tank"}, {"name": "Healer", "primaryTarget": "avatar"},
                  {"name": "Scout", "primaryTarget": "Twin"}],
        "mobs": [{"name": "Twin"}, {"name": "Twin"}]
    })json");
    const auto world = emu::WorldFixture::fromJson(fixture.toUtf8());
    QVERIFY(world);
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    options.world = *world;
    options.fixtureJson = fixture;
    const QString script = QStringLiteral(R"lua(
        local boss = avatar.GetTarget()
        local members = group.GetMembers()
        assert(unit.GetPrimaryTarget(boss) == members[2].id)
        assert(unit.GetTarget(boss) == members[2].id)
        assert(unit.GetTarget(members[3].id) == nil)
        assert(unit.GetPrimaryTarget(members[3].id) == avatar.GetId())
        assert(unit.GetPrimaryTarget(members[4].id) == nil)
        assert(unit.GetTarget(avatar.GetId()) == boss)
        common.RegisterEventHandler(function(p)
            assert(next(p) == nil)
            local from = avatar.GetTarget()
            local to = from ~= avatar.GetId() and from and unit.GetTarget(from)
            LogInfo(to and userMods.FromWString(object.GetName(to)) or "none")
        end, "EVENT_AVATAR_TARGET_TARGET_CHANGED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run);
    const auto* frame = childOf(run->binding().stockForm("Plates"), "TargetsTarget");
    const auto* label = childOf(childOf(frame, "LabelFrame"), "Label");
    QVERIFY(frame && label);
    QVERIFY(run->layout().isShown(*frame));
    QCOMPARE(stockLabel(*run, label), QStringLiteral("Tank"));

    const QString fight = QStringLiteral(R"json({"steps": [
        {"atMs": 10, "do": "unit-target", "source": "Boss", "target": "Tank"},
        {"atMs": 20, "do": "unit-target", "source": "target", "target": "Healer"},
        {"atMs": 30, "do": "unit-target", "source": "Boss", "target": "Twin"},
        {"atMs": 40, "do": "unit-target", "source": "Boss", "target": ""},
        {"atMs": 50, "do": "unit-target", "source": "Boss", "target": "Tank"},
        {"atMs": 60, "do": "despawn", "target": "Tank"},
        {"atMs": 70, "do": "spawn", "role": "group", "name": "Tank"},
        {"atMs": 80, "do": "unit-target", "source": "Boss", "target": "avatar"}
    ]})json");
    const auto scenario = emu::CombatScript::fromJson(fight.toUtf8());
    QVERIFY(scenario);
    QVERIFY(run->playScenario(*scenario, fight));
    run->step(30);
    QCOMPARE(stockLabel(*run, label), QStringLiteral("Healer"));
    run->step(10);
    QVERIFY(!run->layout().isShown(*frame));
    run->step(10);
    QVERIFY(run->layout().isShown(*frame));
    QCOMPARE(stockLabel(*run, label), QStringLiteral("Tank"));
    run->step(20);
    QVERIFY(!run->layout().isShown(*frame));
    run->step(10);
    QCOMPARE(stockLabel(*run, label), QStringLiteral("Avatar"));
    QVERIFY(clickIn(*run, childOf(frame, "Button")));
    const auto avatar = run->world()->roster().avatarId();
    QCOMPARE(run->world()->targetSlot(), std::optional{avatar});
    QVERIFY(!run->layout().isShown(*frame));
    QCOMPARE(saidBy(*run), QStringList({QStringLiteral("Healer"), QStringLiteral("none"),
                                       QStringLiteral("Tank"), QStringLiteral("none"),
                                       QStringLiteral("Avatar"), QStringLiteral("none")}));

    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    emu::RunOptions replayOptions;
    QVERIFY(emu::applyJournalHeader(journal->header(), replayOptions));
    replayOptions.gameRoot = options.gameRoot;
    replayOptions.stockUi = options.stockUi;
    const auto replay = testsupport::startAddon(*m_addon, replayOptions, script, m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(replay);
    replay->replay(*journal);
    QCOMPARE(replay->world()->targetSlot(), std::optional{avatar});
    QCOMPARE(saidBy(*replay), saidBy(*run));
    QCOMPARE(replay->journal().toText(), run->journal().toText());

    auto& host = *run->world();
    const auto boss = host.roster().fixtureTargetId();
    QVERIFY(boss);
    host.setTargetSlot(boss, emu::WorldHost::TargetInput::AlreadyRecorded);
    run->step(16);
    QCOMPARE(stockLabel(*run, label), QStringLiteral("Avatar"));
    // The target selector can change the world while the canvas is paused.
    host.setTargetSlot(std::nullopt, emu::WorldHost::TargetInput::AlreadyRecorded);
    QVERIFY(clickIn(*run, childOf(frame, "Button")));
    QCOMPARE(host.targetSlot(), std::optional{avatar});
}

void TestEmuStock::clientCastBarsTrackTheFightAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QFile raid(QStringLiteral(":/emu/world_raid.json"));
    QVERIFY(raid.open(QIODevice::ReadOnly));
    auto fixture = QJsonDocument::fromJson(raid.readAll()).object();
    const auto book = QJsonDocument::fromJson(R"json({
        "spells": [{"sysName": "Bolt", "name": "Молния", "prepareDurationMs": 4000,
                    "imageRef": "/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb"}],
        "actions": [{"slot": 0, "type": "ACTION_TYPE_SPELL", "sysName": "Bolt"}]
    })json")
                          .object();
    fixture.insert(QStringLiteral("spells"), book.value(QStringLiteral("spells")));
    fixture.insert(QStringLiteral("actions"), book.value(QStringLiteral("actions")));
    options.fixtureJson = QString::fromUtf8(QJsonDocument(fixture).toJson(QJsonDocument::Compact));
    const auto world = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(world);
    options.world = *world;
    QFile file(QStringLiteral(":/emu/scenario_raidboss.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto source = file.readAll();
    const auto scenario = emu::CombatScript::fromJson(source);
    QVERIFY(scenario);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto playerPanel = [](AddonRuntime& runtime) {
        return childOf(runtime.binding().stockForm("Castbar"), "MainPanel");
    };
    const auto targetPanel = [](AddonRuntime& runtime) {
        return childOf(childOf(runtime.binding().stockForm("Plates"), "Target"), "Castbar");
    };
    const auto* target = targetPanel(*run);
    const auto* player = playerPanel(*run);
    QVERIFY(player && target);
    QVERIFY(!run->layout().isShown(*player) && !run->layout().isShown(*target));
    QVERIFY(run->playScenario(*scenario, QString::fromUtf8(source)));
    run->step(10000);
    QVERIFY(run->layout().isShown(*target));
    const auto* targetGauge = childOf(target, "Gauge");
    const auto* targetLabel = childOf(target, "Label");
    QVERIFY(targetGauge && targetLabel);
    QCOMPARE(run->layout().rectOf(*targetGauge).value_or(render::Rect{}).w, 0.0F);
    QCOMPARE(stockLabel(*run, targetLabel), QStringLiteral("Призрачный взрыв – 4.0"));
    run->pressKeyStroke(QStringLiteral("1"), {}, emu::InputEntry::KeyRepeat::First);
    run->step(1000);
    QVERIFY(run->layout().isShown(*player));
    const auto* name = childOf(player, "CastName");
    QVERIFY(name);
    QCOMPARE(stockLabel(*run, name), QStringLiteral("Молния"));
    QCOMPARE(stockLabel(*run, childOf(name, "CastTime")), QStringLiteral("3.0"));
    const auto boss = run->world()->targetSlot();
    QVERIFY(boss);
    run->world()->setTargetSlot(std::nullopt);
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('Castbar')")));
    run->step(500);
    QVERIFY(!run->layout().isShown(*target));
    QVERIFY(!run->binding().registry().alive(*player));
    run->world()->setTargetSlot(boss);
    QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('Castbar')")));
    run->step(500);
    const auto verifyHalf = [&](AddonRuntime& runtime) {
        const auto* panel = playerPanel(runtime);
        const auto* targetBar = targetPanel(runtime);
        const auto* progress = childOf(panel, "CastProgress");
        const auto* gauge = childOf(targetBar, "Gauge");
        QVERIFY(panel && targetBar && progress && gauge);
        QVERIFY(runtime.layout().isShown(*panel) && runtime.layout().isShown(*targetBar));
        const auto* label = childOf(panel, "CastName");
        QCOMPARE(stockLabel(runtime, childOf(label, "CastTime")), QStringLiteral("2.0"));
        QCOMPARE(stockLabel(runtime, childOf(targetBar, "Label")),
                 QStringLiteral("Призрачный взрыв – 2.0"));
        const auto castRect = runtime.layout().rectOf(*progress);
        const auto targetRect = runtime.layout().rectOf(*targetBar);
        const auto fillRect = runtime.layout().rectOf(*gauge);
        QVERIFY(castRect && targetRect && fillRect);
        QCOMPARE(castRect->w, 112.5F);
        const auto full = targetRect->w - 18.0F - 17.0F;
        QCOMPARE(fillRect->w, full * 0.5F);
    };
    verifyHalf(*run);
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    verifyHalf(*replay);
    run->step(2000);
    QVERIFY(!run->layout().isShown(*playerPanel(*run)) && !run->layout().isShown(*target));
    QVERIFY(!run->evaluate(QStringLiteral(
        "common.DelayedCall(100, function() avatar.RunSpell(avatar.GetSpellBook()[1]) end)")));
    run->step(100);
    QVERIFY(run->layout().isShown(*playerPanel(*run)));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.StopCasting()")));
    QVERIFY(!run->layout().isShown(*playerPanel(*run)));
    const auto* icon = childOf(target, "Icon");
    QVERIFY(icon);
    QVERIFY(!icon->Visible.value_or(true));
    run->world()->startCast(*boss, QStringLiteral("Bolt"), 1000);
    run->step(100);
    QVERIFY(run->layout().isShown(*icon));
    QVERIFY(run->binding().textures().value(*icon).value_or(nullptr));
    run->world()->startCast(*boss, QStringLiteral("Unknown"), 1000);
    run->step(100);
    QVERIFY(run->layout().isShown(*target));
    QVERIFY(!run->layout().isShown(*icon));
}

void TestEmuStock::clientBuffsTrackOwnersAndLifetime() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.avatar.buffs = {
        {.sysName = "Hidden", .needVisualize = false},
        {.sysName = "First", .name = "First",
         .imageRef = "/Interface/Icons/Spells/Warrior/WarriorDefender.(UITexture).xdb"},
        {.sysName = "Second", .name = "Second"},
        {.sysName = "Timed",
         .name = "Timed",
         .interfacePriority = "High",
         .stackCount = 2,
         .durationMs = 2500,
         .remainingMs = 2500},
        {.sysName = "Special", .name = "Special", .interfacePriority = "Absolute"}};
    options.world.group = {
        {.name = "Healer", .buffs = {{.sysName = "Party", .name = "Party", .positive = false}}}};
    options.world.target->primaryTarget = QStringLiteral("Healer");
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    const auto* form = run->binding().stockForm("Buffs");
    const auto* positive = childOf(childOf(form, "Avatar"), "Positive");
    const auto* timed = childOf(positive, "Buff01");
    const auto* second = childOf(positive, "Buff02");
    const auto* third = childOf(positive, "Buff03");
    const auto* important = childOf(form, "ImportantBuff");
    QVERIFY(timed && second && third && important);
    QVERIFY(!childOf(positive, "Buff04"));
    const auto* unknownIcon = childOf(childOf(timed, "Frame"), "Icon");
    const auto* namedIcon = childOf(childOf(second, "Frame"), "Icon");
    QVERIFY(unknownIcon && namedIcon);
    const auto unknown = run->textureHook()(*unknownIcon);
    const auto named = run->textureHook()(*namedIcon);
    QVERIFY(unknown && *unknown && named && *named);
    QVERIFY(*named != *unknown);
    QCOMPARE(hoverIn(*run, timed).name, QStringLiteral("Timed"));
    QCOMPARE(hoverIn(*run, second).name, QStringLiteral("First"));
    QCOMPARE(hoverIn(*run, third).name, QStringLiteral("Second"));
    QCOMPARE(hoverIn(*run, important).name, QStringLiteral("Special"));
    QCOMPARE(stockLabel(*run, childOf(childOf(timed, "Frame"), "Count")), QStringLiteral("2"));
    QCOMPARE(stockLabel(*run, childOf(timed, "Countdown")), QStringLiteral("3"));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local id = object.GetBuffBySysName(avatar.GetId(), 'Timed')
        local d = object.GetBuffDynamicInfo(id)
        assert(d.stackCount == 2 and d.remainingMs == 2500)
        assert(not object.GetBuffInfo(object.GetBuffBySysName(avatar.GetId(), 'Hidden')).isNeedVisualize)
    )lua")));
    auto& host = *run->world();
    const auto avatar = host.roster().avatarId();
    auto refresh = options.world.avatar.buffs.at(3);
    refresh.stackCount = 4;
    refresh.remainingMs = 1100;
    host.addBuff(avatar, refresh);
    run->step(100);
    QCOMPARE(stockLabel(*run, childOf(childOf(timed, "Frame"), "Count")), QStringLiteral("4"));
    QCOMPARE(stockLabel(*run, childOf(timed, "Countdown")), QStringLiteral("1"));
    run->step(1000);
    QCOMPARE(hoverIn(*run, timed).name, QStringLiteral("First"));
    QVERIFY(!run->layout().isShown(*third));
    QVERIFY(!run->evaluate(
        QStringLiteral("assert(not object.GetBuffBySysName(avatar.GetId(),'Timed'))")));

    const auto* partner = childOf(childOf(form, "Party"), "Partner01");
    const auto* partnerBuff = childOf(childOf(partner, "Negative"), "Buff01");
    const auto* targetsTarget = childOf(form, "TargetsTarget");
    QVERIFY(partnerBuff && targetsTarget);
    QCOMPARE(hoverIn(*run, childOf(childOf(targetsTarget, "Negative"), "Buff01")).name,
             QStringLiteral("Party"));
    QVERIFY(run->layout().isShown(*partnerBuff));
    QVERIFY(!run->evaluate(
        QStringLiteral("options.SetOptionEnabled('InterfaceShowPartyBuffs', false, true)")));
    run->step(16);
    QVERIFY(!run->layout().isShown(*partnerBuff));
    QVERIFY(!run->evaluate(QStringLiteral(
        "options.SetOptionEnabled('InterfaceShowPartyBuffs', true, true); "
        "options.SetOptionEnabled('InterfacePartyGUIToRaidGUI', true, true)")));
    run->step(16);
    QVERIFY(!run->layout().isShown(*partnerBuff));
    QVERIFY(!run->evaluate(QStringLiteral(
        "options.SetOptionEnabled('InterfacePartyGUIToRaidGUI', false, true)")));
    run->step(16);
    QVERIFY(run->layout().isShown(*partnerBuff));
    host.setTargetSlot(host.roster().withRole(emu::Role::Group).front()->id);
    run->step(16);
    QVERIFY(!run->layout().isShown(*targetsTarget));
    QCOMPARE(hoverIn(*run, childOf(childOf(childOf(form, "Target"), "Negative"), "Buff01")).name,
             QStringLiteral("Party"));
    const auto* foreign = childOf(childOf(childOf(form, "Target"), "Negative"), "Buff01");
    QVERIFY(clickIn(*run, foreign, AddonRuntime::MouseButton::Right));
    const auto dialog = [&] {
        return childOf(run->binding().stockForm("ContextUniMessageBox"), "MessageBox");
    };
    QVERIFY(!dialog() || !run->layout().isShown(*dialog()));

    // An instance can expire while its confirmation is still on the screen.
    host.addBuff(avatar, {.sysName = "Fleeting",
                          .name = "Fleeting",
                          .removable = true,
                          .interfacePriority = "High",
                          .durationMs = 100,
                          .remainingMs = 100});
    run->step(1);
    QVERIFY(clickIn(*run, timed, AddonRuntime::MouseButton::Right));
    QVERIFY(dialog() && run->layout().isShown(*dialog()));
    run->step(100);
    QVERIFY(!run->layout().isShown(*dialog()));
    QCOMPARE(hoverIn(*run, timed).name, QStringLiteral("First"));

    for (int i = 0; i < 12; ++i)
        host.addBuff(avatar, {.sysName = QStringLiteral("Extra%1").arg(i)});
    run->step(16);
    const auto* more = childOf(positive, "More");
    const auto* expand = childOf(childOf(childOf(form, "Avatar"), "Control"), "Lock");
    QVERIFY(more && expand && run->layout().isShown(*more));
    QVERIFY(clickIn(*run, expand));
    const auto* last = childOf(positive, "Buff14");
    QVERIFY(last && run->layout().isShown(*last));
    QVERIFY(!run->layout().isShown(*more));
    QVERIFY(clickIn(*run, expand));
    QVERIFY(!run->layout().isShown(*last));
}

void TestEmuStock::clientBuffLayoutAndRemovalReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const QString script = QStringLiteral(R"lua(
        common.RegisterEventHandler(function(p) LogInfo("BUFF_REMOVED " .. p.sysName) end,
                                    'EVENT_OBJECT_BUFF_REMOVED', {objectId = avatar.GetId()})
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    const auto panel = [&](std::string_view name) {
        return childOf(run->binding().stockForm("Buffs"), name);
    };
    const auto choose = [&](const model::Widget* widget, std::string_view row) {
        if (!clickIn(*run, childOf(childOf(widget, "Control"), "Move"),
                     AddonRuntime::MouseButton::Right))
            return false;
        const auto* popup = childOf(run->binding().stockForm("ContextPopup"), "Popup");
        return popup && run->layout().isShown(*popup) &&
               clickIn(*run, childOf(childOf(childOf(popup, "Container"), row), "LineButton"));
    };
    QVERIFY(choose(panel("Avatar"), "LinePanel01"));
    const auto* positive = panel("AvatarPositive");
    QVERIFY(positive && run->layout().isShown(*positive));
    QVERIFY(!run->layout().isShown(*panel("Avatar")));
    QVERIFY(run->layout().isShown(*panel("Target")));
    const auto* handle = childOf(childOf(positive, "Control"), "Move");
    const auto origin = centreOf(*run, handle);
    QVERIFY(origin);
    const render::Point dest{.x = origin->x + 80.0F, .y = origin->y + 190.0F};
    const auto move = [&] {
        const auto type = AddonRuntime::MouseButton::Left;
        const auto accepted = run->press(origin->x, origin->y, type);
        run->moveCursor(dest.x, dest.y);
        run->release(dest.x, dest.y, type);
        return accepted;
    };
    const auto initialX = positive->Placement.X.Pos;
    const auto initialY = positive->Placement.Y.Pos;
    QVERIFY(move());
    QCOMPARE(positive->Placement.X.Pos, initialX);
    QVERIFY(choose(positive, "LinePanel02"));
    QVERIFY(move());
    const auto x = positive->Placement.X.Pos;
    const auto y = positive->Placement.Y.Pos;
    QVERIFY(x != initialX);
    QVERIFY(choose(positive, "LinePanel01"));
    QVERIFY(choose(panel("Avatar"), "LinePanel01"));
    QCOMPARE(positive->Placement.X.Pos, x);
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('Buffs'); "
                                          "assert(common.GetAddonMainForm('Buffs') == false)")));
    run->step(16);
    QVERIFY(!run->binding().registry().alive(*positive));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('Buffs')")));
    run->step(16);
    positive = panel("AvatarPositive");
    QVERIFY(positive && run->layout().isShown(*positive));
    QCOMPARE(positive->Placement.Y.Pos, y);

    const auto* stance = childOf(childOf(positive, "List"), "Buff01");
    QCOMPARE(hoverIn(*run, stance).name, QStringLiteral("Боевая стойка"));
    QVERIFY(clickIn(*run, stance, AddonRuntime::MouseButton::Right));
    const auto* dialog = childOf(run->binding().stockForm("ContextUniMessageBox"), "MessageBox");
    QVERIFY(dialog && run->layout().isShown(*dialog));
    QVERIFY(clickIn(*run, childOf(dialog, "ButtonDecline")));
    QVERIFY(saidBy(*run).filter(QStringLiteral("BUFF_REMOVED ")).isEmpty());
    QVERIFY(clickIn(*run, stance, AddonRuntime::MouseButton::Right));
    QVERIFY(clickIn(*run, childOf(dialog, "ButtonAccept")));
    QCOMPARE(saidBy(*run).filter(QStringLiteral("BUFF_REMOVED ")),
             QStringList{QStringLiteral("BUFF_REMOVED WarriorBattleStance")});
    QCOMPARE(hoverIn(*run, stance).name, QStringLiteral("Сытость"));
    QVERIFY(!run->evaluate(QStringLiteral(
        "assert(not object.GetBuffBySysName(avatar.GetId(),'WarriorBattleStance'))")));

    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    emu::RunOptions replayOptions;
    QVERIFY(emu::applyJournalHeader(journal->header(), replayOptions));
    replayOptions.gameRoot = options.gameRoot;
    const auto replay = testsupport::startAddon(*m_addon, replayOptions, script, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(replay->layout().isShown(*childOf(replay->binding().stockForm("Buffs"), "Avatar")));
    replay->replay(*journal);
    const auto* replayPanel = childOf(replay->binding().stockForm("Buffs"), "AvatarPositive");
    QVERIFY(replayPanel && replay->layout().isShown(*replayPanel));
    QCOMPARE(replayPanel->Placement.X.Pos, x);
    QCOMPARE(replayPanel->Placement.Y.Pos, y);
    QCOMPARE(saidBy(*replay), saidBy(*run));
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(choose(positive, "LinePanel03"));
    QCOMPARE(positive->Placement.X.Pos, initialX);
    QCOMPARE(positive->Placement.Y.Pos, initialY);
}

void TestEmuStock::clientMenusAnimateAndAcceptInput() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    options.world.loot.open = false; // Esc goes directly to the menu.
    options.world.group.push_back({.name = QStringLiteral("Новый знакомый")});
    const auto source = io::ClientInterface::open(options.gameRoot);
    QVERIFY(source);
    QCOMPARE((*source)->relatedText("Options", "Common", "VideoHeader"),
             QStringLiteral("Настройки графики"));
    QCOMPARE((*source)->relatedText("ContextPopup", "Common", "Tell"), QStringLiteral("Шепнуть"));
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto press = [&](const char* key) {
        run->pressKeyStroke(QString::fromLatin1(key), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto* menu = childOf(run->binding().stockForm("EscMenu"), "MainPanel");
    const auto* frame = childOf(menu, "MainFrame");
    const auto* glow = childOf(menu, "GlowingBackground");
    const auto* buttons = childOf(frame, "PanelButtons");
    const std::array gears{childOf(glow, "LeftBackGear"), childOf(glow, "RightBackGear"),
                           childOf(frame, "LeftFrontGear"), childOf(frame, "CentralFrontGear"),
                           childOf(frame, "RightFrontGear")};
    press("Esc");
    QVERIFY(menu && run->layout().isShown(*menu));
    run->step(100);
    for (const auto* gear : gears) {
        QVERIFY(gear);
        QVERIFY(run->binding().transforms().rotation(*gear) != 0.0F);
    }
    QVERIFY(clickIn(*run, childOf(buttons, "ButtonVideo")));
    const auto* settings = childOf(run->binding().stockForm("Options"), "MainPanel");
    QVERIFY(settings && run->layout().isShown(*settings));
    QVERIFY(!run->binding().effects().isPlaying(*gears.front(), emu::EffectKind::Rotation));
    const auto* audio = childOf(settings, "TabAudioOptions");
    QVERIFY(clickIn(*run, audio));
    QCOMPARE(run->binding().registry().variantOf(*audio), 1);
    QVERIFY(run->binding().effects().isPlaying(*audio, emu::EffectKind::Fade));
    run->step(160);
    QVERIFY(!run->binding().effects().isPlaying(*audio, emu::EffectKind::Fade));
    QVERIFY(clickIn(*run, childOf(childOf(settings, "GoldenCorner"), "CornerCross")));

    QVERIFY(clickIn(*run, childOf(buttons, "ButtonNews")));
    const auto* dialog = childOf(run->binding().stockForm("ContextUniMessageBox"), "MessageBox");
    QVERIFY(dialog && run->layout().isShown(*dialog));
    QVERIFY(clickIn(*run, childOf(dialog, "ButtonAccept")));
    QVERIFY(run->layout().isShown(*menu));
    QVERIFY(clickIn(*run, childOf(buttons, "ButtonRating")));
    const auto* rating = childOf(run->binding().stockForm("Rating"), "MainPanel");
    QVERIFY(rating && run->layout().isShown(*rating));
    press("Esc");
    QVERIFY(clickIn(*run, childOf(buttons, "ButtonAddons")));
    const auto* manager = childOf(run->binding().stockForm("UserAddonManager"), "UserAddonManager");
    QVERIFY(manager && run->layout().isShown(*manager));
    QVERIFY(childOf(childOf(manager, "List"), "Addon01"));
    press("Esc");
    QVERIFY(clickIn(*run, childOf(buttons, "ButtonExit")));
    QVERIFY(clickIn(*run, childOf(dialog, "ButtonDecline")));
    QCOMPARE(run->takeClientCommand(), AddonRuntime::ClientCommand::None);
    QVERIFY(clickIn(*run, childOf(buttons, "ButtonLogout")));
    QVERIFY(clickIn(*run, childOf(dialog, "ButtonAccept")));
    QCOMPARE(run->takeClientCommand(), AddonRuntime::ClientCommand::Stop);

    const auto* avatar = childOf(run->binding().stockForm("Plates"), "Avatar");
    const auto* portrait = childOf(childOf(avatar, "Frame"), "Portrait");
    QVERIFY(clickIn(*run, portrait, AddonRuntime::MouseButton::Right));
    const auto* popup = childOf(run->binding().stockForm("ContextPopup"), "Popup");
    QVERIFY(popup && run->layout().isShown(*popup));
    const auto* row = childOf(childOf(popup, "Container"), "LinePanel01");
    const auto* line = dynamic_cast<const model::WidgetTextView*>(childOf(row, "Line"));
    QVERIFY(line && run->layout().isShown(*line));
    const auto labelRect = run->layout().rectOf(*line);
    QVERIFY(labelRect && labelRect->w > 100.0F && labelRect->h > 16.0F);
    render::TextContext text;
    text.runtimeValue = run->textHook();
    text.runtimeFormat = run->formatHook();
    QCOMPARE(render::resolveText(*line, text).text, QStringLiteral("Осмотреть"));
    QVERIFY(clickIn(*run, childOf(row, "LineButton")));
    QVERIFY(!run->layout().isShown(*popup));
    const auto* character = childOf(run->binding().stockForm("ContextCharacter2"), "MainPanel");
    QVERIFY(character && run->layout().isShown(*character));
    const auto* currency = childOf(childOf(character, "TabsPanel"), "Currency");
    QVERIFY(clickIn(*run, currency));
    QVERIFY(run->layout().isShown(*childOf(character, "FrameCurrency")));
    QVERIFY(!run->layout().isShown(*childOf(character, "FrameEquipment")));
    press("Esc");

    const auto members = run->world()->roster().withRole(emu::Role::Group);
    QVERIFY(!members.empty());
    const auto target = members.back()->id;
    run->world()->setTargetSlot(target, emu::WorldHost::TargetInput::AlreadyRecorded);
    run->step(16);
    const auto* targetFrame = childOf(childOf(run->binding().stockForm("Plates"), "Target"), "Frame");
    const auto* targetPortrait = childOf(targetFrame, "Portrait");
    QVERIFY(clickIn(*run, targetPortrait, AddonRuntime::MouseButton::Right));
    const auto* const addFriend = childOf(childOf(popup, "Container"), "LinePanel03");
    QVERIFY(clickIn(*run, childOf(addFriend, "LineButton")));
    QVERIFY(run->world()->social().find(emu::SocialList::Friends, QStringLiteral("Новый знакомый")));
    QVERIFY(run->pressBind("ToggleSocial"));
    const auto* social = childOf(run->binding().stockForm("ContextSocial"), "MainPanel");
    const auto* friends = childOf(childOf(social, "FriendsPanel"), "Plates");
    const auto* added = childOf(friends, "FriendPlate03");
    QCOMPARE(stockLabel(*run, childOf(added, "Name")), QStringLiteral("Новый знакомый"));
    const auto* online = childOf(added, "Online");
    QVERIFY(online && run->layout().isShown(*online));
    press("Esc");
    QVERIFY(clickIn(*run, targetPortrait, AddonRuntime::MouseButton::Right));
    run->world()->setTargetSlot(std::nullopt, emu::WorldHost::TargetInput::AlreadyRecorded);
    run->step(16);
    QVERIFY(!run->layout().isShown(*popup));
}

void TestEmuStock::classPresetsRespectExplicitActions() {
    const auto parsed = emu::WorldFixture::fromJson(R"json({
        "avatar":{"className":"MAGE"}, "classActionPreset":true,
        "actions":[{"slot":1,"type":"ACTION_TYPE_ITEM","sysName":"Item"}],
        "actionPanels":[{"build":0,"actions":[{"slot":2,"type":"ACTION_TYPE_SPELL","sysName":"Other"}]},
                        {"build":1,"actions":[{"slot":0,"type":"ACTION_TYPE_SPELL","sysName":"Other"}]}]
    })json");
    QVERIFY(parsed);
    QCOMPARE(parsed->spells.size(), std::size_t{1});
    QCOMPARE(parsed->spells.front().name, QStringLiteral("Ледяной поток"));
    QCOMPARE(parsed->actions.size(), std::size_t{2});
    QCOMPARE(parsed->actions.front().sysName, QStringLiteral("Item"));
    QCOMPARE(parsed->actions.back().slot, 0);
    QCOMPARE(parsed->actionPanels.at(1).actions.front().sysName, QStringLiteral("Other"));
}

void TestEmuStock::clientCharacterShowsTheWorld() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto press = [&run](const char* key) {
        run->pressKeyStroke(QString::fromLatin1(key), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto isShown = [&run](const model::Widget* widget) {
        return widget != nullptr && run->layout().isShown(*widget);
    };
    const auto* character = childOf(run->binding().stockForm("ContextCharacter2"), "MainPanel");
    const auto* equipment = childOf(character, "FrameEquipment");
    const auto* stats = childOf(character, "FrameFeatures");
    const auto* currency = childOf(character, "FrameCurrency");
    const auto* currencyList = childOf(currency, "Container");
    QVERIFY(stats);
    QVERIFY(!isShown(character));
    QVERIFY(currencyList);
    QVERIFY(childOf(currencyList, "CurrencyFolder01") == nullptr);
    press("I");
    QVERIFY(isShown(equipment));
    QVERIFY(isShown(stats));
    const auto* mainStats = childOf(childOf(stats, "StatsPanel"), "Main");
    QCOMPARE(stockLabel(*run, childOf(childOf(mainStats, "Stat01"), "Value")),
             QString::number(options.world.sheet.power.effective(), 'f', 2));
    const auto* mainhand = childOf(equipment, "Slot16");
    QCOMPARE(hoverIn(*run, mainhand).name, QStringLiteral("Двуручный меч Тенсеса"));
    QVERIFY(isShown(childOf(mainhand, "Quality")));
    QCOMPARE(stockLabel(*run, childOf(childOf(mainhand, "Frame"), "Level")), QStringLiteral("60"));

    const auto* artifact = childOf(equipment, "Slot24");
    QVERIFY(!hoverIn(*run, artifact).active);
    QVERIFY(!run->evaluate(QStringLiteral("avatar.EquipItemByIdToSlot(containerLib.GetItem(ITEM_"
                                          "CONT_INVENTORY, 3), DRESS_SLOT_ARTIFACT2)")));
    run->step(16);
    QVERIFY(hoverIn(*run, artifact).active);
    QVERIFY(isShown(childOf(artifact, "Quality")));

    const auto* titles = childOf(character, "Titles");
    const auto* current = childOf(titles, "CurrentTitle");
    const auto* list = childOf(titles, "Container");
    QVERIFY(list);
    QVERIFY(!isShown(list));
    QVERIFY(childOf(list, "Title02") == nullptr);
    QVERIFY(clickIn(*run, childOf(current, "Button")));
    QVERIFY(isShown(list));
    const auto* bag = childOf(run->binding().stockForm("ContextBag"), "Bag");
    QVERIFY(bag);
    press("B");
    QVERIFY(isShown(bag));
    press("B");
    QVERIFY(!isShown(bag) && isShown(list));
    press("Esc");
    QVERIFY(isShown(character));
    QVERIFY(!isShown(list));
    QVERIFY(clickIn(*run, childOf(current, "Button")));
    QVERIFY(isShown(list));
    QVERIFY(clickIn(*run, childOf(list, "Title02")));
    QCOMPARE(run->world()->avatar().title, options.world.avatar.titles.front());
    QVERIFY(!isShown(list));

    press("K");
    QVERIFY(isShown(currency) && isShown(stats));
    QVERIFY(!isShown(equipment));
    const auto* folder = childOf(currencyList, "CurrencyFolder01");
    const auto* contents = childOf(folder, "Container");
    QVERIFY(!isShown(contents));
    QVERIFY(clickIn(*run, childOf(childOf(folder, "Frame"), "Button")));
    QVERIFY(isShown(contents));
    const auto* value = childOf(childOf(contents, "CurrencyPlate01"), "Name");
    QCOMPARE(stockLabel(*run, value), options.world.currencies.front().name);
    press("K");
    QVERIFY(!isShown(character));
    press("I");
    const auto* tabs = childOf(character, "TabsPanel");
    QVERIFY(clickIn(*run, childOf(tabs, "Reputation")));
    QVERIFY(isShown(childOf(character, "FrameReputation")) && isShown(stats));
    QVERIFY(childOf(childOf(childOf(character, "FrameReputation"), "ReputationContainer"),
                    "ReputationFolder01"));
    QVERIFY(clickIn(*run, childOf(tabs, "Skills")));
    const auto* skills = childOf(character, "FrameSkills");
    QVERIFY(isShown(skills) && isShown(stats));
    QVERIFY(childOf(childOf(skills, "Skills"), "SkillPlate01"));
    QVERIFY(childOf(childOf(skills, "Unlocks"), "UnlockFolder01"));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientEquipmentMovesBetweenCharacterAndBag() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    using enum emu::ItemContainer;
    constexpr auto mainHand = emu::DressSlot::MainHand;
    emu::FixtureItem sword;
    sword.sysName = QStringLiteral("SpareSword");
    sword.name = QStringLiteral("Spare sword");
    sword.imageRef =
        QStringLiteral("/Interface/Icons/Equipment/Weapon65Meta/2HSword.(UITexture).xdb");
    sword.dressSlot = mainHand;
    auto otherItem = sword;
    otherItem.sysName = QStringLiteral("OtherSword");
    options.world.containers = {
        {.slotType = Inventory, .size = 6, .filled = {{0, sword}, {1, otherItem}}}};
    const QString script = QStringLiteral(R"lua(
        Global("equipmentChanges", 0)
        Global("bagChanges", 0)
        Global("wrongSlot", 0)
        Global("unequipFailures", 0)
        local sword = containerLib.GetItem(ITEM_CONT_INVENTORY, 0)
        common.RegisterEventHandler(function(e)
            assert(e.unitId == avatar.GetId() and e.slotType == ITEM_CONT_EQUIPMENT)
            local worn = unit.GetEquipmentItemId(e.unitId, DRESS_SLOT_MAINHAND, e.slotType)
            if equipmentChanges == 0 then
                assert(worn == sword and containerLib.GetItem(ITEM_CONT_INVENTORY, 0) ~= sword)
            else
                assert(worn == nil and containerLib.GetItem(ITEM_CONT_INVENTORY, 2) == sword)
            end
            equipmentChanges = equipmentChanges + 1
        end, "EVENT_UNIT_EQUIPMENT_CHANGED")
        common.RegisterEventHandler(function() bagChanges = bagChanges + 1 end,
                                    "EVENT_INVENTORY_CHANGED")
        common.RegisterEventHandler(function(e)
            assert(e.itemId == sword and e.sysCode == "ENUM_DressResult_WrongSlot")
            assert(e.slotType == ITEM_CONT_INVENTORY)
            wrongSlot = wrongSlot + 1
        end, "EVENT_EQUIP_FAILED")
        common.RegisterEventHandler(function(e)
            assert(e.slot == 1 and e.sysCode == "ENUM_DressResult_NoSpace")
            unequipFailures = unequipFailures + 1
        end, "EVENT_UNEQUIP_FAILED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run, qPrintable(m_error));
    QVERIFY(run->pressBind("ToggleCharacter"));
    QVERIFY(run->pressBind("ToggleBag"));

    const auto& binding = run->binding();
    const auto* bag = childOf(binding.stockForm("ContextBag"), "Bag");
    const auto* row = childOf(childOf(bag, "Area"), "SlotLine01");
    const auto first = centreOf(*run, childOf(row, "Item01"));
    const auto second = centreOf(*run, childOf(row, "Item02"));
    const auto empty = centreOf(*run, childOf(row, "Item03"));
    const auto* sheet = childOf(binding.stockForm("ContextCharacter2"), "MainPanel");
    const auto* equipment = childOf(sheet, "FrameEquipment");
    const auto* mainHandWidget = childOf(equipment, "Slot16");
    const auto hand = centreOf(*run, mainHandWidget);
    const auto armor = centreOf(*run, childOf(equipment, "Slot02"));
    QVERIFY(first && second && empty && hand && armor);

    const auto preview = run->canvasHooks().dragPreview;
    const auto drag = [&run, &preview](render::Point from, render::Point to) {
        if (!run->press(from.x, from.y))
            return false;
        run->moveCursor(to.x, to.y);
        const bool dragged = preview().has_value();
        run->release(to.x, to.y);
        return dragged && !preview();
    };
    const auto& items = run->world()->items();
    const auto spare = items.at(Inventory, 0);
    const auto original = items.worn(Equipment, mainHand);
    QVERIFY(spare && original && spare != original);
    QVERIFY(drag(*first, *armor));
    QCOMPARE(items.at(Inventory, 0), spare);
    QVERIFY(drag(*first, *hand));
    QCOMPARE(items.worn(Equipment, mainHand), spare);
    QCOMPARE(items.at(Inventory, 0), original);
    QCOMPARE(hoverIn(*run, mainHandWidget).name, sword.name);

    QVERIFY(drag(*hand, *second));
    QCOMPARE(items.worn(Equipment, mainHand), spare);
    QVERIFY(run->press(hand->x, hand->y));
    run->moveCursor(empty->x, empty->y);
    QVERIFY(preview());
    QVERIFY(run->pressBind("ToggleCharacter"));
    QVERIFY(!preview());
    QVERIFY(run->pressBind("ToggleCharacter"));
    run->release(empty->x, empty->y);
    QCOMPARE(items.worn(Equipment, mainHand), spare);
    QVERIFY(!items.at(Inventory, 2));
    QVERIFY(drag(*hand, *empty));
    QVERIFY(!items.worn(Equipment, mainHand));
    QCOMPARE(items.at(Inventory, 2), spare);
    QVERIFY(!hoverIn(*run, mainHandWidget).active);

    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto playback = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(playback, qPrintable(m_error));
    playback->replay(*journal);
    const auto& replayItems = playback->world()->items();
    QVERIFY(!replayItems.worn(Equipment, mainHand));
    QCOMPARE(replayItems.at(Inventory, 0), original);
    QCOMPARE(replayItems.at(Inventory, 2), spare);
    const auto counts = QStringLiteral("assert(equipmentChanges == 2 and bagChanges == 2 and "
                                       "wrongSlot == 1 and unequipFailures == 1)");
    QVERIFY(!run->evaluate(counts));
    QVERIFY(!playback->evaluate(counts));
    QVERIFY(run->handlerErrors().empty());
    QVERIFY(playback->handlerErrors().empty());
}

void TestEmuStock::clientSpellbookPagesAndReplays() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    for (const int count : {0, 12, 13}) {
        emu::RunOptions options;
        options.gameRoot = io::toPath(root);
        options.stockUi = io::StockUiSource::Client;
        options.world.loot.open = false; // Esc goes directly to the menu.
        const auto example = options.world.spells.front();
        options.world.spells.clear();
        for (int i = 1; i <= count; ++i) {
            auto spell = example;
            spell.name = QStringLiteral("Probe %1").arg(i);
            spell.sysName = QStringLiteral("ProbeSpell%1").arg(i);
            options.world.spells.push_back(std::move(spell));
        }
        emu::FixtureSpell halo;
        halo.sysName = QStringLiteral("HaloProbe");
        halo.name = QStringLiteral("Halo probe");
        halo.spellbookPage = emu::SpellbookPage::Halo;
        options.world.spells.push_back(std::move(halo));
        emu::FixtureSpell family;
        family.sysName = QStringLiteral("FamilyProbe");
        family.name = QStringLiteral("Family probe");
        family.familyProgress.emplace();
        options.world.spells.push_back(std::move(family));
        options.world.actions = {
            {.slot = 0, .type = emu::ActionType::Spell, .sysName = QStringLiteral("ProbeSpell1")}};
        const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
        QVERIFY2(run, qPrintable(m_error));
        const auto press = [&run](const char* key) {
            run->pressKeyStroke(QString::fromLatin1(key), {}, emu::InputEntry::KeyRepeat::First);
        };
        const auto isShown = [&run](const model::Widget* widget) {
            return widget != nullptr && run->layout().isShown(*widget);
        };
        const auto* book = childOf(run->binding().stockForm("Spellbook"), "Spellbook");
        const auto* page = childOf(book, "SpellPage");
        const auto* pageMarks = childOf(book, "Pagemarks");
        const auto* bookmarks = childOf(book, "Bookmarks");
        const auto* first = childOf(page, "Spell01");
        const auto* last = childOf(page, "Spell12");
        QVERIFY(book && first && last);
        QVERIFY(!isShown(book));
        const auto* action =
            childOf(childOf(run->binding().stockForm("ContextActionbar"), "ActionBar"), "Action01");
        const auto actionTooltip = hoverIn(*run, action);
        press("P");
        QVERIFY(isShown(book));
        QCOMPARE(isShown(first), count > 0);
        QCOMPARE(isShown(last), count >= 12);
        QCOMPARE(isShown(childOf(page, "Empty")), count == 0);
        QCOMPARE(isShown(childOf(pageMarks, "Right")), count > 12);
        if (count > 0) {
            const auto tooltip = hoverIn(*run, first);
            QCOMPARE(tooltip.name, QStringLiteral("Probe 1"));
            QCOMPARE(tooltip.description, actionTooltip.description);
            QVERIFY(tooltip.description.contains(QStringLiteral("Наносит урон в конусе.")));
            QVERIFY(isShown(childOf(childOf(first, "Slot"), "Frame")));
        }
        if (count > 12) {
            QVERIFY(clickIn(*run, childOf(pageMarks, "Right")));
            QCOMPARE(stockLabel(*run, childOf(first, "Label")), QStringLiteral("Probe 13"));
            QCOMPARE(stockLabel(*run, childOf(pageMarks, "PageLeft")), QStringLiteral("3"));
            QVERIFY(!isShown(last));
            QVERIFY(!isShown(childOf(pageMarks, "Right")));
            QVERIFY(clickIn(*run, childOf(pageMarks, "Left")));
            QCOMPARE(stockLabel(*run, childOf(first, "Label")), QStringLiteral("Probe 1"));
        }
        QVERIFY(clickIn(*run, childOf(bookmarks, "Abilities")));
        QVERIFY(isShown(first));
        QCOMPARE(hoverIn(*run, first).name, options.world.abilities.front().name);
        QVERIFY(clickIn(*run, childOf(bookmarks, "Halo")));
        QCOMPARE(hoverIn(*run, first).name, QStringLiteral("Halo probe"));
        QVERIFY(clickIn(*run, childOf(bookmarks, "Family")));
        QCOMPARE(hoverIn(*run, first).name, QStringLiteral("Family probe"));
        QVERIFY(clickIn(*run, childOf(bookmarks, "Spells")));
        QCOMPARE(isShown(first), count > 0);
        press("I");
        const auto* const character =
            childOf(run->binding().stockForm("ContextCharacter2"), "MainPanel");
        QVERIFY(isShown(character));
        press("Esc");
        QVERIFY(!isShown(character) && isShown(book));
        QVERIFY(clickIn(*run, childOf(childOf(book, "GoldenCorner"), "CornerCross")));
        QVERIFY(!isShown(book));

        if (count != 13)
            continue;
        press("Esc");
        const auto* menu = childOf(run->binding().stockForm("EscMenu"), "MainPanel");
        const auto* buttons = childOf(childOf(menu, "MainFrame"), "PanelButtons");
        QVERIFY(clickIn(*run, childOf(buttons, "ButtonShortcuts")));
        const auto* settings = childOf(run->binding().stockForm("Options"), "MainPanel");
        const auto* hotkeys = childOf(settings, "PageOptions");
        const auto* shortcut = childOf(hotkeys, "ToggleSpellbook");
        QVERIFY(clickIn(*run, childOf(shortcut, "HotkeyPanelButtonLeft")));
        press("F8");
        QVERIFY(clickIn(*run, childOf(settings, "ButtonAccept")));
        press("Esc");
        press("P");
        QVERIFY(!isShown(book));
        press("F8");
        QVERIFY(isShown(book));
        QVERIFY(clickIn(*run, childOf(pageMarks, "Right")));
        const auto journal = emu::InputJournal::fromText(run->journal().toText());
        QVERIFY(journal);
        const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
        QVERIFY2(replay, qPrintable(m_error));
        replay->replay(*journal);
        const auto* replayBook = childOf(replay->binding().stockForm("Spellbook"), "Spellbook");
        QVERIFY(replayBook && replay->layout().isShown(*replayBook));
        const auto* replayRow = childOf(childOf(replayBook, "SpellPage"), "Spell01");
        QCOMPARE(stockLabel(*replay, childOf(replayRow, "Label")), QStringLiteral("Probe 13"));
        QVERIFY(run->handlerErrors().empty());
    }
}

struct StockActionDrag {
    std::reference_wrapper<AddonRuntime> run;
    render::Point first{};
    render::Point second{};
    render::Point side{};

    [[nodiscard]] bool press(render::Point point) const {
        return run.get().press(point.x, point.y);
    }
    void move(render::Point point) const { run.get().moveCursor(point.x, point.y); }
    void drop(render::Point point) const {
        move(point);
        run.get().release(point.x, point.y);
    }
};

void checkSpellbookDrag(const StockActionDrag& input, render::Point bookSpell,
                        const model::Widget& bookIcon) {
    auto& run = input.run.get();
    const auto& panel = run.world()->activePanel();
    const auto preview = run.canvasHooks().dragPreview;
    using enum AddonRuntime::MouseButton;

    // The preview uses the book icon and the current cursor position.
    input.move(input.second);
    QVERIFY(run.tooltip().active);
    run.moveCursor(input.second.x, input.second.y, emu::CursorOutside::Yes);
    QVERIFY(!run.tooltip().active);
    input.move(input.second);
    QVERIFY(run.tooltip().active);
    QVERIFY(input.press(bookSpell));
    QVERIFY(!preview());
    run.moveCursor(bookSpell.x + 1.0F, bookSpell.y);
    QVERIFY(!preview());
    input.move(input.second);
    const auto spellPreview = preview();
    QVERIFY(spellPreview);
    QCOMPARE(spellPreview->texture, run.textureHook()(bookIcon).value_or(nullptr));
    const auto iconRect = run.layout().rectOf(bookIcon);
    QVERIFY(iconRect);
    QCOMPARE(spellPreview->bounds.w, iconRect->w);
    QCOMPARE(spellPreview->bounds.h, iconRect->h);
    QCOMPARE(spellPreview->bounds.x, input.second.x - iconRect->w / 2.0F);
    QCOMPARE(spellPreview->bounds.y, input.second.y - iconRect->h / 2.0F);
    QVERIFY(!run.tooltip().active);
    run.moveCursor(input.second.x, input.second.y, emu::CursorOutside::Yes);
    QVERIFY(!preview());
    input.move(input.second);
    QVERIFY(preview());
    run.clearCursor();
    QVERIFY(!preview());

    // The same spell dropped twice produces just one panel change.
    input.drop(input.first);
    QVERIFY(!preview());
    QVERIFY(input.press(bookSpell));
    input.drop(input.first);
    QVERIFY(panel.action(0));
    QCOMPARE(panel.action(0)->type, emu::ActionType::Spell);
    QVERIFY(!run.evaluate(QStringLiteral("assert(panelChanges == 1 and casts == 0)")));

    // Closing or unloading the source during a drag cancels the drop, even if reopened.
    QVERIFY(input.press(bookSpell));
    input.move(input.side);
    QVERIFY(preview());
    QVERIFY(run.pressBind("ToggleSpellbook"));
    QVERIFY(!preview());
    QVERIFY(run.pressBind("ToggleSpellbook"));
    input.drop(input.side);
    QVERIFY(input.press(bookSpell));
    QVERIFY(!run.evaluate(QStringLiteral(R"lua(
        local book = common.GetAddonMainForm("Spellbook"):GetChildChecked("Spellbook", false)
        book:Show(false)
        book:Show(true)
    )lua")));
    input.drop(input.side);
    QVERIFY(input.press(bookSpell));
    QVERIFY(!run.evaluate(QStringLiteral(R"lua(
        common.StateUnloadManagedAddon("Spellbook")
        common.StateLoadManagedAddon("Spellbook")
    )lua")));
    QVERIFY(run.pressBind("ToggleSpellbook"));
    input.drop(input.side);
    QVERIFY(!panel.action(24));

    // An outside release has no target even if the virtual coordinates hit a slot.
    QVERIFY(input.press(bookSpell));
    input.move(input.side);
    QVERIFY(preview());
    run.release(input.side.x, input.side.y, Left, 0, emu::CursorOutside::Yes);
    QVERIFY(!preview());
    QVERIFY(!panel.action(24));

    QVERIFY(input.press(bookSpell));
    input.move(input.side);
    QVERIFY(preview());
    run.cancelPointerGesture();
    input.move(input.side);
    QVERIFY(!preview());
    input.drop(input.side);
    QVERIFY(!panel.action(24));

    QVERIFY(input.press(bookSpell));
    input.move(input.side);
    run.pressKeyStroke(QStringLiteral("Esc"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!preview());
    input.drop(input.side);
    QVERIFY(!panel.action(24));
    const auto* book = childOf(run.binding().stockForm("Spellbook"), "Spellbook");
    QVERIFY(book && run.layout().isShown(*book));
    run.pressKeyStroke(QStringLiteral("Esc"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!run.layout().isShown(*book));
}

void checkActionBarDrag(const StockActionDrag& input, const model::Widget& lock,
                        emu::ItemId potion, const QString& spellName) {
    auto& run = input.run.get();
    const auto& binding = run.binding();
    auto& world = *run.world();
    const auto& panel = world.activePanel();
    const auto preview = run.canvasHooks().dragPreview;
    using enum AddonRuntime::MouseButton;
    using enum emu::ItemContainer;

    QVERIFY(run.pressBind("ToggleBag"));
    const auto* bag = childOf(binding.stockForm("ContextBag"), "Bag");
    const auto* bagRow = childOf(childOf(bag, "Area"), "SlotLine01");
    const auto bagItem = centreOf(run, childOf(bagRow, "Item01"));
    QVERIFY(bagItem);
    QVERIFY(input.press(*bagItem));
    input.move(input.second);
    QVERIFY(preview());
    input.drop(input.second);
    QVERIFY(!preview());
    QVERIFY(panel.action(1));
    QCOMPARE(panel.action(1)->type, emu::ActionType::Item);
    QCOMPARE(panel.action(1)->index, static_cast<std::size_t>(emu::index(potion)));
    QCOMPARE(world.items().at(Inventory, 0), std::optional{potion});
    QVERIFY(input.press(input.second));
    input.drop(input.side);
    QVERIFY(!panel.action(1));
    // Qt can report the start of this drag as the second press of a double click.
    QVERIFY(run.press(input.first.x, input.first.y, Left, AddonRuntime::ClickKind::Double));
    input.drop(input.side);
    QVERIFY(panel.action(0) && panel.action(24));
    QCOMPARE(panel.action(0)->type, emu::ActionType::Item);
    QCOMPARE(panel.action(24)->type, emu::ActionType::Spell);
    QVERIFY(input.press(input.side));
    input.drop({.x = 5.0F, .y = 5.0F});
    QVERIFY(input.press(input.side));
    input.move(input.second);
    input.drop(input.side);
    QVERIFY(!run.evaluate(QStringLiteral("assert(panelChanges == 4 and casts == 0)")));

    QVERIFY(clickIn(run, &lock));
    QCOMPARE(binding.registry().variantOf(lock), 1);
    QVERIFY(input.press(input.side));
    input.move(input.second);
    QVERIFY(!preview());
    input.drop(input.second);
    QVERIFY(input.press(*bagItem));
    input.drop(input.second);
    QVERIFY(input.press(input.side));
    QVERIFY(world.casting().casting.isEmpty());
    run.release(input.side.x, input.side.y, Left);
    QCOMPARE(world.casting().casting, spellName);
    QVERIFY(clickIn(run, &lock));
    QCOMPARE(binding.registry().variantOf(lock), 0);

    world.setCombat(emu::WorldHost::CombatState::Fighting);
    QVERIFY(input.press(input.side));
    input.drop(input.second);
    QVERIFY(input.press(*bagItem));
    input.drop(input.second);
    world.setCombat(emu::WorldHost::CombatState::Idle);
    QVERIFY(!panel.action(1));
    QVERIFY(!run.evaluate(QStringLiteral(R"lua(
        assert(panelChanges == 4 and casts == 1)
        assert(avatar.GetActionInfo(0).type == ACTION_TYPE_ITEM)
        assert(avatar.GetActionInfo(24).type == ACTION_TYPE_SPELL)
    )lua")));

    QVERIFY(run.pressBind("ToggleDeposit"));
    const auto* bank = childOf(binding.stockForm("ContextDepositeBox"), "MainPanel");
    const auto* border = childOf(childOf(bank, "DepositeBoxContainer"), "__Border");
    const auto* storage = childOf(childOf(border, "__Content"), "DepositeBoxContentInner");
    const auto bankSlot = centreOf(run, childOf(childOf(storage, "SlotsPlate01"), "Slot01"));
    const auto emptyBagSlot = centreOf(run, childOf(bagRow, "Item03"));
    QVERIFY(bankSlot && emptyBagSlot);
    QVERIFY(input.press(*bagItem));
    input.drop(*bankSlot);
    QCOMPARE(world.items().at(Deposite, 0), std::optional{potion});
    const auto* stored = world.items().find(potion);
    QVERIFY(stored);
    const int storedCount = stored->count;
    QVERIFY(run.pressBind("ToggleDeposit"));
    QVERIFY(!world.containerOpen(Deposite));
    QVERIFY(run.click(input.first.x, input.first.y));
    QCOMPARE(world.items().at(Deposite, 0), std::optional{potion});
    const auto* afterClick = world.items().find(potion);
    QVERIFY(afterClick);
    QCOMPARE(afterClick->count, storedCount);
    QVERIFY(run.pressBind("ToggleDeposit"));
    QVERIFY(input.press(*bankSlot));
    input.drop(*emptyBagSlot);
    QCOMPARE(world.items().at(Inventory, 2), std::optional{potion});

    QVERIFY(input.press(input.first));
    input.move(input.second);
    QVERIFY(preview());
    QVERIFY(!run.evaluate(QStringLiteral("avatar.UnBindFromActionPanel(0)")));
    QVERIFY(!preview());
    input.drop(input.second);
    QVERIFY(!panel.action(0) && !panel.action(1));
}

void TestEmuStock::clientActionBarAcceptsDragsAndReplays() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    emu::FixtureSpell spell;
    spell.sysName = QStringLiteral("ReviewActionSpell");
    spell.name = QStringLiteral("Action spell");
    spell.imageRef = QStringLiteral("/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb");
    options.world.spells = {spell};
    options.world.globalCooldownMs = 0;
    options.world.globalCooldownRemainingMs = 0;
    options.world.actions = {{.slot = 1, .type = emu::ActionType::Spell, .sysName = spell.sysName}};
    options.world.actionPanels.clear();
    using enum emu::ItemContainer;
    options.world.containers.push_back({.slotType = Deposite, .size = 12});
    const auto inventory =
        std::ranges::find(options.world.containers, Inventory, &emu::FixtureContainer::slotType);
    QVERIFY(inventory != options.world.containers.end());
    emu::FixtureItem unusableWeapon;
    unusableWeapon.name = QStringLiteral("Unusable weapon");
    unusableWeapon.kinds.weapon = true;
    constexpr int weaponSlot = 5;
    std::erase_if(inventory->filled, [](const auto& entry) { return entry.first == weaponSlot; });
    inventory->filled.emplace_back(weaponSlot, std::move(unusableWeapon));

    const QString script = QStringLiteral(R"lua(
        Global("panelChanges", 0)
        Global("casts", 0)
        common.RegisterEventHandler(function() panelChanges = panelChanges + 1 end,
                                    "EVENT_ACTION_PANEL_CHANGED")
        common.RegisterEventHandler(function() casts = casts + 1 end,
                                    "EVENT_SPELLBOOK_ELEMENT_EFFECT")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto& binding = run->binding();
    auto& world = *run->world();
    const auto& panel = world.activePanel();
    QVERIFY(!panel.action(0) && panel.action(1) && !panel.action(24));
    const auto potion = world.items().at(Inventory, 0);
    QVERIFY(potion);
    QVERIFY(run->pressBind("ToggleSpellbook"));

    const auto* book = childOf(binding.stockForm("Spellbook"), "Spellbook");
    const auto* bookRow = childOf(childOf(book, "SpellPage"), "Spell01");
    const auto bookSpell = centreOf(*run, bookRow);
    const auto* bookIcon = childOf(childOf(childOf(bookRow, "Slot"), "Frame"), "Icon");
    const auto* action = binding.stockForm("ContextActionbar");
    const auto* main = childOf(action, "ActionBar");
    const auto first = centreOf(*run, childOf(main, "Action01"));
    const auto second = centreOf(*run, childOf(main, "Action02"));
    const auto side = centreOf(*run, childOf(childOf(action, "AddSide01"), "Action25"));
    const auto* lock = childOf(binding.stockForm("ActionbarControls"), "Locked");
    QVERIFY(bookSpell);
    QVERIFY(bookIcon);
    QVERIFY(first && second);
    QVERIFY(side);
    QVERIFY(lock);

    const StockActionDrag input{.run = *run, .first = *first, .second = *second, .side = *side};
    checkSpellbookDrag(input, *bookSpell, *bookIcon);
    if (QTest::currentTestFailed())
        return;
    checkActionBarDrag(input, *lock, *potion, spell.sysName);
    if (QTest::currentTestFailed())
        return;
    const auto* bag = childOf(binding.stockForm("ContextBag"), "Bag");
    const auto* row = childOf(childOf(bag, "Area"), "SlotLine01");
    const auto weapon = centreOf(*run, childOf(row, "Item06"));
    QVERIFY(world.items().at(Inventory, weaponSlot));
    QVERIFY(weapon && input.press(*weapon));
    input.drop(input.second);
    QVERIFY(!panel.action(1));

    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto playback = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(playback, qPrintable(m_error));
    playback->replay(*journal);
    QCOMPARE(playback->journal().toText(), run->journal().toText());
    QCOMPARE(playback->world()->activePanel(), panel);
    QCOMPARE(playback->world()->items().at(Inventory, 2), potion);
    QVERIFY(!playback->evaluate(QStringLiteral("assert(panelChanges == 5 and casts == 1)")));
}

void TestEmuStock::clientActionBarUsesImportedHotkeysAndCooldowns() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    constexpr auto fixture = R"json({
        "globalCooldownMs": 600,
        "spells": [{"sysName": "Bolt", "imageRef": "/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb",
                     "cooldownMs": 1200, "cooldownRemainingMs": 100}],
        "actions": [{"slot": 24, "type": "ACTION_TYPE_SPELL", "sysName": "Bolt"}],
        "bindings": [
            {"sysName": "Interface", "name": "Interface", "binds": [
                {"sysName": "ActionSlot1", "name": "Custom", "keys": ["F10"]},
                {"sysName": "ActionSlot26", "keys": ["4"]},
                {"sysName": "ActionSlot48", "keys": ["Ctrl+3", "B"]}]},
            {"sysName": "mission_actions", "name": "Action bar", "binds": [
                {"sysName": "action_26", "keys": ["F12"]}]}]
    })json";
    const auto world = emu::WorldFixture::fromJson(fixture);
    QVERIFY(world);
    options.world = *world;
    options.fixtureJson = QString::fromUtf8(fixture);
    const QString script = QStringLiteral(R"lua(
        Global('casts', 0)
        common.RegisterEventHandler(function() casts = casts + 1 end,
                                    'EVENT_SPELLBOOK_ELEMENT_EFFECT')
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto& binding = run->binding();
    const auto& services = run->world()->services();
    const auto bind = [&services](const char* name) {
        return services.bind(QStringLiteral("Interface"), QString::fromLatin1(name));
    };
    QVERIFY(bind("ActionSlot1") && bind("ActionSlot4") && bind("ActionSlot26") &&
            bind("ActionSlot27") && bind("ActionSlot48") && bind("ToggleBag"));
    QCOMPARE(bind("ActionSlot1")->keys, QStringList{QStringLiteral("F10")});
    QCOMPARE(bind("ActionSlot4")->keys, QStringList{QStringLiteral("4")});
    QCOMPARE(bind("ActionSlot26")->keys, QStringList{QStringLiteral("F12")});
    const QStringList fixtureKeys{QStringLiteral("Ctrl+3"), QStringLiteral("B")};
    QCOMPARE(bind("ActionSlot48")->keys, fixtureKeys);
    QVERIFY(bind("ActionSlot27")->keys.isEmpty());
    QVERIFY(bind("ToggleBag")->keys.isEmpty());
    QVERIFY(bind("ActionSlot26") == services.bind(QStringLiteral("mission_actions"), QStringLiteral("action_26")));

    const auto* bar = binding.stockForm("ContextActionbar");
    const auto* slot = childOf(childOf(bar, "AddSide01"), "Action25");
    const auto* shortcut = childOf(slot, "Shortcut");
    const auto* frame = childOf(slot, "Frame");
    const auto* countdown = childOf(frame, "__CooldownCountdown");
    if (countdown == nullptr)
        countdown = childOf(frame, "Countdown");
    QVERIFY(shortcut && countdown);
    const auto shortcutText = [&] {
        return binding.textValues().value(*shortcut, u"value").value_or(QString{});
    };
    QCOMPARE(shortcutText(), QStringLiteral("Ctrl+1"));
    QVERIFY(run->layout().isShown(*countdown));
    run->step(100);
    QVERIFY(!run->layout().isShown(*countdown));

    const auto press = [&run](const char* key) {
        run->pressKeyStroke(QString::fromLatin1(key), {}, emu::InputEntry::KeyRepeat::First);
    };
    press("Ctrl+1");
    QVERIFY(run->layout().isShown(*countdown));
    QCOMPARE(stockLabel(*run, countdown), QStringLiteral("2"));
    QVERIFY(clickIn(*run, slot));
    QVERIFY(!run->evaluate(QStringLiteral(
        "assert(casts == 1 and spellLib.GetCooldown(avatar.GetSpellBook()[1]).remainingMs == 1200)")));
    run->step(1200);
    press("Return");
    press("Ctrl+1");
    QVERIFY(!run->layout().isShown(*countdown));
    press("Esc");
    press("Esc");

    const auto* menu = childOf(binding.stockForm("EscMenu"), "MainPanel");
    const auto* shortcuts = childOf(childOf(childOf(menu, "MainFrame"), "PanelButtons"), "ButtonShortcuts");
    QVERIFY(clickIn(*run, shortcuts));
    const auto* settings = childOf(binding.stockForm("Options"), "MainPanel");
    const auto* list = childOf(settings, "PageOptions");
    const auto* row = childOf(list, "ActionSlot25");
    const auto* left = childOf(row, "HotkeyPanelButtonLeft");
    const auto* right = childOf(row, "HotkeyPanelButtonRight");
    QVERIFY(list);
    const auto clip = run->layout().rectOf(*list);
    QVERIFY(clip && left && right);
    const auto point = render::centreOf(*clip);
    auto keyPoint = centreOf(*run, left);
    for (int turn = 0; keyPoint && keyPoint->y > point.y && turn < 24; ++turn) {
        QVERIFY(run->wheel(point.x, point.y, AddonRuntime::WheelDirection::Down));
        keyPoint = centreOf(*run, left);
    }
    QVERIFY(clickIn(*run, left));
    press("B");
    QVERIFY(services.waitingRebind());
    press("F8");
    QVERIFY(clickIn(*run, right));
    press("F9");
    QVERIFY(clickIn(*run, childOf(settings, "ButtonAccept")));
    press("Esc");
    QCOMPARE(shortcutText(), QStringLiteral("F8"));
    const QStringList keys{QStringLiteral("F8"), QStringLiteral("F9")};
    const auto* sideBinding = bind("ActionSlot25");
    QVERIFY(sideBinding);
    QCOMPARE(sideBinding->keys, keys);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local native = binding.GetBind('mission_actions', 'action_25')
        local legacy = binding.GetBind('Interface', 'ActionSlot25')
        assert(native.sysName == 'action_25' and legacy.sysName == 'ActionSlot25')
        assert(userMods.FromWString(native.keys[0][0]) == 'F8')
        assert(userMods.FromWString(legacy.keys[1][0]) == 'F9')
        local names = binding.GetSection('Interface').bindNames
        local aliasFound = false
        for _, name in pairs(names) do
            aliasFound = aliasFound or name == 'ActionSlot25'
        end
        assert(aliasFound)
    )lua")));
    press("F9");
    run->step(1200);
    run->pressKeyStroke(QStringLiteral("F8"), {}, emu::InputEntry::KeyRepeat::Repeat);
    QVERIFY(!run->layout().isShown(*countdown));
    press("F8");
    QVERIFY(run->layout().isShown(*countdown));
    QVERIFY(!run->evaluate(QStringLiteral("assert(casts == 3)")));

    press("Esc");
    QVERIFY(clickIn(*run, shortcuts));
    QVERIFY(clickIn(*run, left));
    press("F11");
    QVERIFY(clickIn(*run, childOf(settings, "ButtonCancel")));
    QCOMPARE(shortcutText(), QStringLiteral("F8"));

    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay, qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!replay->evaluate(QStringLiteral("assert(casts == 3)")));
    const auto& replayWorld = *replay->world();
    const auto* replayBind = replayWorld.services().bind(QStringLiteral("Interface"),
                                                         QStringLiteral("ActionSlot25"));
    QVERIFY(replayBind);
    QCOMPARE(replayBind->keys, keys);
    QCOMPARE(replayWorld.globalCooldownRemaining(), run->world()->globalCooldownRemaining());
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        binding.ResetToDefault()
        assert(userMods.FromWString(binding.GetBind('Interface', 'ActionSlot25').keys[0][0]) == 'Ctrl')
        assert(userMods.FromWString(binding.GetBind('mission_actions', 'action_25').keys[0][1]) == '1')
        binding.Cancel()
        assert(userMods.FromWString(binding.GetBind('mission_actions', 'action_25').keys[0][0]) == 'F8')
    )lua")));
}

void TestEmuStock::actionBindAliasesExistWithoutStockWindows() {
    const emu::WorldFixture fixture{};
    emu::ServiceWorld services(fixture);
    const auto legacy = QStringLiteral("Interface");
    const auto alias = QStringLiteral("ActionSlot1");
    services.addStockActionBind(0, legacy, {.sysName = alias, .name = alias, .keys = {QStringLiteral("1")}});
    QVERIFY(services.section(legacy));
    const auto* native = services.bind(QStringLiteral("mission_actions"), QStringLiteral("action_01"));
    QVERIFY(native);
    QCOMPARE(services.bind(legacy, alias), native);
}

void TestEmuStock::clientActionBarKeepsTheSelectedSpellAndIndependentOverlays() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    const auto fixture = emu::WorldFixture::fromJson(R"({
        "spells": [
            {"sysName": "Bolt", "enabled": false, "cooldownMs": 600},
            {"sysName": "Bolt", "cooldownMs": 1000, "ignoreGlobalCooldown": true,
             "imageRef": "/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb"}
        ]
    })");
    QVERIFY(fixture);
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    options.world = *fixture;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run, qPrintable(m_error));
    auto& world = *run->world();
    constexpr int sideSlot = 24;
    QVERIFY(world.activePanel().bindAction(sideSlot, {.type = emu::ActionType::Spell, .index = 1}));
    run->step(0);
    run->pressKeyStroke(QStringLiteral("Ctrl+1"), {}, emu::InputEntry::KeyRepeat::First);
    QCOMPARE(world.spellCooldownRemaining(world.settings().spells.at(0)), 0);
    QCOMPARE(world.spellCooldownRemaining(world.settings().spells.at(1)), 1000);
    const auto& binding = run->binding();
    const auto* bar = binding.stockForm("ContextActionbar");
    const auto* slot = childOf(childOf(bar, "AddSide01"), "Action25");
    const auto* frame = childOf(slot, "Frame");
    const auto* icon = childOf(frame, "Icon");
    const auto* countdown = childOf(frame, "__CooldownCountdown");
    if (countdown == nullptr)
        countdown = childOf(frame, "Countdown");
    QVERIFY(icon && countdown && run->layout().isShown(*countdown));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local bar = common.GetAddonMainForm('ContextActionbar')
        local side = bar:GetChildChecked('AddSide01', false)
        local slot = side:GetChildChecked('Action25', false)
        local frame = slot:GetChildChecked('Frame', false)
        frame:GetChildChecked('Icon', false):DestroyWidget()
        binding.StartRebind('mission_actions', 'action_25', 0)
    )lua")));
    QVERIFY(!binding.registry().alive(*icon));
    run->pressKeyStroke(QStringLiteral("F6"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!run->evaluate(QStringLiteral("binding.ApplyRebind()")));
    run->step(1000);
    QVERIFY(!run->layout().isShown(*countdown));
    const auto* shortcut = childOf(slot, "Shortcut");
    QVERIFY(shortcut);
    QCOMPARE(binding.textValues().value(*shortcut, u"value").value_or(QString{}), QStringLiteral("F6"));
}

void TestEmuStock::clientLuaDndClaimsStockGesture() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    emu::FixtureSpell bookSpell;
    bookSpell.sysName = QStringLiteral("StockDragSpell");
    bookSpell.name = QStringLiteral("Stock drag spell");
    bookSpell.imageRef =
        QStringLiteral("/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb");
    emu::FixtureSpell luaSpell;
    luaSpell.sysName = QStringLiteral("LuaDragSpell");
    luaSpell.name = QStringLiteral("Lua drag spell");
    options.world.spells = {bookSpell, luaSpell};
    options.world.actions.clear();
    options.world.actionPanels.clear();

    const QString script = QStringLiteral(R"lua(
        local book = common.GetAddonMainForm("Spellbook"):GetChildChecked("Spellbook", false)
        Global("source", book:GetChildChecked("SpellPage", false):GetChildChecked("Spell01", false))
        source:DNDRegisterGeneric(true)
        Global("claimPick", false)
        Global("acceptDrop", false)
        Global("picks", 0)
        Global("drops", 0)
        Global("outsideDrops", 0)
        Global("cancels", 0)
        Global("panelChanges", 0)
        common.RegisterEventHandler(function()
            picks = picks + 1
            if claimPick then source:DNDConfirmPickAttempt() end
        end, "EVENT_DND_PICK_ATTEMPT")
        common.RegisterEventHandler(function(params)
            drops = drops + 1
            if params.targetWidget == nil and params.targetId == DND_INVALID_ID then
                outsideDrops = outsideDrops + 1
            end
            if acceptDrop then
                avatar.BindSpellToActionPanel(avatar.GetSpellBook()[2], 0)
                source:DNDConfirmDropAttempt()
            end
        end, "EVENT_DND_DROP_ATTEMPT")
        common.RegisterEventHandler(function() cancels = cancels + 1 end, "EVENT_DND_DRAG_CANCELLED")
        common.RegisterEventHandler(function() panelChanges = panelChanges + 1 end,
                                    "EVENT_ACTION_PANEL_CHANGED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto preview = run->canvasHooks().dragPreview;
    QVERIFY(run->pressBind("ToggleSpellbook"));
    const auto& binding = run->binding();
    const auto* book = childOf(binding.stockForm("Spellbook"), "Spellbook");
    const auto start = centreOf(*run, childOf(childOf(book, "SpellPage"), "Spell01"));
    const auto* bar = childOf(binding.stockForm("ContextActionbar"), "ActionBar");
    const auto end = centreOf(*run, childOf(bar, "Action01"));
    QVERIFY(start && end);
    const auto& panel = run->world()->activePanel();
    QVERIFY(!panel.action(0));

    // Esc cancels both the native press and the Lua drag-only pick waiting for motion.
    QVERIFY(run->press(start->x, start->y));
    run->pressKeyStroke(QStringLiteral("Esc"), {}, emu::InputEntry::KeyRepeat::First);
    run->moveCursor(end->x, end->y);
    run->release(end->x, end->y);
    QVERIFY(run->layout().isShown(*book));
    QVERIFY(!panel.action(0));
    QVERIFY(!run->evaluate(QStringLiteral("assert(picks == 0 and drops == 0 and cancels == 0)")));

    // Declining the Lua pick leaves the native gesture in charge.
    QVERIFY(run->press(start->x, start->y));
    run->moveCursor(end->x, end->y);
    QVERIFY(preview());
    run->release(end->x, end->y);
    QVERIFY(panel.action(0));
    QCOMPARE(panel.action(0)->index, std::size_t{0});
    QVERIFY(
        !run->evaluate(QStringLiteral("assert(picks == 1 and drops == 0 and panelChanges == 1)")));

    // A confirmed drag-only pick stays with Lua even if it is cancelled before release.
    QVERIFY(!run->evaluate(QStringLiteral("claimPick = true; avatar.UnBindFromActionPanel(0)")));
    QVERIFY(!panel.action(0));
    QVERIFY(run->press(start->x, start->y));
    run->moveCursor(end->x, end->y);
    QVERIFY(!preview());
    QVERIFY(!run->evaluate(QStringLiteral("source:DNDCancelDrag()")));
    run->release(end->x, end->y);
    QVERIFY(!panel.action(0));
    QVERIFY(!run->evaluate(QStringLiteral("assert(picks == 2 and drops == 0 and cancels == 1)")));

    // Claim on press as well. A Lua drop may bind a different spell, or decline the drop.
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        source:DNDUnregister()
        source:DNDRegisterGeneric(false)
        acceptDrop = true
    )lua")));
    QVERIFY(run->press(start->x, start->y));
    run->moveCursor(end->x, end->y);
    run->release(end->x, end->y);
    QVERIFY(panel.action(0));
    QCOMPARE(panel.action(0)->index, std::size_t{1});
    QVERIFY(
        !run->evaluate(QStringLiteral("assert(picks == 3 and drops == 1 and panelChanges == 3)")));

    QVERIFY(!run->evaluate(QStringLiteral("acceptDrop = false")));
    QVERIFY(run->press(start->x, start->y));
    run->moveCursor(end->x, end->y);
    run->release(end->x, end->y);
    QVERIFY(panel.action(0));
    QCOMPARE(panel.action(0)->index, std::size_t{1});
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(picks == 4 and drops == 2 and cancels == 2 and panelChanges == 3)
    )lua")));

    QVERIFY(run->press(start->x, start->y));
    run->moveCursor(end->x, end->y);
    QVERIFY(!preview());
    run->release(end->x, end->y, AddonRuntime::MouseButton::Left, 0,
                 emu::CursorOutside::Yes);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(picks == 5 and drops == 3 and cancels == 3 and panelChanges == 3)
        assert(outsideDrops == 1)
    )lua")));

    QVERIFY(run->press(start->x, start->y));
    run->moveCursor(end->x, end->y);
    run->cancelPointerGesture();
    run->cancelPointerGesture();
    run->release(end->x, end->y);
    QVERIFY(!preview());
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(picks == 6 and drops == 3 and cancels == 4 and panelChanges == 3)
    )lua")));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::spellbookPageIsOptionalInFixtures() {
    const auto options = emu::WorldFixture::fromJson(R"json({"spells":[
        {"sysName":"Normal","spellbookPage":"normal"},
        {"sysName":"Halo","spellbookPage":"halo"},
        {"sysName":"Family","spellbookPage":"family"},
        {"sysName":"Other","spellbookPage":"other"},
        {"sysName":"Old"},
        {"sysName":"Unknown","spellbookPage":"invalid"}]})json");
    QVERIFY(options);
    QCOMPARE(options->spells.at(0).spellbookPage, emu::SpellbookPage::Normal);
    QCOMPARE(options->spells.at(1).spellbookPage, emu::SpellbookPage::Halo);
    QCOMPARE(options->spells.at(2).spellbookPage, emu::SpellbookPage::Family);
    QCOMPARE(options->spells.at(3).spellbookPage, emu::SpellbookPage::Other);
    QVERIFY(!options->spells.at(4).spellbookPage);
    QVERIFY(!options->spells.at(5).spellbookPage);
    const auto run = start(QStringLiteral("assert(common.GetAddonMainForm('Spellbook'))"));
    QVERIFY2(run, qPrintable(m_error));
    QVERIFY(!run->hasClientHud());
    QVERIFY(!run->pressBind("ToggleSpellbook"));
}

[[nodiscard]] bool hasStockImage(const model::Widget* widget) {
    if (!widget)
        return false;
    const auto* layer =
        dynamic_cast<const model::WidgetLayerSimpleTexture*>(widget->BackLayer.target);
    if (!layer)
        return false;
    const auto* item = dynamic_cast<const model::UITextureItem*>(layer->textureItem.target);
    const auto* image = render::itemTexture(item);
    return image != nullptr && render::loadTextureImage(*image).has_value();
}

void TestEmuStock::clientClassSpellsHaveIconsAndCast() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    const auto source = io::ClientInterface::open(io::toPath(root));
    QVERIFY(source);
    for (const auto& klass : emu::demoClasses()) {
        emu::RunOptions options;
        options.gameRoot = io::toPath(root);
        options.stockUi = io::StockUiSource::Client;
        const auto json = emu::demoClassWorld(QString(klass.sysName));
        const auto world = emu::WorldFixture::fromJson(json);
        QVERIFY(world);
        options.world = *world;
        options.fixtureJson = QString::fromUtf8(json);
        const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
        QVERIFY2(run, qPrintable(m_error));
        const auto* bar = childOf(run->binding().stockForm("ContextActionbar"), "ActionBar");
        QVERIFY(bar);
        auto& host = *run->world();
        const auto* procs = run->binding().stockForm("ProcsVisualization");
        const auto* panel = childOf(procs, "Panel" + QString(klass.sysName).toStdString());
        QVERIFY(panel && run->layout().isShown(*panel));
        const auto& groups = world->avatar.buffs.front().groups;
        const auto* proc = childOf(panel, groups.contains(QStringLiteral("Proc_Panel03_NoStack"))
                                              ? "ProcsPanel03"
                                              : "ProcsPanel05");
        const auto* part = childOf(proc, "Part01");
        QVERIFY(part && run->layout().isShown(*part));
        QVERIFY2(hasStockImage(part), qPrintable(world->avatar.className));
        constexpr std::array names{"Action01", "Action02", "Action03"};
        for (int i = 0; std::cmp_less(i, names.size()); ++i) {
            const auto* action = run->world()->activePanel().action(i);
            QVERIFY(action && action->type == emu::ActionType::Spell);
            const auto& spell = world->spells.at(action->index);
            const auto* texture = (*source)->iconTexture(spell.imageRef.toStdString());
            QVERIFY2(texture, qPrintable(spell.imageRef));
            QVERIFY(render::loadTextureImage(*texture));
            const auto* slot = childOf(bar, names.at(static_cast<std::size_t>(i)));
            const auto waitForSpell = [&] {
                const auto remaining = host.spellCooldownRemaining(host.settings().spells.at(action->index));
                run->step(std::max(remaining, spell.ignoreGlobalCooldown ? 0 : host.globalCooldownRemaining()));
            };
            const auto* pool = host.sheet().variableNamed(spell.classVariable);
            QVERIFY(pool || spell.classVariable == u"druidCommandPoints");
            QVERIFY(spell.classDelta != 0);
            const auto value = [&] { return pool ? pool->value : host.petPoints(); };
            const auto next = [&] {
                return std::clamp(value() + spell.classDelta, pool ? pool->minValue : 0,
                                  pool ? pool->maxValue : host.settings().druidCommandPointsMax);
            };
            waitForSpell();
            const auto afterClick = next();
            QVERIFY(clickIn(*run, slot));
            QCOMPARE(value(), afterClick);
            QCOMPARE(run->world()->casting().casting, spell.sysName);
            QCOMPARE(run->tooltip().name, spell.name);
            run->step(33);
            run->step(33);
            QVERIFY(run->world()->casting().casting.isEmpty());
            waitForSpell();
            const auto afterKey = next();
            run->pressKeyStroke(QString::number(i + 1), {}, emu::InputEntry::KeyRepeat::First);
            QCOMPARE(run->world()->casting().casting, spell.sysName);
            run->step(33);
            run->step(33);
            QCOMPARE(value(), afterKey);
        }
        if (klass.sysName == QLatin1StringView("WARRIOR")) {
            run->pressKeyStroke(QStringLiteral("1"), {}, emu::InputEntry::KeyRepeat::First);
            const auto journal = emu::InputJournal::fromText(run->journal().toText());
            QVERIFY(journal);
            const auto playback = testsupport::startAddon(*m_addon, options, {}, m_error);
            QVERIFY2(playback, qPrintable(m_error));
            playback->replay(*journal);
            QCOMPARE(playback->world()->casting().casting, run->world()->casting().casting);
        }
    }
}

void TestEmuStock::activityShortcutsNeedClientForms() {
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Map;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    for (const auto* name : {"ToggleCalendar", "ToggleLFG"}) {
        QVERIFY(!run->pressBind(name));
        QVERIFY(
            !run->world()->services().bind(QStringLiteral("Interface"), QString::fromLatin1(name)));
    }
}

void TestEmuStock::clientLfgVotePreservesTheQueueCard() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.joinedQueues = {QStringLiteral("Event_Battleground_Yar")};
    options.world.lfgRoles = {QStringLiteral("ENUM_LFGRole_Tank")};
    const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
        local form = common.GetAddonMainForm("LFG")
        local popup = form:GetChildChecked("VotePopup", false)
        local list = form:GetChildChecked("LFG", false)
        Global("savedList", list:GetInstanceId())
        common.RegisterEventHandler(function()
            common.DelayedCall(15, function()
                assert(popup:IsVisibleEx())
                lfgLib.VoteYes({ENUM_LFGRole_Healer})
                popup:Show(false)
            end)
        end, "EVENT_LFG_VOTE")
    )lua"),
                                             m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->pressBind("ToggleLFG"));
    QVERIFY(clickIn(*run, stockPath(*run, "LFG", {"LFG", "List", "Tabs", "TabPvP"})));
    const auto* list = stockPath(*run, "LFG", {"LFG", "List"});
    const auto* popup = stockPath(*run, "LFG", {"VotePopup"});
    const auto* count =
        stockPath(*run, "LFG", {"LFG", "Current", "Event", "EventInfo", "Tank", "Count"});
    QVERIFY(list && popup && count && run->layout().isShown(*count));
    const auto scenario = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":1,"do":"lfg-vote","durationMs":1000,"source":"Leader"},
        {"atMs":10,"do":"queue-role","sysName":"Event_Battleground_Yar",
         "roles":["ENUM_LFGRole_Healer"]}
    ]})");
    QVERIFY(scenario && run->playScenario(*scenario));
    run->step(1);
    QVERIFY(run->layout().isShown(*popup));
    run->step(30);
    run->step(1);
    QVERIFY(!run->layout().isShown(*popup) && run->layout().isShown(*list));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local list = common.GetAddonMainForm("LFG"):GetChildChecked("LFG", false)
        assert(list:GetInstanceId() == savedList and list:IsVisibleEx())
        assert(matchMaking.GetEvents() and matchMaking.IsEventListValid())
        local card = list:GetChildChecked("EventInfo", true)
        local current = card:GetChildChecked("Current", false):GetChildChecked("Icon", false)
        local texture = card:GetChildChecked("Healer", false):GetBackgroundTexture()
        assert(texture and current:GetBackgroundTexture() == texture)
    )lua")));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientLfgAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto script = QStringLiteral(R"lua(
        Global("joinCount", 0)
        Global("leftQueue", false)
        common.RegisterEventHandler(function(p)
            assert(p.destination == lfgLib.GetCurrentDestination())
            assert(type(p.roles) == "table" and next(p.roles))
            joinCount = joinCount + 1
        end, "EVENT_LFG_JOIN")
        common.RegisterEventHandler(function(p)
            local info = matchMaking.GetEventInfo(p.eventId)
            assert(type(p.eventId) == "number" and info.id == p.eventId)
            assert(not info.isAvatarJoined)
            leftQueue = true
        end, "EVENT_MATCH_MAKING_EVENT_QUEUE_REMOVED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto* main = stockPath(*run, "LFG", {"LFG"});
    const auto* panel = stockPath(*run, "LFG", {"LFG", "Current", "Destination"});
    const auto* controls = childOf(panel, "Controls");
    const auto* tabs = stockPath(*run, "LFG", {"LFG", "List", "Tabs"});
    const auto* list = stockPath(*run, "LFG", {"LFG", "List", "PvE", "Container"});
    const auto& queues = run->world()->queues();
    QVERIFY(main && panel && !run->layout().isShown(*main));
    key("Ctrl+M");
    QVERIFY(run->layout().isShown(*panel));
    QVERIFY(clickIn(*run, childOf(childOf(list, "Activity01"), "Button")));
    QVERIFY(clickIn(*run, childOf(childOf(panel, "Role01"), "Button")));
    QVERIFY(clickIn(*run, childOf(controls, "Join")));
    QCOMPARE(queues.currentDestination(),
             queues.destinationNamed(QStringLiteral("Lfg_TepDungeon")));
    QVERIFY(std::ranges::contains(queues.roles(), emu::LfgRole::Tank));
    key("Esc");
    QVERIFY(!run->layout().isShown(*main));
    QVERIFY(queues.currentDestination());
    QVERIFY(run->pressBind("ToggleLFG"));
    QVERIFY(clickIn(*run, childOf(controls, "Leave")));
    QVERIFY(!queues.currentDestination());
    QVERIFY(clickIn(*run, childOf(childOf(list, "Activity02"), "Button")));
    QVERIFY(clickIn(*run, childOf(controls, "Join")));
    QCOMPARE(queues.currentDestination(),
             queues.destinationNamed(QStringLiteral("Lfg_AstralSector")));
    const auto* depart = childOf(controls, "GoTo");
    QVERIFY(depart && !depart->Enabled.value_or(true));
    QVERIFY(!queues.departedTo());
    QVERIFY(clickIn(*run, childOf(tabs, "TabPvP")));
    const auto* pvp = stockPath(*run, "LFG", {"LFG", "List", "PvP", "Container"});
    const auto* leave = stockPath(*run, "LFG", {"LFG", "Current", "Instance", "Controls", "Leave"});
    QVERIFY(clickIn(*run, childOf(childOf(pvp, "Arena02"), "Button")));
    QVERIFY(leave && (!run->layout().isShown(*leave) || !leave->Enabled.value_or(true)));
    QVERIFY(queues.joinedAny(emu::QueueWorld::Side::Pvp));
    QVERIFY(clickIn(*run, childOf(childOf(pvp, "Instance01"), "Button")));
    QVERIFY(clickIn(*run, leave));
    QVERIFY(!queues.joinedAny(emu::QueueWorld::Side::Pvp));
    QVERIFY(queues.currentDestination());
    QVERIFY(clickIn(*run, childOf(tabs, "TabPvE")));
    QVERIFY(clickIn(*run, childOf(childOf(list, "Activity01"), "Button")));
    QVERIFY(clickIn(*run, depart));
    QVERIFY(!queues.currentDestination());
    QCOMPARE(queues.departedTo(), queues.destinationNamed(QStringLiteral("Lfg_TepDungeon")));
    const auto result = QStringLiteral(
        "assert(joinCount == 2 and leftQueue and not matchMaking.IsEventListValid())");
    QVERIFY(!run->evaluate(result));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QCOMPARE(replay->world()->queues().departedTo(), queues.departedTo());
    QVERIFY(!replay->evaluate(result));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientCalendarAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QVERIFY(options.world.ruleEvents.size() >= 3);
    options.world.ruleEvents.at(2).active = false;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto* main = stockPath(*run, "EventCalendar", {"EventCalendar"});
    const auto* area = childOf(main, "Area");
    const auto* day = childOf(area, "Day");
    const auto* month = childOf(area, "Month");
    const auto* tabs = childOf(area, "Tabs");
    const auto* row = childOf(area, "Row01");
    const auto* details = stockPath(*run, "EventCalendar", {"EventDetailed"});
    const auto* field =
        stockPath(*run, "EventCalendar", {"EventCalendar", "Search", "Name", "EditLine"});
    const auto first = [&] { return stockLabel(*run, childOf(row, "Name")); };
    QVERIFY(main && day && month && details && row && !run->layout().isShown(*main));
    key("H");
    QVERIFY(run->layout().isShown(*day) && !run->layout().isShown(*month));
    QVERIFY(first().contains(QStringLiteral("Праздник урожая")));
    const auto* fourth = childOf(area, "Row04");
    QVERIFY(fourth && !run->layout().isShown(*fourth));
    QVERIFY(clickIn(*run, childOf(row, "Name")));
    QVERIFY(run->layout().isShown(*details));
    const auto title = stockLabel(
        *run, stockPath(*run, "EventCalendar", {"EventDetailed", "Area", "Label", "Label"}));
    QVERIFY(title.contains(QStringLiteral("Праздник урожая")));
    key("Esc");
    QVERIFY(!run->layout().isShown(*details) && run->layout().isShown(*main));
    QVERIFY(clickIn(*run, childOf(tabs, "Month")));
    QVERIFY(run->layout().isShown(*month) && !run->layout().isShown(*day));
    const auto original = stockLabel(*run, childOf(month, "Label"));
    QVERIFY(!original.isEmpty());
    QVERIFY(clickIn(*run, childOf(month, "Next")));
    QVERIFY(stockLabel(*run, childOf(month, "Label")) != original);
    QVERIFY(clickIn(*run, childOf(month, "Home")));
    QCOMPARE(stockLabel(*run, childOf(month, "Label")), original);
    QVERIFY(clickIn(*run, childOf(area, "Scale01")));
    QVERIFY(run->layout().isShown(*day));
    const auto* mini = stockPath(
        *run, "EventCalendar", {"EventCalendar", "Options", "Minimap", "Month", "Week02", "Day03"});
    const auto previous = stockLabel(*run, childOf(day, "Label"));
    QVERIFY(clickIn(*run, mini));
    QVERIFY(stockLabel(*run, childOf(day, "Label")) != previous);
    QVERIFY(clickIn(*run, childOf(day, "Home")));
    const auto* active =
        stockPath(*run, "EventCalendar", {"EventCalendar", "Options", "Type", "User", "Btn01"});
    const auto* third = childOf(area, "Row03");
    QVERIFY(third && run->layout().isShown(*third));
    QVERIFY(clickIn(*run, active));
    QVERIFY(!run->layout().isShown(*third));
    QVERIFY(clickIn(*run, active));
    const auto* guild =
        stockPath(*run, "EventCalendar", {"EventCalendar", "Options", "Type", "Events", "Btn05"});
    QVERIFY(clickIn(*run, guild));
    QVERIFY(first().contains(QStringLiteral("Рейтинговое")));
    const auto* zone =
        stockPath(*run, "EventCalendar", {"EventCalendar", "Search", "Zone", "Button"});
    QVERIFY(clickIn(*run, zone)); // No guild events in Novograd.
    QVERIFY(!run->layout().isShown(*row));
    QVERIFY(clickIn(*run, zone)); // Events without a location.
    QVERIFY(run->layout().isShown(*row));
    QVERIFY(clickIn(*run, zone)); // All locations.
    QVERIFY(clickIn(*run, guild));
    QVERIFY(run->layout().isShown(*third));
    QVERIFY(
        clickIn(*run, stockPath(*run, "EventCalendar",
                                {"EventCalendar", "Area", "Day", "Sort", "Name", "SortButton"})));
    QVERIFY(first().contains(QStringLiteral("Тренировочное")));
    QVERIFY(clickIn(*run, field));
    QCOMPARE(run->focusedWidget(), field);
    run->typeText(QStringLiteral("распродажа"));
    QVERIFY(!run->layout().isShown(*row)); // The matching event is hidden.
    key("Esc");
    QVERIFY(!run->focusedWidget() && run->layout().isShown(*main));
    QVERIFY(clickIn(*run, stockPath(*run, "EventCalendar",
                                    {"EventCalendar", "Options", "Type", "User", "Btn02"})));
    QVERIFY(clickIn(*run, field));
    run->typeText(QStringLiteral("УРОЖАЯ"));
    key("Enter");
    QVERIFY(!run->focusedWidget());
    QVERIFY(first().contains(QStringLiteral("Праздник урожая")));
    const auto* secondRow = childOf(area, "Row02");
    QVERIFY(secondRow && !run->layout().isShown(*secondRow));
    QVERIFY(clickIn(*run, childOf(row, "Name")));
    QVERIFY(run->layout().isShown(*details));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    const auto* restored =
        stockPath(*replay, "EventCalendar", {"EventDetailed", "Area", "Label", "Label"});
    QVERIFY(restored && replay->layout().isShown(*restored));
    QCOMPARE(stockLabel(*replay, restored), title);
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());
}

void TestEmuStock::clientActivitiesScrollRebindAndReload() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    for (int i = 0; i < 20; ++i) {
        auto event = options.world.ruleEvents.front();
        event.name = event.sysName = QStringLiteral("Event_%1").arg(i);
        if (i == 0) {
            event.intervals = {{.kind = emu::IntervalKind::Hourly,
                                .start = {.minute = 5},
                                .finish = {.minute = 10}},
                               {.kind = emu::IntervalKind::Hourly,
                                .start = {.minute = 35},
                                .finish = {.minute = 40}}};
        }
        options.world.ruleEvents.push_back(std::move(event));
        auto destination = options.world.lfgDestinations.front();
        destination.name = destination.sysName = QStringLiteral("Destination_%1").arg(i);
        options.world.lfgDestinations.push_back(std::move(destination));
    }
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto scroll = [&](const model::Widget* widget) {
        const auto point = centreOf(*run, widget);
        QVERIFY(point);
        QVERIFY(run->wheel(point->x, point->y, AddonRuntime::WheelDirection::Down));
    };
    const auto reload = [&](const char* addon, const char* command) {
        const auto* old = run->binding().stockForm(addon);
        QVERIFY(old);
        const auto name = QString::fromLatin1(addon);
        QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('%1')").arg(name)));
        QVERIFY(!run->focusedWidget() && !run->binding().registry().alive(*old));
        QVERIFY(!run->pressBind(command));
        QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('%1')").arg(name)));
        QVERIFY(run->binding().stockForm(addon) != old);
        QVERIFY(run->pressBind(command));
    };
    QVERIFY(run->pressBind("ToggleLFG"));
    const auto* list = stockPath(*run, "LFG", {"LFG", "List", "PvE", "Container"});
    const auto* name = childOf(childOf(childOf(list, "Activity01"), "Info"), "Name");
    const auto before = stockLabel(*run, name);
    QVERIFY(!before.isEmpty());
    scroll(list);
    QVERIFY(stockLabel(*run, name) != before);
    QVERIFY(!run->evaluate(
        QStringLiteral("lfgLib.Join(lfgLib.GetDestinations()[1], lfgLib.GetRoles())")));
    reload("LFG", "ToggleLFG");
    QVERIFY(run->world()->queues().currentDestination());
    key("Esc");

    QVERIFY(!run->evaluate(QStringLiteral("binding.StartRebind('Interface','ToggleCalendar',0)")));
    key("F8");
    QVERIFY(!run->evaluate(QStringLiteral("binding.ApplyRebind()")));
    const auto* calendar = stockPath(*run, "EventCalendar", {"EventCalendar"});
    key("H");
    QVERIFY(calendar && !run->layout().isShown(*calendar));
    key("F8");
    QVERIFY(run->layout().isShown(*calendar));
    const auto* area = childOf(calendar, "Area");
    const auto* rowOne = childOf(area, "Row01");
    const auto* first = childOf(rowOne, "Name");
    const auto initial = stockLabel(*run, first);
    QVERIFY(initial.contains(QStringLiteral("Event_0")));
    // With 48 intervals the condensed scale must still cover the last hour.
    const auto* lastHour = childOf(rowOne, "Interval24");
    const auto* unused = childOf(rowOne, "Interval25");
    QVERIFY(lastHour && run->layout().isShown(*lastHour));
    QVERIFY(unused && !run->layout().isShown(*unused));
    const auto hour = centreOf(*run, lastHour);
    const auto tick = centreOf(*run, childOf(area, "Scale24"));
    QVERIFY(hour && tick && std::abs(hour->x - tick->x) < 1.0F);
    scroll(first);
    QVERIFY(stockLabel(*run, first) != initial);
    const auto* tabs = childOf(area, "Tabs");
    QVERIFY(clickIn(*run, childOf(tabs, "Month")));
    const auto allocated = run->binding().snapshot()->size();
    for (int i = 0; i < 3; ++i) {
        QVERIFY(clickIn(*run, childOf(childOf(area, "Month"), "Next")));
        QVERIFY(clickIn(*run, childOf(tabs, "Day")));
        scroll(first);
        QVERIFY(clickIn(*run, childOf(tabs, "Month")));
    }
    QCOMPARE(run->binding().snapshot()->size(), allocated);
    QVERIFY(clickIn(
        *run, stockPath(*run, "EventCalendar", {"EventCalendar", "Search", "Name", "EditLine"})));
    QVERIFY(run->focusedWidget());
    reload("EventCalendar", "ToggleCalendar");
    key("Esc");
    QVERIFY(run->handlerErrors().empty());
    options.world.ruleEvents.clear();
    options.world.lfgDestinations.clear();
    options.world.instancedEvents.clear();
    const auto empty = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(empty && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(empty->pressBind("ToggleLFG"));
    QVERIFY(empty->pressBind("ToggleCalendar"));
    const auto* row = stockPath(*empty, "EventCalendar", {"EventCalendar", "Area", "Row01"});
    QVERIFY(row && !empty->layout().isShown(*row));
    QVERIFY(!empty->world()->queues().currentDestination());
    QVERIFY(empty->handlerErrors().empty());
}

#include "combat_text.inc"
#include "emu_alchemy.inc"
#include "emu_barriers.inc"
#include "emu_battlegrounds.inc"
#include "emu_casters.inc"
#include "emu_classes.inc"
#include "emu_craft.inc"
#include "emu_death_realm.inc"
#include "emu_pets.inc"
#include "emu_scoreboard.inc"
#include "emu_stock_death.inc"

} // namespace

QTEST_MAIN(TestEmuStock)
#include "test_emu_stock.moc"
