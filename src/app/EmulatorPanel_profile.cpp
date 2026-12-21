#include "app/EmulatorPanel.h"

#include <QWidget>
#include <QLabel>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QMenu>
#include <QInputDialog>
#include <QLineEdit>
#include <QJsonDocument>
#include <QSaveFile>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

#include "app/BreakpointDialog.h"
#include "app/EmulatorSession.h"
#include "app/emulator_panel_detail.h"
#include "app/OutputPane.h"
#include "app/profile_notes.h"
#include "app/cost_delegate.h"
#include "emu/lua_vm.h"
#include "emu/perf_report.h"
#include "emu/profiler.h"
#include "emu/report_labels.h"

// EmulatorPanel, the Profile tab: what the run cost, who called whom, and the
// notes left on its rows.

namespace aoui::app {
namespace {

// The profile tree's columns, by name.
constexpr int kProfileWhatColumn = 0;
constexpr int kProfileCallsColumn = 1;
constexpr int kProfileCostColumn = 2;
constexpr int kProfileInclusiveColumn = 3;
constexpr int kProfileMedianColumn = 4;
constexpr int kProfileMaxColumn = 5;
constexpr int kProfileMinColumn = 6;
constexpr int kProfileNoteColumn = 7;
constexpr int kProfileColumnCount = 8;

} // namespace

void EmulatorPanel::buildProfileTab(QTabWidget& tabs) {
    // What the run costs. A checkbox rather than a live default: measuring is
    // never free, and a person who did not ask to be measured should not be.
    auto* profileTab = new QWidget(&tabs);
    auto* profileColumn = new QVBoxLayout(profileTab);
    profileColumn->setContentsMargins(0, 0, 0, 0);
    auto* profileRow = new QHBoxLayout;
    m_profileRun = new QCheckBox(tr("Profile the run"), this);
    m_profileRun->setObjectName(QStringLiteral("emuProfileRun"));
    m_profileRun->setToolTip(
        tr("Count what the addon spends, by handler and by function. Takes effect on the next "
           "Run; the numbers are work (VM ticks), not milliseconds"));
    connect(m_profileRun, &QCheckBox::toggled, this, [this](bool on) {
        if (m_session != nullptr)
            m_session->setProfiling(on ? EmulatorSession::Profiling::On
                                       : EmulatorSession::Profiling::Off);
    });
    profileRow->addWidget(m_profileRun);
    auto* refresh = new QPushButton(tr("Refresh"), this);
    refresh->setToolTip(tr("Re-read the profile of the running addon"));
    connect(refresh, &QPushButton::clicked, this, &EmulatorPanel::refreshProfile);
    profileRow->addWidget(refresh);
    m_saveProfile = new QPushButton(tr("Save…"), this);
    m_saveProfile->setToolTip(tr("Write the profile as JSON"));
    connect(m_saveProfile, &QPushButton::clicked, this, &EmulatorPanel::saveProfile);
    profileRow->addWidget(m_saveProfile);
    // How a cost reads (cost_delegate.h), and whether the spread columns show.
    m_costFormat->setObjectName(QStringLiteral("emuCostFormat"));
    m_costFormat->addItem(tr("Absolute"), static_cast<int>(CostFormat::Absolute));
    m_costFormat->addItem(tr("Of the run"), static_cast<int>(CostFormat::Relative));
    m_costFormat->addItem(tr("Of the group"), static_cast<int>(CostFormat::RelativeToParent));
    m_costFormat->setToolTip(tr("How a cost reads: ticks, a share of the whole run, or a share "
                                "of its own group (handlers, functions, API calls)"));
    connect(m_costFormat, &QComboBox::currentIndexChanged, this, [this] { refreshProfile(); });
    profileRow->addWidget(m_costFormat);
    m_moreStats = new QCheckBox(tr("More statistics"), this);
    m_moreStats->setObjectName(QStringLiteral("emuMoreStats"));
    m_moreStats->setToolTip(tr("Per call: the median, the dearest and the cheapest call of "
                               "each function"));
    connect(m_moreStats, &QCheckBox::toggled, this, [this](bool on) {
        for (const int spread : {kProfileMedianColumn, kProfileMaxColumn, kProfileMinColumn})
            m_profile->setColumnHidden(spread, !on);
    });
    profileRow->addWidget(m_moreStats);
    profileRow->addWidget(m_profileTotal, 1);
    profileColumn->addLayout(profileRow);

    m_profile->setObjectName(QStringLiteral("emuProfile"));
    m_profile->setRootIsDecorated(false);
    m_profile->setUniformRowHeights(true);
    m_profile->setColumnCount(kProfileColumnCount);
    m_profile->setHeaderLabels({tr("What"), tr("Calls"), tr("Cost"), tr("Inclusive"), tr("Median"),
                                tr("Max"), tr("Min"),
                                tr("Note", "what somebody wrote down about this row")});
    for (const int spread : {kProfileMedianColumn, kProfileMaxColumn, kProfileMinColumn})
        m_profile->setColumnHidden(spread, true);
    m_profile->setItemDelegateForColumn(kProfileCostColumn, m_costDelegate);
    m_profile->setToolTip(tr("Where the run's work went. Double-click a script line to open it; "
                             "select a function to see who calls it and whom it calls. The right "
                             "button leaves a note on a row -- it survives the next run, which a "
                             "measurement does not"));
    m_profile->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_profile, &QTreeWidget::customContextMenuRequested, this,
            &EmulatorPanel::showProfileMenu);
    const auto openRow = [this](QTreeWidgetItem* item, int clicked) {
        if (item == nullptr)
            return;
        // The note column answers the double-click with the note's editor: it
        // is the one cell of the row that is about the person, not the run.
        if (clicked == kProfileNoteColumn &&
            !item->data(0, kProfileNoteKeyRole).toString().isEmpty()) {
            editProfileNote(item);
            return;
        }
        const QString path = item->data(0, kProfilePathRole).toString();
        if (!path.isEmpty())
            emit openScriptRequested(path, item->data(0, kProfileLineRole).toInt());
    };
    connect(m_profile, &QTreeWidget::itemDoubleClicked, this, openRow);
    connect(m_profile, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem*, QTreeWidgetItem*) { refreshRelatives(); });
    profileColumn->addWidget(m_profile, 2);

    // Who calls the selected function, and whom it calls -- the two questions
    // a dear function raises next, answered from the same profile.
    auto* relatives = new QHBoxLayout;
    m_callers->setObjectName(QStringLiteral("emuCallers"));
    m_callees->setObjectName(QStringLiteral("emuCallees"));
    m_callers->setHeaderLabels({tr("Called by"), tr("Calls"), tr("Inclusive")});
    m_callees->setHeaderLabels(
        {tr("Calls", "the functions this one calls"), tr("Calls"), tr("Inclusive")});
    for (QTreeWidget* const tree : {m_callers, m_callees}) {
        tree->setRootIsDecorated(false);
        tree->setUniformRowHeights(true);
        connect(tree, &QTreeWidget::itemDoubleClicked, this, openRow);
        relatives->addWidget(tree, 1);
    }
    profileColumn->addLayout(relatives, 1);
    tabs.addTab(profileTab, tr("Profile"));
}

