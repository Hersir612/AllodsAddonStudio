// The emulator's Lua machine: the client's sandbox (no os/io/require/print),
// the "declare globals with Global()" rule, the runaway-script watchdog, error
// records with line numbers, and loading the game's bytecode dumps -- which
// are stock LuaJIT with a private version byte.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include <QDirIterator>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <lua.hpp>

#include "base/fs_util.h"
#include "emu/lua_vm.h"
#include "emu/script_loader.h"
#include "io/script_path.h"

using namespace aoui;
using emu::ChunkKind;
using emu::LuaVm;

namespace {

[[nodiscard]] std::span<const char> bytesOf(const std::string& s) {
    return {s.data(), s.size()};
}

// Compiles `source` in `vm` and returns its bytecode dump.
[[nodiscard]] std::vector<char> dumpOf(LuaVm& vm, const char* source) {
    lua_State* const L = vm.state();
    const int rc = luaL_loadstring(L, source);
    Q_ASSERT(rc == 0);
    std::vector<char> out;
    const auto writer = [](lua_State*, const void* p, std::size_t sz, void* ud) {
        auto* const sink = static_cast<std::vector<char>*>(ud);
        const std::span<const char> chunk{static_cast<const char*>(p), sz};
        sink->insert(sink->end(), chunk.begin(), chunk.end());
        return 0;
    };
    lua_dump(L, writer, &out);
    lua_pop(L, 1);
    return out;
}

class TestLuaVm : public QObject {
    Q_OBJECT

private slots:
    void sandboxOmitsForbiddenLibraries();
    void undeclaredGlobalsAreRejected();
    void runsLuaJitSyntaxBackport();
    void watchdogAbortsRunawayAndKeepsTheVmUsable();
    void reportsSyntaxErrorLine();
    void reportsRuntimeErrorWithTraceback();
    void doesNotBorrowAnotherChunksLine();
    void readsTheLocationLuaWroteAndNotOneInsideTheMessage();
    void loadsBytecodeWithAForeignVersionByte();
    void rejectsSourceDeclaredAsBytecode();
    void resolvesCompiledScriptForADeclaredSource();
    void loadsPublishedBytecodeCorpus();
};

void TestLuaVm::sandboxOmitsForbiddenLibraries() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    // Every name the client's sandbox withholds. An emulator that offered a
    // richer environment would green-light addons that die in the game.
    for (const char* const name : {"os", "io", "package", "debug", "require", "print",
                                   "dofile", "loadfile", "loadstring", "load", "module",
                                   "newproxy"}) {
        const std::string probe =
            std::string("if ") + name + " ~= nil then error('" + name + " leaked') end";
        const auto ran = (*vm)->run(bytesOf(probe), "probe");
        // The message is built either way, so it must not read the error of a
        // result that has a value: that is undefined, and a build with the
        // library's assertions on aborts on it.
        QVERIFY2(ran.has_value(), qPrintable(ran ? QString() : ran.error().message));
    }
    // The libraries it does provide, including LuaJIT's bit (addons use it).
    const std::string present =
        "assert(table and string and math and bit and coroutine and collectgarbage)";
    QVERIFY((*vm)->run(bytesOf(present), "probe").has_value());
}

void TestLuaVm::runsLuaJitSyntaxBackport() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    const std::string source = R"lua(
        assert((~0) == -1 and (7 & 3) == 3 and (2 | 4) == 6 and (7 ~ 3) == 4)
        assert((1 << 2) == 4 and (8 >> 2) == 2 and (-8 ~>> 2) == -2)
        assert(!(false || false) && (1 != 2))

        local missing = nil
        local selected = true ? false : true
        assert(missing?.field == nil)
        assert(selected == false and (false ?? true) == false)

        const LIMIT = 1_000
        local increment = value -> value + 1
        local total = 0
        for i = 1, 3 do
            if i == 2 then
                continue
            end
            total += increment(i)
        end
        assert(total == 6 and LIMIT == 1000)
    )lua";
    const auto ran = (*vm)->run(bytesOf(source), "syntax");
    QVERIFY2(ran.has_value(), qPrintable(ran ? QString() : ran.error().message));
}

void TestLuaVm::undeclaredGlobalsAreRejected() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());

    const auto bad = (*vm)->run(bytesOf(std::string("x = 1")), "chunk");
    QVERIFY(!bad.has_value());
    QVERIFY(bad.error().message.contains(QStringLiteral("undeclared global 'x'")));

    // Implicit global FUNCTIONS stay legal -- SampleCommon defines LogInfo that way.
    QVERIFY((*vm)->run(bytesOf(std::string("function f() return 1 end")), "chunk").has_value());

    // ...and a declared global becomes assignable.
    (*vm)->declareGlobal("x", [](lua_State* L) { lua_pushinteger(L, 0); });
    QVERIFY((*vm)->run(bytesOf(std::string("x = 2 assert(x == 2)")), "chunk").has_value());
}

