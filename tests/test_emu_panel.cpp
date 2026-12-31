// The emulator dock's event field, and the completion behind it.
//
// The field used to be a bare line edit: 800-odd documented event names, no
// list, and a typo indistinguishable from an event the addon ignores. These
// cases pin both halves of the fix -- the list is the documented one, and a
// name outside it is still sent but no longer silently.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <QAbstractItemModel>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QtTest/QtTest>

#include "app/BreakpointDialog.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/OutputPane.h"
#include "app/breakpoint_store.h"
#include "app/cost_delegate.h"
#include "app/event_completer.h"
#include "app/output_filter.h"
#include "app/play_keys.h"
#include "app/profile_notes.h"
#include "app/value_format.h"
#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/api_stubs.h" // the documented list the API field is measured against
#include "emu/combat_script.h"
#include "emu/debugger.h"
#include "emu/dnd.h"
#include "emu/host_common.h"
#include "emu/input_journal.h"
#include "emu/lua_vm.h"
#include "emu/perf_report.h"   // the profile a note is written about
#include "emu/profiler.h"      // SiteKind, for the seam breakpoint that is stored
#include "emu/report_labels.h" // and the one spelling of its name
#include "emu/screen_geometry.h"
#include "io/archive_extract.h"
#include "io/project.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "render/text.h"
#include "support/script_files.h"

using aoui::app::EmulatorPanel;
using aoui::app::EmulatorSession;
using aoui::app::eventBrief;
using aoui::app::isKnownEventName;
using aoui::app::knownEventNames;
using aoui::app::makeEventCompleter;

namespace {

// Every completion the completer offers for `prefix`, as strings.
QStringList completionsFor(QCompleter& completer, const QString& prefix) {
    completer.setCompletionPrefix(prefix);
    QStringList out;
    for (int row = 0; row < completer.completionCount(); ++row) {
        completer.setCurrentRow(row);
        out.append(completer.currentCompletion());
    }
    return out;
}

} // namespace

namespace {

class EmuPanelTest : public QObject {
    Q_OBJECT

private slots:
    void theListIsTheDocumentedOne();
    void liveTreeTracksRuntimeInstances();
    void matchingIsBySubstringAndCaseBlind();
    void anUndocumentedNameIsRecognisedAsSuch();
    void briefsComeFromTheApiCards();
    void thePanelWiresTheCompleterToTheField();
    void aNoteReachesTheRunLog();
    void theProfileBoxDrivesTheSessionAndFollowsIt();
    void aStoppedFrameOffersItsTablesForOpening();
    void anArmedSetSurvivesAsSettingsText();
    void aStoredLineBreakpointIsWrittenRelativeToTheAddon();
    void theDialogArmsEachOfTheFourKinds();
    void aBreakpointWithNowhereToStopIsRefused();
    void theOnBoxDrivesTheArmedFlag();
    void theApiFieldOffersTheDocumentedFunctions();
    void aJournalPlaysBackIntoTheSameRun();
    void theReportTabAnswersFromTheRun();
    void luaChoicesApplyToTheNextRun();
    void watchesAndTheChosenFightAreReadableBack();
    void aJournalCarriesTheWorldItWasRunIn();
    void aReplayRunsInTheWorldTheJournalCarries();
    void aJournalNoReplayCanHonourLeavesTheRunAlone();
    void aSetRunsSeveralAddonsInOneWorld();
    void switchingPausedMembersSelectsTheirOwnStyles();
    void twoPublishedAddonsHearEachOtherInOneWorld();
    void theTransitionTableForbidsBrokenToStopped();
    void costFormatsReadAsAbsoluteRelativeAndParent();
    void cFramesFoldIntoOneRow();
    void formatsRenderHexAndEscapedBytes();
    void hoverAnswersFromTheSnapshotWithoutTouching();
    void theLastProfileOutlivesTheRun();
    void profileNotesSurviveAsSettingsText();
    void aNoteFindsItsFunctionInTheNextProfile();
    void theConsoleCollectsAChunkUntilItIsWhole();
    void theConsoleHistoryWalksWithTheArrows();
    void debuggerCommandsLandInBothConsolePanes();
    void aTopLevelBreakpointStopsBeforeTheRunIsAnnounced();
    void aStandingRunTakesNoInput();
    void aReleaseLostAtABreakpointCancelsTheDrag();
    void aResumeHandlerCanStopTheRunSafely();
    void aConsoleLineAtAStopIsAskedInTheFrame();
    void aLogpointIsReadInTheRunsLog();
    void theDebugBoxFollowsTheSessionsSwitch();
    void theCanvasKeysMapToTheRunsKeys();
    void theChatLineReachesTheRun();
    void incomingTradeUsesTheSelectedPlayer();
    void theWindowBoxResizesTheRunsScreen();
    void aRunStartsInTheChosenWindow();
    void anAutoRunStartsInTheMonitorsWindow();
    void theWindowBoxChoosesTheStartWindow();
};

namespace {

// A bare addon: a name and a main form, which is all a run needs to exist.
struct Probe {
    std::unique_ptr<aoui::model::WidgetForm> form = std::make_unique<aoui::model::WidgetForm>();
    std::unique_ptr<aoui::model::UIAddon> addon = std::make_unique<aoui::model::UIAddon>();

    Probe() {
        form->Name = "MainForm";
        addon->Name = "PanelProbe";
        addon->Form.target = form.get();
    }
};

} // namespace

void EmuPanelTest::liveTreeTracksRuntimeInstances() {
    Probe probe;
    aoui::model::WidgetPanel seed;
    seed.Name = "Seed";
    probe.form->Children.push_back({.target = &seed, .href = {}});
    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    QVERIFY(session.start(*probe.addon));
    const auto* run = session.runtime();
    QVERIFY(run);
    const QByteArray create = R"(
        local seed = mainForm:GetChildChecked('Seed')
        local item = mainForm:CreateChildByDesc(seed:GetWidgetDesc())
        item:SetName('Dynamic')
        item:DNDRegister(4242, true)
        rawset(_G, "DnDManager", {_widgets = {[4242]={limitsX={min=150,max=1000}, configName='DnD:Panel'}}})
        userMods.SetGlobalConfigSection(common.GetAddonName(), {['DnD:Panel'] = {posX=123}})
    )";
    QVERIFY(run->vm().run(std::span<const char>(create), "create"));
    const auto journal = session.journalText();
    const auto bytes = panel.liveTreeJson();
    QVERIFY(bytes.contains("Dynamic"));
    QVERIFY(bytes.contains("limitsX"));
    QVERIFY(bytes.contains("posX"));
    QCOMPARE(session.journalText(), journal);
    const QByteArray destroy = "mainForm:GetChildChecked('Dynamic'):DestroyWidget()";
    QVERIFY(run->vm().run(std::span<const char>(destroy), "destroy"));
    QVERIFY(!panel.liveTreeJson().contains("Dynamic"));
    session.stop();
    QVERIFY(!panel.liveTreeJson().contains("Seed"));
}

// The canvas' half of the keyboard. Tab used to be Qt's (the widget focus
// chain) and Enter/Esc the window's; in Play they are the run's -- and the
// decisions worth holding are that Shift+Tab is BackTab however Qt spells it,
// and that the keypad's Enter is Enter.
void EmuPanelTest::theCanvasKeysMapToTheRunsKeys() {
    using Key = aoui::emu::InputEntry::ControlKey;
    const auto keyOf = [](int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        const QKeyEvent event(QEvent::KeyPress, key, modifiers);
        return aoui::app::controlKeyOf(event);
    };
    QCOMPARE(keyOf(Qt::Key_Return), std::optional{Key::Enter});
    QCOMPARE(keyOf(Qt::Key_Enter, Qt::KeypadModifier), std::optional{Key::Enter});
    QCOMPARE(keyOf(Qt::Key_Escape), std::optional{Key::Escape});
    QCOMPARE(keyOf(Qt::Key_Tab), std::optional{Key::Tab});
    QCOMPARE(keyOf(Qt::Key_Tab, Qt::ShiftModifier), std::optional{Key::BackTab});
    QCOMPARE(keyOf(Qt::Key_Backtab, Qt::ShiftModifier), std::optional{Key::BackTab});
    // Text and editing keys are somebody else's.
    QCOMPARE(keyOf(Qt::Key_A), std::optional<Key>{});
    QCOMPARE(keyOf(Qt::Key_Backspace), std::optional<Key>{});
}

void EmuPanelTest::incomingTradeUsesTheSelectedPlayer() {
    Probe probe;
    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    QVERIFY(session.start(*probe.addon));
    auto* const target = panel.findChild<QComboBox*>(QStringLiteral("emuTarget"));
    auto* const invite = panel.findChild<QPushButton*>(QStringLiteral("emuTradeInvite"));
    QVERIFY(target && invite);
    auto* const run = session.runtime();
    const auto count = run->journal().entries().size();
    invite->click(); // A training dummy cannot invite the player.
    QCOMPARE(run->journal().entries().size(), count);
    const int row = target->findText(QStringLiteral("Лекарь"));
    QVERIFY(row >= 0);
    target->setCurrentIndex(row);
    invite->click();
    const auto& entries = run->journal().entries();
    QVERIFY(!entries.empty());
    QCOMPARE(entries.back().verb, aoui::emu::InputEntry::Verb::Poke);
    QCOMPARE(entries.back().c, static_cast<int>(aoui::emu::InputEntry::PokeKind::ExchangeInvite));
    QVERIFY(!run->evaluate(QStringLiteral("assert(interaction.IsExchangeInInvitation() and not "
                                          "interaction.IsAvatarExchangeInviter())")));
}

// The dock's chat line is the client's chat box: a slash command typed there
// reaches the addon as EVENT_UNKNOWN_SLASH_COMMAND, and the line empties the
// way a sent chat line does.
void EmuPanelTest::theChatLineReachesTheRun() {
    Probe probe;
    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    QVERIFY(session.start(*probe.addon));
    QVERIFY(!session.runtime()
                 ->evaluate(QStringLiteral(
                     "common.RegisterEventHandler(function(p)\n"
                     "  LogInfo('heard ' .. userMods.FromWString(p.text))\n"
                     "end, 'EVENT_UNKNOWN_SLASH_COMMAND')"))
                 .has_value());
    auto* const line = panel.findChild<QLineEdit*>(QStringLiteral("emuChatLine"));
    QVERIFY(line != nullptr);
    line->setText(QStringLiteral("/mui lock"));
    QTest::keyClick(line, Qt::Key_Return);
    QVERIFY(line->text().isEmpty());
    const std::vector<aoui::emu::LogLine>& said = session.runtime()->transcript();
    QVERIFY(std::ranges::any_of(said, [](const aoui::emu::LogLine& entry) {
        return entry.kind == aoui::emu::LogLine::Kind::Message &&
               entry.text == u"heard /mui lock";
    }));
}