void EmulatorPanel::showProfileTab() {
    auto* const tabs = findChild<QTabWidget*>(QStringLiteral("emuTabs"));
    if (tabs == nullptr)
        return;
    tabs->setCurrentWidget(m_profile->parentWidget());
    refreshProfile();
}

void EmulatorPanel::refreshProfile() {
    m_profile->clear();
    // The session is the truth about whether a run is measured: a headless hook
    // can turn it on without anybody touching the box, and a box that then said
    // "off" over a full table would be the dock lying about its own run.
    if (m_session != nullptr) {
        const QSignalBlocker block(m_profileRun);
        m_profileRun->setChecked(m_session->profiling() == EmulatorSession::Profiling::On);
    }
    const std::optional<emu::PerfReport> profile =
        m_session != nullptr ? m_session->profile() : std::nullopt;
    m_shownProfile = profile;
    m_saveProfile->setEnabled(profile.has_value());
    refreshRelatives();
    if (!profile.has_value()) {
        m_profileTotal->setText(m_session != nullptr && m_session->active()
                                    ? tr("this run is not being measured")
                                    : QString());
        return;
    }
    m_profileTotal->setText(tr("%1 tick(s) of %2 instructions")
                                .arg(profile->ticksInSeams)
                                .arg(profile->tickInstructions));
    const auto format = static_cast<CostFormat>(m_costFormat->currentData().toInt());
    m_costDelegate->setFormat(format);
    const auto whole = static_cast<double>(std::max<std::int64_t>(profile->ticksInSeams, 1));

    // Two groups, because they answer two questions: which door the work came
    // in by, and which function was behind it.
    const auto group = [this](const QString& title) {
        auto* const item = new QTreeWidgetItem(m_profile);
        item->setText(0, title);
        item->setFirstColumnSpanned(true);
        item->setExpanded(true);
        return item;
    };
    // A cost cell: the text for the chosen reading, and the roles the delegate
    // draws its bar from. `parent` is the group's own total.
    const auto costCell = [format, whole](QTreeWidgetItem* item, int column, std::int64_t value,
                                          double parent) {
        const double share = static_cast<double>(value) / whole;
        const double parentShare = parent > 0 ? static_cast<double>(value) / parent : 0.0;
        item->setText(column, formatCost(value, share, parentShare, format));
        item->setData(column, cost::kAbsoluteRole, static_cast<qlonglong>(value));
        item->setData(column, cost::kShareRole, share);
        item->setData(column, cost::kParentShareRole, parentShare);
        item->setTextAlignment(column, Qt::AlignRight | Qt::AlignVCenter);
    };
    // The report's own ranking, not a second one: two views of one run that
    // sort differently is how they start disagreeing, and the tie-break there
    // is what keeps equal rows from shuffling between refreshes.
    auto* const bySeam = group(tr("By handler"));
    for (const emu::PerfSite& site : profile->ranked()) {
        auto* const item = new QTreeWidgetItem(bySeam);
        item->setText(kProfileWhatColumn,
                      QStringLiteral("%1 %2").arg(emu::siteKindLabel(site.kind), site.subject));
        item->setText(kProfileCallsColumn, QString::number(site.cost.calls));
        costCell(item, kProfileCostColumn, site.cost.ticks, whole);
        item->setText(kProfileInclusiveColumn, QString::number(site.cost.ticksInclusive));
        if (site.kind == emu::SiteKind::ScriptLoad) {
            item->setData(0, kProfilePathRole, site.subject);
            item->setData(0, kProfileLineRole, 1);
        }
        // The seam's own label, not the translated column text: a note written
        // under one language has to be found again under another.
        applyProfileNote(item, profileNoteKeyForSeam(emu::siteKindLabel(site.kind), site.subject));
    }
    if (!profile->functions.empty()) {
        std::int64_t functionsTotal = 0;
        for (const emu::Profiler::NamedFunction& function : profile->functions)
            functionsTotal += function.cost.ticks;
        auto* const byFunction = group(tr("By function"));
        for (const emu::Profiler::NamedFunction& function : profile->functions) {
            auto* const item = new QTreeWidgetItem(byFunction);
            const QString path = QString::fromStdString(function.name);
            item->setText(kProfileWhatColumn, QStringLiteral("%1:%2").arg(path).arg(function.line));
            item->setText(kProfileCallsColumn, QString::number(function.cost.calls));
            costCell(item, kProfileCostColumn, function.cost.ticks,
                     static_cast<double>(functionsTotal));
            item->setText(kProfileInclusiveColumn, QString::number(function.cost.ticksInclusive));
            const emu::PerCallStats spread = emu::perCallStats(function.cost);
            item->setText(kProfileMedianColumn, QString::number(spread.median));
            item->setText(kProfileMaxColumn, QString::number(spread.max));
            item->setText(kProfileMinColumn, QString::number(spread.min));
            item->setData(0, kProfilePathRole, path);
            item->setData(0, kProfileLineRole, function.line);
            item->setData(0, kProfileFunctionRole, true);
            applyProfileNote(item, profileNoteKeyForFunction(path, function.line));
        }
    }
    if (!profile->apiCalls.empty()) {
        std::int64_t apiTotal = 0;
        for (const emu::Profiler::NamedFunction& function : profile->apiCalls)
            apiTotal += function.cost.calls;
        auto* const byApi = group(tr("Most-called API"));
        for (const emu::Profiler::NamedFunction& function : profile->apiCalls) {
            auto* const item = new QTreeWidgetItem(byApi);
            item->setText(kProfileWhatColumn, QString::fromStdString(function.name));
            item->setText(kProfileCallsColumn, QString::number(function.cost.calls));
            // An API call has no ticks of its own; its share is of the calls.
            const double share = apiTotal > 0 ? static_cast<double>(function.cost.calls) /
                                                    static_cast<double>(apiTotal)
                                              : 0.0;
            item->setData(kProfileCostColumn, cost::kShareRole, share);
            item->setData(kProfileCostColumn, cost::kParentShareRole, share);
            applyProfileNote(item, profileNoteKeyForApi(QString::fromStdString(function.name)));
        }
    }
    for (int column = 0; column < m_profile->columnCount(); ++column)
        m_profile->resizeColumnToContents(column);
}

