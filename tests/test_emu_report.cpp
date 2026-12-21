// What a run amounted to, as data: the fold that turns eighty repetitions of one
// error into one finding with a number, and the comparison that holds a corpus
// of published addons to its own last answer.

#include <algorithm>
#include <cstddef>
#include <memory>
#include <vector>

#include <QtTest/QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "emu/addon_runtime.h"
#include "emu/corpus_baseline.h"
#include "emu/host_common.h"
#include "emu/load_report.h"
#include "emu/lua_vm.h"
#include "emu/run_report.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;

namespace {

[[nodiscard]] emu::ScriptError raised(const char* chunk, int line, const char* message,
                                      const char* traceback = "") {
    return emu::ScriptError{.chunk = chunk,
                            .line = line,
                            .message = QString::fromUtf8(message),
                            .traceback = QString::fromUtf8(traceback)};
}

[[nodiscard]] QJsonObject addonReport(const QString& name, int shown) {
    return QJsonObject{{QStringLiteral("addon"), name},
                       {QStringLiteral("widgetsShown"), shown},
                       {QStringLiteral("path"), QStringLiteral("/somewhere/") + name},
                       {QStringLiteral("exercise"),
                        QJsonObject{{QStringLiteral("declared"), 4},
                                    {QStringLiteral("inert"), 1}}}};
}

class TestEmuReport : public QObject {
    Q_OBJECT

private slots:
    void repeatedErrorsFoldIntoOneFindingWithACount();
    void theFoldKeepsFirstSeenOrderAndTheFirstTraceback();
    void aChangedFieldIsNamedWithBothSides();
    void anUnstableFieldIsIgnoredAndOnlyThatOne();
    void aRerecordCarriesTheUnstableListFromEitherBaseline();
    void anAddonThatCameOrWentIsReportedAsItself();
    void machineSpecificPathsAreHiddenBeforeComparing();
    void theCommonScriptsRootIsHiddenToo();
    void anEventNoDocNamesIsReportedUnlessTheRunSendsIt();
    void aTextureIdWithNoPictureIsCountedByName();
    void theCursorIsReportedOnlyWhenItIsNotTheDefault();
    void aBaselineWithoutACursorHoldsUntilACursorIsLeftUp();

private:
    // A run of an empty addon with `source` on top, for the two cases that read
    // a report off a real transcript rather than off a hand-built one.
    [[nodiscard]] std::unique_ptr<emu::AddonRuntime> run(const QString& source) {
        m_form = std::make_unique<model::WidgetForm>();
        m_form->Name = "MainForm";
        m_addon = std::make_unique<model::UIAddon>();
        m_addon->Name = "ReportAddon";
        m_addon->Form.target = m_form.get();
        return testsupport::startAddon(*m_addon, {}, source, m_error);
    }
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    QString m_error;
};

// The case the fold exists for: a handler that raises on every second timer
// raises once a second, and the raid run printed eighty identical lines.
void TestEmuReport::repeatedErrorsFoldIntoOneFindingWithACount() {
    constexpr int kRepeats = 80;
    std::vector<emu::ScriptError> raw;
    raw.reserve(kRepeats);
    for (int at = 0; at < kRepeats; ++at)
        raw.push_back(raised("Utils.lua", 306, "widget is destroyed"));
    const std::vector<emu::FoldedError> folded = emu::detail::foldErrors(raw);
    QCOMPARE(folded.size(), std::size_t(1));
    QCOMPARE(folded.front().count, kRepeats);
    QCOMPARE(folded.front().error.line, 306);
}

// Order is part of the report -- the first error usually explains the rest --
// and the traceback kept must not depend on how long the run went on.
void TestEmuReport::theFoldKeepsFirstSeenOrderAndTheFirstTraceback() {
    const std::vector<emu::FoldedError> folded = emu::detail::foldErrors(
        {raised("a.lua", 1, "first", "stack of the first"), raised("b.lua", 2, "second"),
         raised("a.lua", 1, "first", "stack of the third"),
         // Same message, another line: a different finding, because the line is
         // what a person goes to.
         raised("a.lua", 9, "first")});
    QCOMPARE(folded.size(), std::size_t(3));
    QCOMPARE(folded.at(0).error.message, QStringLiteral("first"));
    QCOMPARE(folded.at(0).count, 2);
    QCOMPARE(folded.at(0).error.traceback, QStringLiteral("stack of the first"));
    QCOMPARE(folded.at(1).error.message, QStringLiteral("second"));
    QCOMPARE(folded.at(2).error.line, 9);
    QCOMPARE(folded.at(2).count, 1);
}

void TestEmuReport::aChangedFieldIsNamedWithBothSides() {
    const QJsonArray now{addonReport(QStringLiteral("ModernUI"), 117)};
    const QJsonObject baseline =
        emu::makeBaseline(QJsonArray{addonReport(QStringLiteral("ModernUI"), 112)}, emu::MaskedRoots{},
                          QJsonObject{});
    const std::vector<emu::BaselineDiff> diffs = emu::compareToBaseline(now, emu::MaskedRoots{}, baseline);
    QCOMPARE(diffs.size(), std::size_t(1));
    QCOMPARE(diffs.front().addon, QStringLiteral("ModernUI"));
    QCOMPARE(diffs.front().field, QStringLiteral("widgetsShown"));
    QCOMPARE(diffs.front().was, QStringLiteral("112"));
    QCOMPARE(diffs.front().now, QStringLiteral("117"));
}

// The point of naming an unstable field is that the REST of the corpus stays a
// gate. A test that only checks the ignore would pass with everything ignored.
void TestEmuReport::anUnstableFieldIsIgnoredAndOnlyThatOne() {
    QJsonObject moved = addonReport(QStringLiteral("ModernUI"), 117);
    moved.insert(QStringLiteral("dndRegistrations"), 34);
    QJsonObject before = addonReport(QStringLiteral("ModernUI"), 117);
    before.insert(QStringLiteral("dndRegistrations"), 38);
    const QJsonObject unstable{
        {QStringLiteral("ModernUI"), QJsonArray{QStringLiteral("dndRegistrations")}}};
    QVERIFY(emu::compareToBaseline(QJsonArray{moved}, emu::MaskedRoots{},
                                   emu::makeBaseline(QJsonArray{before}, emu::MaskedRoots{}, unstable))
                .empty());
    // ...and the ignore is per addon, not global.
    QJsonObject other = addonReport(QStringLiteral("Universe"), 590);
    other.insert(QStringLiteral("dndRegistrations"), 34);
    QJsonObject otherBefore = addonReport(QStringLiteral("Universe"), 590);
    otherBefore.insert(QStringLiteral("dndRegistrations"), 38);
    QCOMPARE(emu::compareToBaseline(QJsonArray{other}, emu::MaskedRoots{},
                                    emu::makeBaseline(QJsonArray{otherBefore}, emu::MaskedRoots{}, unstable))
                 .size(),
             std::size_t(1));
}

// A baseline recorded to a fresh path has no file under it to take the list
// from; the one --baseline names lends its own, with the reason. The file being
// overwritten still wins when it names anything.
void TestEmuReport::aRerecordCarriesTheUnstableListFromEitherBaseline() {
    const QJsonObject unstable{
        {QStringLiteral("ModernUI"), QJsonArray{QStringLiteral("dndRegistrations")}}};
    const QJsonObject why{{QStringLiteral("ModernUI.dndRegistrations"), QStringLiteral("because")}};
    const QJsonObject named = emu::makeBaseline(QJsonArray{}, emu::MaskedRoots{}, unstable, why);
    const QJsonObject bare = emu::makeBaseline(QJsonArray{}, emu::MaskedRoots{}, QJsonObject{});

    const emu::UnstableFields lent = emu::carriedUnstable(QJsonObject{}, named);
    QCOMPARE(lent.fields, unstable);
    QCOMPARE(lent.why, why);
    QCOMPARE(emu::carriedUnstable(bare, named).fields, unstable);
    QCOMPARE(emu::unstableNames(lent.fields),
             QStringList{QStringLiteral("ModernUI.dndRegistrations")});

    const QJsonObject otherList{
        {QStringLiteral("Universe"), QJsonArray{QStringLiteral("widgetsShown")}}};
    const QJsonObject own = emu::makeBaseline(QJsonArray{}, emu::MaskedRoots{}, otherList);
    QCOMPARE(emu::carriedUnstable(own, named).fields, otherList);

    QVERIFY(emu::carriedUnstable(bare, QJsonObject{}).fields.isEmpty());
    QVERIFY(emu::unstableNames(QJsonObject{}).isEmpty());
}

// Matched by name, not by position: a corpus that grew one addon must report
// that one addon rather than every field of every report after it.
void TestEmuReport::anAddonThatCameOrWentIsReportedAsItself() {
    const QJsonArray now{addonReport(QStringLiteral("Fresh"), 1),
                         addonReport(QStringLiteral("Kept"), 2)};
    const QJsonObject baseline = emu::makeBaseline(
        QJsonArray{addonReport(QStringLiteral("Kept"), 2), addonReport(QStringLiteral("Gone"), 3)},
        emu::MaskedRoots{}, QJsonObject{});
    const std::vector<emu::BaselineDiff> diffs = emu::compareToBaseline(now, emu::MaskedRoots{}, baseline);
    QCOMPARE(diffs.size(), std::size_t(2));
    QStringList named;
    for (const emu::BaselineDiff& diff : diffs)
        named << diff.addon;
    named.sort();
    QCOMPARE(named, QStringList({QStringLiteral("Fresh"), QStringLiteral("Gone")}));
}

// A baseline recorded on one machine has to read on another: the corpus root is
// a property of the checkout, not of the run.
void TestEmuReport::machineSpecificPathsAreHiddenBeforeComparing() {
    QJsonObject here = addonReport(QStringLiteral("Kept"), 2);
    here.insert(QStringLiteral("path"), QStringLiteral("/home/someone/corpus/Kept/AddonDesc.xdb"));
    QJsonObject there = addonReport(QStringLiteral("Kept"), 2);
    there.insert(QStringLiteral("path"), QStringLiteral("<corpus>/Kept/AddonDesc.xdb"));
    const QJsonObject baseline =
        QJsonObject{{QStringLiteral("reports"), QJsonArray{there}}};
    QVERIFY(emu::compareToBaseline(
                QJsonArray{here},
                emu::MaskedRoots{.corpus = QStringLiteral("/home/someone/corpus"), .common = {}},
                baseline)
                .empty());
    // And the hiding is not a blanket pass: a path that differs for a reason
    // other than the root still counts.
    QVERIFY(!emu::compareToBaseline(
                 QJsonArray{here},
                 emu::MaskedRoots{.corpus = QStringLiteral("/elsewhere"), .common = {}},
                 baseline)
                 .empty());
}

// The second root: an error raised inside a common script names that script in
// its MESSAGE, not in a path field, and the name is this machine's absolute
// path. `<common>` is what makes such a baseline row portable.
void TestEmuReport::theCommonScriptsRootIsHiddenToo() {
    QJsonObject here = addonReport(QStringLiteral("Kept"), 2);
    here.insert(QStringLiteral("loadErrors"),
                QJsonArray{QJsonObject{
                    {QStringLiteral("chunk"), QStringLiteral("<corpus>/Kept/main.luac")},
                    {QStringLiteral("message"),
                     QStringLiteral("/opt/game/SampleCommon/Scripts/WidgetFactory.lua:97: "
                                    "Assertion failed")}}});
    QJsonObject there = addonReport(QStringLiteral("Kept"), 2);
    there.insert(QStringLiteral("loadErrors"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("chunk"), QStringLiteral("<corpus>/Kept/main.luac")},
                     {QStringLiteral("message"),
                      QStringLiteral("<common>/Scripts/WidgetFactory.lua:97: "
                                     "Assertion failed")}}});
    const QJsonObject baseline =
        QJsonObject{{QStringLiteral("reports"), QJsonArray{there}}};
    const emu::MaskedRoots roots{.corpus = QStringLiteral("/home/someone/corpus"),
                                 .common = QStringLiteral("/opt/game/SampleCommon")};
    QVERIFY(emu::compareToBaseline(QJsonArray{here}, roots, baseline).empty());
    // A path under neither root is left alone -- the mask must not turn a real
    // difference into a pass.
    const emu::MaskedRoots elsewhere{.corpus = QStringLiteral("/home/someone/corpus"),
                                     .common = QStringLiteral("/opt/other")};
    QVERIFY(!emu::compareToBaseline(QJsonArray{here}, elsewhere, baseline).empty());
}