void TestLuaVm::watchdogAbortsRunawayAndKeepsTheVmUsable() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    // Counted in VM instructions, not seconds, so the suite is deterministic.
    (*vm)->setWatchdog({.instructionBudget = 200000, .shouldAbort = {}});

    const auto spun = (*vm)->run(bytesOf(std::string("while true do end")), "runaway");
    QVERIFY(!spun.has_value());
    QVERIFY(spun.error().message.contains(QStringLiteral("aborted")));

    // The state survives the abort: the editor must not need a new VM.
    (*vm)->setWatchdog({});
    QVERIFY((*vm)->run(bytesOf(std::string("local a = 1 + 1")), "after").has_value());
}

void TestLuaVm::reportsSyntaxErrorLine() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    const auto broken =
        (*vm)->run(bytesOf(std::string("local a = 1\nlocal b = ((\n")), "/tmp/some/addon/Broken.lua");
    QVERIFY(!broken.has_value());
    QCOMPARE(broken.error().chunk, std::string("/tmp/some/addon/Broken.lua"));
    QCOMPARE(broken.error().line, 3);
    QVERIFY(!broken.error().message.isEmpty());
}

void TestLuaVm::reportsRuntimeErrorWithTraceback() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    const std::string src = "local function inner() error('boom') end\ninner()\n";
    const auto failed = (*vm)->run(bytesOf(src), "/addon/Script.lua");
    QVERIFY(!failed.has_value());
    QCOMPARE(failed.error().line, 1); // error() reports its own call site
    QVERIFY(failed.error().message.contains(QStringLiteral("boom")));
    QVERIFY(!failed.error().traceback.isEmpty());
}

// An error raised inside another chunk carries THAT chunk's line, and claiming
// it for the one being run points the editor at an unrelated line of the wrong
// file -- which is exactly what an addon sees when the client's shared scripts
// assert on its behalf ("WidgetCoreUserMods.lua:297: Assertion failed" while the
// chunk is the addon's Init.lua). No line is better than a wrong one; the
// traceback still says where it happened.
void TestLuaVm::doesNotBorrowAnotherChunksLine() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    // A helper chunk that raises with its own location, called from another.
    QVERIFY((*vm)->run(bytesOf("function helper() error('Assertion failed') end\n"),
                       "/addon/Helper.lua")
                .has_value());
    const auto failed = (*vm)->run(bytesOf("helper()\n"), "/addon/Caller.lua");
    QVERIFY(!failed.has_value());
    QCOMPARE(failed.error().chunk, std::string("/addon/Caller.lua"));
    QCOMPARE(failed.error().line, 0);
    // The location stays in the message, and the stack names the real culprit.
    QVERIFY(failed.error().message.contains(QStringLiteral("Helper.lua:1")));
    QVERIFY(failed.error().traceback.contains(QStringLiteral("Helper.lua")));
}

// A message can carry ":12:" of its own, and one published addon's does: the
// emulator answers ShipControlZ with "no child named '2:14:1' in 'Devices'",
// where 2:14:1 is a ship's side:device:slot. Reading the LAST such pattern took
// that for the location, so the chunk stopped matching, the line was lost, and
// the path LuaJIT had already CUT to LUA_IDSIZE stayed in the message -- which
// is how a fragment of one machine's absolute path reached a checked-in
// baseline. Lua's own format settles it: a location's colon is followed by a
// space.
void TestLuaVm::readsTheLocationLuaWroteAndNotOneInsideTheMessage() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    const std::string src = "local t = 1\nerror(\"no child named '2:14:1' in 'Devices'\")\n";
    const auto failed = (*vm)->run(bytesOf(src), "/addon/Ship.lua");
    QVERIFY(!failed.has_value());
    QCOMPARE(failed.error().line, 2);
    // The whole message, and nothing but it: no location left in front of it.
    QCOMPARE(failed.error().message, QStringLiteral("no child named '2:14:1' in 'Devices'"));
}

