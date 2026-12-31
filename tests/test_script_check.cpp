// The Lua widget-name cross-check: literal GetChild* names are scanned out of
// real script text (comments/strings/dynamic names skipped) and validated
// against the widget graph plus script-assigned SetName names.

#include <cstddef>
#include <filesystem>
#include <memory>
#include <vector>

#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/script_check.h"
#include "io/lua_analysis.h"
#include "model/ref.h"
#include "model/widget.h"
#include "model/widget_types.h"

using namespace aoui;
using app::script::NameUse;

namespace {

class TestScriptCheck : public QObject {
    Q_OBJECT

private slots:
    void protectedCalls();
    void profiles();
    void widgetWrappers();
    void scansLiteralUses();
    void skipsCommentsStringsAndDynamic();
    void collectsAssignedAndGraphNames();
    void stockMainChildRequiresTheRightReceiver();
    void stockMainAliasCanBeRebound();
    void engineScrollbarRequiresAResolvedSlot();
    void crossChecksScriptsOnDisk();
};

void TestScriptCheck::protectedCalls() {
    const auto source = QStringLiteral(R"lua(
--[==[ pcall(f) ]==]
local text = [=[xpcall(f)]=]
local a, b = pcall, _G["xpcall"]
_G.pcall(f)
xpcall(f, handler) -- luacheck: ignore 113
do
  local function pcall() end
  pcall()
  local xpcall = function() end
  xpcall()
end
function func(pcall, xpcall) pcall() xpcall() end
local o = {pcall = f}
o:pcall()
o.xpcall()
local pcall = pcall
pcall()
_G.pcall()
function xpcall() end
xpcall()
)lua");
    const auto errors = io::lua::violations(source, {});
    QCOMPARE(errors.size(), std::size_t(6));
    QCOMPARE(errors.at(1).text, u"xpcall");
    QCOMPARE(errors.at(1).line, 4);
    QCOMPARE(errors.at(4).line, 17);
    for (const auto& error : errors)
        QCOMPARE(QStringView(source).sliced(error.offset, error.text.size()), error.text);
}

void TestScriptCheck::profiles() {
    const QByteArray bom("\xEF\xBB\xBF");
    const auto stripped = io::lua::releaseSource(bom + "--@debug\nlog()\n--@end\nkeep()");
    QVERIFY(stripped);
    QCOMPARE(*stripped, bom + "\n\n\nkeep()");
    const QTemporaryDir dir;
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("docs")));
    QFile lint(dir.filePath(QStringLiteral(".allods-lint")));
    QVERIFY(lint.open(QIODevice::WriteOnly));
    lint.write("probe try/ # in client\ntests tests/\nexclude vendor/\nluals-skip src/\n");
    lint.close();
    QFile docs(dir.filePath(QStringLiteral("docs/lua-exceptions.md")));
    QVERIFY(docs.open(QIODevice::WriteOnly));
    docs.write("## 1. saved\nE.1\n## 2. different\nE.2\n");
    docs.close();
    const auto root = std::filesystem::path(dir.path().toStdString());
    for (const auto* path : {"try/a.lua", "tests/a.lua", "vendor/a.lua"})
        QVERIFY(!io::lua::policyFor(root / path).game);
    const auto source =
        QStringLiteral("pcall(f) -- luacheck: read globals pcall (docs/lua-exceptions.md#1; note)\n"
                       "pcall(f) -- luacheck: read globals pcall (docs/lua-exceptions.md#2)\n"
                       "xpcall(f) -- luacheck: read globals pcall (docs/lua-exceptions.md#1)\n"
                       "pcall(f) -- luacheck: read globals pcall (docs/lua-exceptions.md#3)\n");
    const auto policy = io::lua::policyFor(root / "src/example.lua", source);
    QCOMPARE(io::lua::violations(source, policy).size(), std::size_t(3));
    const auto release = io::lua::releaseSource(
        "a='--@debug'\r\n--@debug\r\nlog()\r\n--@end\r\nf() --@debug\r\nok()");
    QVERIFY(release);
    QCOMPARE(*release, QByteArray("a='--@debug'\r\n\r\n\r\n\r\n\r\nok()"));
    QVERIFY(!io::lua::releaseSource("--@debug\nprint(1)"));
    QVERIFY(!io::lua::releaseSource("--@end"));
}

