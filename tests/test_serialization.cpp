#include <algorithm>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>

#include <archive.h>
#include <archive_entry.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QString>
#include <QTemporaryDir>
#include <QXmlStreamWriter>
#include <QtTest>
#include <zlib.h>

#include "app/addondesc_generator.h"
#include "base/fs_util.h"
#include "io/archive_extract.h"
#include "io/dxt.h"
#include "io/game_resources.h"
#include "io/project.h"
#include "io/save_result.h"
#include "io/texture_import.h"
#include "io/texture_loader.h"
#include "model/registry.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/widget.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "model/widget_vector2.h"
#include "model/xml.h"
#include "render/layout.h"

using namespace aoui;
namespace fs = std::filesystem;

namespace {

QByteArray readFile(const fs::path& path) {
    QFile f{QString::fromStdString(path.string())};
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

fs::path freshDir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    return dir;
}

void writeText(const fs::path& path, const char* body) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    QFile f{QString::fromStdString(path.string())};
    if (f.open(QIODevice::WriteOnly))
        f.write(body);
}

} // namespace

class TestSerialization : public QObject {
    Q_OBJECT

private slots:
    void registryDispatch();
    void inMemoryRoundTrip();
    void gameReadyFidelity();
    void enumRoundTrip();
    void inheritanceWalk();
    void xmlAttributes();
    void filesystemGraph();
    void cyrillicPathRoundTrip();
    void archiveOpenRoundTrip();
    void textRefsAndAddon();
    void userAddonInfoRoundTrip();
    void realDescriptorKeepsItsMetadata();
    void addonDescGenerator();
    void addonDescGeneratorKeepsTheAuthorsText();
    void textureImportRoundTrip();
    void textureDecodeBoundsGuard();
    void textureRoundTrip();
    void fontAliasParse();
    void deepNestingRoundTrip();
    void containerAndResourceRoundTrip();
    void tiledAndAnimatedLayers();
    void addonGroups();
    void reflectivePropertyTree();
    void reflectiveChildRefs();
    void layoutMath();
    void prototypeInheritance();
    void prioritySort();
    void widgetSizing();
    void client18OptionalFieldsRoundTrip();
    void buttonStateLayout();
    void buttonStatePreview();
    void layoutBlendModes();
    void layoutIsolate();
    void projectDiagnostics();
    void typeMismatchDiagnostic();
    void windowsHrefResolution();
    void ingameHrefRoundTrip();
    void ingameResolvesAgainstGameRoot();
    void realAddonSurvivesLoadAndSave();
    void saveAsRebase();
    void addonFormsRoundTrip();
    void dxtDecode();
    void allodsTextureDecode();
};

void TestSerialization::registryDispatch() {
    const auto addon = model::createByTag("UIAddon");
    QVERIFY(addon != nullptr);
    QCOMPARE(QString::fromUtf8(addon->xdbType().data(),
                               static_cast<qsizetype>(addon->xdbType().size())),
             QStringLiteral("UIAddon"));
    QVERIFY(model::createByTag("DoesNotExist") == nullptr);
}

void TestSerialization::inMemoryRoundTrip() {
    model::Widget w;
    w.Name = "Panel";
    w.Priority = 3;
    w.Visible = true;
    w.fade = 0.5f;
    w.Placement.X.Size = 600.0f;
    w.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    w.Children.push_back(model::Ref<model::Widget>{nullptr, "Children/a.(Widget).xdb"});

    const QString first = reflect::xml::writeDocument(w);
    const auto parsed = model::readDocument(first);
    QVERIFY(parsed != nullptr);
    const QString second = reflect::xml::writeDocument(*parsed);
    QCOMPARE(first, second); // write -> read -> write is a fixpoint
}

void TestSerialization::gameReadyFidelity() {
    model::Widget w;
    w.BackLayer.href = "Layers/back.(WidgetLayerSimpleTexture).xdb";

    const QString s = reflect::xml::writeDocument(w);
    QVERIFY(s.startsWith(QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n")));
    QVERIFY(s.contains(QLatin1Char('\t')));        // tab indentation
    QVERIFY(s.contains(QStringLiteral(" />")));     // .NET-style empty element spacing
    QVERIFY(!s.contains(QStringLiteral("\xEF\xBB\xBF"))); // no BOM in the string itself
}

void TestSerialization::enumRoundTrip() {
    model::WidgetLayerSimpleTexture layer;
    layer.BlendEffect = model::BlendEffectType::BLEND_EFFECT_ADD;

    const auto parsed = model::readDocument(reflect::xml::writeDocument(layer));
    const auto* lp = dynamic_cast<model::WidgetLayerSimpleTexture*>(parsed.get());
    QVERIFY(lp != nullptr);
    QVERIFY(lp->BlendEffect.has_value());
    QCOMPARE(static_cast<int>(*lp->BlendEffect),
             static_cast<int>(model::BlendEffectType::BLEND_EFFECT_ADD));
}

void TestSerialization::inheritanceWalk() {
    model::WidgetLayerSimpleTexture layer;
    layer.Color = "0xff8040ff"; // base WidgetLayer member
    layer.flatPlacement = false; // base
    layer.Scaling = true;        // own

    const QString s = reflect::xml::writeDocument(layer);
    QVERIFY(s.contains(QStringLiteral("<Color>")));
    QVERIFY(s.contains(QStringLiteral("<flatPlacement>")));
    QVERIFY(s.contains(QStringLiteral("<Scaling>")));
}

void TestSerialization::xmlAttributes() {
    model::WidgetVector2 v;
    v.x = 1.5f;
    v.y = -2.0f;

    QString out;
    {
        QXmlStreamWriter w(&out);
        w.writeStartElement(QStringLiteral("Pos"));
        reflect::xml::writeAggregate(w, v, nullptr);
        w.writeEndElement();
    }
    QVERIFY(out.contains(QStringLiteral("x=\"1.5\"")));
    QVERIFY(out.contains(QStringLiteral("y=\"-2\"")));
}

// Opening an addon from an archive: build a mini addon, pack it (zip and 7z —
// the same libarchive read path also covers rar, which libarchive cannot
// write), extract with io::extractArchive, locate the AddonDesc and load it.
// One entry name is Cyrillic to pin the UTF-8 handling.
void TestSerialization::archiveOpenRoundTrip() {
    const fs::path stage = freshDir("aoui_test_archive_src");
    auto panel = std::make_unique<model::Widget>();
    panel->file = "Main.(Widget).xdb";
    panel->directory = stage / "MyAddon" / io::utf8ToPath("Виджеты");
    panel->Name = "Main";
    auto addon = std::make_unique<model::UIAddon>();
    addon->file = "AddonDesc.(UIAddon).xdb";
    addon->directory = stage / "MyAddon";
    addon->Name = "MyAddon";
    addon->Form.target = panel.get(); // UIAddon.Form is Ref<WidgetForm>-shaped but type-erased
    io::Project writer{stage};
    QVERIFY(writer.saveTree(*addon).ok());

    for (const char* format : {"zip", "7zip"}) {
        // Pack the staged tree with libarchive's writer.
        const fs::path arcPath =
            freshDir("aoui_test_archive_out") / (std::string("addon_") + format + ".bin");
        std::error_code ec;
        fs::create_directories(arcPath.parent_path(), ec);
        struct archive* w = archive_write_new();
        QCOMPARE(archive_write_set_format_by_name(w, format), ARCHIVE_OK);
        QCOMPARE(archive_write_open_filename(w, io::pathToUtf8(arcPath).c_str()), ARCHIVE_OK);
        for (fs::recursive_directory_iterator it(stage, ec), end; it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec))
                continue;
            const QByteArray body = readFile(it->path());
            struct archive_entry* e = archive_entry_new();
            archive_entry_set_pathname_utf8(
                e, io::pathToUtf8Generic(it->path().lexically_relative(stage)).c_str());
            archive_entry_set_filetype(e, AE_IFREG);
            archive_entry_set_perm(e, 0644);
            archive_entry_set_size(e, body.size());
            QCOMPARE(archive_write_header(w, e), ARCHIVE_OK);
            QCOMPARE(qint64(archive_write_data(w, body.constData(), std::size_t(body.size()))),
                     qint64(body.size()));
            archive_entry_free(e);
        }
        QCOMPARE(archive_write_close(w), ARCHIVE_OK);
        archive_write_free(w);

        // Extract + locate + load, as MainWindow::openArchive does.
        const fs::path dest = freshDir("aoui_test_archive_dst");
        const auto res = io::extractArchive(QString::fromStdString(io::pathToUtf8(arcPath)), dest);
        QVERIFY2(res.has_value(), res ? "" : qPrintable(res.error()));
        const auto desc = io::findAddonDesc(dest);
        QVERIFY(desc.has_value());
        QCOMPARE(io::toQString(desc->parent_path().filename()), QStringLiteral("MyAddon"));
        io::Project reader{desc->parent_path()};
        auto* reloaded = dynamic_cast<model::UIAddon*>(reader.load(*desc));
        QVERIFY(reloaded != nullptr);
        QCOMPARE(QString::fromStdString(reloaded->Name), QStringLiteral("MyAddon"));
        QVERIFY(reloaded->Form.target != nullptr); // the Cyrillic-dir widget resolved
    }

    // Unpacked into a folder named after the archive, not into the scratch
    // folder itself: an addon packed with its descriptor at the archive's root
    // takes that name for its FOLDER_NAME ("UserAddon/" + FOLDER_NAME is its
    // common.GetAddonSysName) instead of the temp folder's random one.
    QCOMPARE(io::addonExtractionDir(fs::path("/tmp/aoui-addon-X"), fs::path("/mods/Published.pak")),
             fs::path("/tmp/aoui-addon-X/Published"));
    // A name that is no folder name -- "...zip" has the stem "..", "..zip" the
    // stem "." -- stays in the scratch folder itself rather than climbing out
    // of it into whatever holds it.
    for (const char* const odd : {"/mods/...zip", "/mods/..zip"})
        QCOMPARE(io::addonExtractionDir(fs::path("/tmp/aoui-addon-X"), fs::path(odd)),
                 fs::path("/tmp/aoui-addon-X"));
}

// A Cyrillic directory AND file name must survive the whole save -> load ->
// save cycle. On Windows this is the crash/mojibake class the Cartographer
// report exposed: fs::path narrow conversions go through the ACP, so every
// QString/std::string <-> path boundary must use the io::*Utf8*/toPath helpers.
void TestSerialization::cyrillicPathRoundTrip() {
    const fs::path root = freshDir("aoui_test_кириллица");

    auto panel = std::make_unique<model::Widget>();
    panel->file = io::pathToUtf8(io::utf8ToPath("Панель.(Widget).xdb"));
    panel->directory = root / io::utf8ToPath("Виджеты");
    panel->Name = "Main";

    auto back = std::make_unique<model::WidgetLayerSimpleTexture>();
    back->file = "back.(WidgetLayerSimpleTexture).xdb";
    back->directory = root / io::utf8ToPath("Виджеты") / io::utf8ToPath("Слои");
    back->Scaling = true;
    panel->BackLayer.target = back.get();

    io::Project writer{root};
    QVERIFY(writer.saveTree(*panel).ok());
    QVERIFY(fs::exists(panel->fullPath()));
    QVERIFY(fs::exists(back->fullPath()));
    // The href to the layer is game-ready UTF-8 with forward slashes.
    QVERIFY(QString::fromUtf8(readFile(panel->fullPath()))
                .contains(QStringLiteral("href=\"Слои/back.(WidgetLayerSimpleTexture).xdb\"")));

    io::Project reader{root};
    auto* reloaded = dynamic_cast<model::Widget*>(reader.load(panel->fullPath()));
    QVERIFY(reloaded != nullptr);
    QCOMPARE(QString::fromStdString(reloaded->file), QStringLiteral("Панель.(Widget).xdb"));
    QVERIFY(reloaded->BackLayer.target != nullptr);

    const QByteArray firstBytes = readFile(panel->fullPath());
    QVERIFY(reader.saveTree(*reloaded, io::SaveScope::Everything).ok());
    QCOMPARE(readFile(panel->fullPath()), firstBytes); // idempotent
    QCOMPARE(reader.errorCount(), 0);
}

