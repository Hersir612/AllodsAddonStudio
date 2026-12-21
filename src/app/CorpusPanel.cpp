#include "app/CorpusPanel.h"

#include <chrono>
#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

#include <QAction>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QProcess>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include "app/game_root.h"
#include "base/fs_util.h"
#include "emu/corpus_baseline.h"
#include "io/archive_extract.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

// Which boxes were ticked, kept across sessions. The corpus is a fixed set of
// names, so a name is the right key -- an index would move the moment an addon
// is added to the folder.
constexpr auto kCheckedKey = "corpus/checked";

// A run that has not answered in this long is not going to. The ctest gate
// gives the whole corpus 600 s; one addon of it is generous at a fifth of that,
// and the number bounds a hang rather than measuring anything.
constexpr std::chrono::milliseconds kAddonTimeout{120000};

// The flags the ctest gate uses (CMakeLists cli_emulate_corpus). Kept as one
// place rather than spelled at the call site: a panel that ran the corpus
// differently from the gate would answer a different question and nobody would
// notice which.
constexpr int kDefaultTicks = 120;

[[nodiscard]] QString outcomeText(CorpusPanel::Outcome outcome) {
    switch (outcome) {
    case CorpusPanel::Outcome::NotRun:
        return CorpusPanel::tr("—");
    case CorpusPanel::Outcome::Passed:
        return CorpusPanel::tr("passed");
    case CorpusPanel::Outcome::Failed:
        return CorpusPanel::tr("raised");
    case CorpusPanel::Outcome::Broken:
        return CorpusPanel::tr("did not run");
    }
    return {};
}

[[nodiscard]] QColor outcomeColour(CorpusPanel::Outcome outcome) {
    switch (outcome) {
    case CorpusPanel::Outcome::Passed:
        return {0x2E, 0x7D, 0x32};
    case CorpusPanel::Outcome::Failed:
        return {0xC6, 0x28, 0x28};
    case CorpusPanel::Outcome::Broken:
        return {0xE6, 0x51, 0x00};
    case CorpusPanel::Outcome::NotRun:
        break;
    }
    return {};
}

// The JSON object a `--emulate --json` run printed. The stream can carry other
// lines before it (a load diagnostic the CLI prints regardless), so the object
// is taken from the first '{' rather than from the first byte.
[[nodiscard]] QJsonObject reportFrom(const QByteArray& output) {
    const qsizetype at = output.indexOf('{');
    if (at < 0)
        return {};
    return QJsonDocument::fromJson(output.mid(at)).object();
}

} // namespace

