// The input journal: what was done to a run, written down, and done again.
//
// A run is already deterministic given its inputs -- virtual clock, no wall
// time anywhere -- so the journal is the missing half of "the same run twice".
// It is also the only honest way back: there is no snapshot to restore, so one
// step back means running forwards again, one input short.

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/combat_script.h"
#include "emu/dnd.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/journal_setup.h"
#include "emu/sandbox_layout.h"
#include "emu/spell_input.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"
#include "io/lua_text.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::InputEntry;
using emu::InputJournal;
using emu::RunOptions;

namespace {

class TestEmuJournal : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aRunWritesDownWhatWasDoneToIt();
    void aLineWithANumberNoClockCanHoldIsRefused();
    void oldJournalsKeepPointerInputInside();
    void replayKeepsEncodingAndSpellPolicy();
    void pointerCoordinatesRoundTripAtDragThreshold();
    void aReplayReproducesTheReport();
    void oneStepBackIsAReplayMinusOne();
    void aFightIsReplayedFromTheJournalThatCarriesIt();
    void combatChangesAreRecordedOnlyForManualInput();
    void successiveScenariosKeepTheirOwnSource();
    void aTargetChangeCausedByAScenarioIsReplayedOnce();
    void endingInspectionRecordsTheTargetBeforeLuaRuns();
    void expiringClocksReplayToTheSameWorld();
    void aJournalRoundTripsThroughText();
    void aChatLineAndADockEventReplayLikeAClick();
    void theDocksHandButtonsAreInputsToo();
    void theKeysThatAreNotTextReplayToo();
    void aMalformedJournalIsRefusedNotGuessed();
    void aJournalSavedAfterAReplayIsTheJournalReplayed();
    void aReplayRunsInTheWorldItsHeaderCarries();
    void aForeignFixtureContradictsTheJournal();
    void aScreenNoWindowCanBeIsRefused();
    void aCommonFolderThisMachineLacksFallsBackWithARemark();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    model::UIAddon* m_addon = nullptr;
    model::WidgetButton* m_button = nullptr;

    template <typename T>
    T* keep(std::unique_ptr<T> object) {
        T* const raw = object.get();
        m_keep.push_back(std::move(object));
        return raw;
    }

    // A run with a handler that counts what reaches it, so two runs can be
    // compared by what the ADDON saw rather than by what we sent.
    [[nodiscard]] std::unique_ptr<AddonRuntime> start() {
        return start({.screenWidth = 800.0F, .screenHeight = 600.0F});
    }
    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const RunOptions& options) {
        static const QString kSetup = QStringLiteral(
            "Global('clicks', 0)\n"
            "Global('seconds', 0)\n"
            "common.RegisterReactionHandler(function() clicks = clicks + 1 end, 'button_click')\n"
            "common.RegisterEventHandler(function() seconds = seconds + 1 end,"
            " 'EVENT_SECOND_TIMER')\n");
        QString error;
        auto runtime = testsupport::startAddon(*m_addon, options, kSetup, error, "setup");
        Q_ASSERT(error.isEmpty());
        return runtime;
    }

    // What the addon believes happened.
    [[nodiscard]] static QString stateOf(AddonRuntime& runtime) {
        static const QString kProbe =
            QStringLiteral("LogInfo(tostring(clicks) .. '/' .. tostring(seconds) .. '/' ..\n"
                           "  tostring(unit.GetRage(avatar.GetId())))\n");
        const QByteArray utf8 = kProbe.toUtf8();
        static_cast<void>(runtime.vm().run(
            std::span<const char>(utf8), "probe"));
        return runtime.transcript().empty() ? QString() : runtime.transcript().back().text;
    }
};

void TestEmuJournal::init() {
    m_keep.clear();
    m_button = keep(std::make_unique<model::WidgetButton>());
    m_button->Name = "Button";
    m_button->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    m_button->Placement.X.Pos = 100.0F;
    m_button->Placement.X.Size = 100.0F;
    m_button->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    m_button->Placement.Y.Pos = 100.0F;
    m_button->Placement.Y.Size = 40.0F;
    m_button->Variants.push_back(model::WidgetButtonVariant{.Reaction = "button_click"});

    auto* const form = keep(std::make_unique<model::WidgetForm>());
    form->Name = "MainForm";
    form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form->Children.push_back(model::Ref<model::Widget>{.target = m_button, .href = {}});

    m_addon = keep(std::make_unique<model::UIAddon>());
    m_addon->Name = "JournalAddon";
    m_addon->Form.target = form;
}

void TestEmuJournal::aRunWritesDownWhatWasDoneToIt() {
    auto runtime = start();
    runtime->step(1000);
    static_cast<void>(runtime->click(150.0F, 120.0F));
    runtime->world()->setRage(42);

    const std::vector<InputEntry>& entries = runtime->journal().entries();
    QCOMPARE(entries.size(), std::size_t{3});
    QCOMPARE(entries.at(0).verb, InputEntry::Verb::Step);
    QCOMPARE(entries.at(0).atMs, 0);          // recorded at the time it happened...
    QCOMPARE(entries.at(0).a, 1000.0);        // ...and it moved the clock this far
    QCOMPARE(entries.at(1).verb, InputEntry::Verb::Click);
    QCOMPARE(entries.at(1).atMs, 1000);
    QCOMPARE(entries.at(2).verb, InputEntry::Verb::Rage);
    QCOMPARE(entries.at(2).c, 42); // a knob is an input like a click is
}