void TestSerialization::filesystemGraph() {
    const fs::path root = freshDir("aoui_test_fsgraph");

    auto panel = std::make_unique<model::Widget>();
    panel->file = "Main.(Widget).xdb";
    panel->directory = root / "Widgets";
    panel->Name = "Main";

    auto back = std::make_unique<model::WidgetLayerSimpleTexture>();
    back->file = "back.(WidgetLayerSimpleTexture).xdb";
    back->directory = root / "Widgets" / "Layers";
    back->Scaling = true;
    panel->BackLayer.target = back.get();

    io::Project writer{root};
    QVERIFY(writer.saveTree(*panel).ok());

    QVERIFY(fs::exists(root / "Widgets" / "Main.(Widget).xdb"));
    QVERIFY(fs::exists(root / "Widgets" / "Layers" / "back.(WidgetLayerSimpleTexture).xdb"));

    const QByteArray firstBytes = readFile(panel->fullPath());
    QVERIFY(QString::fromUtf8(firstBytes).contains(
        QStringLiteral("href=\"Layers/back.(WidgetLayerSimpleTexture).xdb\"")));

    io::Project reader{root};
    auto* reloaded = dynamic_cast<model::Widget*>(reader.load(panel->fullPath()));
    QVERIFY(reloaded != nullptr);
    QVERIFY(reloaded->BackLayer.target != nullptr); // href resolved into the graph

    QVERIFY(reader.saveTree(*reloaded, io::SaveScope::Everything).ok());
    QCOMPARE(readFile(panel->fullPath()), firstBytes); // idempotent
}

void TestSerialization::textRefsAndAddon() {
    const fs::path root = freshDir("aoui_test_addon");

    auto addon = std::make_unique<model::UIAddon>();
    addon->file = "AddonDesc.(UIAddon).xdb";
    addon->directory = root;
    addon->Name = "MyAddon";

    auto form = std::make_unique<model::WidgetForm>();
    form->file = "Main.(WidgetForm).xdb";
    form->directory = root / "Widgets";
    form->Name = "MyAddon";
    addon->Form.target = form.get();

    model::TextRef script;
    script.directory = root / "Scripts";
    script.file = "ScriptMain.lua";
    addon->ScriptFileRefs.push_back(script);

    addon->userAddonInfo.author = "SampleAuthor";
    addon->userAddonInfo.version = "dev";
    addon->userAddonInfo.apiVersion = -1;

    io::Project writer{root};
    QVERIFY(writer.saveTree(*addon).ok());

    const QString xml = QString::fromUtf8(readFile(addon->fullPath()));
    QVERIFY(xml.contains(QStringLiteral("href=\"Scripts/ScriptMain.lua\"")));
    QVERIFY(xml.contains(QStringLiteral("href=\"Widgets/Main.(WidgetForm).xdb\"")));
    QVERIFY(xml.contains(QStringLiteral("<AutoStart>true</AutoStart>")));
    // userAddonInfo: emitted as a nested block with the set fields.
    QVERIFY(xml.contains(QStringLiteral("<userAddonInfo>")));
    QVERIFY(xml.contains(QStringLiteral("<author>SampleAuthor</author>")));
    QVERIFY(xml.contains(QStringLiteral("<version>dev</version>")));
    QVERIFY(xml.contains(QStringLiteral("<apiVersion>-1</apiVersion>")));

    io::Project reader{root};
    auto* reloaded = dynamic_cast<model::UIAddon*>(reader.load(addon->fullPath()));
    QVERIFY(reloaded != nullptr);
    QVERIFY(reloaded->Form.target != nullptr);
    QCOMPARE(reloaded->ScriptFileRefs.size(), static_cast<std::size_t>(1));
    QCOMPARE(QString::fromStdString(reloaded->ScriptFileRefs.front().file),
             QStringLiteral("ScriptMain.lua"));
    QCOMPARE(QString::fromStdString(reloaded->userAddonInfo.author), QStringLiteral("SampleAuthor"));
    QCOMPARE(QString::fromStdString(reloaded->userAddonInfo.version), QStringLiteral("dev"));
    QVERIFY(reloaded->userAddonInfo.apiVersion.has_value());
    QCOMPARE(*reloaded->userAddonInfo.apiVersion, -1);

    // An addon with no author metadata must not emit an empty <userAddonInfo>.
    auto bare = std::make_unique<model::UIAddon>();
    bare->file = "AddonDesc.(UIAddon).xdb";
    bare->directory = root / "bare";
    bare->Name = "Bare";
    QVERIFY(io::Project{root / "bare"}.saveTree(*bare).ok());
    const QString bareXml = QString::fromUtf8(readFile(bare->fullPath()));
    QVERIFY(!bareXml.contains(QStringLiteral("userAddonInfo")));
}

// The whole userAddonInfo block, in the shape the published addons carry it.
// Every field here was being dropped on save before it was modelled -- an addon
// opened and saved in the editor came back without its build stamp, its licence
// or its useCommonScripts flag.
void TestSerialization::userAddonInfoRoundTrip() {
    const fs::path root = freshDir("aoui_test_addoninfo");

    auto addon = std::make_unique<model::UIAddon>();
    addon->file = "AddonDesc.(UIAddon).xdb";
    addon->directory = root;
    addon->Name = "Meter";

    const auto textRef = [&root](const char* file) {
        model::TextRef ref;
        ref.directory = root;
        ref.file = file;
        ref.href = file;
        return ref;
    };
    model::UserAddonInfo& info = addon->userAddonInfo;
    info.name = textRef("name.txt");
    info.description = textRef("desc.txt");
    info.license = textRef("LICENSE");
    info.author = "OLDodin";
    info.version = "1.2";
    info.apiVersion = -1;
    info.buildTime = 1782156742954LL; // milliseconds: too large for int
    info.useCommonScripts = false;

    QVERIFY(io::Project{root}.saveTree(*addon).ok());
    const QString xml = QString::fromUtf8(readFile(addon->fullPath()));
    QVERIFY(xml.contains(QStringLiteral("<buildTime>1782156742954</buildTime>")));
    QVERIFY(xml.contains(QStringLiteral("<useCommonScripts>false</useCommonScripts>")));
    QVERIFY(xml.contains(QStringLiteral("<license href=\"LICENSE\" />")));
    // Member order is output order, and it follows the samples: texts, then
    // links, then the author block, then the stamp.
    QCOMPARE_LT(xml.indexOf(QStringLiteral("<name ")), xml.indexOf(QStringLiteral("<author>")));
    QVERIFY(xml.indexOf(QStringLiteral("<author>")) < xml.indexOf(QStringLiteral("<buildTime>")));

    io::Project reader{root};
    auto* reloaded = dynamic_cast<model::UIAddon*>(reader.load(addon->fullPath()));
    QVERIFY(reloaded != nullptr);
    const model::UserAddonInfo& back = reloaded->userAddonInfo;
    QCOMPARE(QString::fromStdString(back.name.file), QStringLiteral("name.txt"));
    QCOMPARE(QString::fromStdString(back.license.file), QStringLiteral("LICENSE"));
    QVERIFY(back.buildTime.has_value());
    QCOMPARE(*back.buildTime, 1782156742954LL);
    QVERIFY(back.useCommonScripts.has_value());
    QCOMPARE(*back.useCommonScripts, false);

    // ...and writing what was read gives the same bytes back.
    const QString again = reflect::xml::writeDocument(*reloaded);
    QCOMPARE(again, reflect::xml::writeDocument(*addon));
}

// Opt-in: the same guarantee against a real published descriptor. Point
// AOUI_EMU_DESCRIPTOR at an addon folder whose AddonDesc sits directly inside
// it (UniverseMeter carries the fullest userAddonInfo of the corpus) -- every
// element the file has inside that block must survive a load and a save.
//
// Its own name, not AOUI_EMU_ADDON: that one is a ';'-separated list of folders
// for the emulator's acceptance ladder, and a list is not a path. Sharing the
// name meant this case skipped whenever the ladder was configured.
void TestSerialization::realDescriptorKeepsItsMetadata() {
    const QByteArray addonDir = qgetenv("AOUI_EMU_DESCRIPTOR");
    if (addonDir.isEmpty())
        QSKIP("set AOUI_EMU_DESCRIPTOR to an addon folder");
    const fs::path source = io::toPath(QString::fromLocal8Bit(addonDir));
    const fs::path descriptor = source / "AddonDesc.(UIAddon).xdb";
    if (!fs::exists(descriptor))
        QSKIP("no AddonDesc in AOUI_EMU_DESCRIPTOR");

    io::Project reader{source};
    auto* const addon = dynamic_cast<model::UIAddon*>(reader.load(descriptor));
    QVERIFY(addon != nullptr);

    // The names inside <userAddonInfo> that actually carry something. Empty
    // ones (UniverseMeter ships `<sourceLink href="" />` and an empty
    // `<version>`) are dropped on save by the serializer's general rule that an
    // empty value is not written, and carry no information to lose.
    const auto namesInBlock = [](const QString& xml) {
        QStringList names;
        const qsizetype start = xml.indexOf(QStringLiteral("<userAddonInfo>"));
        if (start < 0)
            return names;
        const qsizetype end = xml.indexOf(QStringLiteral("</userAddonInfo>"), start);
        static const QRegularExpression element(
            QStringLiteral("<(\\w+)(?:\\s+href=\"([^\"]*)\"\\s*/>|>([^<]*)</\\1>)"));
        auto it = element.globalMatch(xml.mid(start, end - start));
        while (it.hasNext()) {
            const QRegularExpressionMatch match = it.next();
            if (!match.captured(2).isEmpty() || !match.captured(3).isEmpty())
                names << match.captured(1);
        }
        return names;
    };

    const QStringList before = namesInBlock(QString::fromUtf8(readFile(descriptor)));
    if (before.isEmpty())
        QSKIP("this addon carries no userAddonInfo");
    const QStringList after = namesInBlock(reflect::xml::writeDocument(*addon));
    qInfo().noquote() << "userAddonInfo:" << after.join(QStringLiteral(", "));
    QCOMPARE(after, before);
}

