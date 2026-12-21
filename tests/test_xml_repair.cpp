// The one class of authored damage the loader repairs, and the line past
// which it refuses to. The rule under test is the client's: StatManager ships
// `<Name>BuildNameEdit</Text>` and works in the game, so a closer whose name
// is open nowhere is a typo for the innermost element. Everything else --
// crossed tags, an orphan closer, a truncated file -- must STAY broken, or
// the repair would quietly accept files the client refuses too.

#include <filesystem>
#include <optional>

#include <QByteArray>
#include <QDomDocument>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "io/project.h"
#include "io/xml_repair.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/xdb_object.h"

using namespace aoui;
using io::repairMismatchedClosers;

namespace {

class TestXmlRepair : public QObject {
    Q_OBJECT

private slots:
    void aTypodCloserIsRespelledToTheInnermostOpen();
    void crossedMarkupIsLeftAlone();
    void anOrphanCloserIsRefused();
    void aTruncatedFileIsNotCompleted();
    void commentsAndCdataAreNotMarkup();
    void theLoaderReadsARepairedFileAndSaysSo();
    void theLoaderStillRefusesRealGarbage();
    void aValueThatIsNotOneIsSaidOutLoud();
    void aBoolOrAnIntegerThatIsNotOneIsSaidToo();
    void aPlainBoolKeepsItsDefaultOnlyForWhatIsNotAValue();
};

void TestXmlRepair::aTypodCloserIsRespelledToTheInnermostOpen() {
    const auto repaired = repairMismatchedClosers(QStringLiteral(
        "<WidgetEditLine>\n\t<Name>BuildNameEdit</Text>\n\t<Priority>0</Priority>\n"
        "</WidgetEditLine>\n"));
    QVERIFY(repaired.has_value());
    QDomDocument doc;
    QVERIFY(doc.setContent(*repaired));
    QCOMPARE(doc.documentElement().firstChildElement(QStringLiteral("Name")).text(),
             QStringLiteral("BuildNameEdit"));
}

void TestXmlRepair::crossedMarkupIsLeftAlone() {
    // `</a>` names something deeper on the stack: an ordering problem, not a
    // spelling one. No repair -- and the caller's reparse fails honestly.
    QVERIFY(!repairMismatchedClosers(QStringLiteral("<a><b></a></b>")).has_value());
}

void TestXmlRepair::anOrphanCloserIsRefused() {
    QVERIFY(!repairMismatchedClosers(QStringLiteral("</Name><a></a>")).has_value());
}

void TestXmlRepair::aTruncatedFileIsNotCompleted() {
    // Nothing to respell, nothing appended: a cut-off file is not a typo.
    QVERIFY(!repairMismatchedClosers(QStringLiteral("<a><b>text")).has_value());
}

void TestXmlRepair::commentsAndCdataAreNotMarkup() {
    // A fake closer inside a comment or CDATA must not confuse the stack --
    // and with no real damage present, there is nothing to repair.
    QVERIFY(!repairMismatchedClosers(QStringLiteral(
                 "<a><!-- </x> --><![CDATA[</y>]]><b>t</b></a>"))
                 .has_value());
    // And with real damage present, the fake ones are still skipped.
    const auto repaired = repairMismatchedClosers(
        QStringLiteral("<a><!-- </x> --><b>t</Wrong></a>"));
    QVERIFY(repaired.has_value());
    QDomDocument doc;
    QVERIFY(doc.setContent(*repaired));
}

void TestXmlRepair::theLoaderReadsARepairedFileAndSaysSo() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path root = io::toPath(tmp.path());
    const std::filesystem::path file = root / "Edit.(WidgetEditLine).xdb";
    {
        QFile out{io::toQString(file)};
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                  "<WidgetEditLine>\n\t<Name>BuildNameEdit</Text>\n</WidgetEditLine>\n");
    }
    io::Project project{root};
    const model::XdbObject* const loaded = project.load(file);
    QVERIFY(loaded != nullptr);
    const auto* const widget = dynamic_cast<const model::Widget*>(loaded);
    QVERIFY(widget != nullptr);
    QCOMPARE(QString::fromStdString(widget->Name), QStringLiteral("BuildNameEdit"));
    QCOMPARE(project.errorCount(), 0); // repaired is a warning, not an error
    bool noted = false;
    for (const io::Project::Diagnostic& d : project.diagnostics())
        noted = noted || d.kind == io::Project::Diagnostic::Kind::RepairedMarkup;
    QVERIFY2(noted, "the repair went unremarked");
}

