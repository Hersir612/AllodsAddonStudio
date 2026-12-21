// Addon export (app/addon_export.h): the live-file plan — reachable graph
// files + script-mentioned resources ship; dead descriptors, source images and
// editor litter do not — and the zip round-trip through the extractor.
#include <cstddef>
#include <filesystem>
#include <memory>
#include <system_error>

#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/addon_export.h"
#include "base/fs_util.h"
#include "io/archive_extract.h"
#include "io/game_resources.h"
#include "io/project.h"
#include "io/texture_import.h"
#include "io/texture_loader.h"
#include "model/ref.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "support/temp_files.h"

namespace fs = std::filesystem;
using namespace aoui;
using testsupport::writeBytes;

namespace {

// A minimal saved addon (AddonDesc + Form + panel) plus loose files exercising
// every skip rule.
fs::path buildAddon(const fs::path& root) {
    const fs::path wdir = root / "Widgets";
    auto form = std::make_unique<model::WidgetForm>();
    form->Name = "Form";
    form->file = "Form.(WidgetForm).xdb";
    form->directory = wdir;
    auto p1 = std::make_unique<model::WidgetPanel>();
    p1->Name = "PanelOne";
    p1->file = "PanelOne.(WidgetPanel).xdb";
    p1->directory = wdir;
    form->Children.push_back(model::Ref<model::Widget>{.target = p1.get(), .href = {}});
    auto addon = std::make_unique<model::UIAddon>();
    addon->Name = "TestAddon";
    addon->file = "AddonDesc.(UIAddon).xdb";
    addon->directory = root;
    addon->Form.target = form.get();
    io::Project proj{root};
    if (!proj.saveTree(*addon).ok())
        return {}; // the caller fails on the path that is not there
    return root / "AddonDesc.(UIAddon).xdb";
}

bool planned(const app::pack::ExportPlan& plan, const QString& suffix) {
    for (const fs::path& p : plan.files)
        if (io::toQString(p).endsWith(suffix))
            return true;
    return false;
}

class TestAddonExport : public QObject {
    Q_OBJECT

private slots:
    void planKeepsLiveDropsDead() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "TestAddon";
        const fs::path rootFile = buildAddon(root);

        writeBytes(root / "Widgets" / "Dead.(WidgetPanel).xdb", "<WidgetPanel/>\n");
        writeBytes(root / "Textures" / "runtime.bin", "BIN");
        writeBytes(root / "Textures" / "orphan.bin", "BIN");
        writeBytes(root / "Scripts" / "main.lua",
                   "-- loads by name at runtime\nlocal t = \"Textures/runtime\"\n");
        writeBytes(root / "Texts" / "hello.txt", "hi");
        writeBytes(root / "art" / "button.psd", "PSD");
        writeBytes(root / "core.1234", "DUMP");
        writeBytes(root / ".git" / "config", "x");

        io::Project project{root};
        model::XdbObject* loaded = project.load(rootFile);
        QVERIFY(loaded != nullptr);

        const app::pack::ExportPlan plan = app::pack::planAddonExport(loaded, root);
        QVERIFY(planned(plan, QStringLiteral("AddonDesc.(UIAddon).xdb")));
        QVERIFY(planned(plan, QStringLiteral("Form.(WidgetForm).xdb")));
        QVERIFY(planned(plan, QStringLiteral("PanelOne.(WidgetPanel).xdb")));
        QVERIFY(planned(plan, QStringLiteral("main.lua")));
        QVERIFY(planned(plan, QStringLiteral("hello.txt")));
        QVERIFY(planned(plan, QStringLiteral("runtime.bin"))); // script-mentioned
        QVERIFY(!planned(plan, QStringLiteral("Dead.(WidgetPanel).xdb")));
        QVERIFY(!planned(plan, QStringLiteral("orphan.bin")));
        QVERIFY(!planned(plan, QStringLiteral("button.psd")));
        QVERIFY(!planned(plan, QStringLiteral("core.1234")));
        QVERIFY(!planned(plan, QStringLiteral("config")));
        QCOMPARE(plan.skipped.size(), std::size_t(5));
    }

    // A widget built on the client's own layer references a file outside the
    // addon entirely. It resolves and draws, but it must not be packed: the
    // player already has it, and an addon shipping the game's files would
    // overwrite them.
    void gameResourcesStayOutOfTheZip() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "TestAddon";
        const fs::path gameRoot = io::toPath(tmp.path()) / "GameData";
        const fs::path rootFile = buildAddon(root);

        writeBytes(gameRoot / "Mods" / "SampleCommon" / "Elements" /
                       "Empty.(WidgetLayerSimpleTexture).xdb",
                   "<WidgetLayerSimpleTexture><Scaling>true</Scaling>"
                   "</WidgetLayerSimpleTexture>");
        // Point the addon's panel at it, as the corpus does 180 times over.
        writeBytes(root / "Widgets" / "PanelOne.(WidgetPanel).xdb",
                   "<WidgetPanel><Name>PanelOne</Name><BackLayer href=\"/Mods/SampleCommon/"
                   "Elements/Empty.(WidgetLayerSimpleTexture).xdb\" /></WidgetPanel>\n");

        io::Project project{root};
        project.setGameResources(io::GameResources{gameRoot});
        model::XdbObject* loaded = project.load(rootFile);
        QVERIFY(loaded != nullptr);
        QCOMPARE(project.errorCount(), 0);