// The "Generate AddonDesc" core: scan a folder, build the descriptor from the
// Form + every .lua, with the script order either synced (keep, append new, drop
// gone) or rebuilt sorted -- and never touch the referenced widget files.
void TestSerialization::addonDescGenerator() {
    const fs::path root = freshDir("aoui_test_gendesc");
    writeText(root / "Widgets" / "MainForm.(WidgetForm).xdb",
              "<WidgetForm><Name>X</Name></WidgetForm>");
    writeText(root / "Scripts" / "a.lua", "-- a");
    writeText(root / "Scripts" / "b.lua", "-- b");
    writeText(root / "Scripts" / "Libs" / "lib.lua", "-- lib");
    // Resource files for the groups -- one type-suffixed, two un-suffixed
    // (classified by root element, not filename: Textures.xdb / WidgetTemplates.xdb).
    writeText(root / "Locales" / "rus" / "Locale.(UIRelatedTexts).xdb",
              "<UIRelatedTexts></UIRelatedTexts>");
    writeText(root / "Widgets" / "Resources" / "Textures" / "Textures.xdb",
              "<?xml version=\"1.0\"?><UIRelatedTextures></UIRelatedTextures>");
    writeText(root / "Widgets" / "Resources" / "common" / "WidgetTemplates.xdb",
              "<?xml version=\"1.0\"?><UIRelatedWidgets></UIRelatedWidgets>");
    // Existing AddonDesc with a hand order: b, lib, then a now-missing file.
    writeText(root / "AddonDesc.(UIAddon).xdb",
              "<UIAddon><Name>Old</Name><AutoStart>true</AutoStart><ScriptFileRefs>"
              "<Item href=\"Scripts/b.lua\"/><Item href=\"Scripts/Libs/lib.lua\"/>"
              "<Item href=\"Scripts/gone.lua\"/></ScriptFileRefs>"
              "<soundsGroups><Item><groupName>MyAlerts</groupName>"
              "<sounds href=\"Sounds/Alerts.(UIRelatedSounds).xdb\"/></Item></soundsGroups>"
              "</UIAddon>");
    // Two sound groups in the folder every addon keeps them in: one the
    // AddonDesc above already lists under a name of its own, one it has never
    // seen.
    writeText(root / "Sounds" / "Alerts.(UIRelatedSounds).xdb",
              "<UIRelatedSounds></UIRelatedSounds>");
    writeText(root / "Sounds" / "MBMSounds.(UIRelatedSounds).xdb",
              "<UIRelatedSounds></UIRelatedSounds>");
    const QByteArray formBefore = readFile(root / "Widgets" / "MainForm.(WidgetForm).xdb");

    app::AddonDescGenInput in;
    in.folder = root;
    in.name = "MyAddon";
    in.author = "Me";
    in.version = "1.0";
    in.apiVersion = "-1";
    in.preserveOrder = true;

    // Sync: keep b, lib (in order); drop gone; append the new "a".
    const std::expected<app::AddonDescGenerated, app::AddonDescGenRefusal> synced =
        app::generateAddonDescFile(in);
    QVERIFY(synced.has_value());
    const app::AddonDescGenerated& res = *synced;
    QCOMPARE(res.scriptCount, static_cast<std::size_t>(3));
    QCOMPARE(QString::fromStdString(res.formHref),
             QStringLiteral("Widgets/MainForm.(WidgetForm).xdb"));

    const QString xml = QString::fromUtf8(readFile(root / "AddonDesc.(UIAddon).xdb"));
    const qsizetype pb = xml.indexOf(QStringLiteral("Scripts/b.lua"));
    const qsizetype plib = xml.indexOf(QStringLiteral("Scripts/Libs/lib.lua"));
    const qsizetype pa = xml.indexOf(QStringLiteral("Scripts/a.lua"));
    QVERIFY(pb >= 0 && plib >= 0 && pa >= 0);
    QVERIFY(pb < plib && plib < pa);                          // kept order, new appended
    QVERIFY(!xml.contains(QStringLiteral("gone.lua")));       // missing dropped
    QVERIFY(xml.contains(QStringLiteral("<author>Me</author>")));
    QVERIFY(xml.contains(QStringLiteral("<apiVersion>-1</apiVersion>")));
    QVERIFY(xml.contains(QStringLiteral("href=\"Widgets/MainForm.(WidgetForm).xdb\"")));
    // The Form is referenced by href only -- its widget file is untouched.
    QCOMPARE(readFile(root / "Widgets" / "MainForm.(WidgetForm).xdb"), formBefore);

    // Resource groups: detected by root element (incl. the un-suffixed
    // Textures.xdb / WidgetTemplates.xdb), grouped by parent folder.
    QCOMPARE(res.textsGroups, static_cast<std::size_t>(1));
    QCOMPARE(res.texturesGroups, static_cast<std::size_t>(1));
    QCOMPARE(res.widgetGroups, static_cast<std::size_t>(1));
    QVERIFY(xml.contains(QStringLiteral("<groupName>rus</groupName>")));
    QVERIFY(xml.contains(QStringLiteral("<texts href=\"Locales/rus/Locale.(UIRelatedTexts).xdb\"")));
    QVERIFY(xml.contains(QStringLiteral("<groupName>Textures</groupName>")));
    QVERIFY(xml.contains(
        QStringLiteral("<textures href=\"Widgets/Resources/Textures/Textures.xdb\"")));
    QVERIFY(xml.contains(QStringLiteral("<groupName>common</groupName>")));
    QVERIFY(xml.contains(
        QStringLiteral("<widgets href=\"Widgets/Resources/common/WidgetTemplates.xdb\"")));
    // Sound groups are the exception to "grouped by parent folder": a script
    // asks for the group by name, and the name is the file's -- both of these
    // would otherwise have come out as two groups called "Sounds".
    QCOMPARE(res.soundsGroups, static_cast<std::size_t>(2));
    QVERIFY(xml.contains(QStringLiteral("<groupName>MyAlerts</groupName>"))); // as listed
    QVERIFY(xml.contains(QStringLiteral("<groupName>MBMSounds</groupName>"))); // the file's
    QVERIFY(!xml.contains(QStringLiteral("<groupName>Sounds</groupName>")));

    // From scratch: sorted by path -> "Scripts/Libs/lib.lua" < "Scripts/a.lua"
    // < "Scripts/b.lua" (uppercase 'L' sorts before lowercase letters).
    in.preserveOrder = false;
    QVERIFY(app::generateAddonDescFile(in).has_value()); // no confirm callback -> proceeds
    const QString xml2 = QString::fromUtf8(readFile(root / "AddonDesc.(UIAddon).xdb"));
    const qsizetype qlib = xml2.indexOf(QStringLiteral("Scripts/Libs/lib.lua"));
    const qsizetype qa = xml2.indexOf(QStringLiteral("Scripts/a.lua"));
    const qsizetype qb = xml2.indexOf(QStringLiteral("Scripts/b.lua"));
    QVERIFY(qlib >= 0 && qa >= 0 && qb >= 0);
    QVERIFY(qlib < qa && qa < qb);
    // Rebuilding the list re-sorts it; it does not rename a sound group the
    // addon's scripts already call by name.
    QVERIFY(xml2.contains(QStringLiteral("<groupName>MyAlerts</groupName>")));
    QVERIFY(!xml2.contains(QStringLiteral("<groupName>Alerts</groupName>")));

    // From-scratch is cancellable through the confirm callback.
    const QByteArray beforeCancel = readFile(root / "AddonDesc.(UIAddon).xdb");
    const std::expected<app::AddonDescGenerated, app::AddonDescGenRefusal> cancelled =
        app::generateAddonDescFile(in, [](std::size_t) { return false; });
    QVERIFY(!cancelled.has_value());
    QCOMPARE(cancelled.error().why, app::AddonDescGenRefusal::Why::Cancelled);
    QCOMPARE(readFile(root / "AddonDesc.(UIAddon).xdb"), beforeCancel);

    // A descriptor that could not be written is not reported as written. The
    // generator used to answer "written" whatever the save had said, and the
    // window then reloaded the addon from a file that was not there.
    const QTemporaryDir blockedDir;
    QVERIFY(blockedDir.isValid());
    const fs::path blocked = io::toPath(blockedDir.path());
    std::error_code ec;
    // Where the descriptor goes there is a directory: no file can be put there.
    QVERIFY(fs::create_directories(blocked / "AddonDesc.(UIAddon).xdb", ec));
    app::AddonDescGenInput nowhere = in;
    nowhere.folder = blocked;
    const std::expected<app::AddonDescGenerated, app::AddonDescGenRefusal> refused =
        app::generateAddonDescFile(nowhere);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().why, app::AddonDescGenRefusal::Why::WriteFailed);
    QVERIFY2(QString::fromStdString(refused.error().detail).contains(QStringLiteral("AddonDesc")),
             refused.error().detail.c_str());
}

// The descriptor is the one file of an addon everybody edits by hand, and the
// generator used to build it anew from the handful of things it reads: a
// commented-out script, a note, the localized name were gone after one click.
// Now it changes its own parts in the file that is there.
void TestSerialization::addonDescGeneratorKeepsTheAuthorsText() {
    const fs::path root = freshDir("aoui_test_gendesc_text");
    writeText(root / "Widgets" / "MainForm.(WidgetForm).xdb",
              "<WidgetForm><Name>X</Name></WidgetForm>");
    writeText(root / "Scripts" / "a.lua", "-- a");
    writeText(root / "Scripts" / "b.lua", "-- b");
    writeText(root / "Locales" / "Texts.(UIRelatedTexts).xdb", "<UIRelatedTexts></UIRelatedTexts>");
    const QByteArray authored{
        "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\r\n"
        "<!-- MyAddon, by hand -->\r\n"
        "<UIAddon>\r\n"
        "    <Name>MyAddon</Name>\r\n"
        "    <localizedNameFileRef href=\"Name.txt\" />\r\n"
        "    <AutoStart>true</AutoStart>\r\n"
        "    <userAddonInfo>\r\n"
        "        <author>Me</author>\r\n"
        "        <version>1.0</version>\r\n"
        "        <buildTime>1782156742954</buildTime>\r\n"
        "    </userAddonInfo>\r\n"
        "    <ScriptFileRefs>\r\n"
        "        <Item href=\"Scripts/b.lua\" />\r\n"
        "        <!--<Item href=\"Scripts/Debug.lua\" />-->\r\n"
        "    </ScriptFileRefs>\r\n"
        "    <Form href=\"Widgets/MainForm.(WidgetForm).xdb\" />\r\n"
        "    <Packer>someTool</Packer>\r\n"
        "    <textsGroups>\r\n"
        "        <Item>\r\n"
        "            <groupName>Locales</groupName>\r\n"
        "            <texts href=\"Locales/Texts.(UIRelatedTexts).xdb#xpointer(/UIRelatedTexts)\" "
        "/>\r\n"
        "        </Item>\r\n"
        "    </textsGroups>\r\n"
        "</UIAddon>\r\n"};
    writeText(root / "AddonDesc.(UIAddon).xdb", authored.constData());

    app::AddonDescGenInput in;
    in.folder = root;
    in.name = "MyAddon";
    in.preserveOrder = true;
    const std::expected<app::AddonDescGenerated, app::AddonDescGenRefusal> generated =
        app::generateAddonDescFile(in);
    QVERIFY(generated.has_value());
    QVERIFY(generated->keptAuthoredText);
    QCOMPARE(generated->scriptCount, static_cast<std::size_t>(2));

    // One line came in -- the script the folder has and the list did not --
    // and nothing else moved: not the comments, not the tag the editor has no
    // field for, not the fragment of the group's href, not a line break.
    QByteArray expected = authored;
    expected.replace("        <Item href=\"Scripts/b.lua\" />\r\n",
                     "        <Item href=\"Scripts/b.lua\" />\r\n"
                     "        <Item href=\"Scripts/a.lua\" />\r\n");
    QCOMPARE(readFile(root / "AddonDesc.(UIAddon).xdb"), expected);

    // Generated again with nothing new in the folder, the file is not written.
    const fs::file_time_type written = fs::last_write_time(root / "AddonDesc.(UIAddon).xdb");
    const std::expected<app::AddonDescGenerated, app::AddonDescGenRefusal> again =
        app::generateAddonDescFile(in);
    QVERIFY(again.has_value());
    QVERIFY(again->keptAuthoredText);
    QCOMPARE(fs::last_write_time(root / "AddonDesc.(UIAddon).xdb"), written);
    QCOMPARE(readFile(root / "AddonDesc.(UIAddon).xdb"), expected);
}