// The dock's Window box is the player resizing the game window: the run's
// screen follows, and the session says so to whoever draws it.
void EmuPanelTest::theWindowBoxResizesTheRunsScreen() {
    Probe probe;
    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    QVERIFY(session.start(*probe.addon));
    auto* const box = panel.findChild<QComboBox*>(QStringLiteral("emuWindowSize"));
    QVERIFY(box != nullptr);
    const int narrow = box->findData(QSize(1280, 1024));
    QCOMPARE_GE(narrow, 0);
    const QSignalSpy resized(&session, &EmulatorSession::screenResized);
    emit box->activated(narrow);
    QCOMPARE(resized.count(), 1);
    const auto& screen = session.runtime()->layout().geometry();
    QCOMPARE(screen.realWidth, 1280.0F);
    QCOMPARE(session.runtime()->layout().screenHeight(), 1536.0F);
}

// A run starts in the window chosen for it: the reference size first, then
// the player's window, exactly as `--screen` does it -- so the virtual screen
// is the client's rule for that window, and a replay of the run's journal
// ends up in the same one.
void EmuPanelTest::aRunStartsInTheChosenWindow() {
    Probe probe;
    {
        // Nothing chosen and no monitor known: the reference window, untouched.
        EmulatorSession session;
        QVERIFY(session.start(*probe.addon));
        QCOMPARE(session.runtime()->layout().geometry().realWidth, 1920.0F);
        QVERIFY(session.runtime()->journal().entries().empty());
    }
    EmulatorSession session;
    session.setStartWindow(QSize(1366, 768));
    QVERIFY(session.start(*probe.addon));
    const aoui::emu::ScreenGeometry& screen = session.runtime()->layout().geometry();
    QCOMPARE(screen.realWidth, 1366.0F);
    QCOMPARE(screen.realHeight, 768.0F);
    QCOMPARE(screen.referenceWidth, 1920.0F); // the interface scale's, not the window's
    QCOMPARE(session.runtime()->layout().screenHeight(), 1080.0F);
    session.stepFrame();

    EmulatorSession replay;
    replay.setStartWindow(QSize(2560, 1440)); // the dock's choice has no say in a replay
    QString why;
    QVERIFY2(replay.startReplay(*probe.addon, session.journalText(), why), qPrintable(why));
    QCOMPARE(replay.runtime()->layout().geometry().realWidth, 1366.0F);
    QCOMPARE(replay.runtime()->layout().geometry().realHeight, 768.0F);
}

// "Auto" is the monitor's window within the game's bounds
// (ScreenGeometry::startWindowFor has the table); here, that the session
// measures it against the monitor it was told about.
void EmuPanelTest::anAutoRunStartsInTheMonitorsWindow() {
    Probe probe;
    EmulatorSession session;
    session.setMonitorSize(QSize(1600, 900));
    QCOMPARE(session.autoStartWindow(), QSize(1600, 900));
    QVERIFY(session.start(*probe.addon));
    QCOMPARE(session.runtime()->layout().geometry().realWidth, 1600.0F);
    QCOMPARE(session.runtime()->layout().geometry().realHeight, 900.0F);
    // No window at all is refused, and the choice stays what it was.
    session.setStartWindow(QSize(0, 900));
    QVERIFY(!session.startWindow().has_value());
}

// The box is the choice of the window the next run starts in: chosen while
// stopped it resizes nothing, and it shows what was chosen -- a typed size
// included -- and what "Auto" currently means.
void EmuPanelTest::theWindowBoxChoosesTheStartWindow() {
    Probe probe;
    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    auto* const box = panel.findChild<QComboBox*>(QStringLiteral("emuWindowSize"));
    QVERIFY(box != nullptr);
    session.setMonitorSize(QSize(1600, 900));
    QCOMPARE(box->currentIndex(), 0);
    QVERIFY2(box->itemText(0).contains(QStringLiteral("1600×900")), qPrintable(box->itemText(0)));

    const QSignalSpy resized(&session, &EmulatorSession::screenResized);
    const int wide = box->findData(QSize(2560, 1440));
    QCOMPARE_GT(wide, 0);
    emit box->activated(wide);
    QCOMPARE(session.startWindow(), std::optional(QSize(2560, 1440)));
    QCOMPARE(resized.count(), 0);

    QVERIFY(session.start(*probe.addon));
    QCOMPARE(box->currentData().toSize(), QSize(2560, 1440));
    QCOMPARE(session.runtime()->layout().geometry().realWidth, 2560.0F);
    session.stop();

    // A size no preset has joins the list, and is the one shown.
    const int before = box->count();
    session.setStartWindow(QSize(1700, 950));
    QCOMPARE(box->count(), before + 1);
    QCOMPARE(box->currentData().toSize(), QSize(1700, 950));
    // Back to Auto.
    emit box->activated(0);
    QVERIFY(!session.startWindow().has_value());
    QCOMPARE(box->currentIndex(), 0);
}

// The journal was written on every run since --record existed, and the editor
// was the one place that could neither keep one nor play one back. Round-trip:
// what one run did, another run does again -- and stops there.
void EmuPanelTest::aJournalPlaysBackIntoTheSameRun() {
    Probe probe;
    EmulatorSession first;
    QVERIFY(first.start(*probe.addon));
    for (int frame = 0; frame < 5; ++frame)
        first.stepFrame();
    const QByteArray journal = first.journalText();
    QVERIFY(!journal.isEmpty());
    const std::int64_t reached = first.nowMs();
    QCOMPARE_GT(reached, 0);

    EmulatorSession second;
    QString why;
    QVERIFY2(second.startReplay(*probe.addon, journal, why), qPrintable(why));
    QCOMPARE(second.nowMs(), reached);
    // Held still at the end of it: a replay is something to look at, and a
    // clock left running would move the graph out from under the look.
    QCOMPARE(second.state(), EmulatorSession::State::Paused);

    // And a journal that is not one is refused with a reason rather than
    // starting a run that then does nothing.
    EmulatorSession third;
    QVERIFY(!third.startReplay(*probe.addon, QByteArrayLiteral("not a journal"), why));
    QVERIFY(!why.isEmpty());
}

// The profile lived in the profiler the runtime owned, so Stop took the table
// with it -- and the costs written into the editor with the table.
void EmuPanelTest::theLastProfileOutlivesTheRun() {
    Probe probe;
    EmulatorSession session;
    QVERIFY(!session.profile().has_value());
    session.setProfiling(EmulatorSession::Profiling::On);
    QVERIFY(session.start(*probe.addon));
    session.stepFrame();
    QVERIFY(session.profile().has_value());
    session.stop();
    QCOMPARE(session.state(), EmulatorSession::State::Stopped);
    QVERIFY2(session.profile().has_value(), "the last run's profile is kept until the next run");
    // The next run starts from nothing of the old one.
    session.setProfiling(EmulatorSession::Profiling::Off);
    QVERIFY(session.start(*probe.addon));
    QVERIFY(!session.profile().has_value());
    session.stop();
    QVERIFY(!session.profile().has_value());
}

// A measurement dies with its run; what somebody worked out FROM it should
// not. The notes go to settings as text, keyed by what the row is -- and an
// emptied note is a removed one rather than a key with nothing behind it.
void EmuPanelTest::profileNotesSurviveAsSettingsText() {
    using aoui::app::profileNoteKeyForApi;
    using aoui::app::profileNoteKeyForFunction;
    using aoui::app::profileNoteKeyForSeam;
    using aoui::app::ProfileNotes;
    using aoui::app::profileNotesFromSettings;
    using aoui::app::profileNotesToSettings;

    ProfileNotes wrote;
    wrote.insert(profileNoteKeyForFunction(QStringLiteral("/a/b/Main.lua"), 42),
                 QStringLiteral("the hot loop — cache the roster"));
    wrote.insert(profileNoteKeyForApi(QStringLiteral("GetPlayerInfo")),
                 QStringLiteral("called per frame for no reason"));
    wrote.insert(profileNoteKeyForSeam(QStringLiteral("event"), QStringLiteral("EVENT_TICK")),
                 QStringLiteral("everything hangs off this"));
    wrote.insert(profileNoteKeyForFunction(QStringLiteral("/a/b/Main.lua"), 7), QString());

    const QStringList stored = profileNotesToSettings(wrote);
    QCOMPARE(stored.size(), 3); // the empty one is not a note
    const ProfileNotes back = profileNotesFromSettings(stored);
    QCOMPARE(back.size(), 3);
    QCOMPARE(back.value(profileNoteKeyForFunction(QStringLiteral("/a/b/Main.lua"), 42)),
             QStringLiteral("the hot loop — cache the roster"));
    QCOMPARE(back.value(profileNoteKeyForApi(QStringLiteral("GetPlayerInfo"))),
             QStringLiteral("called per frame for no reason"));
    // Two saves of one set are the same bytes: a config diff has to show the
    // notes that changed and nothing else.
    QCOMPARE(profileNotesToSettings(back), stored);
    // A name is a name of ITS kind: a note about the API call `Main.lua` would
    // otherwise land on a script called Main.lua.
    QVERIFY(profileNoteKeyForApi(QStringLiteral("Main.lua")) !=
            profileNoteKeyForFunction(QStringLiteral("Main.lua"), 0));
    // Junk in the file arms nothing.
    QVERIFY(profileNotesFromSettings({QStringLiteral("not json"), QStringLiteral("{}"),
                                      QStringLiteral("{\"what\":\"fn:x:1\"}")})
                .isEmpty());
    // And the dock is the same door: what it takes back it gives back.
    EmulatorPanel panel;
    panel.setProfileNotes(stored);
    QCOMPARE(panel.profileNotes(), stored);
}

// The point of a note: it is written on one run and read on the next. The rows
// of a profile move as the costs move, so the note is keyed by the function --
// this measures a real addon twice and reads the note off the second table.
void EmuPanelTest::aNoteFindsItsFunctionInTheNextProfile() {
    const QByteArray corpus = qgetenv("AOUI_EMU_MODERNUI");
    if (corpus.isEmpty())
        QSKIP("no corpus configured (AOUI_EMU_MODERNUI)");
    const auto root = aoui::io::toPath(QString::fromLocal8Bit(corpus));
    aoui::io::Project project{root};
    auto* const addon =
        dynamic_cast<aoui::model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);

    EmulatorPanel panel;
    EmulatorSession session;
    panel.setSession(&session);
    session.setProfiling(EmulatorSession::Profiling::On);
    QVERIFY(session.start(*addon));
    for (int frame = 0; frame < 3; ++frame)
        session.stepFrame();
    const std::optional<aoui::emu::PerfReport> measured = session.profile();
    QVERIFY(measured.has_value());
    if (measured->functions.empty())
        QSKIP("this run measured no Lua function to write a note about");
    const aoui::emu::Profiler::NamedFunction& about = measured->functions.front();
    const QString what = QString::fromStdString(about.name);

    const QString key = aoui::app::profileNoteKeyForFunction(what, about.line);
    panel.setProfileNotes(
        aoui::app::profileNotesToSettings({{key, QStringLiteral("measured twice, still dear")}}));
    panel.showProfileTab();

    auto* const table = panel.findChild<QTreeWidget*>(QStringLiteral("emuProfile"));
    QVERIFY(table != nullptr);
    constexpr int kNoteColumn = 7;
    const QString row = QStringLiteral("%1:%2").arg(what).arg(about.line);
    QString shown;
    for (QTreeWidgetItemIterator at(table); *at != nullptr; ++at)
        if ((*at)->text(0) == row)
            shown = (*at)->text(kNoteColumn);
    QCOMPARE(shown, QStringLiteral("measured twice, still dear"));
    session.stop();
    // The run is over and the note is not: that is the whole point of it.
    QCOMPARE(panel.profileNotes().size(), 1);
}