CorpusPanel::CorpusPanel(QWidget* parent)
    : QWidget(parent), m_watchdog(new QTimer(this)), m_tree(new QTreeWidget(this)),
      m_bar(new QToolBar(this)), m_filterBox(new QComboBox(this)),
      m_worldBox(new QComboBox(this)), m_summary(new QLabel(this)) {
    m_tree->setColumnCount(4);
    m_tree->setHeaderLabels({tr("Addon"), tr("Outcome"), tr("Errors"), tr("Time")});
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &CorpusPanel::showContextMenu);
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* /*item*/) {
        QSettings().setValue(kCheckedKey, checkedNames());
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr)
            runOne(item->text(0));
    });

    m_bar->addAction(tr("Run All"), this, [this] { run(Which::All); });
    m_bar->addAction(tr("Run Checked"), this, [this] { run(Which::Checked); });
    // The one a person presses most: after a change, the question is not "does
    // the corpus still pass" but "did the ones that were failing stop".
    m_bar->addAction(tr("Run Failed"), this, [this] { run(Which::Failed); });
    m_bar->addAction(tr("Stop"), this, &CorpusPanel::stop);
    m_bar->addSeparator();
    // The gate's own question, asked from the window: not "did anything raise"
    // (published addons do) but "did anything CHANGE against the recorded
    // answer". Only the addons run in this pass are compared -- holding a
    // baseline of thirty-two to a pass of three would report the other
    // twenty-nine as missing, which is not what moved.
    m_bar->addAction(tr("Compare to baseline…"), this, [this] {
        if (reports().isEmpty()) {
            emit message(tr("Corpus: nothing has been run yet to compare."));
            return;
        }
        const QString file =
            QFileDialog::getOpenFileName(this, tr("Baseline to compare against"), m_dir,
                                         tr("Baseline files (*.json);;All files (*)"));
        if (!file.isEmpty())
            static_cast<void>(compareToBaseline(file));
    });

    m_filterBox->addItem(tr("All"), static_cast<int>(Filter::All));
    m_filterBox->addItem(tr("Passed"), static_cast<int>(Filter::Passed));
    m_filterBox->addItem(tr("Raised"), static_cast<int>(Filter::Failed));
    m_filterBox->addItem(tr("Not run"), static_cast<int>(Filter::NotRun));
    connect(m_filterBox, &QComboBox::currentIndexChanged, this, [this](int index) {
        setFilter(static_cast<Filter>(m_filterBox->itemData(index).toInt()));
    });
    m_bar->addSeparator();
    m_bar->addWidget(m_filterBox);

    m_worldBox->setObjectName(QStringLiteral("corpusWorld"));
    m_worldBox->addItem(tr("Ordinary world"), static_cast<int>(World::Ordinary));
    m_worldBox->addItem(tr("Raid + boss fight"), static_cast<int>(World::RaidBoss));
    m_worldBox->setToolTip(tr("The world every addon of a pass runs in — the same two the "
                              "corpus gates use. Hold the raid pass to the raid baseline"));
    connect(m_worldBox, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_world = static_cast<World>(m_worldBox->itemData(index).toInt());
    });
    m_bar->addWidget(m_worldBox);

    m_watchdog->setSingleShot(true);
    connect(m_watchdog, &QTimer::timeout, this, [this] {
        if (m_process != nullptr)
            m_process->kill(); // finished() follows and records it as Broken
    });

    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->addWidget(m_bar);
    box->addWidget(m_tree, 1);
    box->addWidget(m_summary);
    updateSummary();
}

CorpusPanel::~CorpusPanel() {
    // QProcess can emit errorOccurred and finished during destruction, after
    // QWidget has already deleted the tree. Never advance the queue on close.
    m_watchdog->stop();
    if (QProcess* child = std::exchange(m_process, nullptr); child != nullptr) {
        child->disconnect(this);
        child->kill();
        child->waitForFinished();
    }
}

void CorpusPanel::setCorpusDir(const QString& dir) {
    m_dir = dir;
    rescan();
}

void CorpusPanel::rescan() {
    // The boxes survive the rescan; the outcomes do not. An outcome belongs to
    // a run of a particular tree, and the folder may have just changed under it.
    const QStringList checked =
        m_rows.empty() ? QSettings().value(kCheckedKey).toStringList() : checkedNames();
    m_rows.clear();
    std::error_code ec;
    const fs::path root = io::toPath(m_dir);
    if (fs::is_directory(root, ec))
        for (const fs::directory_entry& entry : fs::directory_iterator(root, ec)) {
            if (!entry.is_directory(ec))
                continue;
            // Only a folder the emulator would accept: a corpus folder holds
            // addons, but it also holds whatever else somebody unpacked there.
            if (!io::findAddonDesc(entry.path()).has_value())
                continue;
            // Filled field by field, not with a brace list: this tree makes
            // -Wmissing-field-initializers an error, so a partial aggregate
            // initializer breaks the moment Row grows a field.
            Row row;
            row.name = io::toQString(entry.path().filename());
            row.dir = io::toQString(entry.path());
            m_rows.push_back(std::move(row));
        }
    std::ranges::sort(m_rows, [](const Row& a, const Row& b) { return a.name < b.name; });
    rebuildTree();
    setCheckedNames(checked);
    updateSummary();
}

