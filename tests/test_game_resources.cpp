#include <QtTest>

#include <filesystem>
#include <system_error>

#include <QFile>
#include <QString>

#include "io/game_resources.h"

using namespace aoui;
namespace fs = std::filesystem;

namespace {

fs::path freshDir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    return dir;
}

void writeFile(const fs::path& path, const char* body) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    QFile f{QString::fromStdString(path.string())};
    if (f.open(QIODevice::WriteOnly))
        f.write(body);
}

} // namespace

// Turning an in-game href into a file: the two layouts people actually have,
// and the refusals that keep untrusted input from walking out of the root.
namespace {

class TestGameResources : public QObject {
    Q_OBJECT
private slots:
    void gameDataLayout();
    void samplePackageLayout();
    void caseInsensitiveComponents();
    void windowsSeparators();
    void refusesToEscapeTheRoot();
    void refusesNonIngameHref();
    void missingFileIsNotFound();
    void autoDetectFindsBothLayouts();
    void commonScriptsFollowTheRoot();
};

// <root>/Mods/... -- a game install, or a dump of its data folder.
void TestGameResources::gameDataLayout() {
    const fs::path root = freshDir("aoui_gr_game");
    const fs::path file = root / "Mods" / "SampleCommon" / "Elements" / "Corks" /
                          "EmptyScalingLayer.(WidgetLayerSimpleTexture).xdb";
    writeFile(file, "<WidgetLayerSimpleTexture />");

    const io::GameResources resources{root};
    const auto resolved = resources.resolve(
        "/Mods/SampleCommon/Elements/Corks/EmptyScalingLayer.(WidgetLayerSimpleTexture).xdb");
    QVERIFY(resolved.has_value());
    QCOMPARE(fs::canonical(*resolved), fs::canonical(file));

    fs::remove_all(root);
}

// <root>/SampleCommon/... -- the official sample package, which is the content
// of the game's Mods folder and is what an addon author usually has unpacked.
void TestGameResources::samplePackageLayout() {
    const fs::path root = freshDir("aoui_gr_samples");
    const fs::path file = root / "SampleCommon" / "Button" / "ButtonRegular.Prototype.(WidgetButton).xdb";
    writeFile(file, "<WidgetButton />");

    const io::GameResources resources{root};
    const auto resolved =
        resources.resolve("/Mods/SampleCommon/Button/ButtonRegular.Prototype.(WidgetButton).xdb");
    QVERIFY(resolved.has_value());
    QCOMPARE(fs::canonical(*resolved), fs::canonical(file));

    fs::remove_all(root);
}

// Hrefs are authored on Windows and disagree in case with the files on disk.
void TestGameResources::caseInsensitiveComponents() {
    const fs::path root = freshDir("aoui_gr_case");
    writeFile(root / "Mods" / "SampleCommon" / "Elements" / "Cork.(Widget).xdb", "<Widget />");

    const io::GameResources resources{root};
    QVERIFY(resources.resolve("/mods/samplecommon/elements/cork.(Widget).xdb").has_value());

    fs::remove_all(root);
}

void TestGameResources::windowsSeparators() {
    const fs::path root = freshDir("aoui_gr_sep");
    writeFile(root / "Mods" / "SampleCommon" / "A.(Widget).xdb", "<Widget />");

    const io::GameResources resources{root};
    QVERIFY(resources.resolve("/Mods\\SampleCommon\\A.(Widget).xdb").has_value());

    fs::remove_all(root);
}

// An href comes out of a file the editor did not write: ".." is refused, not
// followed, however it is spelled.
void TestGameResources::refusesToEscapeTheRoot() {
    const fs::path root = freshDir("aoui_gr_escape");
    writeFile(root / "Mods" / "keep.txt", "x");
    writeFile(root.parent_path() / "aoui_gr_escape_outside.txt", "secret");

    const io::GameResources resources{root};
    for (const char* href :
         {"/../aoui_gr_escape_outside.txt", "/Mods/../../aoui_gr_escape_outside.txt",
          R"(/Mods\..\..\aoui_gr_escape_outside.txt)", "/", "/.."}) {
        const auto resolved = resources.resolve(href);
        QVERIFY2(!resolved.has_value(), href);
        QCOMPARE(resolved.error(), io::GameResources::Error::Escapes);
    }

    fs::remove_all(root);
}

void TestGameResources::refusesNonIngameHref() {
    const io::GameResources resources{freshDir("aoui_gr_rel")};
    const auto resolved = resources.resolve("Widgets/Panel.(Widget).xdb");
    QVERIFY(!resolved.has_value());
    QCOMPARE(resolved.error(), io::GameResources::Error::NotIngame);
}

void TestGameResources::missingFileIsNotFound() {
    const fs::path root = freshDir("aoui_gr_missing");
    writeFile(root / "Mods" / "SampleCommon" / "There.(Widget).xdb", "<Widget />");

    const io::GameResources resources{root};
    const auto resolved = resources.resolve("/Mods/SampleCommon/NotThere.(Widget).xdb");
    QVERIFY(!resolved.has_value());
    QCOMPARE(resolved.error(), io::GameResources::Error::NotFound);

    fs::remove_all(root);
}

void TestGameResources::autoDetectFindsBothLayouts() {
    // The game's own tree: <data>/Mods/Addons/<Addon> -> root is <data>.
    const fs::path game = freshDir("aoui_gr_auto_game");
    const fs::path addon = game / "Mods" / "Addons" / "ModernUI";
    std::error_code ec;
    fs::create_directories(addon, ec);
    const auto fromGame = io::GameResources::autoDetect(addon);
    QVERIFY(fromGame.has_value());
    QCOMPARE(*fromGame, game);

    // The sample package: SampleAddons/<Addon> beside SampleCommon/.
    const fs::path pack = freshDir("aoui_gr_auto_pack");
    fs::create_directories(pack / "SampleCommon", ec);
    fs::create_directories(pack / "SampleAddons" / "SampleHelloWorld", ec);
    const auto fromPack = io::GameResources::autoDetect(pack / "SampleAddons" / "SampleHelloWorld");
    QVERIFY(fromPack.has_value());
    QCOMPARE(*fromPack, pack);

    // Nothing above an addon parked on its own.
    const fs::path lone = freshDir("aoui_gr_auto_lone");
    fs::create_directories(lone / "Addon", ec);
    QVERIFY(!io::GameResources::autoDetect(lone / "Addon").has_value());

    fs::remove_all(game);
    fs::remove_all(pack);
    fs::remove_all(lone);
}

// The emulator's common scripts come from the same root, so there is one place
// to configure and one answer.
void TestGameResources::commonScriptsFollowTheRoot() {
    const fs::path game = freshDir("aoui_gr_common_game");
    std::error_code ec;
    fs::create_directories(game / "Mods" / "SampleCommon" / "CoreScripts", ec);
    QCOMPARE(io::GameResources::commonScriptsIn(game).value(), game / "Mods" / "SampleCommon");

    const fs::path pack = freshDir("aoui_gr_common_pack");
    fs::create_directories(pack / "SampleCommon" / "CoreScripts", ec);
    QCOMPARE(io::GameResources::commonScriptsIn(pack).value(), pack / "SampleCommon");

    const fs::path bare = freshDir("aoui_gr_common_bare");
    fs::create_directories(bare, ec);
    QVERIFY(!io::GameResources::commonScriptsIn(bare).has_value());

    fs::remove_all(game);
    fs::remove_all(pack);
    fs::remove_all(bare);
}

} // namespace

QTEST_MAIN(TestGameResources)
#include "test_game_resources.moc"