// The console took one line and ran it, whatever it was: an `if` on its own
// was an error rather than the start of something. Now the run's own parser
// is asked whether the chunk ends, and the next line joins it until it does.
void EmuPanelTest::theConsoleCollectsAChunkUntilItIsWhole() {
    Probe probe;
    EmulatorPanel panel;
    EmulatorSession session;
    panel.setSession(&session);
    QVERIFY(session.start(*probe.addon));
    auto* const line = panel.findChild<QLineEdit*>(QStringLiteral("emuConsole"));
    QVERIFY(line != nullptr);
    QStringList said;
    QObject::connect(&session, &EmulatorSession::logged, &panel,
                     [&said](const aoui::emu::LogLine& entry) { said << entry.text; });

    // A whole line runs at once. The game's rule holds in the console too: a
    // global is declared with Global(name, value), a bare assignment raises.
    line->setText(QStringLiteral("Global('consoleProbe', 0)"));
    QTest::keyClick(line, Qt::Key_Return);
    QVERIFY(panel.consolePending().isEmpty());
    QVERIFY2(!said.isEmpty() && said.constFirst() == QStringLiteral("> Global('consoleProbe', 0)"),
             qPrintable(said.join(QStringLiteral(" | "))));
    said.clear();

    line->setText(QStringLiteral("if true then"));
    QTest::keyClick(line, Qt::Key_Return);
    QCOMPARE(panel.consolePending(), QStringLiteral("if true then"));
    QVERIFY2(said.isEmpty(), "an unfinished chunk does not run");
    QVERIFY2(line->text().isEmpty(), "the line is taken into the chunk");

    line->setText(QStringLiteral("consoleProbe = 7 end"));
    QTest::keyClick(line, Qt::Key_Return);
    QVERIFY(panel.consolePending().isEmpty());
    QCOMPARE(panel.consoleHistory().size(), 2);
    QCOMPARE(panel.consoleHistory().constLast(),
             QStringLiteral("if true then\nconsoleProbe = 7 end"));
    QVERIFY2(!said.isEmpty() && said.constFirst().startsWith(QStringLiteral("> if true then")),
             qPrintable(said.join(QStringLiteral(" | "))));
    QVERIFY(panel.consoleMineText().contains(QStringLiteral("> if true then")));
    said.clear();
    line->setText(QStringLiteral("consoleProbe"));
    QTest::keyClick(line, Qt::Key_Return);
    QVERIFY2(said.join(QLatin1Char('\n')).contains(QStringLiteral("7")),
             qPrintable(said.join(QStringLiteral(" | "))));

    // Esc throws an unfinished chunk away, and the prompt comes back.
    line->setText(QStringLiteral("while true do"));
    QTest::keyClick(line, Qt::Key_Return);
    QVERIFY(!panel.consolePending().isEmpty());
    QTest::keyClick(line, Qt::Key_Escape);
    QVERIFY(panel.consolePending().isEmpty());
    QCOMPARE(panel.consoleHistory().size(), 3);
    session.stop();
}

// ↑/↓ walk what was run, oldest to newest, and past the newest is an empty
// line; a chunk run twice running is one entry.
void EmuPanelTest::theConsoleHistoryWalksWithTheArrows() {
    Probe probe;
    EmulatorPanel panel;
    EmulatorSession session;
    panel.setSession(&session);
    QVERIFY(session.start(*probe.addon));
    auto* const line = panel.findChild<QLineEdit*>(QStringLiteral("emuConsole"));
    QVERIFY(line != nullptr);
    for (const char* chunk : {"a = 1", "b = 2", "b = 2"}) {
        line->setText(QString::fromLatin1(chunk));
        QTest::keyClick(line, Qt::Key_Return);
    }
    QCOMPARE(panel.consoleHistory(),
             (QStringList{QStringLiteral("a = 1"), QStringLiteral("b = 2")}));
    QTest::keyClick(line, Qt::Key_Up);
    QCOMPARE(line->text(), QStringLiteral("b = 2"));
    QTest::keyClick(line, Qt::Key_Up);
    QCOMPARE(line->text(), QStringLiteral("a = 1"));
    QTest::keyClick(line, Qt::Key_Up);
    QCOMPARE(line->text(), QStringLiteral("a = 1"));
    QTest::keyClick(line, Qt::Key_Down);
    QCOMPARE(line->text(), QStringLiteral("b = 2"));
    QTest::keyClick(line, Qt::Key_Down);
    QVERIFY(line->text().isEmpty());
    // "Repeat" (Ctrl+R in the dock; a shortcut needs an active window, which a
    // headless suite has not) runs the newest again without retyping it.
    QStringList said;
    QObject::connect(&session, &EmulatorSession::logged, &panel,
                     [&said](const aoui::emu::LogLine& entry) { said << entry.text; });
    auto* const repeat = panel.findChild<QPushButton*>(QStringLiteral("emuConsoleRepeat"));
    QVERIFY(repeat != nullptr);
    repeat->click();
    QVERIFY2(!said.isEmpty() && said.constFirst() == QStringLiteral("> b = 2"),
             qPrintable(said.join(QStringLiteral(" | "))));
    session.stop();
}

// A debugger command given anywhere -- the toolbar, a key, the menu -- is the
// person's side of the traffic: it shows in the console's own pane and among
// the run's lines, so the log reads as a dialogue rather than a monologue.
void EmuPanelTest::debuggerCommandsLandInBothConsolePanes() {
    EmulatorPanel panel;
    EmulatorSession session;
    panel.setSession(&session);
    QVERIFY(panel.trafficPane() != nullptr);
    QVERIFY(panel.trafficPane()->plainText().isEmpty());
    emit session.commandIssued(QStringLiteral("Step Over"));
    QVERIFY(panel.consoleMineText().contains(QStringLiteral("Step Over")));
    QVERIFY(panel.trafficPane()->plainText().contains(QStringLiteral("Step Over")));
    // And what the run says arrives through the window, already worded. (An
    // empty document is one block, so the first line fills it and the second
    // is the one that adds a block.)
    panel.appendTraffic({.text = QStringLiteral("• the run said so"),
                         .level = aoui::app::output::Level::Warning,
                         .category = aoui::app::output::Category::Emulator});
    QCOMPARE(panel.trafficPane()->lineCount(), 2);
    QVERIFY(panel.trafficPane()->plainText().contains(QStringLiteral("the run said so")));
    QVERIFY2(!panel.consoleMineText().contains(QStringLiteral("the run said so")),
             "the run's lines stay out of the person's pane");
}

void EmuPanelTest::luaChoicesApplyToTheNextRun() {
    Probe probe;
    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    auto* encoding = panel.findChild<QComboBox*>(QStringLiteral("emuLuaEncoding"));
    auto* spells = panel.findChild<QComboBox*>(QStringLiteral("emuSpellInputPolicy"));
    const auto* active = panel.findChild<QLabel*>(QStringLiteral("emuRuntimeEncoding"));
    QVERIFY(encoding && spells && active);
    QCOMPARE(encoding->currentData().toString(), QStringLiteral("auto"));
    encoding->setCurrentIndex(encoding->findData(QStringLiteral("cp1251")));
    spells->setCurrentIndex(spells->findData(QStringLiteral("strict")));
    QVERIFY(session.start(*probe.addon));
    QVERIFY(active->text().contains(QStringLiteral("CP1251")));
    const auto journal = session.journalText();
    QVERIFY(journal.contains("spell-input-policy strict"));
    encoding->setCurrentIndex(encoding->findData(QStringLiteral("utf8")));
    QVERIFY(active->text().contains(QStringLiteral("CP1251")));
    session.stop();
    QVERIFY(active->text().isEmpty());
    QVERIFY(session.start(*probe.addon));
    QVERIFY(active->text().contains(QStringLiteral("UTF-8")));
    QString why;
    QVERIFY2(session.startReplay(*probe.addon, journal, why), qPrintable(why));
    QVERIFY(active->text().contains(QStringLiteral("CP1251")));
    session.stop();
}

// The report existed only on stdout: --json printed it and the dock could not
// show it at all.
void EmuPanelTest::theReportTabAnswersFromTheRun() {
    Probe probe;
    EmulatorPanel panel;
    EmulatorSession session;
    panel.setSession(&session);
    const auto* const tree = panel.findChild<QTreeWidget*>(QStringLiteral("emuReport"));
    auto* const refresh = panel.findChild<QPushButton*>(QStringLiteral("emuRefreshReport"));
    QVERIFY(tree != nullptr);
    QVERIFY(refresh != nullptr);

    // Nothing running: the tab says so rather than showing a stale run.
    refresh->click();
    QCOMPARE(tree->topLevelItemCount(), 0);

    QVERIFY(session.start(*probe.addon));
    session.stepFrame();
    refresh->click();
    QCOMPARE_GT(tree->topLevelItemCount(), 0);
    QStringList rows;
    for (int at = 0; at < tree->topLevelItemCount(); ++at)
        rows << tree->topLevelItem(at)->text(0);
    // The four the report is actually read for: what loaded, what raised, what
    // the emulator could not answer, and how much is on screen.
    for (const QString& wanted : {QStringLiteral("Scripts run"), QStringLiteral("Handler errors"),
                                  QStringLiteral("Not implemented by the emulator"),
                                  QStringLiteral("Widgets on screen")})
        QVERIFY2(rows.contains(wanted), qPrintable(wanted));
}

// Same source as the API wall and the gap report: what the field offers and
// what a run can deliver cannot drift apart.
void EmuPanelTest::theListIsTheDocumentedOne() {
    const QStringList& names = knownEventNames();
    QCOMPARE_GT(names.size(), 500);
    QVERIFY(names.contains(QStringLiteral("EVENT_AVATAR_CLIENT_ZONE_CHANGED")));
    QVERIFY(std::ranges::is_sorted(names)); // isKnownEventName binary-searches it
    QStringList unique = names;
    QCOMPARE(unique.removeDuplicates(), 0);
    for (const QString& name : names)
        QVERIFY2(name.startsWith(QStringLiteral("EVENT_")), qPrintable(name));
}