// A journal is a file, and the numbers in it are whatever somebody typed. A
// step of 1e300 ms has no integer to become, and `1e999` reads as an infinity;
// both are refused where the line is read, with the line named, before any
// clock arithmetic or any cast can see them.
void TestEmuJournal::aLineWithANumberNoClockCanHoldIsRefused() {
    const auto recorded = start();
    recorded->step(40);
    const QByteArray good = recorded->journal().toText();
    QVERIFY(good.startsWith("# aoui-emu-journal 4\n"));
    QVERIFY2(InputJournal::fromText(good).has_value(), "the control: an honest journal reads");

    const auto refusedWith = [&good](const QByteArray& line) -> QString {
        const auto parsed = InputJournal::fromText(good + line + '\n');
        return parsed.has_value() ? QString() : parsed.error();
    };
    // Text where a number belongs used to read as zero: a step of nothing, a
    // cursor in the corner.
    QVERIFY(refusedWith("40 step abc").contains(QStringLiteral("not all numbers")));
    QVERIFY(refusedWith("40 cursor 10 y").contains(QStringLiteral("not all numbers")));
    QVERIFY(refusedWith("40 click 10 20 left").contains(QStringLiteral("not all numbers")));
    QVERIFY(refusedWith("40 step 1e300").contains(QStringLiteral("a step of")));
    QVERIFY(refusedWith("40 step -5").contains(QStringLiteral("a step of")));
    // `1e999` overflows a double: Qt reports that as text it could not read,
    // which is a refusal all the same. `nan` does read, and is refused as such.
    QVERIFY(!refusedWith("40 step 1e999").isEmpty());
    QVERIFY(!refusedWith("40 resize 1e999 600").isEmpty());
    QVERIFY(refusedWith("40 cursor nan 5").contains(QStringLiteral("not finite")));
    // The longest step there is still reads.
    QVERIFY(refusedWith("40 step " + QByteArray::number(qlonglong{emu::kMaxJournalStepMs}))
                .isEmpty());
    // A finite coordinate past a float is not an error -- the cursor is simply
    // very far away -- and replaying it must not be undefined either.
    const auto far = InputJournal::fromText(good + "40 cursor 1e300 -1e300\n");
    QVERIFY2(far.has_value(), far ? "" : qPrintable(far.error()));
    const auto replayed = start();
    replayed->replay(*far);

    // A release can be the first outside event, for example during a mouse grab.
    recorded->release(10.0F, 20.0F, AddonRuntime::MouseButton::Left, 0, emu::CursorOutside::Yes);
    const QByteArray outside = recorded->journal().toText();
    QVERIFY(outside.startsWith("# aoui-emu-journal 4\n"));
    const auto reread = InputJournal::fromText(outside);
    QVERIFY(reread);
    QCOMPARE(reread->toText(), outside);
    for (const QByteArray line : {"40 cursor 10 20 2", "40 release 10 20 0 -1 0"}) {
        const auto invalid = InputJournal::fromText(outside + line + '\n');
        QVERIFY(!invalid);
        QVERIFY(invalid.error().contains(QStringLiteral("outside flag")));
    }
}

void TestEmuJournal::replayKeepsEncodingAndSpellPolicy() {
    const auto recorded = start({.luaMode = {.requested = io::LuaEncoding::Cp1251},
                                 .spellInputPolicy = emu::SpellInputPolicy::Strict});
    const auto bytes = recorded->journal().toText();
    QVERIFY(bytes.contains("lua-encoding cp1251 cp1251\n"));
    QVERIFY(bytes.contains("spell-input-policy strict\n"));
    const auto journal = InputJournal::fromText(bytes);
    QVERIFY(journal);
    RunOptions options;
    QVERIFY(emu::applyJournalHeader(journal->header(), options));
    QCOMPARE(options.luaMode.requested, std::optional{io::LuaEncoding::Cp1251});
    QCOMPARE(options.luaMode.effective, options.luaMode.requested);
    QCOMPARE(options.spellInputPolicy, emu::SpellInputPolicy::Strict);
    const auto replayed = start(options);
    QCOMPARE(replayed->journal().toText(), bytes);
    const auto windows = InputJournal::fromText(QByteArray(bytes).replace("\n", "\r\n"));
    QVERIFY(windows);
    QCOMPARE(windows->toText(), bytes);
    QVERIFY(!InputJournal::fromText(bytes + "0 eval '\xff'\n"));
    QVERIFY(!InputJournal::fromText(bytes + "0 eval '漢'\n"));
    QVERIFY(!InputJournal::fromText(bytes + "screen xyz 100\n"));
    QVERIFY(!InputJournal::fromText(bytes + "lua-encoding auto cp1251\n"));
    QVERIFY(!InputJournal::fromText(bytes + "spell-input-policy strict\n"));
    QVERIFY(!InputJournal::fromText(QByteArray(bytes).replace("cp1251 cp1251", "utf8 cp1251")));
    QVERIFY(!InputJournal::fromText(QByteArray(bytes).replace("strict", "unknown")));
    QVERIFY(!InputJournal::fromText("# aoui-emu-journal 4\n"));
    for (const char version : {'1', '2', '3'}) {
        const auto legacy =
            InputJournal::fromText(QByteArray("# aoui-emu-journal ") + version + '\n');
        QVERIFY(legacy);
        QVERIFY(emu::applyJournalHeader(legacy->header(), options));
        QVERIFY(!options.luaMode.requested && !options.luaMode.effective);
        QCOMPARE(options.spellInputPolicy, emu::SpellInputPolicy::Compatible);
    }
}