void TestLuaVm::loadsBytecodeWithAForeignVersionByte() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    QCOMPARE_NE((*vm)->bytecodeVersion(), 0);

    std::vector<char> dump = dumpOf(**vm, "function bytecodeRan() return 42 end");
    QVERIFY(emu::isBytecode(dump));
    QCOMPARE(emu::bytecodeVersionOf(dump).value(), (*vm)->bytecodeVersion());

    // Stamp the private version the game uses (LuaJIT reserves 0x80+ for
    // modified formats; Allods dumps carry 0xa1) and load it anyway.
    constexpr auto kAllodsDumpVersion = static_cast<char>(0xa1);
    dump.at(3) = kAllodsDumpVersion;
    QCOMPARE(emu::bytecodeVersionOf(dump).value(), std::uint8_t{0xa1});

    const auto ran = (*vm)->run(dump, "/addon/Compiled.luac");
    QVERIFY2(ran.has_value(), ran ? "" : qPrintable(ran.error().message));
    QVERIFY((*vm)->run(bytesOf(std::string("assert(bytecodeRan() == 42)")), "check").has_value());
}

void TestLuaVm::rejectsSourceDeclaredAsBytecode() {
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    const auto mislabelled =
        (*vm)->run(bytesOf(std::string("return 1")), "plain.lua", ChunkKind::Bytecode);
    QVERIFY(!mislabelled.has_value());
    QVERIFY(mislabelled.error().message.contains(QStringLiteral("bytecode")));
}

void TestLuaVm::resolvesCompiledScriptForADeclaredSource() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto root = io::toPath(dir.path());
    const auto declared = root / "Scripts" / "Only.lua";
    std::error_code ec;
    std::filesystem::create_directories(declared.parent_path(), ec);

    // Published addons list Foo.lua but ship only Foo.luac; the game substitutes.
    QFile compiled(io::toQString(root / "Scripts" / "Only.luac"));
    QVERIFY(compiled.open(QIODevice::WriteOnly));
    compiled.write("\x1bLJ\xa1\x0a", 5);
    compiled.close();

    const auto resolved = io::resolveScriptPath(declared);
    QVERIFY(resolved.has_value());
    QCOMPARE(resolved->filename().string(), std::string("Only.luac"));

    // A real source beside it wins: it carries the line numbers a dump lacks.
    QFile source(io::toQString(declared));
    QVERIFY(source.open(QIODevice::WriteOnly));
    source.write("return 1\n");
    source.close();
    QCOMPARE(io::resolveScriptPath(declared)->filename().string(), std::string("Only.lua"));
}

// Opt-in: the published bytecode addons are not part of the repository, so
// point AOUI_EMU_CORPUS at a directory holding some (e.g. UniverseMeter and
// Universe) to prove the version rewrite against real dumps rather than only
// against ones this VM produced itself.
void TestLuaVm::loadsPublishedBytecodeCorpus() {
    const QByteArray corpus = qgetenv("AOUI_EMU_CORPUS");
    if (corpus.isEmpty())
        QSKIP("set AOUI_EMU_CORPUS to a directory of published addons");

    // FollowSymlinks, because a corpus is usually assembled as a folder of
    // links to the addons rather than as a copy of them -- and without this the
    // walk found nothing at all under exactly that layout. The case already
    // demands `loaded > 0`, so the day it walks the wrong tree it says so.
    QDirIterator it(QString::fromLocal8Bit(corpus), {QStringLiteral("*.luac")}, QDir::Files,
                    QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
    const auto vm = LuaVm::create();
    QVERIFY(vm.has_value());
    int loaded = 0;
    int refused = 0;
    while (it.hasNext()) {
        const QString path = it.next();
        const auto bytes = emu::readScriptBytes(io::toPath(path));
        QVERIFY(bytes.has_value());
        const auto version = emu::bytecodeVersionOf(*bytes);
        QVERIFY(version.has_value());
        const auto compiled = (*vm)->compile(*bytes, path.toStdString(), emu::ChunkKind::Bytecode);
        if (*version == 0xa1) {
            QVERIFY2(compiled.has_value(),
                     qPrintable(path + QStringLiteral(": ") +
                                (compiled ? QString() : compiled.error().message)));
            ++loaded;
        } else {
            // Client-era dumps (LuaJIT 2.0, version 1) must be refused by name
            // rather than mangled into an unexplained load failure.
            QVERIFY(!compiled.has_value());
            QVERIFY2(compiled.error().message.contains(QStringLiteral("unsupported bytecode version")),
                     qPrintable(compiled.error().message));
            ++refused;
        }
    }
    qInfo() << "bytecode chunks: loaded" << loaded << "refused" << refused;
    QVERIFY2(loaded > 0, "no loadable .luac found under AOUI_EMU_CORPUS");
}

} // namespace

QTEST_MAIN(TestLuaVm)
#include "test_lua_vm.moc"