void EmuPanelTest::matchingIsBySubstringAndCaseBlind() {
    QCompleter* const completer = makeEventCompleter(this);

    // The point of MatchContains: "zone" is in the middle of every one of these.
    const QStringList mid = completionsFor(*completer, QStringLiteral("zone"));
    QVERIFY(mid.contains(QStringLiteral("EVENT_AVATAR_CLIENT_ZONE_CHANGED")));
    QVERIFY(!mid.isEmpty());
    for (const QString& name : mid)
        QVERIFY2(name.contains(QStringLiteral("ZONE")), qPrintable(name));

    // A prefix completer would have offered all of them for "zone" and none of
    // these for "ZONE"; case must not matter either way.
    QCOMPARE(completionsFor(*completer, QStringLiteral("ZONE")), mid);

    // And a name nobody documents offers nothing at all.
    QVERIFY(completionsFor(*completer, QStringLiteral("SCRIPT_MUI_NOSUCH")).isEmpty());
}

void EmuPanelTest::anUndocumentedNameIsRecognisedAsSuch() {
    QVERIFY(isKnownEventName(QStringLiteral("EVENT_AVATAR_CLIENT_ZONE_CHANGED")));
    QVERIFY(!isKnownEventName(QStringLiteral("EVENT_AVATAR_CLIENT_ZONE_CHANGE"))); // typo
    QVERIFY(!isKnownEventName(QStringLiteral("SCRIPT_MUI_CONFIG_CHANGED")));       // addon's own
    QVERIFY(!isKnownEventName(QString()));
}

void EmuPanelTest::briefsComeFromTheApiCards() {
    QVERIFY(!eventBrief(QStringLiteral("EVENT_AVATAR_CLIENT_ZONE_CHANGED")).isEmpty());
    QVERIFY(eventBrief(QStringLiteral("SCRIPT_MUI_NOSUCH")).isEmpty());
}

void EmuPanelTest::thePanelWiresTheCompleterToTheField() {
    EmulatorPanel panel;
    auto* const field = panel.findChild<QLineEdit*>(QStringLiteral("emuEventName"));
    QVERIFY(field != nullptr);
    const QCompleter* const completer = field->completer();
    QVERIFY(completer != nullptr);
    QCOMPARE(completer->filterMode(), Qt::MatchContains);
    QCOMPARE(completer->caseSensitivity(), Qt::CaseInsensitive);
    QCOMPARE(completer->completionModel()->rowCount(), knownEventNames().size());

    // No session, no run: Return in the field must be a quiet no-op, not a
    // crash. (Return is how the field sends, so this really does run sendEvent.)
    field->setText(QStringLiteral("EVENT_AVATAR_CLIENT_ZONE_CHANGED"));
    QTest::keyClick(field, Qt::Key_Return);
}

// The channel the panel says "that name is not documented" through.
void EmuPanelTest::aNoteReachesTheRunLog() {
    EmulatorSession session;
    std::vector<aoui::emu::LogLine> lines;
    QObject::connect(&session, &EmulatorSession::logged, &session,
                     [&lines](const aoui::emu::LogLine& line) { lines.push_back(line); });

    session.note(QStringLiteral("не задокументировано"));
    QCOMPARE(lines.size(), std::size_t{1});
    QCOMPARE(lines.front().level, aoui::emu::LogLine::Level::Warning);
    QCOMPARE(lines.front().text, QStringLiteral("не задокументировано"));

    session.note(QString()); // nothing to say, nothing said
    QCOMPARE(lines.size(), std::size_t{1});
}

// The profile row: the box decides whether the NEXT run is measured, and it
// follows the session, because a headless hook can arm profiling without
// anybody touching it -- and a box reading "off" over a full table would be the
// dock lying about its own run.
void EmuPanelTest::theProfileBoxDrivesTheSessionAndFollowsIt() {
    EmulatorPanel panel;
    EmulatorSession session;
    panel.setSession(&session);

    auto* const box = panel.findChild<QCheckBox*>(QStringLiteral("emuProfileRun"));
    QVERIFY(box != nullptr);
    QCOMPARE(session.profiling(), EmulatorSession::Profiling::Off);
    box->setChecked(true);
    QCOMPARE(session.profiling(), EmulatorSession::Profiling::On);
    box->setChecked(false);
    QCOMPARE(session.profiling(), EmulatorSession::Profiling::Off);

    // The other direction: a session that is already measuring (a headless hook
    // armed it) is adopted by the panel, not overwritten by it.
    session.setProfiling(EmulatorSession::Profiling::On);
    EmulatorPanel adopting;
    adopting.setSession(&session);
    QVERIFY(adopting.findChild<QCheckBox*>(QStringLiteral("emuProfileRun"))->isChecked());
    QCOMPARE(session.profiling(), EmulatorSession::Profiling::On);

    // Nothing has run, so there is nothing to save and no table to show.
    const auto* const table = panel.findChild<QTreeWidget*>(QStringLiteral("emuProfile"));
    QVERIFY(table != nullptr);
    QCOMPARE(table->topLevelItemCount(), 0);
    QVERIFY(!session.profile().has_value());
}

// The variables tree: a table arrives as an arrow, opens on the click, and
// opens ONCE -- every read of a table mints a registry handle the run carries
// until it resumes.
void EmuPanelTest::aStoppedFrameOffersItsTablesForOpening() {
    // GlobalGuard::Off: the chunk plants one global for the tree to open, and
    // the strict guard the emulator runs addons under would refuse it -- rightly,
    // for an addon, and beside the point here.
    const auto vm = aoui::emu::LuaVm::create(aoui::emu::GlobalGuard::Off);
    QVERIFY(vm.has_value());
    const QByteArray chunk("held = {count = 7, inner = {deep = 'yes'}} held.inner.back = held\n");
    QVERIFY((*vm)->run(std::span<const char>(chunk.constData(),
                                             static_cast<std::size_t>(chunk.size())),
                       "test")
                .has_value());

    // A front that is never asked anything: this test drives the panel, not a
    // stop, and the debugger is here only to answer what a table holds.
    class SilentFront final : public aoui::emu::DebugFront {
    public:
        aoui::emu::DebugCommand awaitCommand(const aoui::emu::StopEvent&) override {
            return aoui::emu::DebugCommand::Continue;
        }
    } front;
    aoui::emu::Debugger debugger((*vm)->state(), front);

    aoui::emu::StackFrame frame;
    frame.chunk = "test";
    frame.line = 1;
    frame.locals.push_back(debugger.evaluate(0, "held"));
    QCOMPARE_GT(frame.locals.front().ref, 0); // a table, and openable
    aoui::emu::StopEvent stop;
    stop.detail = "for the tree";
    stop.frames.push_back(frame);
    stop.debugger = &debugger;

    EmulatorPanel panel;
    panel.showStop(stop);
    auto* const vars = panel.findChild<QTreeWidget*>(QStringLiteral("emuVars"));
    QVERIFY(vars != nullptr);
    QCOMPARE(vars->topLevelItemCount(), 1); // the "Locals" group
    const QTreeWidgetItem* const row = vars->topLevelItem(0)->child(0);
    QVERIFY(row != nullptr);
    QCOMPARE(row->childIndicatorPolicy(), QTreeWidgetItem::ShowIndicator);
    QCOMPARE(row->childCount(), 0); // nothing read until it is opened

    vars->expandItem(row);
    QCOMPARE(row->childCount(), 2); // count, inner
    vars->collapseItem(row);
    vars->expandItem(row);
    QCOMPARE(row->childCount(), 2); // opened twice, read once

    // A nested table is openable in turn, one level at a time.
    const QTreeWidgetItem* nested = nullptr;
    for (int at = 0; at < row->childCount(); ++at)
        if (row->child(at)->childIndicatorPolicy() == QTreeWidgetItem::ShowIndicator)
            nested = row->child(at);
    QVERIFY(nested != nullptr);
    vars->expandItem(nested);
    QCOMPARE(nested->childCount(), 2);
    const auto back = vars->findItems("*cycle*", Qt::MatchWildcard | Qt::MatchRecursive, 2);
    QCOMPARE(back.size(), 1);
    QCOMPARE(back.front()->childCount(), 0);

    panel.clearStop(); // the run moved on: nothing of it stays on screen
    QCOMPARE(vars->topLevelItemCount(), 0);
}

void EmuPanelTest::theTransitionTableForbidsBrokenToStopped() {
    // The one move the session must never make: tearing the run down while
    // the addon's frames are still on the C++ stack. Everything drawn beside
    // the enum is legal; this is not, and setState asserts it.
    using State = EmulatorSession::State;
    static_assert(EmulatorSession::canTransition(State::Stopped, State::Running));
    static_assert(EmulatorSession::canTransition(State::Running, State::Broken));
    static_assert(EmulatorSession::canTransition(State::Broken, State::Paused));
    static_assert(!EmulatorSession::canTransition(State::Broken, State::Stopped));
    // Stopped --> Broken IS legal, and used to be forbidden here: a breakpoint
    // in a script's top-level code fires inside loadAddon, before start() has
    // announced the run. See aTopLevelBreakpointStopsBeforeTheRunIsAnnounced.
    static_assert(EmulatorSession::canTransition(State::Stopped, State::Broken));
    QVERIFY(!EmulatorSession::canTransition(State::Broken, State::Stopped));
    QVERIFY(EmulatorSession::canTransition(State::Paused, State::Stopped));
}

void EmuPanelTest::costFormatsReadAsAbsoluteRelativeAndParent() {
    using aoui::app::CostFormat;
    using aoui::app::formatCost;
    QCOMPARE(formatCost(1234, 0.123, 0.5, CostFormat::Absolute), QStringLiteral("1234"));
    QCOMPARE(formatCost(1234, 0.123, 0.5, CostFormat::Relative), QStringLiteral("12.3%"));
    QCOMPARE(formatCost(1234, 0.123, 0.5, CostFormat::RelativeToParent), QStringLiteral("50.0%"));
    // The tree starts with the spread hidden and the absolute reading.
    EmulatorPanel panel;
    const auto* const table = panel.findChild<QTreeWidget*>(QStringLiteral("emuProfile"));
    QVERIFY(table != nullptr);
    QCOMPARE(table->columnCount(), 8); // + the note column
    QVERIFY(table->isColumnHidden(4));
    auto* const more = panel.findChild<QCheckBox*>(QStringLiteral("emuMoreStats"));
    QVERIFY(more != nullptr);
    more->setChecked(true);
    QVERIFY(!table->isColumnHidden(4));
}

