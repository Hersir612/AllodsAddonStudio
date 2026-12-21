// How much of the documented API the emulator answers, and the ratchet that
// keeps the number from going backwards.
//
// The floor is per library rather than one total on purpose: a single number
// lets a change lose ten functions in one library while gaining eleven in
// another and still look like progress.

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QtTest/QtTest>

#include <lua.hpp>

#include "emu/api_coverage.h"
#include "emu/api_stubs.h"
#include "emu/host_common.h"
#include "emu/lua_vm.h"

using namespace aoui;
using emu::ApiState;

namespace {

// What each library answered when this ratchet was last raised. Raise an entry
// when a phase implements more of that library; never lower one to make a build
// pass -- a fall means something stopped answering, which is the whole point.
const std::map<QString, int>& coverageFloor() {
    static const std::map<QString, int> kFloor = {
#include "emu_coverage_floor.inc"
    };
    return kFloor;
}

class TestEmuCoverage : public QObject {
    Q_OBJECT

private slots:
    void everyDocumentedFunctionIsAccountedFor();
    void theThreeStatesAreToldApart();
    void noLibraryFallsBelowItsFloor();
    void unmeasuredClassesAreNamedNotCounted();
    void everyAnswerCarriesTheFieldsItsCardNames();
    void noNewAnswerIsTheSameAboutEverybody();
    void noHostFunctionIgnoresTheStateItIsGiven();
};

// Every documented library function appears exactly once, in exactly one state.
// If this fails, every other number here is measuring a subset without saying so.
void TestEmuCoverage::everyDocumentedFunctionIsAccountedFor() {
    const auto coverage = emu::measureCoverage();
    QVERIFY2(coverage.has_value(), qPrintable(coverage ? QString() : coverage.error()));

    int documented = 0;
    for (const std::string& name : emu::ApiNames::builtin().functions)
        if (name.find('.') != std::string::npos)
            ++documented;
    QCOMPARE(static_cast<int>(coverage->functions.size()), documented);
    QCOMPARE(coverage->count(ApiState::Real) + coverage->count(ApiState::Placeholder) +
                 coverage->count(ApiState::Stub),
             documented);
}

// The reason the counter has three states and not two. A shared no-op is
// installed, so it is not the wall's stub -- but it is not an implementation
// either, and a counter that called it one would reward replacing 1300 stubs
// with 1300 no-ops.
void TestEmuCoverage::theThreeStatesAreToldApart() {
    const auto coverage = emu::measureCoverage();
    QVERIFY2(coverage.has_value(), qPrintable(coverage ? QString() : coverage.error()));

    const auto stateOf = [&](const QString& name) -> std::optional<ApiState> {
        for (const emu::ApiEntry& entry : coverage->functions)
            if (entry.qualified == name)
                return entry.state;
        return std::nullopt;
    };

    // Implemented against the fixture roster.
    QCOMPARE(stateOf(QStringLiteral("avatar.GetId")), ApiState::Real);
    // The 18.0 cards disagree on this result type. Record the gap until a
    // client probe resolves it and exercise the stub state on that entry.
    QCOMPARE(stateOf(QStringLiteral("itemLib.GetCategorySysName")), ApiState::Stub);
    QCOMPARE(coverage->count(ApiState::Stub), 1);
    const auto methodStateOf = [&](const QString& name) -> std::optional<ApiState> {
        for (const emu::ApiEntry& entry : coverage->methods)
            if (entry.qualified == name)
                return entry.state;
        return std::nullopt;
    };
    QCOMPARE(coverage->methodCount(ApiState::Stub), 0);
    QCOMPARE_EQ(methodStateOf(QStringLiteral("WidgetSafe:GetDebugInfo")), ApiState::Real);

    // The middle state, proved BY CONSTRUCTION rather than by example.
    //
    // Naming a function that "will stay empty" has now been wrong three times,
    // which is the lesson rather than the nuisance: options.GetPageIds until the
    // run grew a settings screen, then common.CreateValuedObject "because the
    // emulator has no such TYPE" until it grew the type, then common.CreateSound
    // "because there is no audio device" -- and it turned out an addon never
    // observes the device, only the client-side bookkeeping around it
    // (sound_2d.h). Every example was a bet that some part of the client would
    // stay unmodelled, and the milestone is exactly the business of winning
    // those bets back.
    //
    // So the case asks the question the counter actually answers: is a shared
    // no-op told apart from an implementation? Both values are here by address,
    // so this stays true at 100% real, when no documented function is a
    // placeholder any more and no example could exist at all.
    const auto vm = emu::LuaVm::create();
    QVERIFY(vm.has_value());
    lua_State* const L = (*vm)->state();
    for (const lua_CFunction shared : {emu::answerNothing, emu::answerEmptyTable}) {
        lua_pushcfunction(L, shared);
        QVERIFY(emu::isPlaceholder(L, -1));
        QVERIFY(!emu::isUnimplementedStub(L, -1));
        lua_pop(L, 1);
    }
    // The wall's own closure is the third state, and it is told apart from both
    // of the others -- which is what makes a name that nothing implements
    // countable even now that no name is in that position.
    emu::pushUnimplementedStub(L, QStringLiteral("nothing.AtAll"));
    QVERIFY(emu::isUnimplementedStub(L, -1));
    QVERIFY(!emu::isPlaceholder(L, -1));
    lua_pop(L, 1);
    // Any other address is an implementation as far as the counter is
    // concerned, and that is the property the whole scheme rests on: a host
    // function gets its own address, so a table of {name, offset} bindings run
    // through ONE shared reader would have scored as one placeholder repeated.
    lua_pushcfunction(L, [](lua_State*) { return 0; });
    QVERIFY(!emu::isPlaceholder(L, -1));
    QVERIFY(!emu::isUnimplementedStub(L, -1));
    lua_pop(L, 1);

    // And whenever the measurement does report placeholders, they are library
    // functions that exist -- not a state the counter invented for itself.
    for (const emu::ApiEntry& entry : coverage->functions)
        if (entry.state == ApiState::Placeholder)
            QVERIFY(entry.qualified.contains(QLatin1Char('.')));
}

void TestEmuCoverage::noLibraryFallsBelowItsFloor() {
    const auto coverage = emu::measureCoverage();
    QVERIFY2(coverage.has_value(), qPrintable(coverage ? QString() : coverage.error()));

    const std::map<QString, emu::ApiTally> rows = coverage->byLibrary();
    for (const auto& [library, floor] : coverageFloor()) {
        const auto at = rows.find(library);
        const int real = at == rows.end() ? 0 : at->second.real;
        QVERIFY2(real >= floor,
                 qPrintable(QStringLiteral("%1 answers %2 of the documented API for real, "
                                           "and used to answer %3")
                                .arg(library)
                                .arg(real)
                                .arg(floor)));
    }
}

// A class whose methods could not be reached must be named, not silently
// dropped: a coverage number that skipped a class would overstate itself.
void TestEmuCoverage::unmeasuredClassesAreNamedNotCounted() {
    const auto coverage = emu::measureCoverage();
    QVERIFY2(coverage.has_value(), qPrintable(coverage ? QString() : coverage.error()));

    int measured = 0;
    for (const std::string& name : emu::ApiNames::builtin().methods) {
        const std::size_t at = name.find(':');
        if (at == std::string::npos)
            continue;
        const QString className = QString::fromStdString(name.substr(0, at));
        if (!coverage->unmeasuredClasses.contains(className))
            ++measured;
    }
    QCOMPARE(static_cast<int>(coverage->methods.size()), measured);
    // Widgets are reachable; if this ever reads zero the synthetic graph stopped
    // being pushed into Lua and the method half of the count means nothing.
    QCOMPARE_GT(coverage->methodCount(ApiState::Real), 0);

    // And nothing is unmeasured any more. This list held nine classes and 45
    // methods -- the WString, the ValuedText, the wrapped object, the sound and
    // the four resource groups -- for want of an instance to ask; the walk now
    // asks the library for one of each, the way an addon would. An entry
    // reappearing here means some class stopped being handed out at all, which
    // is a REGRESSION dressed as a smaller denominator: the methods of an
    // unmeasured class are silently dropped from the count rather than failing.
    QCOMPARE(coverage->unmeasuredClasses.join(QLatin1Char(',')), QString());
    // Every one of those 45 is a method of a class that is not a widget, so the
    // denominator has to have grown by exactly that much.
    QCOMPARE_GE(coverage->methods.size(), 229);
}

// "Real" is not "correct". This is the half of the milestone that a coverage
// number cannot express: a function can be implemented, be counted, and still
// drop fields its own documentation promises. unit.GetSex did exactly that for
// the life of the project -- it answered one of three fields, and the card's own
// example concatenated the two it was missing.
//
// The audit only reaches no-argument functions, so a clean result here is not a
// clean bill of health for all 1532; it is a floor that cannot fall. The domain
// suites check the rest by hand.
void TestEmuCoverage::everyAnswerCarriesTheFieldsItsCardNames() {
    const auto audit = emu::auditShapes();
    QVERIFY2(audit.has_value(), qPrintable(audit ? QString() : audit.error()));

    QStringList complaints;
    for (const emu::ShapeFinding& finding : audit->findings)
        complaints << QStringLiteral("%1 does not answer %2")
                          .arg(finding.qualified, finding.missing.join(QLatin1String(", ")));
    QCOMPARE(complaints.join(QLatin1String("; ")), QString());
    // The audit has to be looking at something. If a refactor ever stopped it
    // finding callable functions, it would pass by checking nothing at all --
    // which is the failure mode every "no findings" gate has.
    QVERIFY2(audit->checked > 0, "the shape audit checked nothing");
}

// The other half of "Real is not correct", and the one the coverage counter is
// structurally blind to: a hard-coded `return false` has an address like any
// implementation, so it scores as Real. Asking the same question about every
// creature the world holds is what tells an answer from a constant.
//
// A RATCHET rather than a demand for zero, because a constant answer is not
// automatically a defect: nobody in this fixture is AFK, and a world with one
// guild answers one guild's name. What must not happen is a NEW one appearing
// unremarked -- that is a function that stopped looking at its subject, or a
// fixture that stopped distinguishing its creatures. Re-record deliberately:
//   aas --api-coverage --constant --floor > tests/emu_constant_answers.inc
//
// It holds in BOTH directions. A recorded name that stopped being a finding is
// progress -- and progress recorded nowhere is progress that can quietly come
// undone. The stale entry fails until the list is re-recorded, the same
// commit-that-says-why discipline the corpus baseline runs on.
void TestEmuCoverage::noNewAnswerIsTheSameAboutEverybody() {
    const auto audit = emu::auditConstants();
    QVERIFY2(audit.has_value(), qPrintable(audit ? QString() : audit.error()));
    QVERIFY2(audit->twoSubjects, "the probe world holds no second creature to ask about");
    QVERIFY2(audit->worldHeldStill, "the world moved while it was being asked");
    // The same failure mode every "no findings" gate has: a refactor that stops
    // the probe calling anything would pass by measuring nothing.
    QVERIFY2(audit->checked > 0, "the constant probe asked nothing");

    static const QStringList kRecorded{
#include "emu_constant_answers.inc"
    };
    QStringList current;
    for (const emu::ConstantFinding& finding : audit->findings)
        current << finding.qualified;
    QStringList fresh;
    for (const emu::ConstantFinding& finding : audit->findings)
        if (!kRecorded.contains(finding.qualified))
            fresh << QStringLiteral("%1 (%2)").arg(finding.qualified, finding.answer);
    QCOMPARE(fresh.join(QLatin1String("; ")), QString());
    QStringList cured;
    for (const QString& name : kRecorded)
        if (!current.contains(name))
            cured << name;
    QVERIFY2(cured.isEmpty(),
             qPrintable(QStringLiteral("no longer constant (good) -- re-record the list: %1")
                            .arg(cured.join(QLatin1String("; ")))));

    // The judged subset: every exempt row says WHY its constant answer is
    // right, and a reason for an answer that is no longer constant is an
    // obsolete judgement -- the row fails until somebody removes it, the same
    // way an expired canary is retargeted rather than deleted quietly.
    static const std::vector<std::pair<QString, QString>> kExempt{
#include "emu_constant_exempt.inc"
    };
    QStringList stale;
    for (const auto& [name, reason] : kExempt)
        if (!current.contains(name))
            stale << name;
    QCOMPARE(stale.join(QLatin1String("; ")), QString());
}

// A host function that cannot NAME its lua_State cannot read an argument, push
// an answer or say a word: it is a no-op by construction, and the counter,
// which judges by address, calls it real. Four did -- the cursor, the
// screenshot, quitting, the extra frame -- and "1544 real" counted them.
//
// The rule, held structurally: no C function in the emulator takes an unnamed
// lua_State*, except the one shared placeholder the counter knows by address.
// It cannot see a no-op that names the state and still ignores it; review holds
// that one.
void TestEmuCoverage::noHostFunctionIgnoresTheStateItIsGiven() {
    const QDir dir(QStringLiteral(AOUI_EMU_SOURCE_DIR));
    QVERIFY2(dir.exists(), AOUI_EMU_SOURCE_DIR);
    static const QRegularExpression kUnnamed(
        QStringLiteral(R"(\bint\s+(\w+)\s*\(\s*lua_State\s*\*\s*(?:/\*[^*]*\*/\s*)?\))"));
    QStringList found;
    int scanned = 0;
    for (const QFileInfo& file :
         dir.entryInfoList({QStringLiteral("*.cpp"), QStringLiteral("*.h")}, QDir::Files)) {
        QFile source(file.absoluteFilePath());
        QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(file.absoluteFilePath()));
        ++scanned;
        const QString text = QString::fromUtf8(source.readAll());
        for (const QRegularExpressionMatch& match : kUnnamed.globalMatch(text))
            if (match.captured(1) != u"answerNothing")
                found << file.fileName() + u':' + match.captured(1);
    }
    // A guard that scanned nothing passes by measuring nothing.
    QVERIFY2(scanned > 100, qPrintable(QStringLiteral("scanned %1 file(s)").arg(scanned)));
    QCOMPARE(found.join(QLatin1String(", ")), QString());
}

} // namespace

QTEST_MAIN(TestEmuCoverage)
#include "test_emu_coverage.moc"