void TestEmuJournal::oldJournalsKeepPointerInputInside() {
    const QByteArray entries = "0 cursor 10 20 1\n0 release 10 20 0 1 4\n";
    for (const char version : {'1', '2'}) {
        const auto journal =
            InputJournal::fromText(QByteArray("# aoui-emu-journal ") + version + '\n' + entries);
        QVERIFY(journal);
        QCOMPARE(journal->entries().at(0).c, 0);
        QCOMPARE(journal->entries().at(1).d, 0);
        QCOMPARE(journal->entries().at(1).e, 4);
        QVERIFY(journal->toText().startsWith("# aoui-emu-journal 3\n"));
        QVERIFY(journal->toText().contains(" release 10 20 0 0 4\n"));
    }
}

void TestEmuJournal::pointerCoordinatesRoundTripAtDragThreshold() {
    const auto run = start();
    const float pressX = std::nextafter(1000.0F, 1004.0F);
    constexpr float releaseX = 1004.0F;
    // Rounding the press to 1000 would turn sub-threshold motion into a drag.
    static_cast<void>(run->press(pressX, 20.0F));
    run->moveCursor(releaseX, 20.0F);
    run->release(releaseX, 20.0F);
    const auto journal = InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    QCOMPARE(journal->entries().at(0).a, static_cast<double>(pressX));
    QCOMPARE(journal->entries().at(1).a, static_cast<double>(releaseX));
    QCOMPARE(journal->entries().at(2).a, static_cast<double>(releaseX));
}

void TestEmuJournal::aReplayReproducesTheReport() {
    auto recorded = start();
    recorded->step(1000);
    static_cast<void>(recorded->click(150.0F, 120.0F));
    static_cast<void>(recorded->click(150.0F, 120.0F));
    recorded->world()->setRage(42);
    recorded->step(1000);
    const QString before = stateOf(*recorded);
    QCOMPARE(before, QStringLiteral("2/2/42"));

    // A FRESH runtime, told only what was done: one addon per runtime is the
    // contract, so a replay is always a new run.
    auto replayed = start();
    replayed->replay(recorded->journal());
    QCOMPARE(stateOf(*replayed), before);

    // And the replay wrote down what it replayed -- once, not once per call it
    // made (see aJournalSavedAfterAReplayIsTheJournalReplayed).
    QCOMPARE(replayed->journal().entries().size(), recorded->journal().entries().size());
}

void TestEmuJournal::oneStepBackIsAReplayMinusOne() {
    auto recorded = start();
    recorded->step(1000);
    static_cast<void>(recorded->click(150.0F, 120.0F));
    static_cast<void>(recorded->click(150.0F, 120.0F));
    // 45 is the shipped fixture's rage: nothing in this case turns that knob.
    QCOMPARE(stateOf(*recorded), QStringLiteral("2/1/45"));

    // Undoing the last click means replaying everything before it. There is no
    // snapshot to roll back to -- the graph, the Lua state and the effect
    // schedule are one tangle keyed by addresses -- so back is forwards again.
    const InputJournal shorter =
        recorded->journal().prefix(recorded->journal().entries().size() - 1);
    auto stepped = start();
    stepped->replay(shorter);
    QCOMPARE(stateOf(*stepped), QStringLiteral("1/1/45"));
}

// World timers run on the same virtual clock the journal records, so a replay
// walks every ring to the same zero: the same buff expires after the same
// step, the same letter leaves the box, and the addon saw it the same number
// of times. This is the property the tick was designed around -- deltas from
// bus time, nothing from a wall clock.
void TestEmuJournal::expiringClocksReplayToTheSameWorld() {
    const auto parsed = emu::WorldFixture::fromJson(R"({
        "avatar": { "name": "Т", "buffs": [
            { "sysName": "Short", "durationMs": 1000, "remainingMs": 700 },
            { "sysName": "Long",  "durationMs": 100000, "remainingMs": 60000 }
        ] },
        "mail": [ { "participantName": "Гонец", "subject": "Срочно", "remainingMs": 1500 } ]
    })");
    QVERIFY(parsed.has_value());
    static const QString kSetup = QStringLiteral(
        "Global('gone', 0)\n"
        "Global('stale', 0)\n"
        "common.RegisterEventHandler(function() gone = gone + 1 end,"
        " 'EVENT_OBJECT_BUFF_REMOVED')\n"
        "common.RegisterEventHandler(function() stale = stale + 1 end,"
        " 'EVENT_MAILBOX_CHANGED_ON_SERVER')\n");
    const auto probe = [](AddonRuntime& runtime) {
        static const QString kProbe = QStringLiteral(
            "LogInfo(tostring(gone) .. '/' .. tostring(stale) .. '/' ..\n"
            "  tostring(#object.GetBuffs(avatar.GetId(), true)))\n");
        const QByteArray utf8 = kProbe.toUtf8();
        static_cast<void>(runtime.vm().run(std::span<const char>(utf8), "probe"));
        return runtime.transcript().back().text;
    };

    QString error;
    auto recorded = testsupport::startAddon(*m_addon, {.world = *parsed}, kSetup, error, "setup");
    QVERIFY2(error.isEmpty(), qPrintable(error));
    recorded->step(500);
    recorded->step(300); // Short expires inside this step
    recorded->step(800); // and the letter inside this one
    QCOMPARE(probe(*recorded), QStringLiteral("1/1/1"));

    auto replayed = testsupport::startAddon(*m_addon, {.world = *parsed}, kSetup, error, "setup");
    QVERIFY2(error.isEmpty(), qPrintable(error));
    replayed->replay(recorded->journal());
    QCOMPARE(probe(*replayed), QStringLiteral("1/1/1"));
    QCOMPARE(replayed->world()->services().mail().size(),
             recorded->world()->services().mail().size());
}