void CorpusPanel::rebuildTree() {
    const QSignalBlocker block(m_tree); // rebuilding is not somebody ticking boxes
    m_tree->clear();
    for (const Row& row : m_rows) {
        const bool hidden = (m_filter == Filter::Passed && row.outcome != Outcome::Passed) ||
                            (m_filter == Filter::Failed && row.outcome != Outcome::Failed &&
                             row.outcome != Outcome::Broken) ||
                            (m_filter == Filter::NotRun && row.outcome != Outcome::NotRun);
        auto* item = new QTreeWidgetItem(m_tree);
        item->setText(0, row.name);
        item->setCheckState(0, Qt::Unchecked);
        item->setText(1, outcomeText(row.outcome));
        if (const QColor colour = outcomeColour(row.outcome); colour.isValid())
            item->setForeground(1, colour);
        if (row.outcome == Outcome::Passed || row.outcome == Outcome::Failed)
            item->setText(2, QStringLiteral("%1 / %2").arg(row.loadErrors).arg(row.handlerErrors));
        if (row.ms > 0)
            item->setText(3, tr("%1 ms").arg(row.ms));
        if (!row.note.isEmpty())
            item->setToolTip(1, row.note);
        item->setHidden(hidden);
    }
}

int CorpusPanel::rowCount() const {
    return static_cast<int>(m_rows.size());
}

QStringList CorpusPanel::checkedNames() const {
    QStringList names;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        if (const QTreeWidgetItem* item = m_tree->topLevelItem(i);
            item->checkState(0) == Qt::Checked)
            names << item->text(0);
    return names;
}

void CorpusPanel::setCheckedNames(const QStringList& names) {
    const QSignalBlocker block(m_tree);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_tree->topLevelItem(i);
        item->setCheckState(0, names.contains(item->text(0)) ? Qt::Checked : Qt::Unchecked);
    }
}

CorpusPanel::Outcome CorpusPanel::outcomeOf(const QString& name) const {
    const Row* row = rowByName(name);
    return row != nullptr ? row->outcome : Outcome::NotRun;
}

CorpusPanel::Row* CorpusPanel::rowByName(const QString& name) {
    const auto at = std::ranges::find(m_rows, name, &Row::name);
    return at == m_rows.end() ? nullptr : &*at;
}

const CorpusPanel::Row* CorpusPanel::rowByName(const QString& name) const {
    const auto at = std::ranges::find(m_rows, name, &Row::name);
    return at == m_rows.end() ? nullptr : &*at;
}

void CorpusPanel::applyReport(const QString& name, const QJsonObject& report, qint64 ms) {
    Row* row = rowByName(name);
    if (row == nullptr)
        return;
    row->report = report;
    row->ms = ms;
    row->loadErrors = static_cast<int>(report.value(QStringLiteral("loadErrors")).toArray().size());
    row->handlerErrors =
        static_cast<int>(report.value(QStringLiteral("handlerErrors")).toArray().size());
    // The report's own verdict, not a recount: exitCode is what the gate reads,
    // and a panel that decided pass/fail by its own rule would disagree with it
    // exactly when it matters.
    row->outcome =
        report.value(QStringLiteral("exitCode")).toInt() == 0 ? Outcome::Passed : Outcome::Failed;
    row->note.clear();
    rebuildTree();
    updateSummary();
}

void CorpusPanel::applyFailure(const QString& name, const QString& why) {
    Row* row = rowByName(name);
    if (row == nullptr)
        return;
    row->outcome = Outcome::Broken;
    row->note = why;
    row->report = {};
    rebuildTree();
    updateSummary();
}

bool CorpusPanel::running() const {
    return m_process != nullptr;
}

void CorpusPanel::run(Which which) {
    if (running()) {
        emit message(tr("Corpus: a run is already going — Stop it first."));
        return;
    }
    m_queue.clear();
    m_ran.clear();
    const QStringList checked = checkedNames();
    for (const Row& row : m_rows) {
        const bool take = which == Which::All ||
                          (which == Which::Checked && checked.contains(row.name)) ||
                          (which == Which::Failed &&
                           (row.outcome == Outcome::Failed || row.outcome == Outcome::Broken));
        if (take)
            m_queue << row.name;
    }
    if (m_queue.isEmpty()) {
        emit message(which == Which::Checked ? tr("Corpus: nothing is checked.")
                                             : tr("Corpus: nothing to run — no addon matches."));
        return;
    }
    emit message(tr("Corpus: running %n addon(s)…", "", static_cast<int>(m_queue.size())));
    startNext();
}

