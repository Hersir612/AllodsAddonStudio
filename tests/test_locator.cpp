// The Ctrl+K locator: fuzzy camel/snake matching (vendored Qt Creator
// FuzzyMatcher), prefix routing, rank buckets and the popup's accept/complete
// behavior over stub filters.

#include <cstddef>
#include <filesystem>
#include <memory>
#include <vector>

#include <QAbstractItemModel>
#include <QByteArray>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QList>
#include <QListView>
#include <QModelIndex>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/LocatorPopup.h"
#include "app/locator.h"
#include "app/pak_locator.h"
#include "base/fs_util.h"
#include "fuzzymatcher.h"
#include "io/pak_index.h"
#include "support/zip_builder.h"

using namespace aoui::app;

namespace {

// A filter over a fixed candidate list; `hits` counts accepted entries.
std::unique_ptr<LocatorFilter> stubFilter(const QString& prefix,
                                          LocatorFilter::DefaultScope scope,
                                          const QStringList& names, QStringList* hits,
                                          const QString& extra = {}) {
    return std::make_unique<LocatorFilter>(
        prefix, QStringLiteral("stub-%1").arg(prefix), scope, [names, hits, extra] {
            QList<LocatorFilter::Candidate> out;
            for (const QString& n : names)
                out.push_back({.display = n,
                               .extra = extra,
                               .accept = [n, hits] {
                                   if (hits != nullptr)
                                       hits->append(n);
                               }});
            return out;
        });
}

} // namespace

namespace {

class TestLocator : public QObject {
    Q_OBJECT

private slots:
    void fuzzyCamelAndSnake();
    void highlightRunsCoalesce();
    void rankBuckets();
    void prefixRouting();
    void barePrefixListsScope();
    void extraColumnFallback();
    void popupAcceptAndDirectory();
    void paksAreSearchedWhereTheDataIs();
    void anUnbuiltPakIndexOffersToBuildItself();
};

void TestLocator::fuzzyCamelAndSnake() {
    const QRegularExpression camel = FuzzyMatcher::createRegExp(
        QStringLiteral("gAC"), FuzzyMatcher::CaseSensitivity::CaseSensitive);
    QVERIFY(camel.match(QStringLiteral("getActionController")).hasMatch());
    QVERIFY(!camel.match(QStringLiteral("getactioncontroller")).hasMatch());

    const QRegularExpression snake = FuzzyMatcher::createRegExp(
        QStringLiteral("gac"), FuzzyMatcher::CaseSensitivity::CaseSensitive);
    QVERIFY(snake.match(QStringLiteral("get_action_controller")).hasMatch());
}

void TestLocator::highlightRunsCoalesce() {
    // A literal substring match must collapse into one highlight run.
    const QRegularExpression re =
        FuzzyMatcher::createRegExp(QStringLiteral("slot"));
    const QRegularExpressionMatch m = re.match(QStringLiteral("BuffSlotBar"));
    QVERIFY(m.hasMatch());
    const auto runs = FuzzyMatcher::highlightingPositions(m);
    QCOMPARE(runs.starts.size(), 1);
    QCOMPARE(runs.starts.first(), 4);
    QCOMPARE(runs.lengths.first(), 4);
}

void TestLocator::rankBuckets() {
    std::vector<std::unique_ptr<LocatorFilter>> filters;
    filters.push_back(stubFilter(
        {}, LocatorFilter::DefaultScope::Included,
        {QStringLiteral("unrelated"), QStringLiteral("MegaSlot"),
         QStringLiteral("SlotBar"), QStringLiteral("SomeLongOtherThing")},
        nullptr));

    const QList<LocatorEntry> entries =
        runLocatorQuery(filters, QStringLiteral("slot"));
    QCOMPARE(entries.size(), 2);
    // Prefix match outranks a mere substring match.
    QCOMPARE(entries.at(0).display, QStringLiteral("SlotBar"));
    QCOMPARE(entries.at(0).rank, LocatorEntry::Rank::Prefix);
    QCOMPARE(entries.at(1).display, QStringLiteral("MegaSlot"));
    QCOMPARE(entries.at(1).rank, LocatorEntry::Rank::Contains);
    QVERIFY(!entries.at(0).highlights.isEmpty());
}

void TestLocator::prefixRouting() {
    std::vector<std::unique_ptr<LocatorFilter>> filters;
    filters.push_back(stubFilter({}, LocatorFilter::DefaultScope::Included, {QStringLiteral("widgetAbc")}, nullptr));
    filters.push_back(
        stubFilter(QStringLiteral("f"), LocatorFilter::DefaultScope::OptIn, {QStringLiteral("fileAbc.lua")}, nullptr));

    // "f abc" scopes to the file filter…
    const QList<LocatorEntry> scoped = runLocatorQuery(filters, QStringLiteral("f abc"));
    QCOMPARE(scoped.size(), 1);
    QCOMPARE(scoped.at(0).display, QStringLiteral("fileAbc.lua"));

    // …while a bare needle runs only the included-by-default filters.
    const QList<LocatorEntry> bare = runLocatorQuery(filters, QStringLiteral("abc"));
    QCOMPARE(bare.size(), 1);
    QCOMPARE(bare.at(0).display, QStringLiteral("widgetAbc"));
}

void TestLocator::barePrefixListsScope() {
    std::vector<std::unique_ptr<LocatorFilter>> filters;
    filters.push_back(stubFilter(QStringLiteral(">"), LocatorFilter::DefaultScope::OptIn,
                                 {QStringLiteral("Open"), QStringLiteral("Save")}, nullptr));
    // Provider order survives an empty needle (that's how MRU-first works).
    const QList<LocatorEntry> all = runLocatorQuery(filters, QStringLiteral("> "));
    QCOMPARE(all.size(), 2);
    QCOMPARE(all.at(0).display, QStringLiteral("Open"));
    QCOMPARE(all.at(1).display, QStringLiteral("Save"));
}

void TestLocator::extraColumnFallback() {
    std::vector<std::unique_ptr<LocatorFilter>> filters;
    filters.push_back(stubFilter({}, LocatorFilter::DefaultScope::Included, {QStringLiteral("Save")}, nullptr,
                                 QStringLiteral("File › Session")));
    const QList<LocatorEntry> entries =
        runLocatorQuery(filters, QStringLiteral("session"));
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.at(0).rank, LocatorEntry::Rank::Fuzzy);
    QVERIFY(entries.at(0).highlights.isEmpty()); // extra matches carry no runs
}

