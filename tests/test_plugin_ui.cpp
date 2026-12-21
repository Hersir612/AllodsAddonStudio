// The declarative panel: a table becomes widgets, an unknown widget name is
// refused with the path to it, the setters reach what they name, and a table
// that holds itself is refused rather than built forever.

#include <expected>
#include <memory>
#include <utility>

#include <QCheckBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest/QtTest>
#include <lua.hpp>

#include "app/PluginDock.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_spec.h"

using namespace aoui::app;
namespace plug = aoui::plugin;

namespace {

// A host with a state to build tables in. The plugin's folder has to exist
// because the host installs a `require` confined to it.
[[nodiscard]] std::unique_ptr<plug::PluginHost> hostIn(const QString& dir) {
    plug::PluginSpec spec;
    spec.id = QStringLiteral("ui");
    spec.name = QStringLiteral("ui");
    spec.version = QStringLiteral("1.0");
    spec.dir = dir;
    spec.file = QDir(dir).absoluteFilePath(QStringLiteral("ui.lua"));
    auto host = plug::PluginHost::create(std::move(spec));
    return host.has_value() ? std::move(*host) : nullptr;
}

// Evaluates `source` (which must return a table) and leaves it on the stack.
[[nodiscard]] bool pushTable(lua_State* state, const char* source) {
    return luaL_loadstring(state, source) == 0 && lua_pcall(state, 0, 1, 0) == 0 &&
           lua_type(state, -1) == LUA_TTABLE;
}

class TestPluginUi : public QObject {
    Q_OBJECT

private slots:
    void aTableBecomesWidgets();
    void anUnknownWidgetIsRefusedWithItsPath();
    void aTableThatHoldsItselfIsRefused();
    void theSettersReachWhatTheyName();
};

void TestPluginUi::aTableBecomesWidgets() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::unique_ptr<plug::PluginHost> host = hostIn(dir.path());
    QVERIFY(host != nullptr);

    PluginDock panel(*host);
    lua_State* const state = host->state();
    QVERIFY(pushTable(state, "return { \"Column\","
                             "  { \"Label\", id = \"title\", text = \"Widgets\" },"
                             "  { \"Row\", { \"Button\", id = \"go\", text = \"Go\" },"
                             "            { \"Stretch\" } },"
                             "  { \"CheckBox\", id = \"mark\", text = \"Mark\", checked = true },"
                             "  { \"LineEdit\", id = \"name\", text = \"Panel\" },"
                             "  { \"Table\", id = \"rows\", headers = { \"A\", \"B\" },"
                             "            rows = { { \"1\", \"one\" }, { \"2\", \"two\" } } },"
                             "}"));
    QVERIFY(panel.build(state, -1).has_value());
    lua_pop(state, 1);

    const auto* title = panel.findChild<QLabel*>();
    QVERIFY(title != nullptr);
    QCOMPARE(title->text(), QStringLiteral("Widgets"));
    QVERIFY(panel.findChild<QPushButton*>() != nullptr);
    QCOMPARE(panel.valueOf(QStringLiteral("mark")).toBool(), true);
    QCOMPARE(panel.valueOf(QStringLiteral("name")).toString(), QStringLiteral("Panel"));

    const auto* rows = panel.findChild<QTreeWidget*>();
    QVERIFY(rows != nullptr);
    QCOMPARE(rows->columnCount(), 2);
    QCOMPARE(rows->topLevelItemCount(), 2);
    QCOMPARE(rows->topLevelItem(1)->text(1), QStringLiteral("two"));

    // Something nobody named answers with nothing rather than with a guess.
    QVERIFY(!panel.valueOf(QStringLiteral("nosuch")).isValid());
}

void TestPluginUi::anUnknownWidgetIsRefusedWithItsPath() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::unique_ptr<plug::PluginHost> host = hostIn(dir.path());
    QVERIFY(host != nullptr);

    PluginDock panel(*host);
    lua_State* const state = host->state();
    QVERIFY(pushTable(state, "return { \"Column\","
                             "  { \"Label\", text = \"fine\" },"
                             "  { \"Nonesuch\" },"
                             "}"));
    const std::expected<void, QString> built = panel.build(state, -1);
    lua_pop(state, 1);
    QVERIFY(!built.has_value());
    // The path, because that is what the author typed.
    QVERIFY(built.error().contains(QStringLiteral("layout[3]")));
    QVERIFY(built.error().contains(QStringLiteral("Nonesuch")));
    // Nothing was built: half a panel is harder to fix than none.
    QVERIFY(panel.findChild<QLabel*>() == nullptr);

    // Two elements with one id is the same kind of mistake and gets the same
    // kind of answer.
    PluginDock twice(*host);
    QVERIFY(pushTable(state, "return { \"Column\","
                             "  { \"Label\", id = \"same\" },"
                             "  { \"Label\", id = \"same\" },"
                             "}"));
    const std::expected<void, QString> clash = twice.build(state, -1);
    lua_pop(state, 1);
    QVERIFY(!clash.has_value());
    QVERIFY(clash.error().contains(QStringLiteral("same")));
}

void TestPluginUi::aTableThatHoldsItselfIsRefused() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::unique_ptr<plug::PluginHost> host = hostIn(dir.path());
    QVERIFY(host != nullptr);

    PluginDock panel(*host);
    lua_State* const state = host->state();
    // A row whose child is the row: without a depth limit this is a walk that
    // never ends, which is the failure a limit exists to prevent.
    QVERIFY(pushTable(state, "local t = { \"Row\" }\n"
                             "t[2] = t\n"
                             "return t"));
    const std::expected<void, QString> built = panel.build(state, -1);
    lua_pop(state, 1);
    QVERIFY(!built.has_value());
    QVERIFY(built.error().contains(QStringLiteral("too deep")));
}

void TestPluginUi::theSettersReachWhatTheyName() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::unique_ptr<plug::PluginHost> host = hostIn(dir.path());
    QVERIFY(host != nullptr);

    PluginDock panel(*host);
    lua_State* const state = host->state();
    QVERIFY(pushTable(state, "return { \"Column\","
                             "  { \"Label\", id = \"line\", text = \"before\" },"
                             "  { \"Table\", id = \"rows\", headers = { \"A\" } },"
                             "}"));
    QVERIFY(panel.build(state, -1).has_value());
    lua_pop(state, 1);

    QVERIFY(pushTable(state, "return { text = \"after\" }"));
    QVERIFY(panel.apply(QStringLiteral("line"), state, lua_gettop(state)).has_value());
    // An element nobody has is a refusal, not a silent no-op.
    QVERIFY(!panel.apply(QStringLiteral("nosuch"), state, lua_gettop(state)).has_value());
    lua_pop(state, 1);
    QCOMPARE(panel.valueOf(QStringLiteral("line")).toString(), QStringLiteral("after"));

    QVERIFY(pushTable(state, "return { rows = { { \"x\" }, { \"y\" }, { \"z\" } } }"));
    QVERIFY(panel.apply(QStringLiteral("rows"), state, lua_gettop(state)).has_value());
    lua_pop(state, 1);
    const auto* rows = panel.findChild<QTreeWidget*>();
    QVERIFY(rows != nullptr);
    QCOMPARE(rows->topLevelItemCount(), 3);
}

} // namespace

QTEST_MAIN(TestPluginUi)
#include "test_plugin_ui.moc"