void CorpusPanel::runOne(const QString& name) { runNamed(QStringList{name}); }

void CorpusPanel::runNamed(const QStringList& names) {
    if (running()) {
        emit message(tr("Corpus: a run is already going — Stop it first."));
        return;
    }
    m_queue.clear();
    for (const QString& name : names)
        if (rowByName(name) != nullptr)
            m_queue << name;
    if (m_queue.isEmpty())
        return;
    m_ran.clear();
    startNext();
}

void CorpusPanel::setWorld(World world) {
    m_world = world;
    const int index = m_worldBox->findData(static_cast<int>(world));
    if (index >= 0)
        m_worldBox->setCurrentIndex(index);
}

QStringList CorpusPanel::argumentsFor(const QString& addonDir) const {
    const QSettings settings;
    // The raid gate's own numbers (CMakeLists.txt, cli_emulate_corpus_raid): a
    // fight is 2400 ticks long, and a raid pass cut to the ordinary 120 would
    // see its first minute and be compared against all of it.
    constexpr int kRaidTicks = 2400;
    const int ticks = m_world == World::RaidBoss
                          ? kRaidTicks
                          : settings.value(QStringLiteral("corpus/ticks"), kDefaultTicks).toInt();
    QStringList args{QStringLiteral("--emulate"), addonDir,       QStringLiteral("--json"),
                     QStringLiteral("--ticks"),   QString::number(ticks),
                     QStringLiteral("--exercise")};
    if (m_world == World::RaidBoss)
        // The bundled pair, by resource path: the subprocess is this binary,
        // and the world and the fight travel inside it.
        args << QStringLiteral("--fixture") << QStringLiteral(":/emu/world_raid.json")
             << QStringLiteral("--scenario") << QStringLiteral(":/emu/scenario_raidboss.json");
    if (const QString common =
            settings.value(QStringLiteral("emu/commonScriptsDir")).toString().trimmed();
        !common.isEmpty())
        args << QStringLiteral("--common") << common;
    // The game's own icons, from the root the window was told about. Without it
    // the subprocess looks beside the addon, which a corpus folder is not.
    if (const QString root = settings.value(QString::fromLatin1(kGameRootKey)).toString();
        !root.isEmpty())
        args << QStringLiteral("--game-root") << root;
    return args;
}

void CorpusPanel::startNext() {
    if (m_queue.isEmpty()) {
        emit message(tr("Corpus: %1").arg(summary()));
        emit runFinished();
        return;
    }
    m_current = m_queue.takeFirst();
    const Row* row = rowByName(m_current);
    if (row == nullptr) {
        startNext();
        return;
    }

    const QStringList args = argumentsFor(row->dir);

    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_process, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus /*status*/) { onProcessFinished(exitCode); });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (m_process != nullptr && m_process->state() == QProcess::NotRunning)
            onProcessFinished(-1);
    });
    m_startedAt = QDateTime::currentMSecsSinceEpoch();
    m_watchdog->start(kAddonTimeout);
    m_process->start(QCoreApplication::applicationFilePath(), args);
}

void CorpusPanel::onProcessFinished(int exitCode) {
    m_watchdog->stop();
    QProcess* finished = std::exchange(m_process, nullptr);
    if (finished == nullptr)
        return;
    // A crash can emit both errorOccurred and finished for the same child.
    finished->disconnect(this);
    const qint64 ms = QDateTime::currentMSecsSinceEpoch() - m_startedAt;
    const QByteArray output = finished->readAll();
    finished->deleteLater();

    const QJsonObject report = reportFrom(output);
    if (report.isEmpty()) {
        // Exit code 2 is the CLI's "bad input"; a kill leaves no code at all.
        // Either way there is no report, and a row without one must not be
        // counted as an answer.
        applyFailure(m_current, tr("no report (exit %1)").arg(exitCode));
        emit message(tr("Corpus: %1 did not run — exit %2.").arg(m_current).arg(exitCode));
    } else {
        applyReport(m_current, report, ms);
        m_ran << m_current;
    }
    m_current.clear();
    startNext();
}