// A fight is an input like a click is, and the journal carries the fight ITSELF
// rather than its path -- a file edited afterwards would silently make "the
// same run" a different one, the same rule the fixture already follows. This
// also goes through TEXT, because that is how a journal reaches a repository.
void TestEmuJournal::aFightIsReplayedFromTheJournalThatCarriesIt() {
    const QByteArray fightJson = R"({
        "name": "Проба",
        "steps": [ { "atMs": 0, "do": "damage", "target": "avatar", "amount": 700,
                     "ability": "Удар", "repeat": { "everyMs": 500, "times": 3 } } ]
    })";
    const auto script = emu::CombatScript::fromJson(fightJson);
    QVERIFY(script.has_value());

    auto recorded = start();
    const QByteArray watch =
        "Global('hurt', 0)\n"
        "common.RegisterEventHandler(function(p) hurt = hurt + p.amount end,\n"
        "  'EVENT_UNIT_DAMAGE_RECEIVED')\n";
    QVERIFY(recorded->vm().run(std::span<const char>(watch), "watch"));
    QVERIFY(recorded->playScenario(*script, QString::fromUtf8(fightJson)));
    for (int frame = 0; frame < 60; ++frame)
        recorded->step(33);

    const QByteArray probe = "LogInfo(tostring(hurt))\n";
    const auto totalOf = [&probe](AddonRuntime& runtime) {
        static_cast<void>(runtime.vm().run(
            std::span<const char>(probe), "probe"));
        return runtime.transcript().back().text;
    };
    QCOMPARE(totalOf(*recorded), QStringLiteral("2100"));

    // Through text and back, into a fresh runtime that was told nothing else.
    const auto reread = InputJournal::fromText(recorded->journal().toText());
    QVERIFY2(reread.has_value(), reread ? "" : qPrintable(reread.error()));
    QVERIFY(reread->header().scenarioJson.contains(QStringLiteral("Проба")));

    auto replayed = start();
    QVERIFY(replayed->vm().run(std::span<const char>(watch), "watch"));
    replayed->replay(*reread);
    QCOMPARE(totalOf(*replayed), QStringLiteral("2100"));
    // The fight rode in the header, and a journal saved after the replay carries it on.
    QVERIFY(replayed->journal().header().scenarioJson.contains(QStringLiteral("Проба")));
}

void TestEmuJournal::combatChangesAreRecordedOnlyForManualInput() {
    const auto script = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":10,"do":"combat","state":true},
        {"atMs":20,"do":"combat","state":false}
    ]})");
    QVERIFY(script);
    const auto run = start();
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local me = avatar.GetId()
        common.RegisterEventHandler(function(p)
            if p.objectId == me then
                assert(object.IsInCombat(p.objectId) == p.inCombat)
                LogInfo(tostring(p.inCombat))
            end
        end, 'EVENT_OBJECT_COMBAT_STATUS_CHANGED')
    )lua")));
    QVERIFY(run->playScenario(*script));
    run->step(33);
    const auto text = run->journal().toText();
    QVERIFY(text.startsWith("# aoui-emu-journal 4\n"));
    QVERIFY(!text.contains(" combat "));
    const auto journal = InputJournal::fromText(text);
    QVERIFY(journal);
    const auto replay = start();
    replay->replay(*journal);
    const QStringList expected{QStringLiteral("true"), QStringLiteral("false")};
    QCOMPARE(testsupport::saidByTheAddon(*run), expected);
    QCOMPARE(testsupport::saidByTheAddon(*replay), expected);
    QCOMPARE(replay->journal().toText(), text);

    run->world()->setCombat(emu::WorldHost::CombatState::Fighting);
    QCOMPARE(run->journal().entries().back().verb, InputEntry::Verb::Combat);
    const auto manual = start();
    manual->replay(run->journal());
    QCOMPARE(testsupport::saidByTheAddon(*manual), testsupport::saidByTheAddon(*run));
    QVERIFY(manual->world()->avatar().inCombat);
    QVERIFY(manual->handlerErrors().empty());
}