void TestLocator::popupAcceptAndDirectory() {
    QWidget host;
    host.resize(800, 600);
    auto* popup = new LocatorPopup(&host);
    QStringList hits;
    popup->addFilter(stubFilter({}, LocatorFilter::DefaultScope::Included,
                                {QStringLiteral("SlotBar"), QStringLiteral("SlotIcon")},
                                &hits));
    popup->addFilter(stubFilter(QStringLiteral("f"), LocatorFilter::DefaultScope::OptIn,
                                {QStringLiteral("a.lua")}, &hits));

    popup->open();

    // Empty query: the filter directory (only the prefixed filter shows).
    QCOMPARE(popup->entries().size(), 1);
    QCOMPARE(popup->entries().at(0).display, QStringLiteral("f"));
    QVERIFY(popup->entries().at(0).keepOpen);

    // Directory rows complete the prefix instead of closing.
    popup->acceptCurrent();
    QVERIFY(popup->isVisible());
    QCOMPARE(popup->input()->text(), QStringLiteral("f "));
    QCOMPARE(popup->entries().size(), 1); // the file scope listed

    // The list's model is the entries themselves: the same rows, answering the
    // roles the delegate paints from -- and one model with one selection model
    // however many times the query changed (a view owns neither, so a refresh
    // that only replaced them would leave one of each behind per keystroke).
    const auto* const list = popup->findChild<QListView*>();
    QVERIFY(list != nullptr);
    for (const QString& query : {QStringLiteral("s"), QStringLiteral("sl"), QStringLiteral("slot")})
        popup->setQuery(query);
    QCOMPARE(popup->entries().size(), 2);
    QCOMPARE(list->model()->rowCount(), 2);
    const QModelIndex first = list->model()->index(0, 0);
    QCOMPARE(first.data(Qt::DisplayRole).toString(), popup->entries().at(0).display);
    QCOMPARE(first.data(LocatorPopup::kRoleExtra).toString(), popup->entries().at(0).extra);
    const auto runs = first.data(LocatorPopup::kRoleRuns).value<QList<MatchRun>>();
    QCOMPARE(runs, popup->entries().at(0).highlights);
    QCOMPARE(runs, (QList<MatchRun>{{.start = 0, .length = 4}}));
    QCOMPARE(list->findChildren<QAbstractItemModel*>().size(), 1);
    QCOMPARE(list->findChildren<QItemSelectionModel*>().size(), 1);
    QCOMPARE(list->currentIndex().row(), 0);

    popup->setQuery(QStringLiteral("sloti"));
    QCOMPARE(popup->entries().size(), 1);
    popup->acceptCurrent();
    QVERIFY(!popup->isVisible()); // result rows close the popup
    QTRY_COMPARE(hits, QStringList{QStringLiteral("SlotIcon")}); // accept is queued
}