// Image → Allods texture conversion: a PNG is packed to a DXT5 .bin (+ descriptor)
// and decoded back through the game-derived loader within DXT tolerance -- proving
// the encoder and the .bin container (zlib stream + 8-byte header) are correct.
void TestSerialization::textureImportRoundTrip() {
    const fs::path root = freshDir("aoui_test_teximport");
    fs::create_directories(root);
    // A 50x40 RGBA source: smooth colour + alpha ramps (DXT compresses these well).
    QImage srcImg(50, 40, QImage::Format_ARGB32);
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 50; ++x)
            srcImg.setPixel(x, y, qRgba(x * 255 / 49, y * 255 / 39, 128, x * 255 / 49));
    const QString png = QString::fromStdString((root / "src.png").string());
    QVERIFY(srcImg.save(png, "PNG"));

    const QString xdb = QString::fromStdString((root / "Tex.(UITexture).xdb").string());
    // With mips on: verifies both the mip chain and that the decoder still reads
    // level 0 correctly out of a multi-mip .bin (trailing mip data is ignored).
    const auto r = io::importImageAsTexture(png, xdb, QStringLiteral("DXT5"), io::Mipmaps::Generate);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.realW, 50);
    QCOMPARE(r.realH, 40);
    QCOMPARE(r.storW, 64); // next power of two
    QCOMPARE(r.storH, 64);
    QCOMPARE(r.mips, 7); // 64 -> 32 -> 16 -> 8 -> 4 -> 2 -> 1
    const QString desc = QString::fromUtf8(readFile(root / "Tex.(UITexture).xdb"));
    QVERIFY(desc.contains(QStringLiteral("<type>DXT5</type>")));
    QVERIFY(desc.contains(QStringLiteral("<mipsNumber>7</mipsNumber>")));

    // Decode the generated .bin with the editor's (game-derived) loader.
    const QByteArray bin = readFile(fs::path(r.binPath.toStdString()));
    QVERIFY(!bin.isEmpty());
    const auto dec = io::decodeAllodsTexture(bin, r.storW, r.storH, r.realW, r.realH, r.type);
    QVERIFY(dec.has_value());
    QCOMPARE(dec->width(), 50);
    QCOMPARE(dec->height(), 40);
    const QImage got = dec->convertToFormat(QImage::Format_ARGB32);

    long long sum = 0;
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 50; ++x) {
            const QRgb a = srcImg.pixel(x, y), b = got.pixel(x, y);
            sum += std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) +
                   std::abs(qBlue(a) - qBlue(b)) + std::abs(qAlpha(a) - qAlpha(b));
        }
    // PCA endpoints keep a smooth gradient well under a tight bound.
    const double avgErr = double(sum) / (50.0 * 40.0 * 4.0);
    QVERIFY2(avgErr < 6.0, qPrintable(QStringLiteral("avg DXT error %1 too high").arg(avgErr)));
}

// A descriptor claiming more block data than the .bin holds (oversized or wrong
// type) must be rejected, not read past the buffer -- guards the on-open heap
// over-read. Under ASan this test would fault without the loader's size check.
void TestSerialization::textureDecodeBoundsGuard() {
    const fs::path root = freshDir("aoui_test_texbounds");
    fs::create_directories(root);
    QImage img(8, 8, QImage::Format_ARGB32);
    img.fill(Qt::red);
    const QString png = QString::fromStdString((root / "s.png").string());
    QVERIFY(img.save(png, "PNG"));
    const QString xdb = QString::fromStdString((root / "T.(UITexture).xdb").string());
    const auto r = io::importImageAsTexture(png, xdb, QStringLiteral("DXT1"));
    QVERIFY2(r.ok, qPrintable(r.error));
    const QByteArray bin = readFile(fs::path(r.binPath.toStdString()));

    // Correct dimensions decode.
    QVERIFY(io::decodeAllodsTexture(bin, r.storW, r.storH, r.realW, r.realH, r.type).has_value());
    // Oversized descriptor -> rejected (would over-read the DXT block data).
    QVERIFY(!io::decodeAllodsTexture(bin, 512, 512, 512, 512, r.type).has_value());
    // Wrong type (DXT5 needs 2x the bytes/block) -> rejected too.
    QVERIFY(
        !io::decodeAllodsTexture(bin, r.storW, r.storH, r.realW, r.realH, QStringLiteral("DXT5"))
             .has_value());
}

// Texture descriptors (UITexture + its item wrapper) now write to disk and
// round-trip; the binary they point at is left in place untouched.
void TestSerialization::textureRoundTrip() {
    const fs::path root = freshDir("aoui_test_texture");
    const fs::path layers = root / "Widgets" / "Layers";
    fs::create_directories(layers);

    // The texture binary -- preserved beside its descriptor, not authored here.
    {
        QFile bin{QString::fromStdString((layers / "img.bin").string())};
        QVERIFY(bin.open(QIODevice::WriteOnly));
        bin.write("\x01\x02\x03\x04", 4);
    }

    auto tex = std::make_unique<model::UITexture>();
    tex->file = "img.(UITexture).xdb";
    tex->directory = layers;
    tex->binaryFile = "img.bin";
    tex->type = "DXT1";
    tex->width = 64;
    tex->height = 32;

    auto item = std::make_unique<model::UISingleTexture>();
    item->file = "img.(UISingleTexture).xdb";
    item->directory = layers;
    item->singleTexture.target = tex.get();

    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->file = "tex.(WidgetLayerSimpleTexture).xdb";
    layer->directory = layers;
    layer->textureItem.target = item.get();

    io::Project writer{root};
    QVERIFY(writer.saveTree(*layer).ok());

    QVERIFY(fs::exists(layers / "img.(UITexture).xdb"));        // descriptors now written
    QVERIFY(fs::exists(layers / "img.(UISingleTexture).xdb"));
    QVERIFY(fs::exists(layers / "img.bin"));                    // binary untouched

    io::Project reader{root};
    auto* reLayer = dynamic_cast<model::WidgetLayerSimpleTexture*>(reader.load(layer->fullPath()));
    QVERIFY(reLayer != nullptr);
    auto* reItem = dynamic_cast<model::UITextureItem*>(reLayer->textureItem.target);
    QVERIFY(reItem != nullptr);
    auto* reTex = dynamic_cast<model::UITexture*>(reItem->singleTexture.target);
    QVERIFY(reTex != nullptr);
    QCOMPARE(QString::fromStdString(reTex->binaryFile), QStringLiteral("img.bin"));
    QCOMPARE(reTex->width.value_or(0), 64);
    QCOMPARE(reTex->height.value_or(0), 32);
    QCOMPARE(QString::fromStdString(reTex->type), QStringLiteral("DXT1"));

    // Re-saving the reloaded graph is byte-identical for the texture descriptor.
    const QByteArray texBytes = readFile(reTex->fullPath());
    QVERIFY(reader.saveTree(*reLayer, io::SaveScope::Everything).ok());
    QCOMPARE(readFile(reTex->fullPath()), texBytes);
}

// The WidgetFontAlias model parses the shipped FontAlias.xdb structure: <alias>
// text, href-attribute file refs, and the bold/italic flags.
void TestSerialization::fontAliasParse() {
    const QString xml = QStringLiteral(
        "<WidgetFontAlias><Aliases>"
        "<Item><alias>AllodsFantasy</alias>"
        "<systemFontsFileName href=\"AllodsFantasy.txt\" />"
        "<fontFileName href=\"Allods.ttf\" /></Item>"
        "<Item><alias>ContentNarrowBoldItalic</alias>"
        "<systemFontsFileName href=\"ContentNarrowBoldItalic.txt\" />"
        "<bold>true</bold><italic>true</italic></Item>"
        "</Aliases></WidgetFontAlias>");

    auto obj = model::readDocument(xml);
    auto* fa = dynamic_cast<model::WidgetFontAlias*>(obj.get());
    QVERIFY(fa != nullptr);
    QCOMPARE(fa->Aliases.size(), static_cast<std::size_t>(2));

    QCOMPARE(QString::fromStdString(fa->Aliases[0].alias), QStringLiteral("AllodsFantasy"));
    QCOMPARE(QString::fromStdString(fa->Aliases[0].fontFileName.href), QStringLiteral("Allods.ttf"));
    QCOMPARE(QString::fromStdString(fa->Aliases[0].systemFontsFileName.href),
             QStringLiteral("AllodsFantasy.txt"));
    QVERIFY(!fa->Aliases[0].bold.has_value());

    QCOMPARE(QString::fromStdString(fa->Aliases[1].alias),
             QStringLiteral("ContentNarrowBoldItalic"));
    QVERIFY(fa->Aliases[1].bold.value_or(false));
    QVERIFY(fa->Aliases[1].italic.value_or(false));
}

void TestSerialization::containerAndResourceRoundTrip() {
    model::WidgetTextContainer text;
    text.elementsLimit = 15;
    text.elementFixedSize = 14.5F;
    text.rotateOnLimit = true;
    const auto first = reflect::xml::writeDocument(text);
    const auto parsed = model::readDocument(first);
    const auto* container = dynamic_cast<const model::WidgetTextContainer*>(parsed.get());
    QVERIFY(container);
    QCOMPARE(container->elementsLimit.value_or(0), 15);
    QCOMPARE(container->elementFixedSize.value_or(0.0F), 14.5F);
    QVERIFY(container->rotateOnLimit.value_or(false));
    QCOMPARE(reflect::xml::writeDocument(*container), first);

    for (const auto* tag :
         {"UIRelatedTexts", "UIRelatedSounds", "UIRelatedTextures", "UIRelatedWidgets"}) {
        const auto xml = QStringLiteral("<%1><mergePolicy>Custom</mergePolicy></%1>").arg(tag);
        const auto group = model::readDocument(xml);
        QVERIFY(group);
        const auto saved = reflect::xml::writeDocument(*group);
        QVERIFY(saved.contains(QStringLiteral("<mergePolicy>Custom</mergePolicy>")));
        const auto again = model::readDocument(saved);
        QVERIFY(again);
        QCOMPARE(reflect::xml::writeDocument(*again), saved);
    }
}

void TestSerialization::deepNestingRoundTrip() {
    model::WidgetButton btn;
    btn.Name = "OK";
    btn.useDefaultSounds = true;
    btn.TextStyle.multiline = false;
    btn.TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_MIDDLE;
    btn.pushingBindSections.push_back({"sec", {"r1", "r2"}});

    model::WidgetButtonVariant var;
    var.Reaction = "click";
    var.reactionWheelClick = "middle";
    var.ReactionOnUp = true;
    var.PushedOffset.x = 1.0f;
    var.PushedOffset.y = 2.0f;
    var.StateNormal.LayerMain.href = "Layers/n.(WidgetLayerSimpleTexture).xdb";
    var.StateNormal.FormatFileRef.href = "fmt.txt";
    var.soundOver.href = "snd.(UIWidgetSound).xdb";
    btn.Variants.push_back(var);
    btn.Placement.X.Size = 100.0f;

    const QString first = reflect::xml::writeDocument(btn);
    const auto parsed = model::readDocument(first);
    auto* b = dynamic_cast<model::WidgetButton*>(parsed.get());
    QVERIFY(b != nullptr);
    QCOMPARE(reflect::xml::writeDocument(*b), first); // deep fixpoint

    QCOMPARE(b->Variants.size(), static_cast<std::size_t>(1));
    QCOMPARE(QString::fromStdString(b->Variants.front().Reaction), QStringLiteral("click"));
    QCOMPARE(QString::fromStdString(b->Variants.front().reactionWheelClick),
             QStringLiteral("middle"));
    QVERIFY(b->Variants.front().ReactionOnUp.value_or(false));
    QCOMPARE(QString::fromStdString(b->Variants.front().StateNormal.LayerMain.href),
             QStringLiteral("Layers/n.(WidgetLayerSimpleTexture).xdb"));
    QCOMPARE(b->pushingBindSections.size(), static_cast<std::size_t>(1));
    QCOMPARE(b->pushingBindSections.front().bindedReactions.size(), static_cast<std::size_t>(2));
}