void TestEmuJournal::successiveScenariosKeepTheirOwnSource() {
    const auto first = QStringLiteral(R"({"steps":[{"do":"damage","target":"avatar","amount":7}]})");
    const auto second = QStringLiteral(R"json({
        "name": "Проба \\ 2",
        "steps": [{"do":"damage","target":"avatar","amount":11}]
    })json");
    const auto run = start();
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local function report(p) LogInfo('hit ' .. p.amount) end
        common.RegisterEventHandler(report, 'EVENT_UNIT_DAMAGE_RECEIVED')
    )lua")));
    for (const auto& source : {first, second, first}) {
        const auto script = emu::CombatScript::fromJson(source.toUtf8());
        QVERIFY(script);
        QVERIFY(run->playScenario(*script, source));
        run->step(33);
    }
    const auto text = run->journal().toText();
    QVERIFY(text.startsWith("# aoui-emu-journal 4\n"));
    QCOMPARE(text.count(" scenario-inline "), 1);
    const auto journal = InputJournal::fromText(text);
    QVERIFY(journal);
    QCOMPARE(journal->header().scenarioJson, first);
    QCOMPARE(journal->entries().at(3).verb, InputEntry::Verb::ScenarioInline);
    QCOMPARE(journal->entries().at(3).text, second);
    const auto replay = start();
    replay->replay(*journal);
    const QStringList hits{QStringLiteral("hit 7"), QStringLiteral("hit 11"), QStringLiteral("hit 7")};
    QCOMPARE(testsupport::saidByTheAddon(*run), hits);
    QCOMPARE(testsupport::saidByTheAddon(*replay), hits);
    QCOMPARE(replay->world()->avatar().health, run->world()->avatar().health);
    QCOMPARE(replay->journal().toText(), text);
    QVERIFY(replay->handlerErrors().empty());

    const auto prefix = journal->prefix(3);
    QVERIFY(prefix.toText().startsWith("# aoui-emu-journal 4\n"));
    const auto earlier = start();
    earlier->replay(prefix);
    QCOMPARE(testsupport::saidByTheAddon(*earlier), QStringList{hits.front()});
    QVERIFY(!InputJournal::fromText("# aoui-emu-journal 2\n33 scenario-inline {}\n"));
    const auto invalid = InputJournal::fromText(text + "99 scenario-inline {\"steps\":[{\"do\":\"oops\"}]}\n");
    QVERIFY(!invalid);
    QVERIFY(invalid.error().contains(QStringLiteral("oops")));
}

void TestEmuJournal::aTargetChangeCausedByAScenarioIsReplayedOnce() {
    const auto fight = QByteArrayLiteral(R"json({"steps": [
        {"atMs": 10, "do": "unit-target", "source": "target", "target": "avatar"},
        {"atMs": 20, "do": "target", "target": ""}
    ]})json");
    const auto scenario = emu::CombatScript::fromJson(fight);
    QVERIFY(scenario);
    const auto watch = QByteArrayLiteral(R"lua(
        common.RegisterEventHandler(function()
            local selected = avatar.GetTarget()
            local me = avatar.GetId()
            if selected and selected ~= me and unit.GetTarget(selected) == me then
                avatar.TargetSelf()
            end
        end, "EVENT_AVATAR_TARGET_TARGET_CHANGED")
        common.RegisterEventHandler(function()
            LogInfo(avatar.GetTarget() == avatar.GetId() and "self" or "cleared")
        end, "EVENT_AVATAR_TARGET_CHANGED")
    )lua");
    const auto recorded = start();
    QVERIFY(recorded->vm().run(std::span<const char>(watch), "watch"));
    QVERIFY(recorded->playScenario(*scenario, QString::fromUtf8(fight)));
    recorded->step(33);
    const auto text = recorded->journal().toText();
    QVERIFY(text.startsWith("# aoui-emu-journal 4\n"));
    QVERIFY(!text.contains(" target "));
    const QStringList expected{QStringLiteral("self"), QStringLiteral("cleared")};
    QCOMPARE(testsupport::saidByTheAddon(*recorded), expected);
    QVERIFY(recorded->handlerErrors().empty());

    const auto journal = InputJournal::fromText(text);
    QVERIFY(journal);
    const auto replay = start();
    QVERIFY(replay->vm().run(std::span<const char>(watch), "watch"));
    replay->replay(*journal);
    QCOMPARE(testsupport::saidByTheAddon(*replay), expected);
    QVERIFY(replay->handlerErrors().empty());

    auto invalid = journal->header();
    invalid.scenarioJson = QStringLiteral(R"({"steps":[{"do":"unknown-step"}]})");
    RunOptions options;
    const auto refused = emu::applyJournalHeader(invalid, options);
    QVERIFY(!refused);
    QVERIFY(refused.error().contains(QStringLiteral("unknown-step")));

    InputJournal fixtureOnly;
    fixtureOnly.setHeader({.fixtureJson =
        QStringLiteral(R"({"raid":[[{"name":"Healer","primaryTarget":"avatar"}]]})")});
    QVERIFY(fixtureOnly.toText().startsWith("# aoui-emu-journal 3\n"));
    InputJournal spawnOnly;
    spawnOnly.setHeader({.scenarioJson =
        QStringLiteral(R"({"steps":[{"do":"spawn","name":"Mob","primaryTarget":"avatar"}]})")});
    QVERIFY(spawnOnly.toText().startsWith("# aoui-emu-journal 3\n"));
}

void TestEmuJournal::endingInspectionRecordsTheTargetBeforeLuaRuns() {
    const auto run = start();
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local mate = group.GetMembers()[2].id
        avatar.SelectTarget(mate)
        avatar.StartInspect(mate)
        assert(avatar.IsTargetInspected())
        common.RegisterEventHandler(function()
            LogInfo(avatar.GetTarget() and 'selected' or 'cleared')
            avatar.TargetSelf()
        end, 'EVENT_INSPECT_FINISHED')
    )lua")));
    run->world()->setTarget(std::nullopt);
    const auto journal = InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    QCOMPARE(journal->entries().back().verb, InputEntry::Verb::Target);
    QCOMPARE(journal->entries().back().c, -1);
    const auto replay = start();
    replay->replay(*journal);
    QCOMPARE(testsupport::saidByTheAddon(*run), QStringList{QStringLiteral("cleared")});
    QCOMPARE(testsupport::saidByTheAddon(*replay), testsupport::saidByTheAddon(*run));
    QCOMPARE(replay->world()->targetSlot(), std::optional{run->world()->roster().avatarId()});
    QVERIFY(replay->handlerErrors().empty());
}

