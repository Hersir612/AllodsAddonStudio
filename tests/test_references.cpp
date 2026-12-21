// Cross-file reference search + script rename (app/references.h): word-boundary
// find-usages over .lua / .xdb / .txt, and rename constrained to Lua string
// literals (identifiers, substrings and comments must never change).
#include <cstddef>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/references.h"
#include "base/fs_util.h"
#include "io/text_file.h"

using namespace aoui;
using app::refs::Usage;

namespace {

namespace fs = std::filesystem;

void writeBytes(const fs::path& p, const QByteArray& bytes) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    QFile f(io::toQString(p));
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(bytes), bytes.size());
}

QByteArray readBytes(const fs::path& p) {
    QFile f(io::toQString(p));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

int usagesIn(const std::vector<Usage>& usages, const QString& relativeSuffix) {
    int n = 0;
    for (const Usage& u : usages)
        if (u.relative.endsWith(relativeSuffix))
            ++n;
    return n;
}

} // namespace

namespace {

class TestReferences : public QObject {
    Q_OBJECT

private slots:
    void previewKeepsOriginalBytes() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto root = io::toPath(dir.path());
        const auto script = root / "main.lua";
        writeBytes(script, "f('Old')");
        app::refs::RenamePreview preview;
        const auto result =
            app::refs::renameInScripts(root, QStringLiteral("Old"), QStringLiteral("New"),
                                       app::refs::RenameMode::DryRun, &preview);
        QVERIFY(preview.error.isEmpty());
        QCOMPARE(result.files, 1);
        QCOMPARE(preview.changes.at(script).before, readBytes(script));
        QCOMPARE(preview.changes.at(script).after, QByteArray("f('New')"));
    }

    void findUsagesAcrossFileKinds() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const fs::path root = io::toPath(dir.path());

        writeBytes(root / "Scripts" / "main.lua",
                   "local b = getChild(parent, \"Btn\")\n"
                   "local other = MyBtn\n" // identifier: matches nothing ("Btn" is joined)
                   "sub = \"Panel.Btn.Icon\"\n");
        writeBytes(root / "Widgets" / "Btn.(WidgetButton).xdb",
                   "<WidgetButton>\n<Name>Btn</Name>\n</WidgetButton>\n");
        std::error_code ec;
        fs::create_directories(root / "Texts", ec);
        QVERIFY(io::writeTextFile(root / "Texts" / "fmt.txt",
                                  QStringLiteral("<r name=\"Btn\"/>"),
                                  io::TextEncoding::Utf16LE));

        const std::vector<Usage> usages = app::refs::findUsages(root, QStringLiteral("Btn"));
        QCOMPARE(usagesIn(usages, QStringLiteral("main.lua")), 2); // lines 1 + 3
        QCOMPARE(usagesIn(usages, QStringLiteral("Btn.(WidgetButton).xdb")), 1);
        QCOMPARE(usagesIn(usages, QStringLiteral("fmt.txt")), 1); // UTF-16 decoded
        QCOMPARE(usages.size(), std::size_t(4));

        // Line numbers + context come from the matching line.
        for (const Usage& u : usages)
            if (u.relative.endsWith(QStringLiteral("main.lua")) && u.line == 3)
                QCOMPARE(u.context, QStringLiteral("sub = \"Panel.Btn.Icon\""));