void TestSerialization::tiledAndAnimatedLayers() {
    model::WidgetLayerTiledTexture tiled;
    tiled.Color = "0xffffffff";
    tiled.Layout.LeftX = 4;
    tiled.Layout.MiddleX = 32;
    tiled.Layout.RightX = 4;
    tiled.layoutTypeX = model::WidgetLayerTiledLayoutType::WIDGET_LAYER_TILED_LAYOUT_TYPE_SCALED;

    const QString s = reflect::xml::writeDocument(tiled);
    const auto parsed = model::readDocument(s);
    auto* tp = dynamic_cast<model::WidgetLayerTiledTexture*>(parsed.get());
    QVERIFY(tp != nullptr);
    QCOMPARE(tp->Layout.MiddleX, 32);
    QVERIFY(tp->layoutTypeX.has_value());
    QCOMPARE(reflect::xml::writeDocument(*tp), s);

    model::WidgetLayerAnimatedTexture anim;
    anim.delayMs = 40;
    anim.repeatForever = true;
    model::TextureFrame frame;
    frame.rects.push_back({0.5f, 0.5f, 0, 0, 16, 16});
    anim.frames.push_back(frame);

    const QString a = reflect::xml::writeDocument(anim);
    const auto ap = model::readDocument(a);
    auto* anp = dynamic_cast<model::WidgetLayerAnimatedTexture*>(ap.get());
    QVERIFY(anp != nullptr);
    QCOMPARE(anp->delayMs, 40);
    QCOMPARE(anp->frames.size(), static_cast<std::size_t>(1));
    QCOMPARE(anp->frames.front().rects.size(), static_cast<std::size_t>(1));
    QCOMPARE(reflect::xml::writeDocument(*anp), a);
}

void TestSerialization::addonGroups() {
    model::UIAddon addon;
    addon.Name = "A";
    addon.addonGroups = {"g1", "g2"};

    model::UIRelatedTextsGroup group;
    group.groupName = "main";
    group.texts.href = "Texts.(UIRelatedTexts).xdb";
    addon.textsGroups.push_back(group);
    addon.styleSheets.push_back(model::Ref<model::WidgetCss>{nullptr, "style.(WidgetCss).xdb"});

    const QString first = reflect::xml::writeDocument(addon);
    const auto parsed = model::readDocument(first);
    auto* ap = dynamic_cast<model::UIAddon*>(parsed.get());
    QVERIFY(ap != nullptr);
    QCOMPARE(reflect::xml::writeDocument(*ap), first);

    QCOMPARE(ap->addonGroups.size(), static_cast<std::size_t>(2));
    QCOMPARE(ap->textsGroups.size(), static_cast<std::size_t>(1));
    QCOMPARE(QString::fromStdString(ap->textsGroups.front().groupName), QStringLiteral("main"));
    QCOMPARE(ap->styleSheets.size(), static_cast<std::size_t>(1));
}

void TestSerialization::reflectivePropertyTree() {
    model::WidgetButton btn;
    btn.Name = "OK";
    btn.fade = 0.25f;
    btn.TextStyle.multiline = true;

    const auto nodes = btn.propertyNodes(); // reflection -> inspector tree

    const reflect::PropertyNode* nameNode = nullptr;
    const reflect::PropertyNode* textStyle = nullptr;
    for (const auto& n : nodes) {
        if (n->name == QStringLiteral("Name"))
            nameNode = n.get();
        if (n->name == QStringLiteral("TextStyle"))
            textStyle = n.get();
    }
    QVERIFY(nameNode != nullptr);
    QCOMPARE(nameNode->value, QStringLiteral("OK"));
    QVERIFY(nameNode->editable);
    QVERIFY(nameNode->setter != nullptr);

    // Editing through the reflective setter writes back into the object.
    QVERIFY(nameNode->setter(QStringLiteral("Cancel")));
    QCOMPARE(QString::fromStdString(btn.Name), QStringLiteral("Cancel"));

    // Nested aggregate shows up as a group with children (TextStyle.multiline).
    QVERIFY(textStyle != nullptr);
    QVERIFY(!textStyle->children.empty());

    // An enum leaf (Placement.X.Align is std::optional<WidgetAlign>) exposes its
    // choices for the combo editor, and the setter round-trips a chosen value.
    btn.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    const auto liveNodes = btn.propertyNodes();
    const auto childByName = [](const reflect::PropertyNode* p,
                                const QString& name) -> const reflect::PropertyNode* {
        for (const auto& c : p->children)
            if (c->name == name)
                return c.get();
        return nullptr;
    };
    const reflect::PropertyNode* placement = nullptr;
    for (const auto& n : liveNodes)
        if (n->name == QStringLiteral("Placement"))
            placement = n.get();
    QVERIFY(placement != nullptr);
    const reflect::PropertyNode* xAxis = childByName(placement, QStringLiteral("X"));
    QVERIFY(xAxis != nullptr);
    const reflect::PropertyNode* align = childByName(xAxis, QStringLiteral("Align"));
    QVERIFY(align != nullptr);
    QVERIFY(align->enumValues.contains(QStringLiteral("WIDGET_ALIGN_BOTH")));
    QVERIFY(align->enumValues.contains(QStringLiteral("WIDGET_ALIGN_CENTER")));
    QVERIFY(align->setter != nullptr);
    QVERIFY(align->setter(QStringLiteral("WIDGET_ALIGN_CENTER")));
    QCOMPARE(btn.Placement.X.Align.value(), model::WidgetAlign::WIDGET_ALIGN_CENTER);
}

void TestSerialization::reflectiveChildRefs() {
    auto back = std::make_unique<model::WidgetLayerSimpleTexture>();
    auto child = std::make_unique<model::Widget>();

    model::Widget panel;
    panel.BackLayer.target = back.get();
    panel.Children.push_back(model::Ref<model::Widget>{child.get(), {}});

    std::vector<model::XdbObject*> found;
    panel.collectChildren([&](const QString&, model::XdbObject* obj) { found.push_back(obj); });

    QCOMPARE_NE(std::find(found.begin(), found.end(), back.get()), found.end());
    QCOMPARE_NE(std::find(found.begin(), found.end(), child.get()), found.end());
}

void TestSerialization::layoutMath() {
    // Color parse: 0xAARRGGBB.
    const QColor c = render::parseLayerColor("0xff804020");
    QCOMPARE(c.alpha(), 255);
    QCOMPARE(c.red(), 128);
    QCOMPARE(c.green(), 64);
    QCOMPARE(c.blue(), 32);
    QCOMPARE(render::parseLayerColor("").rgba(), QColor(255, 255, 255, 255).rgba()); // default

    // CalculatePosition: WIDGET_ALIGN_BOTH over parent [0,100] with Pos/HighPos.
    model::WidgetPlacement p;
    p.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    p.Pos = 10.0f;
    p.HighPos = 20.0f;
    const auto [pos, size] = render::calcAxis(p, 0.0f, 100.0f);
    QCOMPARE(pos, 10.0f);
    QCOMPARE(size, 70.0f);

    // A Form filling the screen with a LOW-aligned child carrying a BackLayer.
    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0x80ff0000";
    auto child = std::make_unique<model::Widget>();
    child->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.X.Pos = 10.0f;
    child->Placement.X.Size = 50.0f;
    child->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.Y.Pos = 10.0f;
    child->Placement.Y.Size = 40.0f;
    child->BackLayer.target = layer.get();

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{child.get(), {}});

    const render::Layout lay = render::layoutWidget(form, 1000.0f, 800.0f, {.selected = child.get()});
    QCOMPARE(lay.outlines.size(), static_cast<std::size_t>(2)); // form + child
    QCOMPARE(lay.draws.fills().size(), static_cast<std::size_t>(1)); // child BackLayer
    QCOMPARE(lay.draws.fills().front().rect.x, 10.0f);
    QCOMPARE(lay.draws.fills().front().rect.w, 50.0f);
    QVERIFY(lay.selected.has_value());
    QCOMPARE(lay.selected->w, 50.0f);
    // The selected child's parent (the form) fills the canvas -> orange border.
    QVERIFY(lay.selectedParent.has_value());
    QCOMPARE(lay.selectedParent->w, 1000.0f);
    QCOMPARE(lay.selectedParent->h, 800.0f);

    // Canvas hit-test: the topmost widget (deepest child) under the point wins;
    // a point over the form but outside the child hits the form; outside all
    // widgets returns null.
    QCOMPARE(lay.picks.size(), static_cast<std::size_t>(2));
    QCOMPARE(render::pickAt(lay.picks, 30.0f, 30.0f),
             static_cast<const model::Widget*>(child.get()));
    QCOMPARE(render::pickAt(lay.picks, 500.0f, 500.0f),
             static_cast<const model::Widget*>(&form));
    QVERIFY(render::pickAt(lay.picks, -5.0f, -5.0f) == nullptr);

    // Drag-move math: shifting an axis by +d moves the rendered low edge by +d,
    // for each alignment (HIGH adjusts HighPos, BOTH preserves the size).
    const auto movedPos = [](model::WidgetAlign align, float d) {
        model::WidgetPlacement mp;
        mp.Align = align;
        mp.Pos = 5.0f;
        mp.HighPos = 5.0f;
        mp.Size = 30.0f;
        render::moveAxis(mp, d);
        const auto [axisPos, axisSize] = render::calcAxis(mp, 0.0f, 200.0f);
        return std::pair{axisPos, axisSize};
    };
    const auto [lowPos, lowSize] = movedPos(model::WidgetAlign::WIDGET_ALIGN_LOW, 12.0f);
    QCOMPARE(lowPos, 17.0f); // start + (5+12)
    QCOMPARE(lowSize, 30.0f);
    const auto [highPos, highSize] = movedPos(model::WidgetAlign::WIDGET_ALIGN_HIGH, 12.0f);
    QCOMPARE(highPos, 177.0f); // baseline 200-5-30=165, +12
    QCOMPARE(highSize, 30.0f);
    const auto [bothPos, bothSize] = movedPos(model::WidgetAlign::WIDGET_ALIGN_BOTH, 12.0f);
    QCOMPARE(bothPos, 17.0f);   // 0 + (5+12)
    QCOMPARE(bothSize, 190.0f); // size preserved (was 200-5-5=190)

    // Resize math: moving one edge keeps the opposite edge fixed (LOW align).
    const auto resized = [](void (*fn)(model::WidgetPlacement&, float), float d) {
        model::WidgetPlacement rp;
        rp.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        rp.Pos = 5.0f;
        rp.Size = 30.0f; // edges [5, 35]
        fn(rp, d);
        const auto [axisPos, axisSize] = render::calcAxis(rp, 0.0f, 200.0f);
        return std::pair{axisPos, axisPos + axisSize}; // low, high
    };
    const auto [hiLow, hiHigh] = resized(&render::resizeHighEdge, 10.0f);
    QCOMPARE(hiLow, 5.0f);   // low edge fixed
    QCOMPARE(hiHigh, 45.0f); // high edge moved +10
    const auto [loLow, loHigh] = resized(&render::resizeLowEdge, 10.0f);
    QCOMPARE(loLow, 15.0f);  // low edge moved +10
    QCOMPARE(loHigh, 35.0f); // high edge fixed
}