void TestEmuJournal::aJournalRoundTripsThroughText() {
    auto recorded = start();
    recorded->step(33);
    recorded->moveCursor(150.0F, 120.0F);
    static_cast<void>(recorded->click(150.0F, 120.0F, AddonRuntime::MouseButton::Right,
                                      AddonRuntime::ClickKind::Double, 7));
    recorded->world()->setZone(QStringLiteral("Новоград"), QStringLiteral("Торговая площадь"));
    recorded->clearCursor();

    const QByteArray text = recorded->journal().toText();
    const auto parsed = InputJournal::fromText(text);
    QVERIFY2(parsed.has_value(), parsed ? "" : qPrintable(parsed.error()));
    QCOMPARE(parsed->entries().size(), recorded->journal().entries().size());
    for (std::size_t i = 0; i < parsed->entries().size(); ++i) {
        const InputEntry& original = recorded->journal().entries().at(i);
        const InputEntry& round = parsed->entries().at(i);
        QCOMPARE(round.verb, original.verb);
        QCOMPARE(round.atMs, original.atMs);
        QCOMPARE(round.a, original.a);
        QCOMPARE(round.b, original.b);
        QCOMPARE(round.c, original.c);
        QCOMPARE(round.d, original.d);
        QCOMPARE(round.e, original.e);
        // A zone name has a space in it and the two halves are tab-separated:
        // the escaping is what keeps that readable AND reversible.
        QCOMPARE(round.text, original.text);
    }
}

// Two inputs from outside the canvas. The chat line is the player's; the event
// is the dock's Event row -- which the journal always knew how to REPLAY and
// which nothing ever recorded, so a run poked from the dock came back as a run
// in which nobody had.
void TestEmuJournal::aChatLineAndADockEventReplayLikeAClick() {
    static const QString kSetup = QStringLiteral(
        "Global('heard', '')\n"
        "Global('zones', 0)\n"
        "common.RegisterEventHandler(function(params)\n"
        "  heard = heard .. userMods.FromWString(params.text) .. ';'\n"
        "end, 'EVENT_UNKNOWN_SLASH_COMMAND')\n"
        "common.RegisterEventHandler(function() zones = zones + 1 end,"
        " 'EVENT_AVATAR_CLIENT_ZONE_CHANGED')\n");
    const auto run = [this] {
        QString error;
        auto runtime = testsupport::startAddon(*m_addon, {}, kSetup, error, "setup");
        Q_ASSERT(error.isEmpty());
        return runtime;
    };
    const auto heardBy = [](AddonRuntime& runtime) {
        const QByteArray probe =
            QByteArrayLiteral("LogInfo(heard .. '/' .. tostring(zones))\n");
        static_cast<void>(runtime.vm().run(std::span<const char>(probe), "probe"));
        return runtime.transcript().empty() ? QString() : runtime.transcript().back().text;
    };

    auto recorded = run();
    // A tab and a newline in the line, because the journal is line-per-entry
    // text and those two are what its escaping exists for.
    recorded->sendChatLine(QStringLiteral("/mui\tlock\nnow"));
    recorded->fireEvent("EVENT_AVATAR_CLIENT_ZONE_CHANGED");
    recorded->step(100);
    const QString before = heardBy(*recorded);
    QCOMPARE(before, QStringLiteral("/mui\tlock\nnow;/1"));

    const auto parsed = InputJournal::fromText(recorded->journal().toText());
    QVERIFY2(parsed.has_value(), parsed ? "" : qPrintable(parsed.error()));
    QCOMPARE(parsed->entries().at(0).verb, InputEntry::Verb::Chat);
    QCOMPARE(parsed->entries().at(0).text, QStringLiteral("/mui\tlock\nnow"));
    QCOMPARE(parsed->entries().at(1).verb, InputEntry::Verb::Event);

    auto replayed = run();
    replayed->replay(*parsed);
    QCOMPARE(heardBy(*replayed), before);
}

// The dock's Hit / Heal / Buff / Stack went straight at the world and were the
// one input nothing recorded: a run somebody poked replayed as a run nobody
// had. Now they are journalled like a click, names and all.
void TestEmuJournal::theDocksHandButtonsAreInputsToo() {
    static const QString kSetup = QStringLiteral(
        "Global('seen', '')\n"
        "local function note(mark)\n"
        "  return function(params)\n"
        "    local info = object.GetBuffInfo(params.buffId)\n"
        "    seen = seen .. mark .. tostring(info and info.stackCount)\n"
        "  end\n"
        "end\n"
        "common.RegisterEventHandler(note('+'), 'EVENT_OBJECT_BUFF_ADDED')\n"
        "common.RegisterEventHandler(note('~'), 'EVENT_OBJECT_BUFF_CHANGED')\n"
        "common.RegisterEventHandler(function(params)\n"
        "  seen = seen .. '!' .. userMods.FromWString(params.ability)\n"
        "end, 'EVENT_UNIT_DAMAGE_RECEIVED')\n");
    const auto run = [this] {
        QString error;
        auto runtime = testsupport::startAddon(*m_addon, {}, kSetup, error, "setup");
        Q_ASSERT(error.isEmpty());
        return runtime;
    };
    const auto seenBy = [](AddonRuntime& runtime) {
        const QByteArray probe = QByteArrayLiteral("LogInfo(seen)\n");
        static_cast<void>(runtime.vm().run(std::span<const char>(probe), "probe"));
        return runtime.transcript().empty() ? QString() : runtime.transcript().back().text;
    };

    auto recorded = run();
    const emu::SlotId avatar = recorded->world()->roster().avatarId();
    recorded->poke(InputEntry::PokeKind::Buff, avatar, QStringLiteral("Проба"));
    recorded->poke(InputEntry::PokeKind::Stack, avatar, QStringLiteral("Проба"));
    recorded->poke(InputEntry::PokeKind::Stack, avatar, QStringLiteral("Проба"));
    recorded->poke(InputEntry::PokeKind::Hit, avatar, QStringLiteral("Тычок пальцем"));
    recorded->step(33);
    const QString before = seenBy(*recorded);
    QCOMPARE(before, QStringLiteral("+1~2~3!Тычок пальцем"));

    const auto parsed = InputJournal::fromText(recorded->journal().toText());
    QVERIFY2(parsed.has_value(), parsed ? "" : qPrintable(parsed.error()));
    QCOMPARE(parsed->entries().at(3).verb, InputEntry::Verb::Poke);
    QCOMPARE(parsed->entries().at(3).text, QStringLiteral("Тычок пальцем"));

    auto replayed = run();
    replayed->replay(*parsed);
    QCOMPARE(seenBy(*replayed), before);
}