void CorpusPanel::stop() {
    m_queue.clear();
    m_watchdog->stop();
    if (QProcess* running = std::exchange(m_process, nullptr); running != nullptr) {
        running->disconnect(this); // the kill must not walk back into startNext
        running->kill();
        running->deleteLater();
        applyFailure(m_current, tr("stopped"));
    }
    m_current.clear();
    emit message(tr("Corpus: stopped."));
    emit runFinished();
}

void CorpusPanel::setFilter(Filter filter) {
    m_filter = filter;
    rebuildTree();
    setCheckedNames(QSettings().value(kCheckedKey).toStringList());
}

QString CorpusPanel::summary() const {
    int passed = 0;
    int failed = 0;
    int broken = 0;
    int notRun = 0;
    for (const Row& row : m_rows)
        switch (row.outcome) {
        case Outcome::Passed:
            ++passed;
            break;
        case Outcome::Failed:
            ++failed;
            break;
        case Outcome::Broken:
            ++broken;
            break;
        case Outcome::NotRun:
            ++notRun;
            break;
        }
    QString text = tr("%1 passed, %2 raised").arg(passed).arg(failed);
    if (broken > 0)
        text += tr(", %1 did not run").arg(broken);
    if (notRun > 0)
        text += tr(", %1 not tried").arg(notRun);
    return text;
}

void CorpusPanel::updateSummary() {
    m_summary->setText(summary());
}

QJsonArray CorpusPanel::reports() const {
    QJsonArray out;
    // In the order they were run, so two comparisons of the same set line up.
    for (const QString& name : m_ran)
        if (const Row* row = rowByName(name); row != nullptr && !row->report.isEmpty())
            out.append(row->report);
    return out;
}

int CorpusPanel::compareToBaseline(const QString& baselineFile) {
    QFile file(baselineFile);
    if (!file.open(QIODevice::ReadOnly)) {
        emit message(tr("Corpus: cannot read the baseline %1.").arg(baselineFile));
        return -1;
    }
    const QJsonObject baseline = QJsonDocument::fromJson(file.readAll()).object();
    const emu::MaskedRoots roots{
        .corpus = m_dir,
        .common = QSettings().value(QStringLiteral("emu/commonScriptsDir")).toString().trimmed()};
    const std::vector<emu::BaselineDiff> diffs = emu::compareToBaseline(reports(), roots, baseline);
    for (const emu::BaselineDiff& diff : diffs)
        emit message(
            tr("Corpus: %1 %2 moved — %3 → %4").arg(diff.addon, diff.field, diff.was, diff.now));
    emit message(diffs.empty() ? tr("Corpus: the %n addon(s) run answer as recorded.", "",
                                    static_cast<int>(reports().size()))
                               : tr("Corpus: %n field(s) moved against the baseline.", "",
                                    static_cast<int>(diffs.size())));
    return static_cast<int>(diffs.size());
}

void CorpusPanel::showContextMenu(const QPoint& where) {
    const QTreeWidgetItem* item = m_tree->itemAt(where);
    if (item == nullptr)
        return;
    const QString name = item->text(0);
    const Row* row = rowByName(name);
    if (row == nullptr)
        return;

    QMenu menu(this);
    menu.addAction(tr("Run this one"), this, [this, name] { runOne(name); });
    // The walk from a failure into the debugger, which is the whole point of
    // having the corpus in the window: a red row is a question, and the answer
    // is one stop away.
    if (QAction* debug = menu.addAction(tr("Debug this one"), this,
                                        [this, dir = row->dir] { emit debugRequested(dir); });
        debug != nullptr)
        debug->setEnabled(row->outcome == Outcome::Failed || row->outcome == Outcome::Broken);
    menu.addSeparator();
    menu.addAction(tr("Check all"), this, [this] {
        QStringList all;
        for (const Row& each : m_rows)
            all << each.name;
        setCheckedNames(all);
        QSettings().setValue(kCheckedKey, all);
    });
    menu.addAction(tr("Uncheck all"), this, [this] {
        setCheckedNames({});
        QSettings().setValue(kCheckedKey, QStringList{});
    });
    menu.exec(m_tree->viewport()->mapToGlobal(where));
}

} // namespace aoui::app