namespace {

// A 4x4 solid-red DXT1 block: both endpoints = red565 (0xF800), all indices 0.
QByteArray solidRedDxt1Block() {
    return QByteArray("\x00\xF8\x00\xF8\x00\x00\x00\x00", 8);
}

QByteArray rawDeflate(const QByteArray& in) {
    z_stream s{};
    deflateInit2(&s, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
    s.avail_in = static_cast<uInt>(in.size());
    QByteArray out;
    char buf[4096];
    int ret = Z_OK;
    do {
        s.next_out = reinterpret_cast<Bytef*>(buf);
        s.avail_out = sizeof(buf);
        ret = deflate(&s, Z_FINISH);
        out.append(buf, static_cast<qsizetype>(sizeof(buf) - s.avail_out));
    } while (ret != Z_STREAM_END);
    deflateEnd(&s);
    return out;
}

} // namespace

// A widget that derives from a prototype inherits the fields it leaves null
// (Priority / BackLayer / Placement components) up the chain, and overrides win.
void TestSerialization::prototypeInheritance() {
    auto protoLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
    protoLayer->Color = "0xff223344";
    auto proto = std::make_unique<model::Widget>();
    proto->Priority = 7;
    proto->BackLayer.target = protoLayer.get();
    proto->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    proto->Placement.X.Pos = 5.0f;
    proto->Placement.X.Size = 60.0f;
    proto->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    proto->Placement.Y.Size = 40.0f;

    auto child = std::make_unique<model::Widget>();
    child->Header.Prototype.target = proto.get(); // derive from the prototype
    child->Placement.X.Pos = 99.0f;               // override Pos only; inherit the rest

    QCOMPARE(render::effectivePriority(*child), 7.0f);
    QCOMPARE(render::effectiveBackLayer(*child),
             static_cast<const model::WidgetLayer*>(protoLayer.get()));
    const model::WidgetPlacementXY pl = render::effectivePlacement(*child);
    QCOMPARE(pl.X.Pos.value_or(-1.0f), 99.0f);  // own override
    QCOMPARE(pl.X.Size.value_or(-1.0f), 60.0f); // inherited
    QCOMPARE_EQ(pl.X.Align, model::WidgetAlign::WIDGET_ALIGN_LOW);

    // The renderer draws the inherited BackLayer.
    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{child.get(), {}});
    const render::Layout lay = render::layoutWidget(form, 1000.0f, 800.0f);
    QCOMPARE(lay.draws.fills().size(), static_cast<std::size_t>(1));
    QCOMPARE(lay.draws.fills().front().color, render::parseLayerColor("0xff223344"));
}

// Children draw/enumerate in ascending resolved-Priority order.
void TestSerialization::prioritySort() {
    auto a = std::make_unique<model::Widget>();
    a->Priority = 10;
    auto b = std::make_unique<model::Widget>();
    b->Priority = 5;
    model::Widget form;
    form.Children.push_back(model::Ref<model::Widget>{a.get(), {}}); // declared A then B
    form.Children.push_back(model::Ref<model::Widget>{b.get(), {}});

    const auto kids = render::effectiveChildren(form);
    QCOMPARE(kids.size(), static_cast<std::size_t>(2));
    QCOMPARE(kids[0].widget, static_cast<const model::Widget*>(b.get())); // priority 5 first
    QCOMPARE(kids[1].widget, static_cast<const model::Widget*>(a.get())); // priority 10 last
}

// WidgetSizing INTERNAL fixes the size; CHILDREN sizes from the sizingWidget.
void TestSerialization::widgetSizing() {
    model::Widget internal;
    internal.Placement.X.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    internal.Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    const model::WidgetPlacementXY pi = render::effectivePlacement(internal);
    QCOMPARE(pi.X.Size.value_or(-1.0f), 45.0f);
    QCOMPARE(pi.Y.Size.value_or(-1.0f), 15.0f);
    internal.Placement.X.MaxSize = 30.0F;
    internal.Placement.Y.MinSize = 20.0F;
    const auto limited = render::effectivePlacement(internal);
    QCOMPARE(limited.X.Size.value_or(-1.0F), 30.0F);
    QCOMPARE(limited.Y.Size.value_or(-1.0F), 20.0F);

    auto kid = std::make_unique<model::Widget>();
    kid->Placement.X.Size = 30.0f;
    kid->Placement.X.Pos = 10.0f;
    model::Widget parent;
    parent.Placement.X.Sizing = model::WidgetSizing::WIDGET_SIZING_CHILDREN;
    parent.Placement.sizingWidget.target = kid.get();
    parent.Children.push_back(model::Ref<model::Widget>{kid.get(), {}});
    const model::WidgetPlacementXY pc = render::effectivePlacement(parent);
    QCOMPARE(pc.X.Size.value_or(-1.0f), 40.0f); // 30 + 10 + 0

    kid->Placement.X.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    kid->Placement.X.MaxSize = 20.0F;
    parent.Placement.sizingWidget = {};
    parent.Placement.sizingWidgets = parent.Children;
    model::Widget derived;
    derived.Header.Prototype.target = &parent;
    const auto lay = render::layoutWidget(derived, 200.0F, 200.0F);
    QCOMPARE(lay.picks.size(), std::size_t{2});
    QCOMPARE(lay.picks.front().rect.w, 30.0F); // constrained child + its offset
    QCOMPARE(lay.picks.back().rect.w, 20.0F);
    derived.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    derived.Placement.X.MaxSize = 80.0F;
    QCOMPARE(render::layoutWidget(derived, 200.0F, 200.0F).picks.front().rect.w, 80.0F);
}

void TestSerialization::client18OptionalFieldsRoundTrip() {
    const auto obj = model::readDocument(QStringLiteral(
        "<WidgetTextView><Placement><X><MinSize>0</MinSize></X><Y><MaxSize>42.5</MaxSize></Y>"
        "</Placement><TextStyle><allowSpacesInLineBegin>false</allowSpacesInLineBegin></TextStyle>"
        "</WidgetTextView>"));
    const auto* view = dynamic_cast<const model::WidgetTextView*>(obj.get());
    QVERIFY(view != nullptr);
    QCOMPARE(view->Placement.X.MinSize, std::optional{0.0F});
    QCOMPARE(view->Placement.Y.MaxSize, std::optional{42.5F});
    QCOMPARE(view->TextStyle.allowSpacesInLineBegin, std::optional{false});
    const QString first = reflect::xml::writeDocument(*view);
    QVERIFY(first.contains(u"<MinSize>0</MinSize>"));
    QVERIFY(first.contains(u"<MaxSize>42.5</MaxSize>"));
    QVERIFY(first.contains(u"<allowSpacesInLineBegin>false</allowSpacesInLineBegin>"));
    const auto again = model::readDocument(first);
    QVERIFY(again != nullptr);
    QCOMPARE(reflect::xml::writeDocument(*again), first);
    const auto legacy =
        model::readDocument(QStringLiteral("<WidgetTextView><Name>Old</Name></WidgetTextView>"));
    QVERIFY(legacy != nullptr);
    const QString old = reflect::xml::writeDocument(*legacy);
    QVERIFY(!old.contains(u"MinSize") && !old.contains(u"MaxSize") &&
            !old.contains(u"allowSpacesInLineBegin"));
}

void TestSerialization::buttonStateLayout() {
    auto stateLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
    stateLayer->Color = "0xff44aa44";
    auto backLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
    backLayer->Color = "0xffff0000"; // a button's BackLayer draws beneath its state

    model::WidgetButton btn;
    btn.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    btn.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    btn.BackLayer.target = backLayer.get();
    model::WidgetButtonVariant var;
    var.StateNormal.LayerMain.target = stateLayer.get();
    btn.Variants.push_back(var);

    // The game draws a button's BackLayer beneath its state layer -- an AceGUI tab's
    // body is exactly this (a BackLayer with an empty state variant), so it must not
    // render blank. Fill order: BackLayer first, then the resolved state.
    const render::Layout lay = render::layoutWidget(btn, 100.0f, 100.0f);
    QCOMPARE(lay.draws.fills().size(), static_cast<std::size_t>(2));
    QCOMPARE(lay.draws.fills()[0].color,
             render::parseLayerColor("0xffff0000")); // BackLayer beneath
    QCOMPARE(lay.draws.fills()[1].color,
             render::parseLayerColor("0xff44aa44")); // StateNormal above
}

// The button-state preview draws the selected state's layer (with PushedOffset),
// falling back to StateNormal when a state has no own layer.
void TestSerialization::buttonStatePreview() {
    auto normal = std::make_unique<model::WidgetLayerSimpleTexture>();
    normal->Color = "0xff111111";
    auto pushed = std::make_unique<model::WidgetLayerSimpleTexture>();
    pushed->Color = "0xff222222";

    model::WidgetButton btn;
    btn.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    btn.Placement.X.Pos = 0.0f;
    btn.Placement.X.Size = 50.0f;
    btn.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    btn.Placement.Y.Size = 20.0f;
    model::WidgetButtonVariant var;
    var.StateNormal.LayerMain.target = normal.get();
    var.StatePushed.LayerMain.target = pushed.get();
    var.PushedOffset.x = 4.0f;
    var.PushedOffset.y = 6.0f;
    // StateDisabled has no layer -> must fall back to StateNormal's.
    btn.Variants.push_back(var);

    const auto fillAt = [&](render::ButtonStateSel sel) {
        return render::layoutWidget(btn, 200.0f, 200.0f, {.buttonState = sel})
            .draws.fills()
            .front();
    };

    const auto normalFill = fillAt(render::ButtonStateSel::Normal);
    QCOMPARE(normalFill.color, render::parseLayerColor("0xff111111"));
    QCOMPARE(normalFill.rect.x, 0.0f);

    const auto pushedFill = fillAt(render::ButtonStateSel::Pushed);
    QCOMPARE(pushedFill.color, render::parseLayerColor("0xff222222"));
    QCOMPARE(pushedFill.rect.x, 4.0f); // shifted by PushedOffset.x
    QCOMPARE(pushedFill.rect.y, 6.0f);

    const auto disabledFill = fillAt(render::ButtonStateSel::Disabled);
    QCOMPARE(disabledFill.color, render::parseLayerColor("0xff111111")); // fell back to Normal
}

// A layer's BlendEffect is carried into the layout so the renderer can pick the
// additive pipeline; ALPHABLND is the default.
void TestSerialization::layoutBlendModes() {
    auto over = std::make_unique<model::WidgetLayerSimpleTexture>();
    over->Color = "0xffffffff";
    auto add = std::make_unique<model::WidgetLayerSimpleTexture>();
    add->Color = "0xffffffff";
    add->BlendEffect = model::BlendEffectType::BLEND_EFFECT_ADD;

    model::Widget w;
    w.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    w.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    w.BackLayer.target = over.get();
    w.FrontLayer.target = add.get();

    const render::Layout lay = render::layoutWidget(w, 100.0f, 100.0f);
    QCOMPARE(lay.draws.fills().size(), static_cast<std::size_t>(2));
    QCOMPARE(lay.draws.fills()[0].blend, model::BlendEffectType::BLEND_EFFECT_ALPHABLND); // default
    QCOMPARE(lay.draws.fills()[1].blend, model::BlendEffectType::BLEND_EFFECT_ADD);
}