// Enter, Esc and Tab are keys like the ones that edit: a replay that dropped
// them would repeat a run in which nobody pressed them.
void TestEmuJournal::theKeysThatAreNotTextReplayToo() {
    auto recorded = start();
    recorded->pressControlKey(InputEntry::ControlKey::Tab);
    recorded->pressControlKey(InputEntry::ControlKey::Escape);
    recorded->pressControlKey(InputEntry::ControlKey::BackTab);
    // And the window: a resize is the player's too.
    recorded->resizeScreen(1280.0F, 1024.0F);
    const auto parsed = InputJournal::fromText(recorded->journal().toText());
    QVERIFY2(parsed.has_value(), parsed ? "" : qPrintable(parsed.error()));
    QCOMPARE(parsed->entries().size(), std::size_t{4});
    QCOMPARE(parsed->entries().at(0).verb, InputEntry::Verb::Key);
    QCOMPARE(parsed->entries().at(2).c, static_cast<int>(InputEntry::ControlKey::BackTab));
    QCOMPARE(parsed->entries().at(3).verb, InputEntry::Verb::Resize);
    auto resized = start();
    resized->replay(*parsed);
    QCOMPARE(resized->layout().geometry().realWidth, 1280.0F);
    // This run started at 800x600, which is therefore its reference: a 5:4
    // window is narrower, so the width stays 800 and the height is 800 / 1.25.
    QCOMPARE(resized->layout().screenHeight(), 640.0F);
    // An unknown key number is a key some later build knew: skipped on replay
    // rather than folded onto another.
    const auto future = InputJournal::fromText(QByteArrayLiteral("# aoui-emu-journal 2\n0 key 9\n"));
    QVERIFY(future.has_value());
    auto replayed = start();
    replayed->replay(*future);
}

void TestEmuJournal::aMalformedJournalIsRefusedNotGuessed() {
    // A half-understood transcript would replay as a DIFFERENT run and look
    // like a result, which is worse than refusing to start.
    QVERIFY(!InputJournal::fromText(QByteArrayLiteral("clicks here please")).has_value());
    QVERIFY(!InputJournal::fromText(
                 QByteArrayLiteral("# aoui-emu-journal 1\nnotatime step 33\n"))
                 .has_value());
    QVERIFY(!InputJournal::fromText(QByteArrayLiteral("# aoui-emu-journal 1\n-5 step 33\n"))
                 .has_value());
    QVERIFY(!InputJournal::fromText(QByteArrayLiteral("# aoui-emu-journal 1\n0 teleport 1 2\n"))
                 .has_value());
    // ...but an empty one is a run in which nothing was done, which is legal.
    QVERIFY(InputJournal::fromText(QByteArrayLiteral("# aoui-emu-journal 1\n")).has_value());
}

// A journal saved after a replay used to be EMPTY: the replay recorded none of
// what it did, so a run replayed in the dock and saved came back as a run in
// which nothing had happened. Now it is the journal that was replayed, byte for
// byte -- and replaying THAT is the same run again, nothing doubled.
void TestEmuJournal::aJournalSavedAfterAReplayIsTheJournalReplayed() {
    auto recorded = start();
    recorded->step(1000);
    static_cast<void>(recorded->click(150.0F, 120.0F));
    recorded->world()->setRage(42);
    recorded->step(1000);

    auto replayed = start();
    replayed->replay(recorded->journal());
    QCOMPARE(replayed->journal().toText(), recorded->journal().toText());

    auto again = start();
    again->replay(replayed->journal());
    QCOMPARE(again->journal().entries().size(), recorded->journal().entries().size());
    QCOMPARE(stateOf(*again), stateOf(*recorded));
}