void EmulatorPanel::refreshRelatives() {
    m_callers->clear();
    m_callees->clear();
    const QTreeWidgetItem* const current = m_profile->currentItem();
    if (!m_shownProfile.has_value() || current == nullptr ||
        !current->data(0, kProfileFunctionRole).toBool())
        return;
    const std::string name = current->data(0, kProfilePathRole).toString().toStdString();
    const int line = current->data(0, kProfileLineRole).toInt();
    const auto row = [](QTreeWidget* tree, const QString& what, const QString& path, int at,
                        const emu::Profiler::CallEdge& edge) {
        auto* const item = new QTreeWidgetItem(tree);
        item->setText(0, what);
        item->setText(1, QString::number(edge.calls));
        item->setText(2, edge.toIsApi ? QString() : QString::number(edge.ticksInclusive));
        if (!path.isEmpty() && at > 0) {
            item->setData(0, kProfilePathRole, path);
            item->setData(0, kProfileLineRole, at);
        }
    };
    for (const emu::Profiler::CallEdge& edge : m_shownProfile->edges) {
        if (!edge.toIsApi && edge.to == name && edge.toLine == line) {
            const QString from = QString::fromStdString(edge.from);
            row(m_callers, QStringLiteral("%1:%2").arg(from).arg(edge.fromLine), from,
                edge.fromLine, edge);
        }
        if (edge.from == name && edge.fromLine == line) {
            const QString to = QString::fromStdString(edge.to);
            row(m_callees, edge.toIsApi ? to : QStringLiteral("%1:%2").arg(to).arg(edge.toLine),
                edge.toIsApi ? QString() : to, edge.toLine, edge);
        }
    }
    for (QTreeWidget* const tree : {m_callers, m_callees})
        for (int column = 0; column < tree->columnCount(); ++column)
            tree->resizeColumnToContents(column);
}