// A misspelt event is the one mistake a run could not see at all: the handler
// registers, nothing ever fires it, and the game is exactly as silent. The
// report names it -- and only it: a documented name is not a finding, a name
// without the engine's prefix is the addon's own business, and an EVENT_* name
// the addon SENDS itself is its own event borrowing the prefix.
void TestEmuReport::anEventNoDocNamesIsReportedUnlessTheRunSendsIt() {
    const auto runtime = run(QStringLiteral(
        "local nothing = function() end\n"
        "common.RegisterEventHandler(nothing, 'EVENT_AVATAR_CREATED')\n"
        "common.RegisterEventHandler(nothing, 'EVENT_AVATAR_CRAETED')\n"
        "common.RegisterEventHandler(nothing, 'EVENT_AVATAR_CRAETED')\n"
        "common.RegisterEventHandler(nothing, 'EVENT_MYADDON_READY')\n"
        "common.RegisterEventHandler(nothing, 'LIBGS_PING')\n"
        "common.SendEvent('EVENT_MYADDON_READY', {})\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const emu::RunReport report = emu::collectReport(*runtime, emu::LoadReport{});
    QCOMPARE(report.undocumentedEvents, std::vector<QString>{QStringLiteral("EVENT_AVATAR_CRAETED")});
    // Said once however often the addon registers it.
    const auto said = std::ranges::count_if(runtime->transcript(), [](const emu::LogLine& line) {
        return line.kind == emu::LogLine::Kind::UndocumentedEvent &&
               line.subject == u"EVENT_AVATAR_CRAETED";
    });
    QCOMPARE(static_cast<int>(said), 1);
    // Not an error of the addon's: the exit code stays clean.
    QCOMPARE(report.exitCode(), 0);
}

// An icon with nothing behind it draws as an empty square, and until this was
// counted nothing said so. Counted by NAME: asking for one icon twice is one
// square, two icons are two -- and the two are not EQUAL either, which they were
// while every picture-less id compared as the same null texture.
void TestEmuReport::aTextureIdWithNoPictureIsCountedByName() {
    // No game resources in this run, so every spell icon is picture-less.
    const auto runtime = run(QStringLiteral(
        "local book = avatar.GetSpellBook()\n"
        "local first, again, second =\n"
        "  spellLib.GetIcon(book[1]), spellLib.GetIcon(book[1]), spellLib.GetIcon(book[2])\n"
        "LogInfo(tostring(first == again) .. '/' .. tostring(first == second))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(runtime->transcript().back().text, QStringLiteral("true/false"));
    const emu::RunReport report = emu::collectReport(*runtime, emu::LoadReport{});
    QCOMPARE(report.texturesWithoutPicture, 2);
    QCOMPARE(report.toJson().value(QStringLiteral("texturesWithoutPicture")).toInt(), 2);
}

// The cursor an addon left up (common.SetCursor): a drag given up half-way
// leaves "drag" behind it, and the report says so. The client's default is
// what every other run ends with, so it is not written at all.
void TestEmuReport::theCursorIsReportedOnlyWhenItIsNotTheDefault() {
    const auto dragging = run(QStringLiteral("common.SetCursor('drag')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QJsonObject left = emu::collectReport(*dragging, emu::LoadReport{}).toJson();
    QCOMPARE(left.value(QStringLiteral("cursor")).toString(), QStringLiteral("drag"));

    const auto dropped = run(QStringLiteral("common.SetCursor('drag')\n"
                                            "common.SetCursor('default')\n"));
    QVERIFY(!emu::collectReport(*dropped, emu::LoadReport{}).toJson().contains(u"cursor"));
    const auto untouched = run(QStringLiteral("-- never asks\n"));
    QVERIFY(!emu::collectReport(*untouched, emu::LoadReport{}).toJson().contains(u"cursor"));
}

// Why the field is written only when it says something: the corpus baselines
// were recorded before it existed, and compareToBaseline counts a key on one
// side only as a change. A baseline taken from a run that never took the
// pointer over holds for a run that handed it back -- by whatever case the
// script spells the client's Default.cur -- and not for one that left a drag
// up.
void TestEmuReport::aBaselineWithoutACursorHoldsUntilACursorIsLeftUp() {
    const auto untouched = run(QStringLiteral("-- never asks\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QJsonObject recorded = emu::collectReport(*untouched, emu::LoadReport{}).toJson();
    QVERIFY(!recorded.contains(u"cursor"));
    const QJsonObject baseline = emu::makeBaseline(QJsonArray{recorded}, emu::MaskedRoots{}, {});

    const auto handedBack = run(QStringLiteral("common.SetCursor('drag')\n"
                                               "common.SetCursor('Default')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QJsonObject back = emu::collectReport(*handedBack, emu::LoadReport{}).toJson();
    QVERIFY(emu::compareToBaseline(QJsonArray{back}, emu::MaskedRoots{}, baseline).empty());

    const auto leftUp = run(QStringLiteral("common.SetCursor('drag')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const std::vector<emu::BaselineDiff> drifted =
        emu::compareToBaseline(QJsonArray{emu::collectReport(*leftUp, emu::LoadReport{}).toJson()},
                               emu::MaskedRoots{}, baseline);
    QVERIFY(std::ranges::any_of(drifted, [](const emu::BaselineDiff& diff) {
        return diff.field == u"cursor" && diff.now == u"drag";
    }));
}

} // namespace

QTEST_MAIN(TestEmuReport)
#include "test_emu_report.moc"