// The header says what the recorded run stood in, and a replay stands there
// too: the world that came with the journal, not the one the replaying side
// happens to have configured. Until now the header was written and never read,
// and a journal of one world replayed into another as a different run.
void TestEmuJournal::aReplayRunsInTheWorldItsHeaderCarries() {
    const QByteArray world = R"({ "avatar": { "name": "Т", "rage": 7 } })";
    const auto parsed = emu::WorldFixture::fromJson(world);
    QVERIFY(parsed.has_value());
    auto recorded = start({.screenWidth = 800.0F,
                           .screenHeight = 600.0F,
                           .world = *parsed,
                           .fixtureJson = QString::fromUtf8(world)});
    recorded->step(1000);
    static_cast<void>(recorded->click(150.0F, 120.0F));
    const QString before = stateOf(*recorded);
    QVERIFY2(before.endsWith(QStringLiteral("/7")), qPrintable(before));
    const auto reread = InputJournal::fromText(recorded->journal().toText());
    QVERIFY(reread.has_value());

    // The replaying side configured nothing -- the shipped world, whose rage is 45.
    emu::RunOptions options;
    const auto applied = emu::applyJournalHeader(reread->header(), options);
    QVERIFY2(applied.has_value(), applied ? "" : qPrintable(applied.error()));
    QCOMPARE(options.fixtureJson, QString::fromUtf8(world));
    QCOMPARE(options.screenWidth, 800.0F);
    auto replayed = start(options);
    replayed->replay(*reread);
    QCOMPARE(stateOf(*replayed), before);

    // The contrast: the same entries without the header land in another world.
    auto elsewhere = start();
    elsewhere->replay(*reread);
    QVERIFY(stateOf(*elsewhere).endsWith(QStringLiteral("/45")));
}

// A world the caller NAMES must be the journal's own. Preferring either one
// silently would be a replay of something else under the same name.
void TestEmuJournal::aForeignFixtureContradictsTheJournal() {
    InputJournal::Header header{.screenWidth = 1920.0F,
                                .screenHeight = 1080.0F,
                                .fixtureJson = QStringLiteral(R"({ "avatar": { "rage": 7 } })")};
    emu::RunOptions options{.fixtureJson = QStringLiteral(R"({ "avatar": { "rage": 8 } })")};
    const emu::ReplayGiven named{.fixture = emu::Given::ByCaller};
    const auto refused = emu::applyJournalHeader(header, options, named);
    QVERIFY(!refused.has_value());
    QVERIFY2(refused.error().contains(QStringLiteral("different world")),
             qPrintable(refused.error()));
    // The journal's own world, named again, is no contradiction.
    options.fixtureJson = header.fixtureJson;
    QVERIFY(emu::applyJournalHeader(header, options, named).has_value());
    // A journal of the shipped world is a different world from a named file too.
    const InputJournal::Header shipped{.screenWidth = 1920.0F, .screenHeight = 1080.0F};
    QVERIFY(!emu::applyJournalHeader(shipped, options, named).has_value());
    // A world the header carries but that does not read is refused, not
    // swapped for the default.
    header.fixtureJson = QStringLiteral("{ not json");
    emu::RunOptions fresh;
    const auto broken = emu::applyJournalHeader(header, fresh);
    QVERIFY(!broken.has_value());
    QVERIFY2(broken.error().contains(QStringLiteral("does not read")), qPrintable(broken.error()));
}

// The window the recorded run BEGAN in (every later resize is an entry of its
// own). Zero by zero is a journal written before the header carried it, and the
// run keeps its own start; a size no window can have is refused.
void TestEmuJournal::aScreenNoWindowCanBeIsRefused() {
    emu::RunOptions options;
    QVERIFY(!emu::applyJournalHeader({.screenWidth = 0.0F, .screenHeight = 1080.0F}, options)
                 .has_value());
    QVERIFY(!emu::applyJournalHeader({.screenWidth = -5.0F, .screenHeight = 600.0F}, options)
                 .has_value());
    emu::RunOptions untouched;
    QVERIFY(emu::applyJournalHeader({}, untouched).has_value());
    QCOMPARE(untouched.screenWidth, emu::SandboxLayout::kDefaultScreenWidth);
    QVERIFY(emu::applyJournalHeader({.screenWidth = 1280.0F, .screenHeight = 1024.0F}, options)
                .has_value());
    QCOMPARE(options.screenWidth, 1280.0F);
    QCOMPARE(options.screenHeight, 1024.0F);
}

// The CoreScripts folder is a path on the machine that recorded. Here it is
// used when it exists; otherwise the folder configured here, said out loud. A
// run recorded without one replays without one, and a folder the caller NAMES
// wins -- the caller knows where the scripts live on this machine.
void TestEmuJournal::aCommonFolderThisMachineLacksFallsBackWithARemark() {
    const QTemporaryDir configuredHere;
    const QTemporaryDir recordedHere;
    QVERIFY(configuredHere.isValid() && recordedHere.isValid());
    const std::filesystem::path configured = io::toPath(configuredHere.path());

    emu::RunOptions options{.commonScriptsDir = configured};
    auto applied = emu::applyJournalHeader(
        {.commonScriptsDir = QStringLiteral("/nowhere/on/this/machine/SampleCommon")}, options);
    QVERIFY(applied.has_value());
    QCOMPARE(applied->size(), std::size_t{1});
    QVERIFY2(applied->front().contains(QStringLiteral("not on this machine")),
             qPrintable(applied->front()));
    QCOMPARE(options.commonScriptsDir, configured);

    options.commonScriptsDir = configured;
    applied = emu::applyJournalHeader({.commonScriptsDir = recordedHere.path()}, options);
    QVERIFY(applied.has_value() && applied->empty());
    QCOMPARE(options.commonScriptsDir, io::toPath(recordedHere.path()));

    options.commonScriptsDir = configured;
    QVERIFY(emu::applyJournalHeader({}, options).has_value());
    QVERIFY(options.commonScriptsDir.empty());

    options.commonScriptsDir = configured;
    QVERIFY(emu::applyJournalHeader({.commonScriptsDir = recordedHere.path()}, options,
                                    {.common = emu::Given::ByCaller})
                .has_value());
    QCOMPARE(options.commonScriptsDir, configured);
}

} // namespace

QTEST_MAIN(TestEmuJournal)
#include "test_emu_journal.moc"