        // A name that only occurs joined to identifiers is not a usage.
        QVERIFY(app::refs::findUsages(root, QStringLiteral("Bt")).empty());
    }

    void renameTouchesOnlyStringLiterals() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const fs::path root = io::toPath(dir.path());
        const fs::path lua = root / "Scripts" / "main.lua";
        writeBytes(lua,
                   "local b = getChild(parent, \"Btn\")\n"   // replaced
                   "local p = 'Panel.Btn.Icon'\n"            // replaced (boundary in a path)
                   "local i = Btn\n"                          // identifier: untouched
                   "local j = \"MyBtn\"\n"                    // joined inside a literal: untouched
                   "-- disabled: getChild(parent, \"Btn\")\n" // comment: untouched
                   "local esc = \"a\\\"Btn\\\"b\"\n");        // replaced (escapes tracked)

        // The dry run reports without touching the file.
        const QByteArray before = readBytes(lua);
        const app::refs::ScriptRename dry = app::refs::renameInScripts(
            root, QStringLiteral("Btn"), QStringLiteral("Knopka"), app::refs::RenameMode::DryRun);
        QCOMPARE(dry.replacements, 3);
        QCOMPARE(dry.files, 1);
        QCOMPARE(readBytes(lua), before);

        const app::refs::ScriptRename applied = app::refs::renameInScripts(
            root, QStringLiteral("Btn"), QStringLiteral("Knopka"), app::refs::RenameMode::Apply);
        QCOMPARE(applied.replacements, 3);
        const QByteArray after = readBytes(lua);
        QCOMPARE(after, QByteArray(
            "local b = getChild(parent, \"Knopka\")\n"
            "local p = 'Panel.Knopka.Icon'\n"
            "local i = Btn\n"
            "local j = \"MyBtn\"\n"
            "-- disabled: getChild(parent, \"Btn\")\n"
            "local esc = \"a\\\"Knopka\\\"b\"\n"));
    }

    // The Usages dock's partial replace: only the checked lines change.
    void renameAtCheckedLinesOnly() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const fs::path root = io::toPath(dir.path());
        const fs::path lua = root / "Scripts" / "main.lua";
        writeBytes(lua,
                   "a = getChild(p, \"Btn\")\n"  // line 1: checked
                   "b = getChild(p, \"Btn\")\n"  // line 2: unchecked
                   "c = getChild(p, \"Btn\")\n"); // line 3: checked

        const std::vector<std::pair<fs::path, QSet<int>>> rows = {{lua, QSet<int>{1, 3}}};
        const app::refs::ScriptRename r =
            app::refs::renameAtLines(rows, QStringLiteral("Btn"), QStringLiteral("Knopka"));
        QCOMPARE(r.replacements, 2);
        QCOMPARE(r.files, 1);
        QCOMPARE(readBytes(lua), QByteArray("a = getChild(p, \"Knopka\")\n"
                                            "b = getChild(p, \"Btn\")\n"
                                            "c = getChild(p, \"Knopka\")\n"));
    }

    // The checked-lines replace matches case-insensitively and adapts the
    // replacement's case to each found spelling (preserve-case).
    void renameAtLinesPreservesCase() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const fs::path root = io::toPath(dir.path());
        const fs::path lua = root / "Scripts" / "main.lua";
        writeBytes(lua,
                   "a = f(\"Btn\")\n"
                   "b = f(\"btn\")\n"
                   "c = f(\"BTN\")\n");

        const std::vector<std::pair<fs::path, QSet<int>>> rows = {
            {lua, QSet<int>{1, 2, 3}}};
        const app::refs::ScriptRename r =
            app::refs::renameAtLines(rows, QStringLiteral("Btn"), QStringLiteral("Knopka"));
        QCOMPARE(r.replacements, 3);
        QCOMPARE(readBytes(lua), QByteArray("a = f(\"Knopka\")\n"
                                            "b = f(\"knopka\")\n"
                                            "c = f(\"KNOPKA\")\n"));
    }

    void renameNoMatchesLeavesFilesAlone() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const fs::path root = io::toPath(dir.path());
        const fs::path lua = root / "a.lua";
        writeBytes(lua, "local x = \"Something\"\n");
        const app::refs::ScriptRename r = app::refs::renameInScripts(
            root, QStringLiteral("Btn"), QStringLiteral("K"), app::refs::RenameMode::Apply);
        QCOMPARE(r.replacements, 0);
        QCOMPARE(r.files, 0);
        QCOMPARE(readBytes(lua), QByteArray("local x = \"Something\"\n"));
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestReferences)
#include "test_references.moc"
