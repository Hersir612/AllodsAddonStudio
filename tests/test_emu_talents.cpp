// The talent grids: their shape, the cells inside them, and the client's
// two-step write (mark, then commit).

#include <memory>
#include <utility>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/world_fixture.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;
using testsupport::saidByTheAddon;

namespace {

class TestEmuTalents : public QObject {
    Q_OBJECT

private slots:
    void init();

    void bothTableSizesAreTablesAndNotTwoReturnedValues();
    void everyCellInsideTheDeclaredRangeExists();
    void aCellOutsideItDoesNot();
    void markingATalentChangesNothingUntilItIsApplied();
    void clearingTheMarksDiscardsThem();
    void applyingNothingAnnouncesNothing();
    void aBuildOutsideTheCharactersBuildsIsRefused();
    void theFixturesLearnedCellsAreLearnedFromTheFirstFrame();
    void bothGridsCanLearnTheRankTheyAdvertise();

private:
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    QString m_error;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(
        const QString& source, WorldFixture fixture = WorldFixture::builtin()) {
        return testsupport::startAddon(*m_addon, {.world = std::move(fixture)}, source, m_error);
    }
};

void TestEmuTalents::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "TalentsAddon";
    m_addon->Form.target = m_form.get();
}

// The case that pins a decision the documentation does not make for us. The doc
// card lists the sizes the way it lists multiple return values, but the
// published build manager writes `local s = avatar.GetBaseTalentTableSize()`
// and then reads `s.layersCount` -- so the client answers with a TABLE, and a
// shipping addon is the evidence. Two returned values kill it on its first
// talent line, which is where this was found.
void TestEmuTalents::bothTableSizesAreTablesAndNotTwoReturnedValues() {
    const auto runtime = start(QStringLiteral(
        "local base = avatar.GetBaseTalentTableSize()\n"
        "assert(type(base) == 'table', 'the base size is a table')\n"
        "local fields = avatar.GetFieldTalentTableSize()\n"
        "assert(type(fields) == 'table', 'the field size is a table')\n"
        "LogInfo(string.format('%dx%d %dx%dx%d', base.layersCount, base.linesCount,\n"
        "                      fields.fieldsCount, fields.rowsCount, fields.columnsCount))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("4x6 3x5x4")}));
}

// "GetFieldTalentInfo(field, 4, 3).ranks[1].name" is read with no check at all
// by a published addon, so a hole in the middle of a declared range is not
// something this world is allowed to have.
void TestEmuTalents::everyCellInsideTheDeclaredRangeExists() {
    const auto runtime = start(QStringLiteral(
        "local size = avatar.GetFieldTalentTableSize()\n"
        "for field = 0, size.fieldsCount - 1 do\n"
        "  for row = 0, size.rowsCount - 1 do\n"
        "    for column = 0, size.columnsCount - 1 do\n"
        "      local cell = avatar.GetFieldTalentInfo(field, row, column)\n"
        "      assert(cell ~= nil, 'a hole at ' .. field .. ':' .. row .. ':' .. column)\n"
        "      assert(cell.isEmpty ~= nil, 'a cell with no isEmpty')\n"
        "      if not cell.isEmpty then\n"
        "        assert(cell.ranks[1] ~= nil, 'a cell with no first rank')\n"
        "        assert(cell.ranks[1].name ~= nil, 'a rank with no name')\n"
        "      end\n"
        "    end\n"
        "  end\n"
        "end\n"
        // The tab labels the build manager reads, one per field.
        "for field = 0, size.fieldsCount - 1 do\n"
        "  LogInfo(userMods.FromWString(avatar.GetFieldTalentInfo(field, 4, 3).ranks[1].name))\n"
        "end\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QString::fromUtf8("Оборона"), QString::fromUtf8("Нападение"),
                          QString::fromUtf8("Поддержка")}));
}

// "nil в случае, если таланта в данной ячейке не существует" -- which is what
// being outside the grid means, and the only thing it means.
void TestEmuTalents::aCellOutsideItDoesNot() {
    const auto runtime = start(QStringLiteral(
        "local base = avatar.GetBaseTalentTableSize()\n"
        "assert(avatar.GetBaseTalentInfo(base.layersCount, 0) == nil, 'past the last layer')\n"
        "assert(avatar.GetBaseTalentInfo(-1, 0) == nil, 'before the first')\n"
        "local fields = avatar.GetFieldTalentTableSize()\n"
        "assert(avatar.GetFieldTalentInfo(fields.fieldsCount, 0, 0) == nil, 'past the last field')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// The client's write is two steps, and the first one changes nothing an addon
// can read back. A build manager depends on exactly that: it marks a whole
// build and commits it in one go.
void TestEmuTalents::markingATalentChangesNothingUntilItIsApplied() {
    const auto runtime = start(QStringLiteral(
        "local spentBefore = avatar.GetSpentTalentPoints()\n"
        "assert(avatar.GetBaseTalentInfo(2, 2).isLearned == false, 'already learned')\n"
        "avatar.StoreBaseTalent(2, 2)\n"
        "assert(avatar.GetBaseTalentInfo(2, 2).isLearned == false, 'marking learned it')\n"
        "assert(avatar.GetSpentTalentPoints() == spentBefore, 'marking spent a point')\n"
        "local told = 0\n"
        "common.RegisterEventHandler(function() told = told + 1 end, 'EVENT_TALENTS_CHANGED')\n"
        "avatar.ApplyStoredTalents()\n"
        "assert(avatar.GetBaseTalentInfo(2, 2).isLearned == true, 'applying did nothing')\n"
        "LogInfo(tostring(avatar.GetSpentTalentPoints() - spentBefore) .. '/' .. tostring(told))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("1/1")}));
}

void TestEmuTalents::clearingTheMarksDiscardsThem() {
    const auto runtime = start(QStringLiteral(
        "local spentBefore = avatar.GetSpentTalentPoints()\n"
        "avatar.StoreBaseTalent(2, 2)\n"
        "avatar.StoreFieldTalent(0, 1, 1)\n"
        "avatar.ClearStoredTalents()\n"
        "avatar.ApplyStoredTalents()\n"
        "assert(avatar.GetBaseTalentInfo(2, 2).isLearned == false, 'a discarded mark applied')\n"
        "assert(avatar.GetFieldTalentInfo(0, 1, 1).isLearned == false, 'and the other one')\n"
        "assert(avatar.GetSpentTalentPoints() == spentBefore, 'a discarded mark cost a point')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// An addon that clears its marks and commits has not changed the character, and
// an event saying otherwise would send every listener redrawing a tree that did
// not move.
void TestEmuTalents::applyingNothingAnnouncesNothing() {
    const auto runtime = start(QStringLiteral(
        "local told = 0\n"
        "common.RegisterEventHandler(function() told = told + 1 end, 'EVENT_TALENTS_CHANGED')\n"
        "avatar.ApplyStoredTalents()\n"
        "LogInfo(tostring(told))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("0")}));
}

// Which build the interface is LOOKING at, which is not the one being played:
// avatar.GetActiveBuild keeps answering the active one, and confusing the two
// would make a build manager save over the wrong slot without a word.
void TestEmuTalents::aBuildOutsideTheCharactersBuildsIsRefused() {
    const auto runtime = start(QStringLiteral(
        "local active = avatar.GetActiveBuild()\n"
        "avatar.SetViewedBuild(2)\n"
        "assert(avatar.GetViewedBuild() == 2, 'valid view did not move')\n"
        "assert(avatar.GetActiveBuild() == active, 'viewing changed the active build')\n"
        "avatar.SetViewedBuild(99)\n" // refused, and quietly: the client raises nothing
        "assert(avatar.GetViewedBuild() == 2, 'invalid view moved the selection')\n"
        "assert(avatar.GetActiveBuild() == active, 'a refused view moved something')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuTalents::theFixturesLearnedCellsAreLearnedFromTheFirstFrame() {
    const auto runtime = start(QStringLiteral(
        "assert(avatar.GetBaseTalentInfo(0, 0).isLearned, 'the fixture learned this one')\n"
        "assert(avatar.GetBaseTalentInfo(0, 1).isLearned, 'and this one')\n"
        "assert(not avatar.GetBaseTalentInfo(3, 5).isLearned, 'but not this one')\n"
        "assert(avatar.GetFieldTalentInfo(1, 2, 2).isEmpty, 'the fixture emptied this cell')\n"
        "assert(avatar.GetBaseTalentInfo(1, 2).canUpdate == false, 'a locked cell cannot be taken')\n"
        "LogInfo(tostring(avatar.GetSpentTalentPoints()))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("3")}));
}

void TestEmuTalents::bothGridsCanLearnTheRankTheyAdvertise() {
    const auto fixture =
        WorldFixture::fromJson(R"({"builds":{"count":2,"freeTalent":2,"freeRuby":1},"talents":{
      "base":{"cells":[{"layer":0,"line":0,"ranks":[{"name":"I"},{"name":"II"}]},
                       {"layer":0,"line":1,"requiredSpentTP":1,"ranks":[{"name":"Later"}]}]},
      "fields":{"cells":[{"field":0,"row":0,"column":0,"currentRank":1,
                          "ranks":[{"name":"I"},{"name":"II"}]}]}}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local function base() return avatar.GetBaseTalentInfo(0,0) end
        local function field() return avatar.GetFieldTalentInfo(0,0,0) end
        assert(base().currentRank == 0 and base().nextRank == 1)
        assert(field().currentRank == 1 and field().nextRank == 2)
        assert(not avatar.CanUpdateBaseTalent(0,1) and avatar.GetBaseTalentInfo(0,1).nextRank == nil)
        avatar.StoreBaseTalent(0,1)
        avatar.ApplyStoredTalents()
        assert(avatar.GetBaseTalentInfo(0,1).currentRank == 0)
        local spent = avatar.GetSpentTalentPoints()
        avatar.StoreBaseTalent(0,0)
        avatar.StoreFieldTalent(0,0,0)
        avatar.ApplyStoredTalents()
        assert(base().currentRank == 1 and base().nextRank == 2 and base().canUpdate)
        assert(avatar.CanUpdateBaseTalent(0,1))
        assert(avatar.GetViewedBuildFreeTalentPoints() == 1 and avatar.GetViewedBuildFreeRubyPoints() == 0)
        assert(field().currentRank == 2 and field().nextRank == nil and not field().canUpdate)
        assert(not avatar.CanUpdateFieldTalent(0,0,0))
        avatar.StoreBaseTalent(0,0)
        avatar.StoreBaseTalent(0,1)
        avatar.StoreFieldTalent(0,0,0)
        avatar.ApplyStoredTalents()
        assert(base().currentRank == 2 and base().nextRank == nil and not base().canUpdate)
        assert(avatar.GetSpentTalentPoints() == spent + 2 and avatar.GetViewedBuildFreeTalentPoints() == 0)
        assert(avatar.GetBaseTalentInfo(0,1).currentRank == 0 and not avatar.CanUpdateBaseTalent(0,1))
        avatar.SetViewedBuild(1)
        assert(base().currentRank == 0 and avatar.GetViewedBuildFreeTalentPoints() == 2)
        avatar.SetViewedBuild(0)
        assert(base().currentRank == 2 and avatar.GetViewedBuildFreeTalentPoints() == 0)
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

} // namespace

QTEST_MAIN(TestEmuTalents)
#include "test_emu_talents.moc"