void EmuPanelTest::cFramesFoldIntoOneRow() {
    // A stop three frames deep with two host frames in the middle: the stack
    // shows the addon's two frames and ONE row standing for the pair between
    // them, so the addon's own code is what the eye lands on.
    class SilentFront final : public aoui::emu::DebugFront {
    public:
        aoui::emu::DebugCommand awaitCommand(const aoui::emu::StopEvent&) override {
            return aoui::emu::DebugCommand::Continue;
        }
    } front;
    const auto vm = aoui::emu::LuaVm::create(aoui::emu::GlobalGuard::Off);
    QVERIFY(vm.has_value());
    aoui::emu::Debugger debugger((*vm)->state(), front);
    aoui::emu::StopEvent stop;
    stop.debugger = &debugger;
    const auto frame = [](const char* what, const char* name, int line) {
        aoui::emu::StackFrame out;
        out.chunk = "/addons/Demo/Scripts/Init.lua";
        out.what = what;
        out.name = name;
        out.line = line;
        return out;
    };
    stop.frames = {frame("Lua", "inner", 3), frame("C", "", 0), frame("C", "", 0),
                   frame("main", "", 9)};

    EmulatorPanel panel;
    panel.showStop(stop);
    auto* const stack = panel.findChild<QTreeWidget*>(QStringLiteral("emuStack"));
    QVERIFY(stack != nullptr);
    QCOMPARE(stack->topLevelItemCount(), 3);
    QCOMPARE(stack->topLevelItem(0)->text(0), QStringLiteral("0"));
    QCOMPARE(stack->topLevelItem(0)->text(1), QStringLiteral("inner"));
    QCOMPARE(stack->topLevelItem(0)->text(2), QStringLiteral("Init.lua"));
    QCOMPARE(stack->topLevelItem(0)->text(3), QStringLiteral("3"));
    QVERIFY(stack->topLevelItem(1)->text(1).contains(QStringLiteral("2")));
    QCOMPARE(stack->topLevelItem(2)->text(0), QStringLiteral("3"));
    QCOMPARE(stack->topLevelItem(2)->text(1), QStringLiteral("(main)"));
    // The innermost frame is the one shown, and the dock says so.
    QCOMPARE(panel.selectedFrame(), 0);
    stack->setCurrentItem(stack->topLevelItem(2));
    QCOMPARE(panel.selectedFrame(), 3);
    panel.clearStop();
}

void EmuPanelTest::formatsRenderHexAndEscapedBytes() {
    EmulatorPanel panel;
    aoui::emu::Variable number;
    number.name = "flags";
    number.type = "number";
    number.value = "255";
    number.number = 255.0;
    aoui::emu::Variable text;
    text.name = "s";
    text.type = "string";
    text.value = "\"a\nb\"";
    text.bytes = std::string("a\nb");
    aoui::emu::Variable fraction;
    fraction.name = "f";
    fraction.type = "number";
    fraction.value = "2.5";
    fraction.number = 2.5;

    QCOMPARE(panel.renderValue(number), QStringLiteral("255"));
    panel.setFormats({.number = aoui::app::NumberFormat::Hexadecimal,
                      .string = aoui::app::StringFormat::Escaped});
    QCOMPARE(panel.renderValue(number), QStringLiteral("0xff"));
    QCOMPARE(panel.renderValue(fraction), QStringLiteral("2.5")); // not an integer: as it was
    QCOMPARE(panel.renderValue(text), QStringLiteral("\"a\\nb\""));
    panel.setFormats(
        {.number = aoui::app::NumberFormat::Decimal, .string = aoui::app::StringFormat::Hex});
    QCOMPARE(panel.renderValue(text), QStringLiteral("61 0a 62"));
}

void EmuPanelTest::hoverAnswersFromTheSnapshotWithoutTouching() {
    // A plain name is answered from the frame the stop handed over -- no Lua
    // runs, and the run stays a function of its inputs. A path off a local is
    // evaluated (and says so through touchedTheRun, as a watch does); a name
    // the frame does not hold is nobody's business to evaluate.
    const auto vm = aoui::emu::LuaVm::create(aoui::emu::GlobalGuard::Off);
    QVERIFY(vm.has_value());
    const QByteArray chunk("held = {count = 7}\n");
    QVERIFY(
        (*vm)
            ->run(std::span<const char>(chunk.constData(), static_cast<std::size_t>(chunk.size())),
                  "test")
            .has_value());
    class SilentFront final : public aoui::emu::DebugFront {
    public:
        aoui::emu::DebugCommand awaitCommand(const aoui::emu::StopEvent&) override {
            return aoui::emu::DebugCommand::Continue;
        }
    } front;
    aoui::emu::Debugger debugger((*vm)->state(), front);

    aoui::emu::StackFrame frame;
    frame.chunk = "test";
    frame.line = 1;
    aoui::emu::Variable n;
    n.name = "n";
    n.type = "number";
    n.value = "8";
    n.number = 8.0;
    frame.locals.push_back(n);
    aoui::emu::Variable held;
    held.name = "held";
    held.type = "table";
    held.value = "table";
    frame.locals.push_back(held);
    aoui::emu::StopEvent stop;
    stop.frames.push_back(frame);
    stop.debugger = &debugger;

    EmulatorPanel panel;
    panel.showStop(stop);
    QCOMPARE(panel.hoverValue(QStringLiteral("test"), 0, QStringLiteral("n")),
             std::optional<QString>(QStringLiteral("n = 8  (number)")));
    QVERIFY(!panel.hoverValue(QStringLiteral("test"), 0, QStringLiteral("nope")).has_value());
    QVERIFY(!panel.hoverValue(QStringLiteral("other.lua"), 0, QStringLiteral("n")).has_value());
    QVERIFY(!debugger.touchedTheRun());
    const std::optional<QString> deep =
        panel.hoverValue(QStringLiteral("test"), 0, QStringLiteral("held.count"));
    QVERIFY(deep.has_value());
    QVERIFY2(deep->contains(QStringLiteral("= 7")), qPrintable(*deep));
    QVERIFY(debugger.touchedTheRun());
    panel.clearStop();
    QVERIFY(!panel.hoverValue(QStringLiteral("test"), 0, QStringLiteral("n")).has_value());
}

// Breakpoints outlive the editor session that armed them, so the whole set has
// to survive a trip through settings text -- all four kinds, and everything a
// breakpoint carries besides its place.
void EmuPanelTest::anArmedSetSurvivesAsSettingsText() {
    const std::filesystem::path root("/addons/Foo");
    std::vector<aoui::emu::Breakpoint> armed;
    aoui::emu::Breakpoint line = aoui::emu::Breakpoint::onLine("/addons/Foo/Scripts/Init.lua", 19);
    line.condition = "count > 3";
    line.logMessage = "count={count}";
    line.ignoreBefore = 5;
    armed.push_back(line);
    aoui::emu::Breakpoint seam =
        aoui::emu::Breakpoint::onSeam(aoui::emu::SiteKind::Reaction, "OnClick");
    seam.armed = aoui::emu::Breakpoint::Armed::No;
    armed.push_back(seam);
    armed.push_back(aoui::emu::Breakpoint::onApi("avatar.GetId"));
    armed.push_back(aoui::emu::Breakpoint::onError());

    const QStringList stored = aoui::app::breakpointsToSettings(armed, root);
    QCOMPARE(stored.size(), 4);
    const std::vector<aoui::emu::Breakpoint> back =
        aoui::app::breakpointsFromSettings(stored, root);
    QCOMPARE(back.size(), armed.size());

    QCOMPARE(back.at(0).kind, aoui::emu::BreakKind::Line);
    QCOMPARE(back.at(0).chunk, armed.at(0).chunk); // absolute again
    QCOMPARE(back.at(0).line, 19);
    QCOMPARE(back.at(0).condition, std::string("count > 3"));
    QCOMPARE(back.at(0).logMessage, std::string("count={count}"));
    QCOMPARE(back.at(0).ignoreBefore, std::int64_t{5});
    QCOMPARE(back.at(0).armed, aoui::emu::Breakpoint::Armed::Yes); // the default

    QCOMPARE(back.at(1).kind, aoui::emu::BreakKind::Seam);
    QCOMPARE(back.at(1).seam, aoui::emu::SiteKind::Reaction);
    QCOMPARE(back.at(1).subject, std::string("OnClick"));
    QCOMPARE(back.at(1).armed, aoui::emu::Breakpoint::Armed::No); // switched off, and stays off

    QCOMPARE(back.at(2).kind, aoui::emu::BreakKind::ApiCall);
    QCOMPARE(back.at(2).member, std::string("avatar.GetId"));
    QCOMPARE(back.at(3).kind, aoui::emu::BreakKind::Error);

    // Nonsense in the settings file arms nothing.
    QVERIFY(aoui::app::breakpointsFromSettings({QStringLiteral("not json")}, root).empty());
    QVERIFY(aoui::app::breakpointsFromSettings(
                {QStringLiteral(R"({"kind":"line","chunk":"a.lua"})")}, root)
                .empty()); // a line breakpoint without a line
}

void EmuPanelTest::aStoredLineBreakpointIsWrittenRelativeToTheAddon() {
    const std::filesystem::path root("/addons/Foo");
    const std::vector<aoui::emu::Breakpoint> armed{
        aoui::emu::Breakpoint::onLine("/addons/Foo/Scripts/Init.lua", 19),
        aoui::emu::Breakpoint::onLine("/elsewhere/Other.lua", 3)};
    const QStringList stored = aoui::app::breakpointsToSettings(armed, root);

    // Inside the addon: relative, so renaming or copying the folder keeps the
    // breakpoints. Outside it: left absolute, because there is nothing to be
    // relative to.
    QVERIFY(stored.at(0).contains(QStringLiteral("Scripts/Init.lua")));
    QVERIFY(!stored.at(0).contains(QStringLiteral("/addons/Foo")));
    QVERIFY(stored.at(1).contains(QStringLiteral("/elsewhere/Other.lua")));

    const std::vector<aoui::emu::Breakpoint> moved =
        aoui::app::breakpointsFromSettings(stored, std::filesystem::path("/addons/Renamed"));
    QCOMPARE(moved.at(0).chunk, std::string("/addons/Renamed/Scripts/Init.lua"));
    QCOMPARE(moved.at(1).chunk, std::string("/elsewhere/Other.lua"));
}