void TestScriptCheck::widgetWrappers() {
    const auto uses = app::script::scanWidgetNameUses(QStringLiteral(
        "local x = NS.W('Root')\nfor i=1,3 do Child(get(a,b), 'Row' .. i .. 'Icon') end\n"
        "W('Join' .. 'ed')\nW('Unresolved' .. i)"));
    QCOMPARE(uses.size(), std::size_t(5));
    QCOMPARE(uses.at(1).name, QStringLiteral("Row1Icon"));
    QCOMPARE(uses.at(3).name, QStringLiteral("Row3Icon"));
    QCOMPARE(uses.at(4).name, QStringLiteral("Joined"));
}

void TestScriptCheck::scansLiteralUses() {
    const QString lua = QStringLiteral(
        "local a = parent:GetChildChecked( \"BardBuffSlot\", false )\n"
        "local b = a:GetChildByName('Icon')\n"
        "local c = a:GetChildUnchecked(\n    \"Deep\", true )\n");
    const std::vector<NameUse> uses = app::script::scanWidgetNameUses(lua);
    QCOMPARE(uses.size(), std::size_t(3));
    QCOMPARE(uses.at(0).name, QStringLiteral("BardBuffSlot"));
    QCOMPARE(uses.at(0).function, QStringLiteral("GetChildChecked"));
    QCOMPARE(uses.at(0).line, 1);
    QCOMPARE(uses.at(1).name, QStringLiteral("Icon"));
    QCOMPARE(uses.at(1).line, 2);
    QCOMPARE(uses.at(2).name, QStringLiteral("Deep"));
    QCOMPARE(uses.at(2).line, 4); // the literal sits on the call's second line
    // Offsets point exactly at the literal text.
    QCOMPARE(QStringView(lua).sliced(uses.at(0).offset, uses.at(0).length).toString(),
             QStringLiteral("BardBuffSlot"));
}

void TestScriptCheck::skipsCommentsStringsAndDynamic() {
    const QString lua = QStringLiteral(
        "-- x:GetChildChecked(\"InLineComment\", false)\n"
        "--[[ x:GetChildChecked(\"InBlockComment\") ]]\n"
        "--[==[ x:GetChildChecked(\"InLevelComment\") ]==]\n"
        "log(\"GetChildChecked(\\\"InString\\\")\")\n"
        "local s = [[ GetChildChecked(\"InLongString\") ]]\n"
        "x:GetChildChecked( widgetName, false )\n"     // variable: dynamic
        "x:GetChildChecked(\"Prefix\" .. i, false)\n"  // concatenation: dynamic
        "y:myGetChildChecked(\"NotTheApi\")\n"         // word boundary
        "z:GetChildChecked(\"Real\", false)\n");
    const std::vector<NameUse> uses = app::script::scanWidgetNameUses(lua);
    QCOMPARE(uses.size(), std::size_t(1));
    QCOMPARE(uses.at(0).name, QStringLiteral("Real"));
    QCOMPARE(uses.at(0).line, 9);
}

void TestScriptCheck::collectsAssignedAndGraphNames() {
    QCOMPARE(app::script::scanAssignedNames(
                 QStringLiteral("clone:SetName( \"BardBuffSlot_1\" )")),
             QSet<QString>{QStringLiteral("BardBuffSlot_1")});

    model::WidgetPanel root;
    root.Name = "Root";
    auto child = std::make_unique<model::WidgetButton>();
    child->Name = "Child";
    model::Ref<model::Widget> ref;
    ref.target = child.get();
    root.Children.push_back(ref);
    const QSet<QString> names = app::script::collectWidgetNames(&root);
    QVERIFY(names.contains(QStringLiteral("Root")));
    QVERIFY(names.contains(QStringLiteral("Child")));
}