// The pak scope matches inside the index instead of through the base class:
// the base asks its provider for EVERY candidate, and there are 365 000 of
// them behind this one.
void TestLocator::paksAreSearchedWhereTheDataIs() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path packs = aoui::io::toPath(tmp.path()) / "Packs";
    aoui::testsupport::ZipBuilder archive;
    archive.addStored("Interface/Icons/SlotIcon.(UITexture).bin", QByteArray(512, 'a'));
    archive.addStored("Interface/Icons/Other.(UITexture).bin", QByteArray(512, 'b'));
    archive.addStored("Interface/SlotIcons/Deep.(UITexture).bin", QByteArray(512, 'c'));
    static_cast<void>(
        aoui::testsupport::writeArchive(packs / "Interface.Mini.pak", archive.finish()));
    const std::shared_ptr<const aoui::io::PakIndex> index =
        std::make_shared<aoui::io::PakIndex>(aoui::io::PakIndex::build(packs));
    QCOMPARE(index->entries().size(), std::size_t(3));

    QStringList revealed;
    const PakLocatorFilter filter(
        // The copy is spelled out: returning the const handle itself reads to
        // clang-tidy as a move it could not make.
        QStringLiteral("paks"),
        [&index] { return std::shared_ptr<const aoui::io::PakIndex>(index); },
        [&revealed](const QString& path) { revealed.append(path); }, [] {});

    // One letter is not a question this scope can answer usefully.
    QVERIFY(filter.match(QStringLiteral("s")).isEmpty());

    const QList<LocatorEntry> hits = filter.match(QStringLiteral("sloticon"));
    QCOMPARE(hits.size(), 2);
    // A hit in the file NAME ranks above one that only matches a folder --
    // which is the order PakIndex::search already returns.
    QCOMPARE(hits.at(0).display, QStringLiteral("SlotIcon.(UITexture).bin"));
    QCOMPARE(hits.at(0).extra, QStringLiteral("Interface/Icons"));
    QCOMPARE(hits.at(0).rank, LocatorEntry::Rank::Contains);
    QCOMPARE(hits.at(1).display, QStringLiteral("Deep.(UITexture).bin"));
    QCOMPARE(hits.at(1).rank, LocatorEntry::Rank::Fuzzy);
    QVERIFY(!hits.at(0).highlights.isEmpty()); // and the match is shown

    hits.at(0).accept();
    QCOMPARE(revealed, QStringList{QStringLiteral("Interface/Icons/SlotIcon.(UITexture).bin")});
}

void TestLocator::anUnbuiltPakIndexOffersToBuildItself() {
    bool offered = false;
    // No index yet -- and typing a query must not build one: reading 711
    // archives is the dock's price to pay, never a keystroke's.
    const PakLocatorFilter filter(
        QStringLiteral("paks"), [] { return std::shared_ptr<const aoui::io::PakIndex>(); },
        [](const QString&) {}, [&offered] { offered = true; });

    const QList<LocatorEntry> hits = filter.match(QStringLiteral("icon"));
    QCOMPARE(hits.size(), 1); // one row, and it is an offer rather than a result
    hits.front().accept();
    QVERIFY(offered);
}

} // namespace

QTEST_MAIN(TestLocator)
#include "test_locator.moc"