// Until this milestone only a line breakpoint could be armed from the window;
// the other three lived in command-line switches. One form, four faces.
void EmuPanelTest::theDialogArmsEachOfTheFourKinds() {
    using aoui::app::BreakpointDialog;
    using aoui::emu::BreakKind;
    using aoui::emu::Breakpoint;

    {
        BreakpointDialog dialog(Breakpoint::onLine("Scripts/Init.lua", 19));
        dialog.findChild<QLineEdit*>(QStringLiteral("breakCondition"))
            ->setText(QStringLiteral("count > 3"));
        dialog.findChild<QLineEdit*>(QStringLiteral("breakLog"))
            ->setText(QStringLiteral("count={count}"));
        dialog.findChild<QSpinBox*>(QStringLiteral("breakSkip"))->setValue(4);
        dialog.findChild<QCheckBox*>(QStringLiteral("breakArmed"))->setChecked(false);
        const Breakpoint out = dialog.breakpoint();
        QCOMPARE(out.kind, BreakKind::Line);
        QCOMPARE(out.chunk, std::string("Scripts/Init.lua"));
        QCOMPARE(out.line, 19);
        QCOMPARE(out.condition, std::string("count > 3"));
        QCOMPARE(out.logMessage, std::string("count={count}"));
        QCOMPARE(out.ignoreBefore, std::int64_t{4});
        QCOMPARE(out.armed, Breakpoint::Armed::No);
        QVERIFY(out.member.empty()); // the fields of the other kinds stay empty
        QVERIFY(out.subject.empty());
    }
    {
        // The kind combo re-faces the form; what it produces follows it.
        BreakpointDialog dialog(Breakpoint::onLine("Scripts/Init.lua", 19));
        auto* const kind = dialog.findChild<QComboBox*>(QStringLiteral("breakKind"));
        QCOMPARE(kind->count(), 4);
        kind->setCurrentIndex(1); // on a seam
        dialog.findChild<QComboBox*>(QStringLiteral("breakSeam"))
            ->setCurrentText(aoui::emu::siteKindLabel(aoui::emu::SiteKind::Reaction));
        dialog.findChild<QLineEdit*>(QStringLiteral("breakSubject"))
            ->setText(QStringLiteral("OnClick"));
        const Breakpoint out = dialog.breakpoint();
        QCOMPARE(out.kind, BreakKind::Seam);
        QCOMPARE(out.seam, aoui::emu::SiteKind::Reaction);
        QCOMPARE(out.subject, std::string("OnClick"));
        QVERIFY(out.chunk.empty());
    }
    {
        BreakpointDialog dialog(Breakpoint::onError());
        dialog.findChild<QComboBox*>(QStringLiteral("breakKind"))->setCurrentIndex(2);
        dialog.findChild<QLineEdit*>(QStringLiteral("breakMember"))
            ->setText(QStringLiteral("avatar.GetId"));
        const Breakpoint out = dialog.breakpoint();
        QCOMPARE(out.kind, BreakKind::ApiCall);
        QCOMPARE(out.member, std::string("avatar.GetId"));
    }
    {
        BreakpointDialog dialog(Breakpoint::onError());
        QCOMPARE(dialog.breakpoint().kind, BreakKind::Error);
    }
}

void EmuPanelTest::aBreakpointWithNowhereToStopIsRefused() {
    aoui::app::BreakpointDialog dialog(aoui::emu::Breakpoint::onLine("", 0));
    dialog.accept(); // a line breakpoint with no script cannot be armed
    QVERIFY(!dialog.result());
}

// The one edit that reaches a run in progress, and the field nobody wrote until
// now: Breakpoint::armed.
void EmuPanelTest::theOnBoxDrivesTheArmedFlag() {
    EmulatorPanel panel;
    EmulatorSession session;
    session.setBreakpoints({aoui::emu::Breakpoint::onLine("Scripts/Init.lua", 19)});
    panel.setSession(&session);

    const auto* const table = panel.findChild<QTreeWidget*>(QStringLiteral("emuBreakpoints"));
    QVERIFY(table != nullptr);
    QCOMPARE(table->topLevelItemCount(), 1);
    QTreeWidgetItem* const row = table->topLevelItem(0);
    QCOMPARE(row->checkState(0), Qt::Checked); // armed by default
    QVERIFY(row->text(1).contains(QStringLiteral("Scripts/Init.lua:19")));

    const QSignalSpy changed(&panel, &EmulatorPanel::breakpointsChanged);
    row->setCheckState(0, Qt::Unchecked);
    QCOMPARE(session.breakpoints().front().armed, aoui::emu::Breakpoint::Armed::No);
    QCOMPARE(changed.size(), 1);
    row->setCheckState(0, Qt::Checked);
    QCOMPARE(session.breakpoints().front().armed, aoui::emu::Breakpoint::Armed::Yes);

    // Filling the table is not a person ticking boxes: refreshing must not
    // report changes of its own.
    panel.refreshBreakpoints();
    QCOMPARE(changed.size(), 2);

    // What a breakpoint carries shows in the row, or the list would say four
    // identical things about four different breakpoints: the condition and
    // the skip in columns of their own, the logpoint beside the place.
    aoui::emu::Breakpoint conditional = aoui::emu::Breakpoint::onLine("Scripts/Init.lua", 19);
    conditional.condition = "count > 3";
    conditional.logMessage = "seen";
    conditional.ignoreBefore = 2;
    session.setBreakpoints({conditional});
    panel.refreshBreakpoints();
    QCOMPARE(table->topLevelItem(0)->text(2), QStringLiteral("count > 3"));
    QCOMPARE(table->topLevelItem(0)->text(3), QStringLiteral("2"));
    QVERIFY(table->topLevelItem(0)->text(1).contains(QStringLiteral("seen")));
    // The tooltip lays requested beside obtained.
    QVERIFY(table->topLevelItem(0)->toolTip(1).contains(QStringLiteral("count &gt; 3")));

    // The two editable cells reach the armed set: a condition typed in place,
    // a skip count typed in place -- and a skip that is not a number is none.
    const qsizetype before = changed.size();
    table->topLevelItem(0)->setText(2, QStringLiteral("count > 5"));
    QCOMPARE(session.breakpoints().front().condition, std::string("count > 5"));
    table->topLevelItem(0)->setText(3, QStringLiteral("7"));
    QCOMPARE(session.breakpoints().front().ignoreBefore, 7);
    table->topLevelItem(0)->setText(3, QStringLiteral("many"));
    QCOMPARE(session.breakpoints().front().ignoreBefore, 0);
    QCOMPARE(changed.size(), before + 3);
}

void EmuPanelTest::theApiFieldOffersTheDocumentedFunctions() {
    const QStringList& names = aoui::app::knownApiNames();
    QCOMPARE_GT(names.size(), 500);
    QVERIFY(std::ranges::is_sorted(names));
    QCOMPARE(names.size(),
             static_cast<qsizetype>(aoui::emu::ApiNames::builtin().functions.size()));
    QVERIFY(names.contains(QStringLiteral("avatar.GetId")));
    // Methods are NOT offered: a run's API index walks _G and one level of
    // library tables, so a breakpoint on "ButtonSafe:SetVal" could only ever
    // come back refused.
    for (const QString& name : names)
        QVERIFY2(!name.contains(u':'), qPrintable(name));
}

} // namespace

// What the window persists per addon has to be readable back off the dock, or
// there is nothing to save. The fight is the interesting half: a file chosen
// from disk answers "?" in the combo, and "?" is not something a later session
// can reopen -- so the panel keeps the resolved path, and restoring one the
// built-in list does not carry adds an item for it.
void EmuPanelTest::watchesAndTheChosenFightAreReadableBack() {
    EmulatorPanel panel;
    EmulatorSession session;
    panel.setSession(&session);

    QVERIFY(panel.watches().isEmpty());
    panel.setWatches({QStringLiteral("avatar.GetId()"), QStringLiteral("#book")});
    QCOMPARE(panel.watches(),
             QStringList({QStringLiteral("avatar.GetId()"), QStringLiteral("#book")}));

    // Nothing chosen yet, and an empty restore is not a choice either.
    QVERIFY(panel.scenarioPath().isEmpty());
    panel.setScenarioPath(QString());
    QVERIFY(panel.scenarioPath().isEmpty());

    // One of the shipped fights, by the path the combo carries for it.
    panel.setScenarioPath(QStringLiteral(":/emu/scenario_dummy.json"));
    QCOMPARE(panel.scenarioPath(), QStringLiteral(":/emu/scenario_dummy.json"));
}

// A journal is only a record of the same run if it carries the world that run
// believed in. The CLI has always embedded the fixture's bytes (--fixture does
// it); the dock never did, so a journal saved from the editor replayed against
// whatever fixture happened to be configured at playback time -- a different
// run wearing the same name.
void EmuPanelTest::aJournalCarriesTheWorldItWasRunIn() {
    Probe probe;
    EmulatorSession session;
    session.setFixturePath(QStringLiteral(":/emu/world_raid.json"));
    QVERIFY(session.start(*probe.addon));
    session.stepFrame();
    const QByteArray journal = session.journalText();
    QVERIFY(!journal.isEmpty());
    QVERIFY2(journal.contains("fixture "), journal.left(200).constData());

    // And the default: no fixture chosen, nothing to embed.
    EmulatorSession plain;
    QVERIFY(plain.start(*probe.addon));
    plain.stepFrame();
    QVERIFY(!plain.journalText().contains("fixture "));
}

// ...and the replay stands in it. The dock embedded the world since v0.17 but
// its Replay never read it back: the journal replayed into whatever world the
// replaying session had chosen, as a different run under the same name. And
// the journal the replayed run holds is the one it replayed -- it used to be
// empty, so "save journal" after a replay wrote down a run with nothing in it.
void EmuPanelTest::aReplayRunsInTheWorldTheJournalCarries() {
    Probe probe;
    EmulatorSession recorded;
    recorded.setFixturePath(QStringLiteral(":/emu/world_raid.json"));
    QVERIFY(recorded.start(*probe.addon));
    recorded.stepFrame();
    const QByteArray journal = recorded.journalText();
    recorded.stop();

    const auto rageOf = [](EmulatorSession& session) {
        const QByteArray probeChunk = "LogInfo(tostring(unit.GetRage(avatar.GetId())))\n";
        static_cast<void>(session.runtime()->vm().run(std::span<const char>(probeChunk), "probe"));
        return session.runtime()->transcript().back().text;
    };
    // No world chosen here: the shipped one, whose rage is 45 -- the raid's is 0.
    EmulatorSession replaying;
    QString why;
    QVERIFY2(replaying.startReplay(*probe.addon, journal, why), qPrintable(why));
    QCOMPARE(rageOf(replaying), QStringLiteral("0"));
    QCOMPARE(replaying.journalText(), journal);
}

// A journal whose header no replay can honour -- a window no screen can be --
// is refused before the run the dock already has is touched: the refusal is
// the answer, and it must not cost the player the run they were in. Nor does
// the dock's own world get a say it will not have.
void EmuPanelTest::aJournalNoReplayCanHonourLeavesTheRunAlone() {
    Probe probe;
    EmulatorSession session;
    session.setFixturePath(QStringLiteral(":/emu/world_raid.json"));
    QVERIFY(session.start(*probe.addon));
    const aoui::emu::AddonRuntime* const running = session.runtime();
    QList<QByteArray> lines = session.journalText().split('\n');
    const auto screen = std::ranges::find_if(
        lines, [](const QByteArray& line) { return line.startsWith("screen "); });
    QCOMPARE_NE(screen, lines.end());
    *screen = "screen 0 5";

    QStringList said;
    QObject::connect(&session, &EmulatorSession::logged, &session,
                     [&said](const aoui::emu::LogLine& line) { said << line.text; });
    QString why;
    QVERIFY(!session.startReplay(*probe.addon, lines.join('\n'), why));
    QVERIFY(!why.isEmpty());
    QCOMPARE(session.state(), EmulatorSession::State::Running);
    QCOMPARE(session.runtime(), running);
    QVERIFY2(said.filter(QStringLiteral("world fixture")).isEmpty(), qPrintable(said.join(u'\n')));
}