        const app::pack::ExportPlan plan = app::pack::planAddonExport(loaded, root);
        QVERIFY(planned(plan, QStringLiteral("PanelOne.(WidgetPanel).xdb")));
        QVERIFY(!planned(plan, QStringLiteral("Empty.(WidgetLayerSimpleTexture).xdb")));
        for (const fs::path& f : plan.files)
            QVERIFY2(io::toQString(f).contains(io::toQString(root)),
                     qPrintable(io::toQString(f)));
    }

    // Like TrackLink's window, this panel has one scalable background. Follow
    // the exported descriptors and check the alpha of every interior pixel.
    void packedPanelKeepsItsOpaqueDxt5Interior() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "TestAddon";
        const auto descriptor = buildAddon(root);
        const auto widgets = root / "Widgets";
        constexpr int width = 64;
        constexpr int height = 32;
        constexpr int side = 4;
        constexpr int edge = 8;
        QImage source(width, height, QImage::Format_ARGB32);
        source.fill(Qt::transparent);
        for (int y = edge; y < height - edge; ++y)
            for (int x = side; x < width - side; ++x)
                source.setPixel(x, y, qRgb(20, 40, 60));
        const auto png = tmp.filePath(QStringLiteral("panel.png"));
        QVERIFY(source.save(png));
        const auto chain = io::importImageAsTextureChain(
            png, io::toQString(widgets / "Background.(UITexture).xdb"),
            io::TextureLayerKind::Simple);
        QVERIFY2(chain.texture.ok, qPrintable(chain.texture.error));
        writeBytes(
            widgets / "PanelOne.(WidgetPanel).xdb",
            R"(<WidgetPanel><Name>PanelOne</Name><BackLayer href="Background.(WidgetLayerSimpleTexture).xdb"/></WidgetPanel>)");
        writeBytes(root / "addon-manifest.json", "{}");
        io::Project project{root};
        auto* addon = project.load(descriptor);
        QVERIFY(addon);
        const auto plan = app::pack::planAddonExport(addon, root);
        const auto pak = io::toPath(tmp.filePath(QStringLiteral("TestAddon.pak")));
        QVERIFY(app::pack::exportAddonZip(plan, root, pak).has_value());
        const auto out = io::toPath(tmp.path()) / "unpacked";
        QVERIFY(io::extractArchive(io::toQString(pak), out).has_value());
        const auto packed = out / "Mods" / "Addons" / "TestAddon";
        io::Project unpacked{packed};
        const auto* panel = dynamic_cast<const model::WidgetPanel*>(
            unpacked.load(packed / "Widgets" / "PanelOne.(WidgetPanel).xdb"));
        QVERIFY(panel);
        const auto* layer =
            dynamic_cast<const model::WidgetLayerSimpleTexture*>(panel->BackLayer.target);
        QVERIFY(layer && layer->Scaling.value_or(false));
        const auto* item = dynamic_cast<const model::UITextureItem*>(layer->textureItem.target);
        QVERIFY(item);
        const auto* texture = dynamic_cast<const model::UITexture*>(item->singleTexture.target);
        QVERIFY(texture && texture->type == "DXT5");
        QFile bin(io::toQString(texture->directory / io::utf8ToPath(texture->binaryFile)));
        QVERIFY(bin.open(QIODevice::ReadOnly));
        const auto decoded = io::decodeAllodsTexture(
            bin.readAll(), texture->width.value_or(0), texture->height.value_or(0),
            texture->realWidth.value_or(0), texture->realHeight.value_or(0),
            QString::fromStdString(texture->type));
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->size(), source.size());
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                QCOMPARE(qAlpha(decoded->pixel(x, y)), qAlpha(source.pixel(x, y)));
    }

    void zipRoundTripsUnderTopLevelDir() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path()) / "TestAddon";
        const fs::path rootFile = buildAddon(root);
        writeBytes(root / "Scripts" / "main.lua", "-- entry\n");
        writeBytes(root / "core", "DUMP");

        io::Project project{root};
        model::XdbObject* loaded = project.load(rootFile);
        QVERIFY(loaded != nullptr);
        const app::pack::ExportPlan plan = app::pack::planAddonExport(loaded, root);

        const fs::path zip = io::toPath(tmp.path()) / "TestAddon.zip";
        const auto packed = app::pack::exportAddonZip(plan, root, zip);
        QVERIFY2(packed.has_value(), qPrintable(packed ? QString() : packed.error()));

        const fs::path out = io::toPath(tmp.path()) / "unpacked";
        const auto extracted = io::extractArchive(io::toQString(zip), out);
        QVERIFY2(extracted.has_value(),
                 qPrintable(extracted ? QString() : extracted.error()));
        std::error_code ec;
        QVERIFY(fs::exists(out / "TestAddon" / "AddonDesc.(UIAddon).xdb", ec));
        QVERIFY(fs::exists(out / "TestAddon" / "Scripts" / "main.lua", ec));
        QVERIFY(fs::exists(out / "TestAddon" / "Widgets" / "Form.(WidgetForm).xdb", ec));
        QVERIFY(!fs::exists(out / "TestAddon" / "core", ec));
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestAddonExport)
#include "test_addon_export.moc"