// Isolate mode lays out only the selected widget's subtree; the rest still
// recurses for positioning but contributes no drawable / pickable rects.
void TestSerialization::layoutIsolate() {
    auto a = std::make_unique<model::Widget>();
    a->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    a->Placement.X.Size = 30.0f;
    auto b = std::make_unique<model::Widget>();
    b->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_HIGH;
    b->Placement.X.Size = 30.0f;

    model::Widget root;
    root.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    root.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    root.Children.push_back(model::Ref<model::Widget>{a.get(), {}});
    root.Children.push_back(model::Ref<model::Widget>{b.get(), {}});

    const render::Layout full = render::layoutWidget(root, 200.0f, 200.0f);
    QCOMPARE(full.outlines.size(), static_cast<std::size_t>(3)); // root + a + b

    const render::Layout iso =
        render::layoutWidget(root, 200.0f, 200.0f, {.selected = a.get(), .isolate = a.get()});
    QCOMPARE(iso.outlines.size(), static_cast<std::size_t>(1)); // only the isolated widget
    QCOMPARE(iso.picks.size(), static_cast<std::size_t>(1));
    QVERIFY(iso.selected.has_value());
}

// Load failures are categorized and counted (missing file, unknown root type).
void TestSerialization::projectDiagnostics() {
    const fs::path dir = freshDir("aoui_diag");
    fs::create_directories(dir);

    // Missing file.
    io::Project missing{dir};
    QVERIFY(missing.load(dir / "nope.(UIAddon).xdb") == nullptr);
    QCOMPARE(missing.errorCount(), 1);
    QCOMPARE(missing.diagnostics().front().kind, io::Project::Diagnostic::Kind::MissingFile);

    // Unknown root type.
    const fs::path bogus = dir / "bogus.(Bogus).xdb";
    QFile f{QString::fromStdString(bogus.string())};
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("<Bogus><field>x</field></Bogus>");
    f.close();

    io::Project unknown{dir};
    QVERIFY(unknown.load(bogus) == nullptr);
    QCOMPARE(unknown.errorCount(), 1);
    QCOMPARE(unknown.diagnostics().front().kind, io::Project::Diagnostic::Kind::UnknownType);

    // A second reference to the same missing file is not double-counted.
    QVERIFY(missing.load(dir / "nope.(UIAddon).xdb") == nullptr);
    QCOMPARE(missing.errorCount(), 1);

    fs::remove_all(dir);
}

// A ref whose resolved object is the wrong type is reported as a type mismatch.
void TestSerialization::typeMismatchDiagnostic() {
    const fs::path dir = freshDir("aoui_typemismatch");
    fs::create_directories(dir);
    const auto write = [&](const char* name, const char* xml) {
        QFile f{QString::fromStdString((dir / name).string())};
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(xml);
    };
    // The addon's Form (a Ref<WidgetForm>) points at a WidgetPanel file.
    write("AddonDesc.(UIAddon).xdb",
          "<UIAddon><Name>x</Name><Form href=\"Wrong.(WidgetPanel).xdb\" /></UIAddon>");
    write("Wrong.(WidgetPanel).xdb", "<WidgetPanel><Name>nope</Name></WidgetPanel>");

    io::Project project{dir};
    auto* addon = dynamic_cast<model::UIAddon*>(project.load(dir / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr); // the addon itself loads
    QCOMPARE(project.errorCount(), 1);
    QCOMPARE(project.diagnostics().front().kind, io::Project::Diagnostic::Kind::TypeMismatch);

    fs::remove_all(dir);
}

// Windows-authored hrefs (backslash separators, wrong filename case) resolve on
// a case-sensitive filesystem the way the game loads them.
void TestSerialization::windowsHrefResolution() {
    const fs::path dir = freshDir("aoui_winhref");
    fs::create_directories(dir / "Sub");
    const auto write = [&](const fs::path& path, const char* xml) {
        QFile f{QString::fromStdString(path.string())};
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(xml);
    };
    // The real child file is capitalised; the root references it with a
    // backslash separator and the wrong case ("Sub\\child" vs "Sub/Child").
    write(dir / "Sub" / "Child.(Widget).xdb", "<Widget><Name>c</Name></Widget>");
    write(dir / "Root.(Widget).xdb",
          "<Widget><Name>r</Name><Children>"
          "<Item href=\"Sub\\child.(Widget).xdb\" /></Children></Widget>");

    io::Project project{dir};
    auto* root = dynamic_cast<model::Widget*>(project.load(dir / "Root.(Widget).xdb"));
    QVERIFY(root != nullptr);
    QCOMPARE(project.errorCount(), 0); // resolved despite backslash + case
    QCOMPARE(root->Children.size(), static_cast<std::size_t>(1));
    QVERIFY(dynamic_cast<model::Widget*>(root->Children[0].target) != nullptr);

    fs::remove_all(dir);
}

// An "/Mods/..." href names a resource of the GAME, not of the addon: whatever
// the editor manages to make of it locally, a save has to put the game's own
// name back, byte for byte. Today the reference stays unresolved; once a game
// data root is configured it resolves to a real file somewhere else entirely --
// and this test pins both cases, because the second one is how an addon's XDBs
// would get quietly rewritten with a path off this machine.
void TestSerialization::ingameHrefRoundTrip() {
    const fs::path dir = freshDir("aoui_ingame_href");
    constexpr auto kLayerHref = "/Mods/SampleCommon/Elements/Corks/EmptyScalingLayer."
                                "(WidgetLayerSimpleTexture).xdb";
    writeText(dir / "Root.(Widget).xdb",
              "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
              "<Widget>\n\t<Name>r</Name>\n"
              "\t<BackLayer href=\"/Mods/SampleCommon/Elements/Corks/EmptyScalingLayer."
              "(WidgetLayerSimpleTexture).xdb\" />\n</Widget>\n");

    io::Project project{dir};
    auto* const root = dynamic_cast<model::Widget*>(project.load(dir / "Root.(Widget).xdb"));
    QVERIFY(root != nullptr);
    // Unresolved (no game root configured), but the href is remembered verbatim.
    QVERIFY(root->BackLayer.target == nullptr);
    QCOMPARE(QString::fromStdString(root->BackLayer.href), QString::fromLatin1(kLayerHref));

    QVERIFY(project.saveTree(*root, io::SaveScope::Everything).ok());
    const QByteArray first = readFile(dir / "Root.(Widget).xdb");
    QVERIFY(first.contains(kLayerHref));

    // Now the case the resolver will create: the reference points at a real
    // object that lives OUTSIDE the addon, in the game's data root.
    const fs::path gameRoot = freshDir("aoui_ingame_href_game");
    model::WidgetLayerSimpleTexture resolved;
    resolved.isIngame = true;
    resolved.directory = gameRoot / "Mods" / "SampleCommon" / "Elements" / "Corks";
    resolved.file = "EmptyScalingLayer.(WidgetLayerSimpleTexture).xdb";
    root->BackLayer.target = &resolved;

    QVERIFY(project.saveTree(*root, io::SaveScope::Everything).ok());
    const QByteArray second = readFile(dir / "Root.(Widget).xdb");
    QCOMPARE(second, first); // the game's name, not the local path
    QVERIFY(!second.contains(gameRoot.string().c_str()));
    // And the game's own file is never written by a save of the addon.
    QVERIFY(!fs::exists(resolved.fullPath()));

    fs::remove_all(dir);
}

// With a game resources folder configured, "/Mods/..." stops being a dead end:
// the object loads, everything it references loads with it, and all of it is
// marked as the game's -- read-only, never written back, still written out
// under the game's own name.
void TestSerialization::ingameResolvesAgainstGameRoot() {
    const fs::path addonDir = freshDir("aoui_ingame_addon");
    const fs::path gameRoot = freshDir("aoui_ingame_game");
    const fs::path corks = gameRoot / "Mods" / "SampleCommon" / "Elements" / "Corks";

    // A game layer that references a game texture, relatively, from inside the
    // game's own tree -- the shape ButtonRegular.Prototype really has.
    writeText(corks / "Empty.(WidgetLayerSimpleTexture).xdb",
              "<WidgetLayerSimpleTexture><Scaling>true</Scaling>"
              "<textureItem href=\"EmptyTexture.(UISingleTexture).xdb\" />"
              "</WidgetLayerSimpleTexture>");
    writeText(corks / "EmptyTexture.(UISingleTexture).xdb", "<UISingleTexture />");
    writeText(addonDir / "Root.(Widget).xdb",
              "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Widget>\n\t<Name>r</Name>\n"
              "\t<BackLayer href=\"/Mods/SampleCommon/Elements/Corks/Empty."
              "(WidgetLayerSimpleTexture).xdb\" />\n</Widget>\n");
    const QByteArray authored = readFile(addonDir / "Root.(Widget).xdb");

    io::Project project{addonDir};
    project.setGameResources(io::GameResources{gameRoot});
    auto* const root = dynamic_cast<model::Widget*>(project.load(addonDir / "Root.(Widget).xdb"));
    QVERIFY(root != nullptr);
    QCOMPARE(project.errorCount(), 0);

    auto* const layer = dynamic_cast<model::WidgetLayerSimpleTexture*>(root->BackLayer.target);
    QVERIFY(layer != nullptr);
    QVERIFY(layer->isIngame);
    QCOMPARE(layer->fullPath(), corks / "Empty.(WidgetLayerSimpleTexture).xdb");
    QVERIFY(fs::exists(layer->fullPath())); // the renderer reads its texture from here
    // Reached by a RELATIVE href from inside the game's tree -- still the game's.
    QVERIFY(layer->textureItem.target != nullptr);
    QVERIFY(layer->textureItem.target->isIngame);

    // Saving the addon leaves the game's files alone and writes the game's name.
    const QByteArray layerBefore = readFile(corks / "Empty.(WidgetLayerSimpleTexture).xdb");
    QVERIFY(project.saveTree(*root, io::SaveScope::Everything).ok());
    QCOMPARE(readFile(addonDir / "Root.(Widget).xdb"), authored);
    QCOMPARE(readFile(corks / "Empty.(WidgetLayerSimpleTexture).xdb"), layerBefore);

    // Without a root the reference stays unresolved -- and now says so, once,
    // without claiming the addon is broken.
    io::Project bare{addonDir};
    auto* const lonely = dynamic_cast<model::Widget*>(bare.load(addonDir / "Root.(Widget).xdb"));
    QVERIFY(lonely != nullptr);
    QVERIFY(lonely->BackLayer.target == nullptr);
    QCOMPARE(bare.diagnostics().size(), static_cast<std::size_t>(1));
    QCOMPARE(bare.diagnostics()[0].kind, io::Project::Diagnostic::Kind::IngameUnresolved);
    QCOMPARE(bare.errorCount(), 0);

    fs::remove_all(addonDir);
    fs::remove_all(gameRoot);
}

// Opt-in, on a real addon: AOUI_CORPUS_ADDON names its folder and AOUI_GAME_ROOT
// the game resources. What is asserted is what a save must never do to somebody
// else's addon -- change where a file points, or drift on every save. Byte
// equality with the authored file is NOT the bar: these were written by other
// tools (their XML declaration reads `encoding="UTF-8" ?>`), so the editor's
// first save reformats them and every save after that is identical.
void TestSerialization::realAddonSurvivesLoadAndSave() {
    const QByteArray addonEnv = qgetenv("AOUI_CORPUS_ADDON");
    if (addonEnv.isEmpty())
        QSKIP("set AOUI_CORPUS_ADDON (and optionally AOUI_GAME_ROOT)");
    const fs::path source = io::toPath(QString::fromLocal8Bit(addonEnv));
    const fs::path work = freshDir("aoui_corpus_addon");

    std::error_code ec;
    fs::copy(source, work, fs::copy_options::recursive, ec);
    QVERIFY2(!ec, ec.message().c_str());

    const std::optional<fs::path> desc = io::findAddonDesc(work);
    QVERIFY(desc.has_value());

    const auto gameResources = []() -> std::optional<io::GameResources> {
        const QByteArray root = qgetenv("AOUI_GAME_ROOT");
        if (root.isEmpty())
            return std::nullopt;
        return io::GameResources{io::toPath(QString::fromLocal8Bit(root))};
    };
    // Normalizations the editor applies on purpose and documents: an XPointer
    // fragment is stripped on read and a Windows separator becomes a forward
    // slash (both in clearHref), an empty href is not written at all (it
    // carries nothing), and a case-insensitive resolve replaces
    // "mage.(UITexture).xdb" with the file's real name on disk -- these addons
    // are authored on Windows, where all of these are the same reference.
    // Compare paths relative to the owning XDB. UniverseMeter 3.1 uses
    // "../CheckBoxTemp/foo" inside CheckBoxTemp, which saves as "foo".
    const auto hrefsIn = [](const QByteArray& xml, const QDir& owner) {
        static const QRegularExpression re(QStringLiteral("href=\"([^\"]*)\""));
        QStringList found;
        auto it = re.globalMatch(QString::fromUtf8(xml));
        while (it.hasNext()) {
            QString href = it.next().captured(1).section(QLatin1Char('#'), 0, 0);
            if (!href.isEmpty()) {
                href.replace(QLatin1Char('\\'), QLatin1Char('/'));
                found << QDir::cleanPath(owner.filePath(href)).toLower();
            }
        }
        found.sort();
        return found;
    };

    // Which elements a file carries a value in -- names only, since comparing
    // values would trip over formatting the serializer legitimately normalises.
    //
    // This is REPORTED, not asserted, and the reason is worth writing down. A
    // field the model does not declare is dropped on save, silently, because
    // the reader walks the struct's members and the writer emits only those.
    // That sounds like data loss until you look at what actually turns up:
    // authored XDBs carry fields the engine's own schema does not have --
    // pickObjectsOnly on a panel, ReactionRightClick outside a button variant
    // -- which the docs and the C# original both put on other types entirely.
    // Dropping those is cleaning, not damage. So the list is printed for a
    // human to judge, and only the href check, where every entry means
    // something, decides whether the test passes.
    const auto valuedElementsIn = [](const QByteArray& xml) {
        static const QRegularExpression element(
            QStringLiteral("<(\\w+)>([^<]+)</\\1>"));
        QStringList found;
        auto it = element.globalMatch(QString::fromUtf8(xml));
        while (it.hasNext()) {
            const QRegularExpressionMatch match = it.next();
            if (!match.captured(2).trimmed().isEmpty())
                found << match.captured(1);
        }
        found.sort();
        return found;
    };

    io::Project project{work};
    project.setGameResources(gameResources());
    model::XdbObject* const addon = project.load(*desc);
    QVERIFY(addon != nullptr);
    // An addon of somebody else's may have its own broken references; they are
    // reported, not asserted away -- what is under test is what SAVING does.
    for (const io::Project::Diagnostic& d : project.diagnostics())
        qWarning().noquote() << "load:" << QString::fromStdString(d.detail);
    QVERIFY(project.saveTree(*addon, io::SaveScope::Everything).ok());

    // Every reference still points where the author put it. Every mismatch is
    // reported, not just the first: one dropped field can affect hundreds of
    // files, and the list is the useful output.
    int compared = 0;
    int damaged = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(work, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".xdb")
            continue;
        const fs::path rel = entry.path().lexically_relative(work);
        const QByteArray nowBytes = readFile(entry.path());
        const QByteArray wasBytes = readFile(source / rel);
        const QDir owner{QString::fromStdString(io::pathToUtf8(rel.parent_path()))};
        const QStringList now = hrefsIn(nowBytes, owner);
        const QStringList was = hrefsIn(wasBytes, owner);
        if (now != was) {
            ++damaged;
            qWarning().noquote() << QString::fromStdString(io::pathToUtf8(rel)) << ":"
                                 << was.join(QStringLiteral(", ")) << "->"
                                 << now.join(QStringLiteral(", "));
        }
        QStringList unmodelled = valuedElementsIn(wasBytes);
        for (const QString& name : valuedElementsIn(nowBytes))
            unmodelled.removeOne(name);
        if (!unmodelled.isEmpty())
            qInfo().noquote() << QString::fromStdString(io::pathToUtf8(rel))
                              << ": not in the model, so not written back:"
                              << unmodelled.join(QStringLiteral(", "));
        ++compared;
    }
    QCOMPARE(damaged, 0);
    QCOMPARE_GT(compared, 0);

    // And a second pass changes nothing at all: no drift file by file.
    std::vector<std::pair<fs::path, QByteArray>> afterFirst;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(work, ec))
        if (entry.is_regular_file(ec))
            afterFirst.emplace_back(entry.path(), readFile(entry.path()));

    io::Project again{work};
    again.setGameResources(gameResources());
    model::XdbObject* const reopened = again.load(*desc);
    QVERIFY(reopened != nullptr);
    QVERIFY(again.saveTree(*reopened, io::SaveScope::Everything).ok());
    for (const auto& [path, bytes] : afterFirst)
        QVERIFY2(readFile(path) == bytes, io::pathToUtf8(path.filename()).c_str());
    qInfo() << "xdb files whose hrefs survived:" << compared;

    fs::remove_all(work, ec);
}