// Several addons in one world, driven from the dock's own session rather than
// the CLI: the canvas shows one member at a time, the clock is one clock, and
// the journal refuses to speak for a set (it records one graph, and there are
// several here).
void EmuPanelTest::aSetRunsSeveralAddonsInOneWorld() {
    Probe first;
    Probe second;
    second.addon->Name = "Peer";
    QString source;
    EmulatorSession session;
    // No peers on disk here: the primary alone still makes a SET, which is the
    // property under test -- the machinery, not the corpus.
    QVERIFY(session.startTogether(*first.addon, {}));
    QVERIFY(session.isSet());
    QCOMPARE(session.memberCount(), std::size_t(1));
    QCOMPARE(session.shownMember(), std::size_t(0));
    QVERIFY(session.runtime() != nullptr);

    const std::int64_t before = session.nowMs();
    session.stepFrame();
    QCOMPARE_GT(session.nowMs(), before); // one clock, and it moved

    // The fight belongs to the SET: one director over the shared world. A
    // member runtime has none of its own, and the dock's Play used to ask the
    // member -- which played nothing and said nothing.
    const QByteArray listen = "common.RegisterEventHandler(function(p) LogInfo('hit ' .. p.amount)"
                              " end, 'EVENT_UNIT_DAMAGE_RECEIVED')\n";
    QVERIFY(session.runtime()->vm().run(std::span<const char>(listen), "listen"));
    const auto fight = aoui::emu::CombatScript::fromJson(
        R"({ "steps": [ { "atMs": 0, "do": "damage", "source": "avatar", "target": "avatar",
                          "amount": 1500 } ] })");
    QVERIFY(fight.has_value());
    QVERIFY(!session.runtime()->playScenario(*fight));
    QVERIFY(session.playScenario(*fight, {}));
    session.stepFrame();
    QVERIFY(std::ranges::any_of(session.runtime()->transcript(), [](const aoui::emu::LogLine& line) {
        return line.text == QLatin1String("hit 1500");
    }));

    // The journal answers for one run, and a set is not one.
    QVERIFY(session.journalText().isEmpty());
    // Nothing crossed: one addon has nobody to send to.
    QVERIFY(session.crossings().empty());
    connect(&session, &EmulatorSession::logged, &session, [&](const aoui::emu::LogLine& line) {
        if (line.text == "probe-source")
            source = session.logSource();
    });
    const QByteArray payload = R"(
        LogInfo("probe-source")
        local p = {nested = {answer = 42}}
        common.SendEvent("SCRIPT_INSPECT", p)
        p.nested.answer = 10
    )";
    QVERIFY(session.runtime()->vm().run(std::span<const char>(payload), "send"));
    QCOMPARE(source, QStringLiteral("PanelProbe"));
    QVERIFY(session.logSource().isEmpty());
    session.stepFrame();
    const auto crossings = session.crossings();
    QCOMPARE(crossings.size(), std::size_t{1});
    QVERIFY(crossings.front().latest.contains("42"));

    // A member that does not exist is not shown: the caller is a combo, and a
    // combo can be stale.
    session.showMember(7);
    QCOMPARE(session.shownMember(), std::size_t(0));

    session.stop();
    QVERIFY(!session.isSet());
    QVERIFY(session.runtime() == nullptr);
}

void EmuPanelTest::switchingPausedMembersSelectsTheirOwnStyles() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = aoui::io::toPath(tmp.path());
    Probe first;
    first.addon->directory = root;
    aoui::model::WidgetCss sheet;
    sheet.Id = "Theme";
    sheet.Selectors.push_back(
        {.Name = "caption", .Comment = {}, .Items = {{.Key = "fontsize", .Value = "20"}}});
    first.addon->styleSheets.push_back({.target = &sheet, .href = {}});
    const auto peer = root / "Peer" / "AddonDesc.(UIAddon).xdb";
    aoui::testsupport::writeScriptFile(peer, R"(<UIAddon><Name>Peer</Name>
        <styleSheets><Item href="theme.(WidgetCss).xdb"/></styleSheets></UIAddon>)");
    aoui::testsupport::writeScriptFile(
        peer.parent_path() / "theme.(WidgetCss).xdb",
        R"(<WidgetCss><Id>Theme</Id><Selectors><Item><Name>caption</Name><Items>
        <Item><Key>fontsize</Key><Value>31</Value></Item></Items></Item></Selectors></WidgetCss>)");

    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    auto* const members = panel.findChild<QComboBox*>(QStringLiteral("emuMember"));
    auto* const console = panel.findChild<QLineEdit*>(QStringLiteral("emuConsole"));
    QVERIFY(members != nullptr && console != nullptr);
    auto* const encoding = panel.findChild<QComboBox*>(QStringLiteral("emuLuaEncoding"));
    QVERIFY(encoding);
    encoding->setCurrentIndex(encoding->findData(QStringLiteral("cp1251")));
    QVERIFY(session.startTogether(*first.addon, {peer}));
    session.pause();
    const auto fontSize = [&session] {
        return session.shownTextContext()
            .styles.properties(u"caption")
            .value(QStringLiteral("fontsize"));
    };
    QCOMPARE(fontSize(), QStringLiteral("20"));
    const auto rev = session.runtime()->styles().revision();
    QStringList displayed;
    connect(&session, &EmulatorSession::shownMemberChanged, &session,
            [&] { displayed << fontSize(); });
    QSignalSpy frames(&session, &EmulatorSession::advanced);
    const auto atPause = session.nowMs();
    members->setCurrentIndex(1);
    QVERIFY(!encoding->isEnabled());
    QCOMPARE(encoding->currentData().toString(), QStringLiteral("auto"));
    QCOMPARE(session.runtime()->styles().revision(), rev);
    QCOMPARE(frames.count(), 0);
    // A multiline command goes through the dock's parser and runs in the
    // selected peer, even though a set has no standalone m_runtime.
    console->setText(QStringLiteral("if common.GetAddonName() == 'Peer' then"));
    QTest::keyClick(console, Qt::Key_Return);
    QVERIFY(!panel.consolePending().isEmpty());
    console->setText(QStringLiteral("common.SetCursor('talk') end"));
    QTest::keyClick(console, Qt::Key_Return);
    QVERIFY(panel.consolePending().isEmpty());
    QCOMPARE(aoui::emu::cursorAlias(session.runtime()->vm()), QStringLiteral("talk"));
    QCOMPARE(frames.count(), 1); // console refresh, not a tick
    frames.clear();
    members->setCurrentIndex(0);
    QVERIFY(encoding->isEnabled());
    QCOMPARE(encoding->currentData().toString(), QStringLiteral("cp1251"));
    QVERIFY(aoui::emu::cursorAlias(session.runtime()->vm()).isEmpty());
    QCOMPARE(displayed, (QStringList{QStringLiteral("31"), QStringLiteral("20")}));
    QCOMPARE(session.state(), EmulatorSession::State::Paused);
    QCOMPARE(frames.count(), 0);
    QCOMPARE(session.nowMs(), atPause);
    session.stop();
    sheet.Selectors.front().Items.front().Value = "42";
    QVERIFY(session.start(*first.addon));
    QCOMPARE(fontSize(), QStringLiteral("42")); // member 0 of a fresh run, same revision
}

// The acceptance the set exists for, on published addons: ModernUI carries a
// gear-score library that announces itself to everybody, and until a run could
// hold two addons there was nobody for it to announce itself TO. Driven through
// the session the dock uses, not the CLI -- the dock is the half that was
// missing.
void EmuPanelTest::twoPublishedAddonsHearEachOtherInOneWorld() {
    const QByteArray first = qgetenv("AOUI_EMU_MODERNUI");
    const QByteArray second = qgetenv("AOUI_EMU_MDM");
    if (first.isEmpty() || second.isEmpty())
        QSKIP("no corpus configured (AOUI_EMU_MODERNUI / AOUI_EMU_MDM)");

    const auto root = aoui::io::toPath(QString::fromLocal8Bit(first));
    aoui::io::Project project{root};
    auto* const addon = dynamic_cast<aoui::model::UIAddon*>(
        project.load(root / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);

    const std::optional<std::filesystem::path> peer =
        aoui::io::findAddonDesc(aoui::io::toPath(QString::fromLocal8Bit(second)));
    QVERIFY(peer.has_value());

    EmulatorSession session;
    QVERIFY(session.startTogether(*addon, {*peer}));
    QCOMPARE(session.memberCount(), std::size_t(2));
    for (int frame = 0; frame < 5; ++frame)
        session.stepFrame();

    const std::vector<EmulatorSession::Crossing> crossings = session.crossings();
    QVERIFY2(!crossings.empty(), "nothing crossed between two addons in one world");
    const bool announced =
        std::ranges::any_of(crossings, [](const EmulatorSession::Crossing& one) {
            return one.event == QLatin1String("LIBGS_PRESENT") && one.times > 0;
        });
    QVERIFY2(announced, "ModernUI's gear-score library did not reach the other addon");

    // And the canvas can be pointed at either of them.
    session.showMember(1);
    QCOMPARE(session.shownMember(), std::size_t(1));
    QVERIFY(session.runtime() != nullptr);
}

// A breakpoint in a script's TOP-LEVEL code fires inside loadAddon -- that is
// exactly why breakpoints are armed BEFORE the load -- and loadAddon runs
// before start() has announced the run. The session used to call its own state
// machine a liar there and abort the process: arming a breakpoint in Init.lua
// and pressing Run took the editor down. Found while re-shooting the debugger
// screenshot, which does precisely that.
void EmuPanelTest::aTopLevelBreakpointStopsBeforeTheRunIsAnnounced() {
    const QByteArray corpus = qgetenv("AOUI_EMU_MODERNUI");
    if (corpus.isEmpty())
        QSKIP("no corpus configured (AOUI_EMU_MODERNUI)");
    const auto root = aoui::io::toPath(QString::fromLocal8Bit(corpus));
    aoui::io::Project project{root};
    auto* const addon =
        dynamic_cast<aoui::model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);

    EmulatorSession session;
    session.setDebugging(EmulatorSession::Debugging::On);
    // Top-level code of the corpus addon -- the same line the documentation
    // screenshot stops on.
    session.setBreakpoints({aoui::emu::Breakpoint::onLine("Scripts/Init.lua", 19)});
    const QSignalSpy stopped(&session, &EmulatorSession::stoppedAt);
    // The resume has to come from INSIDE the nested loop the stop spins, and
    // stoppedAt is emitted just before that loop starts.
    QObject::connect(&session, &EmulatorSession::stoppedAt, &session, [&session] {
        QTimer::singleShot(0, &session,
                           [&session] { session.resumeWith(aoui::emu::DebugCommand::Continue); });
    });
    QVERIFY(session.start(*addon));
    QVERIFY2(stopped.count() > 0, "the breakpoint is on top-level code and must have fired");
    QCOMPARE(session.state(), EmulatorSession::State::Running);
    session.stop();
}