void TestXmlRepair::theLoaderStillRefusesRealGarbage() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path root = io::toPath(tmp.path());
    const std::filesystem::path file = root / "Bad.(WidgetPanel).xdb";
    {
        QFile out{io::toQString(file)};
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write("<WidgetPanel><a><b></a></b></WidgetPanel>");
    }
    io::Project project{root};
    QVERIFY(project.load(file) == nullptr);
    bool parseError = false;
    QString where;
    for (const io::Project::Diagnostic& d : project.diagnostics())
        if (d.kind == io::Project::Diagnostic::Kind::ParseError) {
            parseError = true;
            where = QString::fromStdString(d.detail);
        }
    QVERIFY2(parseError, "crossed markup slipped through the repair");
    // The diagnostic says WHERE, the way a compiler does: the path, then the
    // line and the column the parser stopped at, then its own words. It used to
    // be the path alone, and the person was left to find the place by eye.
    QVERIFY2(where.contains(QStringLiteral("Bad.(WidgetPanel).xdb:1:")), qPrintable(where));
    QVERIFY2(where.size() > where.indexOf(QStringLiteral(".xdb:1:")) + 10, qPrintable(where));
}

// `<Priority>high</Priority>` parses as XML and is not a priority. The reader
// has always given such a field its default -- silently, so the next save wrote
// the default over what the file said and nobody ever knew. The object still
// loads; what changed is that the loader says which field of which file.
void TestXmlRepair::aValueThatIsNotOneIsSaidOutLoud() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path root = io::toPath(tmp.path());
    const std::filesystem::path file = root / "Odd.(WidgetPanel).xdb";
    {
        QFile out{io::toQString(file)};
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write("<WidgetPanel>\n\t<Name>Odd</Name>\n\t<Priority>high</Priority>\n"
                  "\t<Visible />\n\t<fade />\n</WidgetPanel>\n");
    }
    io::Project project{root};
    const model::XdbObject* const loaded = project.load(file);
    QVERIFY(loaded != nullptr);
    const auto* const widget = dynamic_cast<const model::Widget*>(loaded);
    QVERIFY(widget != nullptr);
    QCOMPARE(QString::fromStdString(widget->Name), QStringLiteral("Odd"));
    QCOMPARE(project.errorCount(), 0); // a warning: the object is whole

    QStringList said;
    for (const io::Project::Diagnostic& d : project.diagnostics())
        if (d.kind == io::Project::Diagnostic::Kind::BadValue)
            said << QString::fromStdString(d.detail);
    // One report, for the field that had something to lose. An empty element
    // is how a file says "nothing here" and is not one -- `<Visible />` and
    // `<fade />` are the cases that pin it (neither empty text is a value of
    // its field, and neither is worth a word).
    QCOMPARE(said.size(), 1);
    QVERIFY2(said.front().contains(QStringLiteral("Odd.(WidgetPanel).xdb")) &&
                 said.front().contains(QStringLiteral("Priority = \"high\"")),
             qPrintable(said.front()));
}