// Save As writes a self-contained copy to a new root: XDBs and referenced files
// are copied, paths rebased, and hrefs stay relative (no source path leaks).
void TestSerialization::saveAsRebase() {
    const fs::path src = freshDir("aoui_saveas_src");
    const fs::path dst = freshDir("aoui_saveas_dst");

    // A tiny addon on disk: AddonDesc -> Form (Widgets/) + a script TextRef.
    model::UIAddon addon;
    addon.file = "AddonDesc.(UIAddon).xdb";
    addon.directory = src;
    addon.Name = "SaveAsTest";
    model::WidgetForm form;
    form.file = "MainForm.(WidgetForm).xdb";
    form.directory = src / "Widgets";
    form.Name = "SaveAsTest";
    addon.Form.target = &form;
    model::TextRef script;
    script.directory = src / "Scripts";
    script.file = "ScriptMain.lua";
    script.href = "Scripts/ScriptMain.lua";
    addon.ScriptFileRefs.push_back(script);

    QVERIFY(io::Project{src}.saveTree(addon).ok());
    fs::create_directories(src / "Scripts");
    { // the script file the TextRef points at (saveTree doesn't write texts)
        QFile f(QString::fromStdString((src / "Scripts" / "ScriptMain.lua").string()));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("-- hi\n");
    }

    // Load the graph, then Save As to a fresh directory.
    io::Project project{src};
    model::XdbObject* loaded = project.load(src / "AddonDesc.(UIAddon).xdb");
    QVERIFY(loaded != nullptr);
    QVERIFY(project.saveTreeAs(*loaded, dst).has_value());

    // The new tree is self-contained.
    QVERIFY(fs::exists(dst / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(fs::exists(dst / "Widgets" / "MainForm.(WidgetForm).xdb"));
    QVERIFY(fs::exists(dst / "Scripts" / "ScriptMain.lua")); // copied alongside

    // hrefs stay relative -- no absolute source path leaked into the XDB.
    const QByteArray descXml = readFile(dst / "AddonDesc.(UIAddon).xdb");
    QVERIFY(!descXml.contains(QByteArray::fromStdString(src.string())));
    QVERIFY(descXml.contains("Widgets/MainForm"));

    // The copy reloads cleanly and its Form resolves.
    io::Project reopened{dst};
    auto* a2 = dynamic_cast<model::UIAddon*>(reopened.load(dst / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(a2 != nullptr);
    QVERIFY(dynamic_cast<model::WidgetForm*>(a2->Form.target) != nullptr);
    QCOMPARE(reopened.errorCount(), 0);

    fs::remove_all(src);
    fs::remove_all(dst);
}

// The deprecated multi-form fields (UIAddon.Forms / MainFormId) round-trip.
void TestSerialization::addonFormsRoundTrip() {
    model::UIAddon addon;
    addon.Name = "Multi";
    model::UIAddonForm f1;
    f1.Id = "main";
    f1.Form.href = "Widgets/Main.(WidgetForm).xdb";
    model::UIAddonForm f2;
    f2.Id = "alt";
    f2.Form.href = "Widgets/Alt.(WidgetForm).xdb";
    addon.Forms = {f1, f2};
    addon.MainFormId = "main";
    // The rest of the deprecated-14.1 block: single UIRelated* references.
    addon.texts.href = "Texts.(UIRelatedTexts).xdb";
    addon.textures.href = "Textures.(UIRelatedTextures).xdb";
    addon.visObjects.href = "Vis.(UIRelatedVisObjects).xdb";

    const QString xml = reflect::xml::writeDocument(addon);
    QVERIFY(xml.contains(QStringLiteral("<Forms>")));
    QVERIFY(xml.contains(QStringLiteral("<MainFormId>main</MainFormId>")));
    QVERIFY(xml.contains(QStringLiteral("<texts href=\"Texts.(UIRelatedTexts).xdb\" />")));
    QVERIFY(xml.contains(QStringLiteral("<visObjects href=\"Vis.(UIRelatedVisObjects).xdb\" />")));

    const auto parsed = model::readDocument(xml);
    auto* a2 = dynamic_cast<model::UIAddon*>(parsed.get());
    QVERIFY(a2 != nullptr);
    QCOMPARE(a2->Forms.size(), static_cast<std::size_t>(2));
    QCOMPARE(QString::fromStdString(a2->Forms[0].Id), QStringLiteral("main"));
    QCOMPARE(QString::fromStdString(a2->Forms[0].Form.href),
             QStringLiteral("Widgets/Main.(WidgetForm).xdb"));
    QCOMPARE(QString::fromStdString(a2->MainFormId), QStringLiteral("main"));
    QCOMPARE(QString::fromStdString(a2->texts.href), QStringLiteral("Texts.(UIRelatedTexts).xdb"));
    QCOMPARE(QString::fromStdString(a2->textures.href),
             QStringLiteral("Textures.(UIRelatedTextures).xdb"));
    QCOMPARE(QString::fromStdString(a2->visObjects.href),
             QStringLiteral("Vis.(UIRelatedVisObjects).xdb"));
    QCOMPARE(reflect::xml::writeDocument(*a2), xml); // write -> read -> write fixpoint
}

void TestSerialization::dxtDecode() {
    const QByteArray block = solidRedDxt1Block();
    const auto pixels = io::dxt::decompressDXT1(
        std::span{reinterpret_cast<const std::uint8_t*>(block.constData()),
                  static_cast<std::size_t>(block.size())},
        4, 4);
    QCOMPARE(pixels.size(), static_cast<std::size_t>(16));
    for (std::uint32_t p : pixels)
        QCOMPARE(p, 0xFFFF0000u); // opaque red, 0xAARRGGBB
}

void TestSerialization::allodsTextureDecode() {
    QByteArray uncompressed(8, '\0');         // 8-byte mip header (ignored)
    uncompressed.append(solidRedDxt1Block()); // + one DXT1 block
    QByteArray file("\x78\x9C", 2);           // zlib header bytes the loader skips
    file.append(rawDeflate(uncompressed));

    const auto img = io::decodeAllodsTexture(file, 4, 4, 4, 4, QStringLiteral("DXT1"));
    QVERIFY(img.has_value());
    QCOMPARE(img->width(), 4);
    QCOMPARE(img->height(), 4);
    const QRgb px = img->pixel(0, 0);
    QCOMPARE(qRed(px), 255);
    QCOMPARE(qGreen(px), 0);
    QCOMPARE(qBlue(px), 0);
    QCOMPARE(qAlpha(px), 255);
}

QTEST_GUILESS_MAIN(TestSerialization)
#include "test_serialization.moc"
