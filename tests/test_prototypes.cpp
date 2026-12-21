// Prototype catalog + template installer (io/prototypes.h). Exercises the
// embedded Prototypes.json parse and the raw template copy-out that the
// NewWidgetDialog "Create widget file" flow relies on. The templates.qrc is
// linked into this target, so ":/templates/..." resolves here just as in the app.
#include <filesystem>

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "io/prototypes.h"

namespace fs = std::filesystem;
using namespace aoui::io;

namespace {

// Find a variant by name within a type's list (null if absent).
const PrototypeVariant* byName(const QList<PrototypeVariant>& vs, const QString& name) {
    for (const PrototypeVariant& v : vs)
        if (v.name == name)
            return &v;
    return nullptr;
}

} // namespace

namespace {

class TestPrototypes : public QObject {
    Q_OBJECT

private slots:
    // The embedded catalog parses and exposes the expected shape.
    void catalogLoads() {
        const auto& cat = PrototypeCatalog::instance();
        const QList<PrototypeVariant>* panel = cat.variantsFor(QStringLiteral("WidgetPanel"));
        QVERIFY(panel != nullptr);
        QCOMPARE_GE(panel->size(), 2); // blank + at least one template

        // Index 0 is always the blank default (no MainFile => not a template).
        QCOMPARE(panel->front().name, QStringLiteral("Empty"));
        QVERIFY(!panel->front().isTemplate());

        // A known template carries a MainFile + companion Files.
        const PrototypeVariant* msg = byName(*panel, QStringLiteral("MsgBoxLight"));
        QVERIFY(msg != nullptr);
        QVERIFY(msg->isTemplate());
        QVERIFY(msg->mainFile.contains(QStringLiteral("(WidgetPanel).xdb")));
        QVERIFY(!msg->files.isEmpty());
    }

    // The blank WidgetTextView variant ships the .txt format-file body.
    void textViewEmptyHasFormat() {
        const auto* tv = PrototypeCatalog::instance().variantsFor(QStringLiteral("WidgetTextView"));
        QVERIFY(tv != nullptr);
        QVERIFY(!tv->front().isTemplate());
        QVERIFY(tv->front().format.contains(QStringLiteral("<body")));
    }

    // Types with no catalog entry return null (callers offer just the blank).
    void unknownTypeHasNoVariants() {
        QCOMPARE(PrototypeCatalog::instance().variantsFor(QStringLiteral("NoSuchType")), nullptr);
    }

    // installTemplate drops the MainFile + every Files[] entry into
    // <addonRoot>/Widgets/... byte-for-byte, and returns the prototype href.
    void installCopiesFilesAndReturnsHref() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path addonRoot = tmp.path().toStdString();
        const fs::path newWidgetDir = addonRoot / "Widgets";

        const auto* panel = PrototypeCatalog::instance().variantsFor(QStringLiteral("WidgetPanel"));
        QVERIFY(panel != nullptr);
        const PrototypeVariant* msg = byName(*panel, QStringLiteral("MsgBoxLight"));
        QVERIFY(msg != nullptr);

        const TemplateInstall inst = installTemplate(*msg, addonRoot, newWidgetDir);
        QVERIFY2(inst.ok, inst.error.toUtf8().constData());

        // Href is relative from the new widget's dir to the copied MainFile.
        QCOMPARE(QString::fromStdString(inst.prototypeHref),
                 QStringLiteral("EditorCommon/MsgBox/MsgBoxLight.Prototype.(WidgetPanel).xdb"));

        // MainFile landed under <addonRoot>/Widgets/... and matches the resource byte-for-byte.
        const fs::path mainDst =
            addonRoot / "Widgets" / "EditorCommon" / "MsgBox" /
            "MsgBoxLight.Prototype.(WidgetPanel).xdb";
        QVERIFY(fs::exists(mainDst));
        QFile res(QStringLiteral(
            ":/templates/EditorCommon/MsgBox/MsgBoxLight.Prototype.(WidgetPanel).xdb"));
        QVERIFY(res.open(QIODevice::ReadOnly));
        QFile out(QString::fromStdString(mainDst.string()));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QCOMPARE(out.readAll(), res.readAll());
        // The copied file must be writable (resource copies come read-only).
        QVERIFY(QFileInfo(QString::fromStdString(mainDst.string())).isWritable());

        // Every companion file was copied too.
        for (const QString& f : msg->files) {
            const fs::path dst = addonRoot / "Widgets" / QString(f).replace(u'\\', u'/').toStdString();
            QVERIFY2(fs::exists(dst), f.toUtf8().constData());
        }
    }

    // writeUtf16File emits a BOM + UTF-16LE, round-tripping the text.
    void utf16FormatFile() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path path = fs::path(tmp.path().toStdString()) / "fmt.txt";
        const QString body = QStringLiteral("<body><r name=\"value\"/></body>");
        QVERIFY(writeUtf16File(path, body));

        QFile f(QString::fromStdString(path.string()));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray raw = f.readAll();
        QVERIFY(raw.startsWith("\xff\xfe")); // UTF-16LE BOM
        QStringDecoder dec(QStringConverter::Utf16LE);
        QCOMPARE(dec(raw.mid(2)), body);
    }
};

} // namespace

QTEST_MAIN(TestPrototypes)
#include "test_prototypes.moc"
