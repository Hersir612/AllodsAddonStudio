// Cross-addon widget transfer (app/addon_import.h): the file closure — widget
// xdbs, layer descriptors, texture binaries, TextRef payloads — is copied
// mirroring the reference's relative layout, and the copy loads into another
// addon's graph with its references intact.
#include <cstddef>
#include <filesystem>
#include <memory>
#include <system_error>

#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/addon_import.h"
#include "base/fs_util.h"
#include "io/project.h"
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

class TestAddonImport : public QObject {
    Q_OBJECT

private slots:
    void copiesClosureAndLoadsInTarget() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path ref = io::toPath(tmp.path()) / "RefAddon";
        const fs::path mine = io::toPath(tmp.path()) / "MyAddon";

        // The reference: a panel with a textured layer (own files) + a text
        // view with a format-file TextRef; plus payloads on disk.
        const fs::path wdir = ref / "Widgets";
        auto tex = std::make_unique<model::UITexture>();
        tex->file = "Frame.(UITexture).xdb";
        tex->directory = wdir / "Textures";
        tex->binaryFile = "Frame.bin";
        tex->type = "DXT1";
        auto item = std::make_unique<model::UISingleTexture>();
        item->file = "Frame.(UISingleTexture).xdb";
        item->directory = wdir / "Textures";
        item->singleTexture.target = tex.get();
        auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
        layer->file = "Back.(WidgetLayerSimpleTexture).xdb";
        layer->directory = wdir;
        layer->textureItem.target = item.get();

        auto text = std::make_unique<model::WidgetTextView>();
        text->Name = "Label";
        text->file = "Label.(WidgetTextView).xdb";
        text->directory = wdir;
        text->FormatFileRef.directory = wdir / "Texts";
        text->FormatFileRef.file = "label.txt";
        text->FormatFileRef.href = "Texts/label.txt";

        auto panel = std::make_unique<model::WidgetPanel>();
        panel->Name = "Panel";
        panel->file = "Panel.(WidgetPanel).xdb";
        panel->directory = wdir;
        panel->BackLayer.target = layer.get();
        panel->Children.push_back(model::Ref<model::Widget>{.target = text.get(), .href = {}});

        io::Project refProject{ref};
        QVERIFY(refProject.saveTree(*panel).ok());
        writeBytes(wdir / "Textures" / "Frame.bin", "BIN");
        writeBytes(wdir / "Texts" / "label.txt", "fmt");

        // My addon: a bare form.
        auto form = std::make_unique<model::WidgetForm>();
        form->Name = "Form";
        form->file = "Form.(WidgetForm).xdb";
        form->directory = mine / "Widgets";
        auto addon = std::make_unique<model::UIAddon>();
        addon->Name = "Mine";
        addon->file = "AddonDesc.(UIAddon).xdb";
        addon->directory = mine;
        addon->Form.target = form.get();
        io::Project mineSetup{mine};
        QVERIFY(mineSetup.saveTree(*addon).ok());

        // Copy the panel's closure over.
        const fs::path destBase = mine / "Imported" / "RefAddon";
        const app::xfer::ImportResult res =
            app::xfer::importWidgetFiles(*panel, ref, destBase);
        QVERIFY2(res.ok, qPrintable(res.error));
        // 5 descriptors (panel, label, layer, single, texture) + bin + txt.
        QCOMPARE(res.copied, 7);

        std::error_code ec;
        QVERIFY(fs::exists(destBase / "Widgets" / "Panel.(WidgetPanel).xdb", ec));
        QVERIFY(fs::exists(destBase / "Widgets" / "Label.(WidgetTextView).xdb", ec));
        QVERIFY(fs::exists(destBase / "Widgets" / "Back.(WidgetLayerSimpleTexture).xdb", ec));
        QVERIFY(fs::exists(destBase / "Widgets" / "Textures" / "Frame.(UITexture).xdb", ec));
        QVERIFY(fs::exists(destBase / "Widgets" / "Textures" / "Frame.bin", ec));
        QVERIFY(fs::exists(destBase / "Widgets" / "Texts" / "label.txt", ec));

        // The copy loads in my addon's graph with the texture chain resolved.
        io::Project mineProject{mine};
        const auto* copied = dynamic_cast<model::WidgetPanel*>(mineProject.load(res.widgetXdb));
        QVERIFY(copied != nullptr);
        QCOMPARE(copied->Children.size(), std::size_t(1));
        const auto* copiedLayer =
            dynamic_cast<const model::WidgetLayerSimpleTexture*>(copied->BackLayer.target);
        QVERIFY(copiedLayer != nullptr);
        const auto* copiedItem =
            dynamic_cast<const model::UISingleTexture*>(copiedLayer->textureItem.target);
        QVERIFY(copiedItem != nullptr);
        const auto* copiedTex =
            dynamic_cast<const model::UITexture*>(copiedItem->singleTexture.target);
        QVERIFY(copiedTex != nullptr);
        // ...and its files live under MY addon now, not the reference.
        QVERIFY(io::toQString(copiedTex->fullPath())
                    .startsWith(io::toQString(destBase)));
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestAddonImport)
#include "test_addon_import.moc"