// A bool took any text: whatever was not `true` read as false, so `1` and
// `yes` -- which mean true to whoever wrote them -- became false without a
// word. An integer took any number: one past the field's range kept its low
// bits and was called the value. Both are now what `high` is to a priority.
void TestXmlRepair::aBoolOrAnIntegerThatIsNotOneIsSaidToo() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path root = io::toPath(tmp.path());
    const std::filesystem::path file = root / "Odd.(WidgetPanel).xdb";
    {
        QFile out{io::toQString(file)};
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write("<WidgetPanel>\n\t<Name>Odd</Name>\n\t<Priority>5000000000</Priority>\n"
                  "\t<Visible>1</Visible>\n\t<Enabled>yes</Enabled>\n"
                  "\t<TransparentInput>TRUE</TransparentInput>\n"
                  "\t<PickChildrenOnly>false</PickChildrenOnly>\n</WidgetPanel>\n");
    }
    io::Project project{root};
    const auto* const widget = dynamic_cast<const model::Widget*>(project.load(file));
    QVERIFY(widget != nullptr);
    QCOMPARE(project.errorCount(), 0); // warnings: the object is whole

    QStringList said;
    for (const io::Project::Diagnostic& d : project.diagnostics())
        if (d.kind == io::Project::Diagnostic::Kind::BadValue)
            said << QString::fromStdString(d.detail);
    const QString all = said.join(QLatin1Char('\n'));
    QCOMPARE(said.size(), 3);
    QVERIFY2(all.contains(QStringLiteral("Priority = \"5000000000\"")), qPrintable(all));
    QVERIFY2(all.contains(QStringLiteral("Visible = \"1\"")), qPrintable(all));
    QVERIFY2(all.contains(QStringLiteral("Enabled = \"yes\"")), qPrintable(all));

    // The two words are read in any case, and neither is reported.
    QCOMPARE(widget->TransparentInput, std::optional<bool>{true});
    QCOMPARE(widget->PickChildrenOnly, std::optional<bool>{false});
    // These fields are optionals, and an element that is PRESENT engages one
    // whatever its text: what was not a value reads as the type's zero -- not
    // the low 32 bits of the number (705032704).
    QCOMPARE(widget->Priority, std::optional<int>{0});
    QCOMPARE(widget->Visible, std::optional<bool>{false});
}

// A plain bool with a default of true is where the two readings part: text
// that is not a value now leaves the default (it used to become false), a
// word with spaces around it is the word, and an EMPTY element is false, as
// it has always been -- nothing is reported for one, so it must not change.
void TestXmlRepair::aPlainBoolKeepsItsDefaultOnlyForWhatIsNotAValue() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path root = io::toPath(tmp.path());
    const auto autoStartOf = [&](const char* name, const char* element) -> std::optional<bool> {
        const std::filesystem::path file = root / name;
        QFile out{io::toQString(file)};
        if (!out.open(QIODevice::WriteOnly))
            return std::nullopt;
        out.write(QByteArray("<UIAddon>\n\t<Name>A</Name>\n\t") + element + "\n</UIAddon>\n");
        out.close();
        io::Project project{root};
        const auto* const addon = dynamic_cast<const model::UIAddon*>(project.load(file));
        return addon != nullptr ? std::optional<bool>{addon->AutoStart} : std::nullopt;
    };
    QCOMPARE(autoStartOf("None.(UIAddon).xdb", ""), std::optional<bool>{true}); // the default
    QCOMPARE(autoStartOf("Off.(UIAddon).xdb", "<AutoStart>false</AutoStart>"),
             std::optional<bool>{false});
    QCOMPARE(autoStartOf("Spaced.(UIAddon).xdb", "<AutoStart> false </AutoStart>"),
             std::optional<bool>{false});
    QCOMPARE(autoStartOf("Empty.(UIAddon).xdb", "<AutoStart />"), std::optional<bool>{false});
    QCOMPARE(autoStartOf("Odd.(UIAddon).xdb", "<AutoStart>0</AutoStart>"),
             std::optional<bool>{true});
}

} // namespace

QTEST_MAIN(TestXmlRepair)
#include "test_xml_repair.moc"
