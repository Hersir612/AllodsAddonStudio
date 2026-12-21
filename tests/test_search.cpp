// The text search engine (io/text_search.h): what it finds across an addon's
// three text file kinds, and what replacing writes back. The encodings are the
// substance here -- a .lua is cp1251 or UTF-8, a .txt is UTF-16, and a search
// that reads the bytes wrong finds nothing while a replace that writes them
// wrong destroys the file.
#include <cstddef>
#include <filesystem>
#include <optional>
#include <system_error>
#include <vector>

#include <expected>

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "io/cp1251.h"
#include "io/text_file.h"
#include "io/text_search.h"

using namespace aoui;
using io::search::CaseSensitivity;
using io::search::Match;
using io::search::MatchKind;
using io::search::Query;

namespace {

namespace fs = std::filesystem;

void writeBytes(const fs::path& p, const QByteArray& bytes) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    QFile f(io::toQString(p));
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(bytes), bytes.size());
}

[[nodiscard]] QByteArray readBytes(const fs::path& p) {
    QFile f(io::toQString(p));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

// A Query with the defaults spelled once: the tree builds aggregates with every
// field named (-Wmissing-field-initializers is an error here), and twenty
// four-field literals would bury what each case actually varies.
[[nodiscard]] Query query(const QString& pattern, MatchKind kind = MatchKind::Substring,
                          CaseSensitivity sensitivity = CaseSensitivity::Insensitive,
                          const QString& mask = {}) {
    return {.pattern = pattern,
            .kind = kind,
            .caseSensitivity = sensitivity,
            .fileMask = mask};
}

class TestSearch : public QObject {
    Q_OBJECT

private:
    // One addon tree for the read-only cases; the replacing cases build their
    // own so they never depend on each other's writes.
    static void buildAddon(const fs::path& root) {
        writeBytes(root / "Scripts" / "Main.lua",
                   QByteArray("local panel = mainForm:GetChildChecked(\"HealthBar\", true)\n"
                              "-- HealthBarBackground is a different widget\n"
                              "panel:Show(true)\n"));
        writeBytes(root / "Widgets" / "HealthBar.(Widget).xdb",
                   QByteArray("<Widget><Name>HealthBar</Name></Widget>\n"));
        const std::optional<QByteArray> cyrillic = io::encodeCp1251(
            QString::fromUtf8("-- полоска здоровья\nlocal caption = \"Здоровье\"\n"));
        QVERIFY(cyrillic.has_value());
        writeBytes(root / "Scripts" / "Cyrillic.lua", *cyrillic);
        std::error_code ec;
        fs::create_directories(root / "Texts", ec); // writeTextFile writes, it does not mkdir
        QVERIFY(io::writeTextFile(root / "Texts" / "Strings.txt",
                                  QStringLiteral("Health=Здоровье\nMana=Мана\n"),
                                  io::TextEncoding::Utf16LE));
    }

private slots:
    void substringFindsInsideAWordButWholeWordsDoesNot() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        const auto substring = io::search::findInAddon(root, query(QStringLiteral("HealthBar")));
        QVERIFY(substring.has_value());
        // Main.lua: the GetChildChecked literal + the comment about
        // HealthBarBackground; plus the .xdb line that names the widget.
        QCOMPARE(substring->size(), std::size_t{3});

        const auto words = io::search::findInAddon(
            root, query(QStringLiteral("HealthBar"), MatchKind::WholeWords));
        QVERIFY(words.has_value());
        // HealthBarBackground is one identifier, so whole-words skips it.
        QCOMPARE(words->size(), std::size_t{2});
    }

    void caseSensitivityIsHonoured() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        const auto none = io::search::findInAddon(
            root, query(QStringLiteral("healthbar"), MatchKind::Substring,
                        CaseSensitivity::Sensitive));
        QVERIFY(none.has_value());
        QVERIFY(none->empty());

        const auto some = io::search::findInAddon(root, query(QStringLiteral("healthbar")));
        QVERIFY(some.has_value());
        QCOMPARE(some->size(), std::size_t{3});
    }

    void cyrillicIsFoundInACp1251Script() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        const auto hits =
            io::search::findInAddon(root, query(QString::fromUtf8("Здоровье")));
        QVERIFY(hits.has_value());
        // Once in the cp1251 .lua, once in the UTF-16 .txt.
        QCOMPARE(hits->size(), std::size_t{2});

        // Negative control: the same text read the way find-usages used to read
        // .lua (bytes as UTF-8) is not there at all -- the defect this engine
        // exists to close.
        const QByteArray raw = readBytes(root / "Scripts" / "Cyrillic.lua");
        QVERIFY(!QString::fromUtf8(raw).contains(QString::fromUtf8("Здоровье")));
    }

    void cyrillicIsFoundInAUtf16TextFile() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        const auto hits = io::search::findInAddon(root, query(QString::fromUtf8("Мана")));
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{1});
        QCOMPARE(hits->front().line, 2);
    }

    void aBrokenRegexIsAnErrorAndNotAnEmptyResult() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        const auto hits = io::search::findInAddon(
            root, query(QStringLiteral("Health(Bar"), MatchKind::Regex));
        QVERIFY(!hits.has_value());
        QVERIFY(!hits.error().isEmpty());
    }

    void theMaskNarrowsTheFileSet() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        const auto onlyScripts = io::search::findInAddon(
            root, query(QStringLiteral("HealthBar"), MatchKind::Substring,
                        CaseSensitivity::Insensitive, QStringLiteral("*.lua")));
        QVERIFY(onlyScripts.has_value());
        QCOMPARE(onlyScripts->size(), std::size_t{2}); // the .xdb line is out

        const auto byFolder = io::search::findInAddon(
            root, query(QStringLiteral("HealthBar"), MatchKind::Substring,
                        CaseSensitivity::Insensitive, QStringLiteral("Widgets/*")));
        QVERIFY(byFolder.has_value());
        QCOMPARE(byFolder->size(), std::size_t{1});
    }

    void maskPartsAreAlternatives() {
        QVERIFY(io::search::maskAdmits(QStringLiteral("Scripts/Main.lua"),
                                       QStringLiteral("*.xdb;*.lua")));
        QVERIFY(!io::search::maskAdmits(QStringLiteral("Scripts/Main.lua"),
                                        QStringLiteral("*.xdb;*.txt")));
        QVERIFY(io::search::maskAdmits(QStringLiteral("Scripts/Main.lua"), QString()));
    }

    void anUnsavedBufferIsSearchedInsteadOfTheDisk() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);
        const fs::path script = root / "Scripts" / "Main.lua";

        io::search::Hooks hooks;
        hooks.buffer = [&script](const fs::path& p) -> std::optional<QString> {
            if (p != script)
                return std::nullopt;
            return QStringLiteral("local typedButNotSaved = 1\n");
        };
        const auto hits = io::search::findInAddon(
            root, query(QStringLiteral("typedButNotSaved")), hooks);
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{1});
        QCOMPARE(hits->front().file, script);

        // …and the text that is only on disk is no longer reported for that file.
        const auto gone =
            io::search::findInAddon(root, query(QStringLiteral("GetChildChecked")), hooks);
        QVERIFY(gone.has_value());
        QVERIFY(gone->empty());
    }

    void replacingKeepsTheScriptInItsOwnEncoding() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);
        const fs::path script = root / "Scripts" / "Cyrillic.lua";

        const Query q = query(QString::fromUtf8("Здоровье"));
        const auto hits = io::search::findInFile(script, root, q);
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{1});

        const auto applied = io::search::applyReplacements(*hits, QString::fromUtf8("Жизнь"), q);
        QVERIFY(applied.has_value());
        QCOMPARE(applied->replacements, 1);
        QCOMPARE(applied->files, 1);

        // The bytes must still be cp1251: read as UTF-8 the new word is not
        // there, read as cp1251 it is.
        const QByteArray raw = readBytes(script);
        QVERIFY(io::decodeCp1251(raw).contains(QString::fromUtf8("Жизнь")));
        QVERIFY(!QString::fromUtf8(raw).contains(QString::fromUtf8("Жизнь")));
    }

    void replacingKeepsCrlfAndTheBom() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        const fs::path script = root / "Scripts" / "Crlf.lua";
        writeBytes(script, QByteArray("\xEF\xBB\xBF" "local a = 1\r\nlocal name = \"Old\"\r\n"));

        const Query q = query(QStringLiteral("Old"));
        const auto hits = io::search::findInFile(script, root, q);
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{1});
        QVERIFY(io::search::applyReplacements(*hits, QStringLiteral("New"), q).has_value());

        QCOMPARE(readBytes(script),
                 QByteArray("\xEF\xBB\xBF" "local a = 1\r\nlocal name = \"New\"\r\n"));
    }

    void aTextFileKeepsItsUtf16() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);
        const fs::path text = root / "Texts" / "Strings.txt";

        const Query q = query(QString::fromUtf8("Мана"));
        const auto hits = io::search::findInFile(text, root, q);
        QVERIFY(hits.has_value());
        QVERIFY(
            io::search::applyReplacements(*hits, QString::fromUtf8("Энергия"), q).has_value());

        const io::TextContent after = io::readTextFile(text);
        QVERIFY(after.ok);
        QCOMPARE(after.encoding, io::TextEncoding::Utf16LE);
        QVERIFY(after.text.contains(QString::fromUtf8("Энергия")));
        QVERIFY(after.text.contains(QStringLiteral("Health="))); // the other line is untouched
    }

    void onlyTheGivenMatchesAreReplaced() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        const fs::path script = root / "Scripts" / "Three.lua";
        writeBytes(script, QByteArray("local a = \"tag\"\nlocal b = \"tag\"\nlocal c = \"tag\"\n"));

        const Query q = query(QStringLiteral("tag"));
        const auto hits = io::search::findInFile(script, root, q);
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{3});

        // Only the middle one: the dock's per-line checkboxes hand over a subset.
        const std::vector<Match> chosen{hits->at(1)};
        const auto applied = io::search::applyReplacements(chosen, QStringLiteral("mark"), q);
        QVERIFY(applied.has_value());
        QCOMPARE(applied->replacements, 1);
        QCOMPARE(readBytes(script),
                 QByteArray("local a = \"tag\"\nlocal b = \"mark\"\nlocal c = \"tag\"\n"));
    }

    void twoHitsOnOneLineBothLand() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        const fs::path script = root / "Scripts" / "Twice.lua";
        writeBytes(script, QByteArray("local pair = \"tag\" .. \"tag\"\n"));

        const Query q = query(QStringLiteral("tag"));
        const auto hits = io::search::findInFile(script, root, q);
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{2});

        const auto applied = io::search::applyReplacements(*hits, QStringLiteral("longer"), q);
        QVERIFY(applied.has_value());
        QCOMPARE(applied->replacements, 2);
        QCOMPARE(readBytes(script), QByteArray("local pair = \"longer\" .. \"longer\"\n"));
    }

    void aRegexReplacementExpandsItsGroups() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        const fs::path script = root / "Scripts" / "Groups.lua";
        writeBytes(script,
                   QByteArray("common.RegisterEventHandler(OnDeath, \"EVENT_UNIT_DIED\")\n"));

        const Query q = query(QStringLiteral("\"EVENT_([A-Z_]+)\""), MatchKind::Regex);
        const auto hits = io::search::findInFile(script, root, q);
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{1});

        const auto applied =
            io::search::applyReplacements(*hits, QStringLiteral("\"MY_\\1\""), q);
        QVERIFY(applied.has_value());
        QCOMPARE(applied->replacements, 1);
        QCOMPARE(readBytes(script),
                 QByteArray("common.RegisterEventHandler(OnDeath, \"MY_UNIT_DIED\")\n"));
    }

    void aMatchThatMovedIsCountedStaleAndNotApplied() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        const fs::path script = root / "Scripts" / "Moved.lua";
        writeBytes(script, QByteArray("local a = \"tag\"\n"));

        const Query q = query(QStringLiteral("tag"));
        const auto hits = io::search::findInFile(script, root, q);
        QVERIFY(hits.has_value());

        // Somebody edits the file between the search and the replace.
        const QByteArray edited("local a = 1 -- no match in that column any more\n");
        writeBytes(script, edited);
        const auto applied = io::search::applyReplacements(*hits, QStringLiteral("mark"), q);
        QVERIFY(applied.has_value());
        QCOMPARE(applied->replacements, 0);
        QCOMPARE(applied->stale, 1);
        QCOMPARE(readBytes(script), edited);
    }

    void matchesCarryTheirColumnAndLength() {
        const auto hits =
            io::search::findInText(QStringLiteral("abc tag def"), query(QStringLiteral("tag")));
        QVERIFY(hits.has_value());
        QCOMPARE(hits->size(), std::size_t{1});
        QCOMPARE(hits->front().line, 1);
        QCOMPARE(hits->front().column, 4);
        QCOMPARE(hits->front().length, 3);
    }

    void searchIsLineOriented() {
        // A pattern is matched within a line, so a newline in it finds nothing
        // -- stated by a test rather than left for a user to discover.
        const auto hits = io::search::findInText(QStringLiteral("first\nsecond"),
                                                 query(QStringLiteral("first\nsecond")));
        QVERIFY(hits.has_value());
        QVERIFY(hits->empty());
    }

    void cancellingKeepsWhatWasFound() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        io::search::Hooks hooks;
        // Stop after the first file: the partial answer must survive.
        hooks.progress = [](int done, int) {
            return done < 1 ? io::search::Progress::Continue : io::search::Progress::Cancel;
        };
        const auto partial =
            io::search::findInAddon(root, query(QStringLiteral("a")), hooks);
        QVERIFY(partial.has_value());
        const auto all = io::search::findInAddon(root, query(QStringLiteral("a")));
        QVERIFY(all.has_value());
        QCOMPARE_LT(partial->size(), all->size());
    }

    void fileOrderIsStable() {
        const QTemporaryDir dir;
        const fs::path root = io::toPath(dir.path());
        buildAddon(root);

        const Query q = query(QStringLiteral("a"));
        QCOMPARE(io::search::searchableFiles(root, q), io::search::searchableFiles(root, q));
    }
};

} // namespace

QTEST_MAIN(TestSearch)
#include "test_search.moc"