void TestScriptCheck::stockMainChildRequiresTheRightReceiver() {
    const auto source = QStringLiteral(
        "common.GetAddonMainForm('Main'):GetChildChecked('MainScreenControl3D')\n"
        "local main = common.GetAddonMainForm and common.GetAddonMainForm(\"Main\") or nil\n"
        "if main then main:GetChildUnchecked('MainScreenControl3D', false) end\n"
        "own:GetChildUnchecked('MainScreenControl3D')\n"
        "common.GetAddonMainForm('Other'):GetChildChecked('MainScreenControl3D')\n"
        "local form = common.GetAddonMainForm('Main')\n"
        "form:GetChildUnchecked('MainScreenControl3X')\n"
        "form = anotherForm\n"
        "form:GetChildUnchecked('MainScreenControl3D')\n"
        "-- local fake = common.GetAddonMainForm('Main')\n"
        "fake:GetChildUnchecked('MainScreenControl3D')\n");
    QCOMPARE(app::script::scanWidgetNameUses(source).size(), std::size_t(7));
    const auto unknown = app::script::unknownWidgetNameUses(source, {});
    QCOMPARE(unknown.size(), std::size_t(5));
    QCOMPARE(unknown.at(0).line, 4);
    QCOMPARE(unknown.at(1).line, 5);
    QCOMPARE(unknown.at(2).line, 7);
    QCOMPARE(unknown.at(2).name, QStringLiteral("MainScreenControl3X"));
    QCOMPARE(unknown.at(3).line, 9);
    QCOMPARE(unknown.at(4).line, 11);
}

void TestScriptCheck::stockMainAliasCanBeRebound() {
    const auto check = [](QStringView code) {
        const auto source = QStringLiteral("local m = common.GetAddonMainForm('Main')\n") + code +
                            QStringLiteral("\nm:GetChildUnchecked('MainScreenControl3D')");
        return app::script::unknownWidgetNameUses(source, {});
    };
    for (const auto* write :
         {u"m, dummy = own, other", u"dummy, m, o = x, y, z", u"dummy, m = x, y", u"local x, m",
          u"local x, m, z", u"m, o[f(i)] = own, other", u"local m = other"})
        QCOMPARE(check(write).size(), std::size_t(1));
    QVERIFY(check(u"log(m, f(value))").empty());
    QVERIFY(check(u"own.m = other").empty());
    QVERIFY(check(u"local x, y = m, other").empty());
}

void TestScriptCheck::engineScrollbarRequiresAResolvedSlot() {
    model::WidgetGlideScrollBar bar;
    bar.Name = "VisBar";
    model::WidgetScrollableContainer list;
    list.scrollBar.href = "VisBar.xdb";
    const auto source = QStringLiteral("c:GetChildUnchecked('__ScrollBar', false)\n"
                                       "c:GetChildUnchecked('__ScrollBra', false)\n");
    const auto diagnostics = [&] {
        return app::script::unknownWidgetNameUses(
            source, app::script::collectWidgetNames(&list, app::script::WidgetNames::WithAliases));
    };
    QCOMPARE(diagnostics().size(), std::size_t(2));
    list.scrollBar.target = &bar;
    const auto declared = app::script::collectWidgetNames(&list);
    QVERIFY(declared.contains(QStringLiteral("VisBar")));
    QVERIFY(!declared.contains(QStringLiteral("__ScrollBar")));
    const auto unknown = diagnostics();
    QCOMPARE(unknown.size(), std::size_t(1));
    QCOMPARE(unknown.at(0).line, 2);
    QCOMPARE(unknown.at(0).name, QStringLiteral("__ScrollBra"));
}

void TestScriptCheck::crossChecksScriptsOnDisk() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto write = [&](const QString& rel, const QByteArray& body) {
        QFile f(dir.filePath(rel));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(body);
    };
    write(QStringLiteral("a.lua"),
          "local w = m:GetChildChecked(\"Child\", false)\n"      // exists in the graph
          "local x = m:GetChildChecked(\"Runtime_1\", false)\n"  // SetName'd in b.lua
          "local y = m:GetChildChecked(\"Missing\", false)\n");  // nowhere -> flagged
    write(QStringLiteral("b.lua"), "clone:SetName(\"Runtime_1\")\n");

    model::WidgetPanel root;
    root.Name = "Child";
    const auto unknown = app::script::unknownNamesInScripts(
        &root, std::filesystem::path(dir.path().toStdString()));
    QCOMPARE(unknown.size(), std::size_t(1));
    QCOMPARE(unknown.at(0).use.name, QStringLiteral("Missing"));
    QCOMPARE(unknown.at(0).use.line, 3);
}

} // namespace

QTEST_MAIN(TestScriptCheck)
#include "test_script_check.moc"