void EmulatorPanel::applyProfileNote(QTreeWidgetItem* item, const QString& key) {
    item->setData(0, kProfileNoteKeyRole, key);
    const QString note = m_profileNotes.value(key);
    item->setText(kProfileNoteColumn, note);
    // The cell shows one line however long the note is; the tooltip shows all
    // of it, which is where a note longer than a column goes to be read.
    item->setToolTip(kProfileNoteColumn, note);
}

void EmulatorPanel::editProfileNote(QTreeWidgetItem* item) {
    if (item == nullptr)
        return;
    const QString key = item->data(0, kProfileNoteKeyRole).toString();
    if (key.isEmpty())
        return;
    bool wrote = false;
    const QString note = QInputDialog::getText(
        this, tr("Note"),
        tr("What is worth remembering about %1:").arg(item->text(kProfileWhatColumn)),
        QLineEdit::Normal, m_profileNotes.value(key), &wrote);
    if (!wrote)
        return;
    // An emptied note is a removed one, so that a set saved after it does not
    // keep a key with nothing behind it.
    if (note.isEmpty())
        m_profileNotes.remove(key);
    else
        m_profileNotes.insert(key, note);
    applyProfileNote(item, key);
    m_profile->resizeColumnToContents(kProfileNoteColumn);
}

void EmulatorPanel::showProfileMenu(const QPoint& where) {
    QTreeWidgetItem* const item = m_profile->itemAt(where);
    if (item == nullptr)
        return;
    const QString key = item->data(0, kProfileNoteKeyRole).toString();
    if (key.isEmpty())
        return; // a group heading: nothing measured, nothing to say about it
    QMenu menu(this);
    const bool has = m_profileNotes.contains(key);
    const QAction* const write = menu.addAction(has ? tr("Edit Note…") : tr("Add Note…"));
    QAction* const clear = menu.addAction(tr("Clear Note"));
    clear->setEnabled(has);
    const QAction* open = nullptr;
    if (!item->data(0, kProfilePathRole).toString().isEmpty()) {
        menu.addSeparator();
        open = menu.addAction(tr("Open in the Editor"));
    }
    const QAction* const chosen = menu.exec(m_profile->viewport()->mapToGlobal(where));
    if (chosen == write) {
        editProfileNote(item);
    } else if (chosen == clear) {
        m_profileNotes.remove(key);
        applyProfileNote(item, key);
    } else if (chosen != nullptr && chosen == open) {
        emit openScriptRequested(item->data(0, kProfilePathRole).toString(),
                                 item->data(0, kProfileLineRole).toInt());
    }
}

QStringList EmulatorPanel::profileNotes() const {
    return profileNotesToSettings(m_profileNotes);
}

void EmulatorPanel::setProfileNotes(const QStringList& notes) {
    m_profileNotes = profileNotesFromSettings(notes);
    // The tree may already be showing the run these notes are about (the window
    // restores them when an addon is opened, and a profile outlives its run).
    for (QTreeWidgetItemIterator row(m_profile); *row != nullptr; ++row)
        if (const QString key = (*row)->data(0, kProfileNoteKeyRole).toString(); !key.isEmpty())
            applyProfileNote(*row, key);
}

void EmulatorPanel::saveProfile() {
    const std::optional<emu::PerfReport> profile =
        m_session != nullptr ? m_session->profile() : std::nullopt;
    if (!profile.has_value())
        return;
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save Profile"), QStringLiteral("profile.json"),
        tr("JSON (*.json);;All files (*)"));
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        m_session->note(tr("cannot write %1").arg(path));
        return;
    }
    file.write(QJsonDocument(profile->toJson()).toJson(QJsonDocument::Indented));
    if (!file.commit())
        m_session->note(tr("cannot write %1").arg(path));
}

} // namespace aoui::app