namespace {

// A watched run of the bare addon with two handlers in it: one that holds a
// local and stops on the line after it, one that only says it ran.
constexpr auto kStandingHandlers =
    "common.RegisterEventHandler(function()\n"
    "  local held = 41\n"
    "  LogInfo('stood with ' .. held)\n"
    "end, 'EVENT_STAND')\n"
    "common.RegisterEventHandler(function() LogInfo('entered') end, 'EVENT_OTHER')";

[[nodiscard]] bool saidByTheRun(const EmulatorSession& session, QStringView text) {
    return std::ranges::any_of(session.runtime()->transcript(),
                               [text](const aoui::emu::LogLine& entry) {
                                   return entry.kind == aoui::emu::LogLine::Kind::Message &&
                                          entry.text == text;
                               });
}

} // namespace

// The window stays alive at a stop, and so do its buttons and its canvas. None
// of them may reach the run: the addon's frames are on the C++ stack, and a
// handler started now would run on top of them.
void EmuPanelTest::aStandingRunTakesNoInput() {
    Probe probe;
    EmulatorSession session;
    session.setDebugging(EmulatorSession::Debugging::On);
    session.setBreakpoints({aoui::emu::Breakpoint::onLine("<console>", 3)});
    QVERIFY(session.start(*probe.addon));
    QVERIFY(!session.runtime()->evaluate(QString::fromUtf8(kStandingHandlers)).has_value());

    int stops = 0;
    bool offeredARun = true;
    bool replayRejected = false;
    bool setRejected = false;
    const auto original = session.runtime();
    const auto journal = session.journalText();
    QObject::connect(&session, &EmulatorSession::stoppedAt, &session, [&] {
        ++stops;
        // What every input path asks for is nothing...
        offeredARun = session.inputRuntime() != nullptr;
        // ...and a path that forgot to ask is turned away by the run itself.
        session.runtime()->fireEvent("EVENT_OTHER");
        QString why;
        replayRejected = !session.startReplay(*probe.addon, journal, why) && !why.isEmpty();
        QTimer::singleShot(0, &session,
                           [&session] { session.resumeWith(aoui::emu::DebugCommand::Continue); });
    });
    QObject::connect(&session, &EmulatorSession::resumedRun, &session, [&] {
        setRejected = !session.startTogether(*probe.addon, {});
    });
    session.runtime()->fireEvent("EVENT_STAND");
    QCOMPARE(stops, 1);
    QVERIFY(!offeredARun);
    QVERIFY(replayRejected);
    QVERIFY(setRejected);
    QCOMPARE(session.runtime(), original);
    QVERIFY(saidByTheRun(session, u"stood with 41"));
    QVERIFY(!saidByTheRun(session, u"entered"));
    // Moving again, the run takes input as it always did.
    QVERIFY(session.inputRuntime() != nullptr);
    session.runtime()->fireEvent("EVENT_OTHER");
    QVERIFY(saidByTheRun(session, u"entered"));
    session.stop();
}

void EmuPanelTest::aReleaseLostAtABreakpointCancelsTheDrag() {
    using namespace aoui;
    model::WidgetPanel source;
    source.Name = "Source";
    source.Placement.X = {.Align = model::WidgetAlign::WIDGET_ALIGN_LOW, .Size = 100.0F};
    source.Placement.Y = {.Align = model::WidgetAlign::WIDGET_ALIGN_LOW, .Size = 100.0F};
    Probe probe;
    probe.form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    probe.form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    probe.form->Children.push_back({.target = &source, .href = {}});
    EmulatorSession session;
    session.setDebugging(EmulatorSession::Debugging::On);
    session.setBreakpoints({emu::Breakpoint::onLine("<console>", 3)});
    QVERIFY(session.start(*probe.addon));
    auto& run = *session.runtime();
    // Keep a single console chunk so only EVENT_STAND owns the breakpoint on line 3.
    const auto dragSetup = QString::fromUtf8(kStandingHandlers) + QStringLiteral(R"lua(
        local src = mainForm:GetChildChecked('Source', true)
        src:DNDRegisterGeneric(false)
        common.RegisterEventHandler(function() src:DNDConfirmPickAttempt() end,
                                    'EVENT_DND_PICK_ATTEMPT')
        common.RegisterEventHandler(function() LogInfo('stale drop') end, 'EVENT_DND_DROP_ATTEMPT')
        common.RegisterEventHandler(function() LogInfo('cancelled') end, 'EVENT_DND_DRAG_CANCELLED')
    )lua");
    QVERIFY(!run.evaluate(dragSetup));
    static_cast<void>(run.press(50.0F, 50.0F));
    QVERIFY(run.dnd().dragging());

    bool wasDeferred = false;
    bool deferredThroughResume = false;
    QObject::connect(&session, &EmulatorSession::stoppedAt, &session, [&] {
        session.cancelPointerGesture();
        wasDeferred = session.pointerRuntime() == nullptr && run.dnd().dragging();
        QTimer::singleShot(0, &session,
                           [&session] { session.resumeWith(emu::DebugCommand::Continue); });
    });
    QObject::connect(&session, &EmulatorSession::resumedRun, &session, [&] {
        session.cancelPointerGesture();
        deferredThroughResume = session.pointerRuntime() == nullptr && run.dnd().dragging();
    });
    run.fireEvent("EVENT_STAND");
    QVERIFY(wasDeferred);
    QVERIFY(deferredThroughResume);
    QCOMPARE(session.pointerRuntime(), &run);
    QVERIFY(!run.dnd().dragging());
    run.release(50.0F, 50.0F);
    QVERIFY(!saidByTheRun(session, u"stale drop"));
    QVERIFY(saidByTheRun(session, u"cancelled"));
    const auto journal = session.journalText();
    QCOMPARE(journal.count(" pointer-cancel\n"), 1);
    session.stop();

    EmulatorSession replay;
    QString why;
    QVERIFY2(replay.startReplay(*probe.addon, journal, why), qPrintable(why));
    QVERIFY(saidByTheRun(replay, u"stood with 41"));
    QVERIFY(saidByTheRun(replay, u"cancelled"));
    QVERIFY(!saidByTheRun(replay, u"stale drop"));
    QVERIFY(!replay.runtime()->dnd().dragging());
    QCOMPARE(replay.journalText(), journal);
    replay.stop();
}

void EmuPanelTest::aResumeHandlerCanStopTheRunSafely() {
    using namespace aoui;
    Probe probe;
    EmulatorSession session;
    session.setDebugging(EmulatorSession::Debugging::On);
    session.setBreakpoints({emu::Breakpoint::onLine("<console>", 3)});
    QVERIFY(session.start(*probe.addon));
    QVERIFY(!session.runtime()->evaluate(QString::fromUtf8(kStandingHandlers)));

    QObject::connect(&session, &EmulatorSession::stoppedAt, &session, [&session] {
        QTimer::singleShot(0, &session,
                           [&session] { session.resumeWith(emu::DebugCommand::Continue); });
    });
    bool stopWasDeferred = false;
    QObject::connect(&session, &EmulatorSession::resumedRun, &session, [&] {
        session.stop();
        stopWasDeferred = session.active() && session.busy();
    });
    session.runtime()->fireEvent("EVENT_STAND");
    QVERIFY(stopWasDeferred);
    QTRY_VERIFY(!session.active());
}

// A console line typed at a stop used to be printed and dropped. It is asked
// the way a watch is: in the frame being looked at, where the locals are.
void EmuPanelTest::aConsoleLineAtAStopIsAskedInTheFrame() {
    Probe probe;
    EmulatorSession session;
    session.setDebugging(EmulatorSession::Debugging::On);
    session.setBreakpoints({aoui::emu::Breakpoint::onLine("<console>", 3)});
    QVERIFY(session.start(*probe.addon));
    QVERIFY(!session.runtime()->evaluate(QString::fromUtf8(kStandingHandlers)).has_value());

    QStringList logged;
    QObject::connect(&session, &EmulatorSession::logged, &session,
                     [&logged](const aoui::emu::LogLine& line) { logged << line.text; });
    QObject::connect(&session, &EmulatorSession::stoppedAt, &session, [&session] {
        session.evaluate(QStringLiteral("held + 1"));
        QTimer::singleShot(0, &session,
                           [&session] { session.resumeWith(aoui::emu::DebugCommand::Continue); });
    });
    session.runtime()->fireEvent("EVENT_STAND");
    QVERIFY2(logged.contains(QStringLiteral("42")), qPrintable(logged.join(u'\n')));
    session.stop();
}

// A logpoint never stops, so the only place it can be read is the log -- which
// in a window is the run's own, not a report nobody asked for.
void EmuPanelTest::aLogpointIsReadInTheRunsLog() {
    Probe probe;
    EmulatorSession session;
    session.setDebugging(EmulatorSession::Debugging::On);
    aoui::emu::Breakpoint noisy = aoui::emu::Breakpoint::onLine("<console>", 3);
    noisy.logMessage = "held is {held}";
    session.setBreakpoints({noisy});
    QVERIFY(session.start(*probe.addon));
    QVERIFY(!session.runtime()->evaluate(QString::fromUtf8(kStandingHandlers)).has_value());

    QStringList logged;
    QObject::connect(&session, &EmulatorSession::logged, &session,
                     [&logged](const aoui::emu::LogLine& line) { logged << line.text; });
    session.runtime()->fireEvent("EVENT_STAND");
    session.stepFrame();
    QVERIFY2(std::ranges::any_of(
                 logged, [](const QString& line) { return line.endsWith(u"held is 41"); }),
             qPrintable(logged.join(u'\n')));
    session.stop();
}

// The box is one of several hands on the switch -- the stored setting, an
// agent's run_start and a documentation shot turn it too.
void EmuPanelTest::theDebugBoxFollowsTheSessionsSwitch() {
    EmulatorSession session;
    EmulatorPanel panel;
    panel.setSession(&session);
    auto* const box = panel.findChild<QCheckBox*>(QStringLiteral("emuDebugRun"));
    QVERIFY(box != nullptr);
    QVERIFY(!box->isChecked());
    session.setDebugging(EmulatorSession::Debugging::On);
    QVERIFY(box->isChecked());
    box->setChecked(false);
    QCOMPARE(session.debugging(), EmulatorSession::Debugging::Off);
}

QTEST_MAIN(EmuPanelTest)
#include "test_emu_panel.moc"
