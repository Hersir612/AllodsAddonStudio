#include "app/EmulatorPanel.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QCursor>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLatin1StringView>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTextDocument>
#include <QToolBar>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/BreakpointDialog.h"
#include "app/EmulatorSession.h"
#include "app/OutputPane.h"
#include "app/cost_delegate.h"
#include "app/emulator_panel_detail.h"
#include "app/event_completer.h"
#include "emu/addon_runtime.h"
#include "emu/combat_director.h"
#include "emu/combat_script.h"
#include "emu/lua_mode.h"
#include "emu/lua_vm.h"
#include "emu/reaction_bus.h"
#include "emu/reaction_map.h"
#include "emu/run_report.h"
#include "emu/spell_input.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "io/lua_text.h"
#include "model/widget.h"

namespace aoui::app {
namespace {

// What input the reaction answers to, for the list's second column.
[[nodiscard]] QString triggerLabel(emu::ReactionTrigger trigger) {
    switch (trigger) {
        case emu::ReactionTrigger::Click: return EmulatorPanel::tr("click");
        case emu::ReactionTrigger::MiddleClick:
            return EmulatorPanel::tr("middle click");
        case emu::ReactionTrigger::RightClick: return EmulatorPanel::tr("right click");
        case emu::ReactionTrigger::DoubleClick: return EmulatorPanel::tr("double click");
        case emu::ReactionTrigger::Pointing: return EmulatorPanel::tr("hover");
        case emu::ReactionTrigger::WheelUp: return EmulatorPanel::tr("wheel up");
        case emu::ReactionTrigger::WheelDown: return EmulatorPanel::tr("wheel down");
        case emu::ReactionTrigger::Bind: return EmulatorPanel::tr("key bind");
        case emu::ReactionTrigger::Enter: return EmulatorPanel::tr("Enter");
        case emu::ReactionTrigger::Escape: return EmulatorPanel::tr("Esc");
        case emu::ReactionTrigger::Changed: return EmulatorPanel::tr("text changed");
        case emu::ReactionTrigger::FocusChanged: return EmulatorPanel::tr("focus changed");
    }
    return {};
}

[[nodiscard]] QString inputLabel(const emu::DeclaredReaction& reaction) {
    if (reaction.trigger != emu::ReactionTrigger::Bind)
        return triggerLabel(reaction.trigger);
    const auto kind = reaction.delivery == emu::BindDelivery::PushButton
                          ? EmulatorPanel::tr("button bind")
                          : triggerLabel(reaction.trigger);
    return QStringLiteral("%1 · %2 / %3")
        .arg(kind, QString::fromStdString(reaction.section),
             QString::fromStdString(reaction.bindName));
}

[[nodiscard]] QString spellCheckLabel(emu::SpellInputCheck check) {
    QString source;
    switch (check.origin) {
    case emu::SeamOrigin::MouseButton:
        source = EmulatorPanel::tr("mouse button");
        break;
    case emu::SeamOrigin::KeyboardBind:
        source = EmulatorPanel::tr("key bind");
        break;
    case emu::SeamOrigin::PushingBind:
        source = EmulatorPanel::tr("button bind");
        break;
    case emu::SeamOrigin::Other:
        source = EmulatorPanel::tr("other input");
        break;
    }
    switch (check.decision) {
    case emu::SpellInputDecision::Allowed:
        return EmulatorPanel::tr("Spell input (%1) passed the input check.").arg(source);
    case emu::SpellInputDecision::RequiresMouse:
        return EmulatorPanel::tr("Spell input (%1) refused. A mouse click is required.")
            .arg(source);
    case emu::SpellInputDecision::PvPActivity:
        return EmulatorPanel::tr("Spell input (%1) refused during a PvP activity.").arg(source);
    }
    return {};
}

// A quarter of real time per click of the spin box: enough to slow an
// animation down to look at it, or to run a timer-driven addon forward.
constexpr double kSpeedStep = 0.25;

} // namespace

// The rows' backing data: what the running graph declared, in list order.
struct EmulatorPanel::Rows {
    std::vector<emu::DeclaredReaction> declared;
    QLabel* spellCheck = nullptr; // owned by the reactions tab
};

EmulatorPanel::~EmulatorPanel() = default;

EmulatorPanel::EmulatorPanel(QWidget* parent)
    : QWidget(parent), m_toolBar(new QToolBar(this)), m_clock(new QLabel(this)),
      m_speed(new QDoubleSpinBox(this)), m_reactions(new QTreeWidget(this)),
      m_eventName(new QLineEdit(this)), m_chatLine(new QLineEdit(this)),
      m_console(new QLineEdit(this)),
      m_mine(new QPlainTextEdit(this)),
      m_traffic(new OutputPane(QLatin1StringView("emuConsole"), this)),
      m_consolePrompt(new QLabel(this)), m_zone(new QLineEdit(this)),
      m_subZone(new QLineEdit(this)), m_target(new QComboBox(this)), m_dndSummary(new QLabel(this)),
      m_ownedSummary(new QLabel(this)), m_report(new QTreeWidget(this)),
      m_reportSummary(new QLabel(this)), m_profile(new QTreeWidget(this)),
      m_profileTotal(new QLabel(this)), m_costFormat(new QComboBox(this)),
      m_costDelegate(new CostDelegate(m_profile)), m_callers(new QTreeWidget(this)),
      m_callees(new QTreeWidget(this)), m_debugWhere(new QLabel(this)),
      m_stack(new QTreeWidget(this)), m_vars(new QTreeWidget(this)),
      m_watchInput(new QLineEdit(this)), m_watches(new QTreeWidget(this)),
      m_breakpoints(new QTreeWidget(this)), m_fixture(new QComboBox(this)),
      m_member(new QComboBox(this)), m_crossings(new QTreeWidget(this)),
      m_scenario(new QComboBox(this)), m_fightPosition(new QLabel(this)),
      m_window(new QComboBox(this)), m_rows(std::make_unique<Rows>()) {
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);

    buildTransportRow(*column);
    buildWorldRow(*column);
    buildTargetRow(*column);
    buildPoolRow(*column);
    buildFixtureRow(*column);
    buildTogetherRow(*column);
    buildFightRow(*column);
    buildDndRow(*column);
    // The tabs sit in the middle of the column, with three more rows under
    // them; the rest of the tabs are added once those rows exist.
    QTabWidget* const tabs = buildTabsWithReactions(*column);
    buildEventRow(*column);
    buildChatRow(*column);
    buildJournalRow(*column);
    buildReportTab(*tabs);
    buildCrossingsTab(*tabs);
    buildProfileTab(*tabs);
    buildDebuggerTab(*tabs);
    buildConsoleTab(*tabs);
    buildLiveTreeTab(*tabs);

    refreshWorld();
    refreshProfile();
    refreshBreakpoints();
    updateClock();
}

// ---- the constructor, row by row and tab by tab ---------------------------------
//
// Each builds one row of the dock's column or one tab, and is called from the
// constructor once. The ORDER of the calls is the order of the rows, of the
// tabs and of the keyboard focus, so it is the constructor that owns it.

void EmulatorPanel::buildTransportRow(QVBoxLayout& column) {
    m_toolBar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    column.addWidget(m_toolBar);

    auto* status = new QHBoxLayout;
    status->addWidget(m_clock);
    status->addStretch();
    status->addWidget(new QLabel(tr("Speed:"), this));
    m_speed->setRange(EmulatorSession::kMinSpeed, EmulatorSession::kMaxSpeed);
    m_speed->setSingleStep(kSpeedStep);
    m_speed->setValue(1.0);
    m_speed->setSuffix(QStringLiteral("×"));
    m_speed->setToolTip(tr("How much virtual time one frame is worth"));
    connect(m_speed, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_session != nullptr)
            m_session->setSpeed(value);
    });
    status->addWidget(m_speed);
    column.addLayout(status);

    auto* modes = new QHBoxLayout;
    modes->addWidget(new QLabel(tr("Lua encoding"), this));
    m_luaEncoding = new QComboBox(this);
    m_luaEncoding->setObjectName(QStringLiteral("emuLuaEncoding"));
    m_luaEncoding->addItem(tr("Automatic"), QStringLiteral("auto"));
    m_luaEncoding->addItem(QStringLiteral("UTF-8"), QStringLiteral("utf8"));
    m_luaEncoding->addItem(QStringLiteral("CP1251"), QStringLiteral("cp1251"));
    m_luaEncoding->setToolTip(
        tr("Lua strings for this addon on the next run. Script files stay unchanged."));
    connect(m_luaEncoding, &QComboBox::currentIndexChanged, this, [this] {
        if (m_session != nullptr)
            m_session->setLuaEncoding(
                emu::explicitEncoding(m_luaEncoding->currentData().toString()));
    });
    modes->addWidget(m_luaEncoding);
    m_runtimeMode = new QLabel(this);
    m_runtimeMode->setObjectName(QStringLiteral("emuRuntimeEncoding"));
    modes->addWidget(m_runtimeMode);
    modes->addStretch();
    modes->addWidget(new QLabel(tr("Spell input"), this));
    m_spellInput = new QComboBox(this);
    m_spellInput->setObjectName(QStringLiteral("emuSpellInputPolicy"));
    m_spellInput->addItem(tr("Compatible"), QStringLiteral("compatible"));
    m_spellInput->addItem(tr("Strict"), QStringLiteral("strict"));
    m_spellInput->setToolTip(
        tr("Strict mode requires mouse input outside PvP. Applies on the next run."));
    connect(m_spellInput, &QComboBox::currentIndexChanged, this, [this] {
        if (m_session != nullptr)
            m_session->setSpellInputPolicy(
                emu::spellPolicyFromName(m_spellInput->currentData().toString())
                    .value_or(emu::SpellInputPolicy::Compatible));
    });
    modes->addWidget(m_spellInput);
    column.addLayout(modes);

    auto* stock = new QHBoxLayout;
    stock->addWidget(new QLabel(tr("Stock UI"), this));
    auto* source = new QComboBox(this);
    source->setObjectName(QStringLiteral("emuStockUi"));
    source->addItem(tr("Automatic"), QStringLiteral("auto"));
    source->addItem(tr("Installed client"), QStringLiteral("client"));
    source->addItem(tr("Widget map"), QStringLiteral("map"));
    source->setToolTip(tr("Choose the source of the stock interface for the next run"));
    const auto saved = QSettings().value(QStringLiteral("emu/stockUi"), QStringLiteral("auto"));
    source->setCurrentIndex(std::max(0, source->findData(saved)));
    connect(source, &QComboBox::currentIndexChanged, this, [source](int) {
        QSettings().setValue(QStringLiteral("emu/stockUi"), source->currentData());
    });
    stock->addWidget(source);
    const auto addWindow = [this, stock](const QString& label, const char* bind) {
        auto* button = new QPushButton(label, this);
        button->setEnabled(false);
        stock->addWidget(button);
        connect(this, &EmulatorPanel::stockWindowsAvailable, button, &QPushButton::setEnabled);
        connect(button, &QPushButton::clicked, this, [this, bind] {
            auto* run = m_session == nullptr ? nullptr : m_session->inputRuntime();
            if (run != nullptr && !run->pressBind(bind))
                QToolTip::showText(QCursor::pos(), tr("This window is unavailable in the current world"), this);
            else if (m_session != nullptr)
                emit m_session->advanced(0);
        });
    };
    addWindow(tr("Bag"), "ToggleBag");
    addWindow(tr("Deposit"), "ToggleDeposit");
    column.addLayout(stock);
}

QTabWidget* EmulatorPanel::buildTabsWithReactions(QVBoxLayout& column) {
    // Every reaction the running graph declares, so an addon can be exercised
    // without hunting for the pixel that triggers it -- and so reactions with
    // no cursor at all (key binds) are reachable in the first place.
    m_reactions->setColumnCount(3);
    m_reactions->setHeaderLabels({tr("Widget"), tr("Input"), tr("Reaction")});
    m_reactions->setRootIsDecorated(false);
    m_reactions->setAlternatingRowColors(true);
    m_reactions->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_reactions->setToolTip(tr("Double-click a row to send that reaction"));
    connect(m_reactions, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem*, int) { invokeSelectedReaction(); });
    // Two tabs, because the dock is already tall and the two lists answer two
    // questions asked at different moments: what this addon reacts to, and what
    // it cost. Stacked, the second one would be below the fold on any dock a
    // person actually keeps open.
    auto* tabs = new QTabWidget(this);
    tabs->setObjectName(QStringLiteral("emuTabs"));
    auto* reactionsTab = new QWidget(tabs);
    auto* reactionsColumn = new QVBoxLayout(reactionsTab);
    reactionsColumn->setContentsMargins(0, 0, 0, 0);
    reactionsColumn->addWidget(m_reactions, 1);
    m_rows->spellCheck = new QLabel(reactionsTab);
    m_rows->spellCheck->setWordWrap(true);
    m_rows->spellCheck->hide();
    reactionsColumn->addWidget(m_rows->spellCheck);

    auto* invokeRow = new QHBoxLayout;
    auto* invoke = new QPushButton(tr("Send Reaction"), this);
    connect(invoke, &QPushButton::clicked, this, &EmulatorPanel::invokeSelectedReaction);
    invokeRow->addWidget(invoke);
    // One pass over the whole list. A run that only ticks proves the addon
    // starts; its handlers are most of what it is, and until this button
    // nothing but a human with a mouse ever called one.
    auto* exercise = new QPushButton(tr("Exercise All"), this);
    exercise->setToolTip(tr("Send every declared reaction once, a frame apart"));
    connect(exercise, &QPushButton::clicked, this, &EmulatorPanel::exerciseAllReactions);
    invokeRow->addWidget(exercise);
    invokeRow->addStretch();
    reactionsColumn->addLayout(invokeRow);
    tabs->addTab(reactionsTab, tr("Reactions"));
    column.addWidget(tabs, 1);
    return tabs;
}

void EmulatorPanel::buildEventRow(QVBoxLayout& column) {
    auto* eventRow = new QHBoxLayout;
    eventRow->addWidget(new QLabel(tr("Event:"), this));
    m_eventName->setObjectName(QStringLiteral("emuEventName")); // the AOUI_EMUEVENT hook
    m_eventName->setPlaceholderText(QStringLiteral("EVENT_AVATAR_CLIENT_ZONE_CHANGED"));
    m_eventName->setToolTip(
        tr("An event name — start typing any part of it (\"zone\", \"buff\") for the list"));
    // The documented events, offered as you type. Substring matching: they all
    // start with EVENT_, so the part worth typing is in the middle.
    auto* eventCompleter = makeEventCompleter(m_eventName);
    m_eventName->setCompleter(eventCompleter);
    // What the highlighted name means, beside the list. The docs are already in
    // the binary for the API Help dock; this is the same card's first sentence.
    connect(eventCompleter, qOverload<const QString&>(&QCompleter::highlighted), this,
            [eventCompleter](const QString& name) {
                const QString brief = eventBrief(name);
                QAbstractItemView* const popup = eventCompleter->popup();
                if (brief.isEmpty() || popup == nullptr || !popup->isVisible())
                    return;
                QToolTip::showText(popup->mapToGlobal(QPoint(popup->width() + 2, 0)), brief,
                                   popup);
            });
    connect(m_eventName, &QLineEdit::returnPressed, this, &EmulatorPanel::sendEvent);
    eventRow->addWidget(m_eventName, 1);
    auto* send = new QPushButton(tr("Send"), this);
    connect(send, &QPushButton::clicked, this, &EmulatorPanel::sendEvent);
    eventRow->addWidget(send);
    column.addLayout(eventRow);
}

void EmulatorPanel::buildChatRow(QVBoxLayout& column) {
    // The client's chat box. Not the Event row with a different label: a line
    // sent here is what the PLAYER typed, and the client decides what it is --
    // a slash command it does not know is how an addon gets a command of its
    // own (/mui, /mdm), and that is the event this row exists to produce.
    auto* chatRow = new QHBoxLayout;
    chatRow->addWidget(new QLabel(tr("Chat:"), this));
    m_chatLine->setObjectName(QStringLiteral("emuChatLine"));
    m_chatLine->setPlaceholderText(QStringLiteral("/mui"));
    m_chatLine->setToolTip(tr("A line the player sends from the chat box. A slash command the "
                              "client does not know reaches every addon as "
                              "EVENT_UNKNOWN_SLASH_COMMAND"));
    connect(m_chatLine, &QLineEdit::returnPressed, this, &EmulatorPanel::sendChatLine);
    chatRow->addWidget(m_chatLine, 1);
    auto* say = new QPushButton(tr("Send"), this);
    say->setObjectName(QStringLiteral("emuChatSend"));
    connect(say, &QPushButton::clicked, this, &EmulatorPanel::sendChatLine);
    chatRow->addWidget(say);
    column.addLayout(chatRow);
}

void EmulatorPanel::buildJournalRow(QVBoxLayout& column) {
    // The journal. Every run has written one all along -- it is what --replay
    // reads -- and until now the editor was the one place that could neither
    // keep one nor play one back.
    auto* journalRow = new QHBoxLayout;
    journalRow->addWidget(new QLabel(tr("Journal:"), this));
    auto* saveJournal = new QPushButton(tr("Save…"), this);
    saveJournal->setObjectName(QStringLiteral("emuSaveJournal"));
    saveJournal->setToolTip(tr("Write down everything done to this run — steps, clicks, the "
                               "wheel, reactions, world knobs, the fight — so it can be played "
                               "again, here or with --replay"));
    connect(saveJournal, &QPushButton::clicked, this, &EmulatorPanel::saveJournal);
    journalRow->addWidget(saveJournal);
    auto* replay = new QPushButton(tr("Replay…"), this);
    replay->setObjectName(QStringLiteral("emuReplayJournal"));
    replay->setToolTip(tr("Start the addon again and do it all over, then hold still at the end "
                          "of it. The fixture and the fight travel inside the journal, so the "
                          "run is the same one"));
    connect(replay, &QPushButton::clicked, this, &EmulatorPanel::replayJournal);
    journalRow->addWidget(replay);
    journalRow->addStretch(1);
    column.addLayout(journalRow);
}

void EmulatorPanel::buildReportTab(QTabWidget& tabs) {
    // What the run amounted to. The same report --json prints, which until now
    // the editor could not show at all: the numbers existed only on stdout.
    auto* reportTab = new QWidget(&tabs);
    auto* reportColumn = new QVBoxLayout(reportTab);
    reportColumn->setContentsMargins(0, 0, 0, 0);
    auto* reportRow = new QHBoxLayout;
    auto* refreshReport = new QPushButton(tr("Refresh"), this);
    refreshReport->setObjectName(QStringLiteral("emuRefreshReport"));
    refreshReport->setToolTip(tr("Re-read what the run amounts to right now"));
    connect(refreshReport, &QPushButton::clicked, this, &EmulatorPanel::refreshReport);
    reportRow->addWidget(refreshReport);
    reportRow->addWidget(m_reportSummary, 1);
    reportColumn->addLayout(reportRow);
    m_report->setObjectName(QStringLiteral("emuReport"));
    m_report->setUniformRowHeights(true);
    m_report->setColumnCount(2);
    m_report->setHeaderLabels({tr("What"), tr("Answer")});
    m_report->setToolTip(tr("The run as data: what it loaded, what raised, what it could not "
                            "answer, and how much of the addon is on screen"));
    reportColumn->addWidget(m_report, 1);
    tabs.addTab(reportTab, tr("Report"));
}

void EmulatorPanel::buildCrossingsTab(QTabWidget& tabs) {
    // What crossed between the addons. Its own tab because it is the one thing
    // a set can show that a single run cannot have at all: an event leaving one
    // addon and arriving at another is the whole reason to run them together.
    auto* crossingsTab = new QWidget(&tabs);
    auto* crossingsColumn = new QVBoxLayout(crossingsTab);
    crossingsColumn->setContentsMargins(0, 0, 0, 0);
    m_crossings->setObjectName(QStringLiteral("emuCrossings"));
    m_crossings->setUniformRowHeights(true);
    m_crossings->setColumnCount(5);
    m_crossings->setHeaderLabels(
        {tr("Event"), tr("From"), tr("To"), tr("Times"), tr("Last payload")});
    m_crossings->setToolTip(tr("Events one addon sent and another received. Empty with a "
                               "single addon running: there is nobody to cross to"));
    crossingsColumn->addWidget(m_crossings, 1);
    tabs.addTab(crossingsTab, tr("Crossings"));
}

void EmulatorPanel::saveJournal() {
    if (m_session == nullptr)
        return;
    const QByteArray journal = m_session->journalText();
    if (journal.isEmpty()) {
        m_session->note(tr("nothing to write down: no run is going"));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Journal"),
                                                      QStringLiteral("run.journal"),
                                                      tr("Journals (*.journal);;All files (*)"));
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(journal) != journal.size()
        || !file.commit()) {
        m_session->note(tr("cannot write %1").arg(path));
        return;
    }
    m_session->note(tr("journal written: %1").arg(path));
}

void EmulatorPanel::replayJournal() {
    if (m_session == nullptr || m_session->busy())
        return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Replay Journal"), QString(),
                                                      tr("Journals (*.journal);;All files (*)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_session->note(tr("cannot read %1").arg(path));
        return;
    }
    // The window owns the document, and a replay starts the addon again -- so
    // this asks for it rather than reaching for it, the same way a profile row
    // asks for a script to be opened.
    emit replayRequested(file.readAll());
}

void EmulatorPanel::refreshReport() {
    if (m_report == nullptr)
        return;
    m_report->clear();
    const emu::AddonRuntime* const runtime =
        m_session != nullptr ? m_session->runtime() : nullptr;
    if (runtime == nullptr) {
        m_reportSummary->setText(tr("nothing is running"));
        return;
    }
    const emu::RunReport report = emu::collectReport(*runtime, m_session->loadReport());
    const auto row = [this](const QString& what, const QString& answer) {
        auto* item = new QTreeWidgetItem(m_report);
        item->setText(0, what);
        item->setText(1, answer);
        return item;
    };
    const auto list = [&row](const QString& what, const std::vector<QString>& names) {
        QTreeWidgetItem* const head = row(what, QString::number(names.size()));
        for (const QString& name : names) {
            auto* child = new QTreeWidgetItem(head);
            child->setText(0, name);
        }
        return head;
    };
    row(tr("Lua encoding"), tr("%1 (requested %2)")
                                .arg(emu::encodingName(report.luaMode.effective),
                                     emu::encodingName(report.luaMode.requested)));
    row(tr("Spell input"), emu::spellPolicyName(report.spellInputPolicy));
    if (!report.mixedEncodingFiles.isEmpty())
        row(tr("Possible mixed encodings"), report.mixedEncodingFiles.join(QStringLiteral(", ")));
    row(tr("Scripts run"), QString::number(report.scriptsRun));
    if (report.scriptsMissing > 0)
        row(tr("Scripts declared but missing"), QString::number(report.scriptsMissing));
    // Folded, like the CLI's: eighty repetitions of one error are one finding
    // with a number beside it, not eighty rows to scroll past.
    for (const auto& [what, errors] :
         std::initializer_list<std::pair<QString, const std::vector<emu::FoldedError>&>>{
             {tr("Load errors"), report.loadErrors}, {tr("Handler errors"), report.handlerErrors}}) {
        QTreeWidgetItem* const head = row(what, QString::number(errors.size()));
        for (const emu::FoldedError& folded : errors) {
            auto* child = new QTreeWidgetItem(head);
            child->setText(0, QString::fromStdString(folded.error.chunk)
                                  + (folded.error.line > 0
                                         ? QStringLiteral(":%1").arg(folded.error.line)
                                         : QString()));
            child->setText(1, folded.count > 1
                                  ? tr("%1  (raised %2 times)")
                                        .arg(folded.error.message)
                                        .arg(folded.count)
                                  : folded.error.message);
        }
    }
    list(tr("Not implemented by the emulator"), report.unimplemented);
    list(tr("Answered with a stand-in"), report.standIns);
    list(tr("The client's own interface, from the map of it"), report.stockForms);
    list(tr("Handlers on events no documentation names"), report.undocumentedEvents);
    row(tr("Texture ids with no picture behind them"),
        QString::number(report.texturesWithoutPicture));
    row(tr("Widgets on screen"),
        tr("%1 of %2").arg(report.widgetsShown).arg(report.widgetsInGraph));
    row(tr("Widgets written into / values written"),
        QStringLiteral("%1 / %2").arg(report.widgetsWritten).arg(report.valuesWritten));
    row(tr("Drag-and-drop registrations"), QString::number(report.dndRegistrations));
    row(tr("Personal-event claims"), QString::number(report.personalClaims));
    if (!report.scenario.isEmpty())
        row(tr("Fight"), tr("%1 — %2 of %3 step(s) played")
                             .arg(report.scenario)
                             .arg(report.scenarioDone)
                             .arg(report.scenarioSteps));
    m_report->expandAll();
    m_report->resizeColumnToContents(0);
    m_reportSummary->setText(
        tr("%1 s of virtual time")
            .arg(static_cast<double>(report.virtualMs) / EmulatorSession::kSecondMs, 0, 'f', 1));
}

void EmulatorPanel::setActions(const std::vector<QAction*>& actions) {
    m_toolBar->clear();
    for (QAction* const action : actions)
        m_toolBar->addAction(action);
}

void EmulatorPanel::setSession(EmulatorSession* session) {
    m_session = session;
    resetLiveTree();
    if (m_session == nullptr)
        return;
    // Adopted, not imposed. The session may already carry what somebody chose
    // in an earlier editor session (the window restores it), and a dock that
    // wrote its own defaults over that would silently undo the restore.
    refreshSettings();
    refreshMembers();
    connect(m_session, &EmulatorSession::stateChanged, this,
            [this](EmulatorSession::State) {
                // The rows point into whichever graph is current: the run's
                // while it lasts, the document's once it ends.
                refreshReactions();
                refreshWorld();
                // On every transition, so the table is there to read the moment
                // a run is paused or stopped -- which is when it is read.
                refreshProfile();
                refreshBreakpoints();
                updateClock();
                // Who is in the run, and what has crossed between them.
                refreshMembers();
                refreshCrossings();
                refreshWindowChoice();
            });
    connect(m_session, &EmulatorSession::shownMemberChanged, this, &EmulatorPanel::resetLiveTree);
    connect(m_session, &EmulatorSession::stateChanged, this, &EmulatorPanel::resetLiveTree);
    connect(m_session, &EmulatorSession::screenResized, this, &EmulatorPanel::refreshWindowChoice);
    connect(m_session, &EmulatorSession::startWindowChanged, this,
            &EmulatorPanel::refreshWindowChoice);
    // The panel adopts the session's settings rather than imposing its own: a
    // headless hook may have armed profiling before the dock ever appeared.
    refreshProfile();
    refreshBreakpoints();
    connect(m_session, &EmulatorSession::stateChanged, this, [this] {
        const auto* run = m_session->active() ? m_session->inputRuntime() : nullptr;
        emit stockWindowsAvailable(run != nullptr && run->hasClientHud());
        refreshRuntimeModes();
        if (!m_session->active()) {
            m_report->clear();
            m_reportSummary->clear();
        }
    });
    connect(m_session, &EmulatorSession::shownMemberChanged, this, [this] {
        m_report->clear();
        m_reportSummary->clear();
    });
    connect(m_session, &EmulatorSession::stoppedAt, this, &EmulatorPanel::showStop);
    connect(m_session, &EmulatorSession::resumedRun, this, &EmulatorPanel::clearStop);
    // The box follows the switch: the saved setting, an agent's run_start and a
    // documentation shot all turn it without touching this dock.
    m_debugRun->setChecked(m_session->debugging() == EmulatorSession::Debugging::On);
    connect(m_session, &EmulatorSession::debuggingChanged, this,
            [this](EmulatorSession::Debugging debugging) {
                m_debugRun->setChecked(debugging == EmulatorSession::Debugging::On);
            });
    // The person's side of the traffic, wherever the command was given.
    connect(m_session, &EmulatorSession::commandIssued, this, &EmulatorPanel::noteCommand);
    connect(m_session, &EmulatorSession::advanced, this, [this](std::int64_t) {
        updateClock();
        refreshCrossings();
        // A held hover can end without the dock doing anything -- the cursor
        // moving over the canvas takes it -- so the label follows the run.
        refreshReactionHolds();
    });
}

// The knobs, read off the session. Called when the dock meets a session and
// again after the window has restored what an earlier session left -- which is
// the only moment the two can disagree, because every other change comes FROM
// one of these widgets.
void EmulatorPanel::refreshRuntimeModes() {
    // Stop is announced before the session releases its last runtime. The
    // selected peer has its own settings, editable in its own project.
    const auto* shown = m_session->active() ? m_session->runtime() : nullptr;
    const bool peer = shown != nullptr && m_session->shownMember() != 0;
    const auto selected =
        peer ? shown->journal().header().luaMode.requested : m_session->luaEncoding();
    const QSignalBlocker encodingGuard(m_luaEncoding);
    const QSignalBlocker policyGuard(m_spellInput);
    m_luaEncoding->setEnabled(!peer);
    m_luaEncoding->setCurrentIndex(m_luaEncoding->findData(emu::encodingName(selected)));
    m_spellInput->setCurrentIndex(
        m_spellInput->findData(emu::spellPolicyName(m_session->spellInputPolicy())));
    if (shown == nullptr || !shown->journal().header().luaMode.effective) {
        m_runtimeMode->clear();
        return;
    }
    const auto& mode = shown->journal().header().luaMode;
    const QString label = mode.effective == io::LuaEncoding::Cp1251 ? QStringLiteral("CP1251")
                                                                    : QStringLiteral("UTF-8");
    m_runtimeMode->setText(mode.requested ? tr("%1 (manual)").arg(label)
                                          : tr("%1 (auto)").arg(label));
}

void EmulatorPanel::refreshSettings() {
    if (m_session == nullptr)
        return;
    refreshRuntimeModes();
    const bool wasUpdating = m_updatingWorld;
    m_updatingWorld = true; // these are answers, not new choices
    m_speed->setValue(m_session->speed());
    m_clipLikeGame->setChecked(m_session->clipFidelity() ==
                               EmulatorSession::ClipFidelity::AsTheGameDoes);
    m_showHidden->setChecked(m_session->visibilityFidelity() ==
                             EmulatorSession::VisibilityFidelity::ShowEverything);
    const int fixtureAt = m_fixture->findData(m_session->fixturePath());
    if (fixtureAt >= 0)
        m_fixture->setCurrentIndex(fixtureAt);
    m_updatingWorld = wasUpdating;
    // The session says nothing when the value is the one it already has, so
    // answering it here cannot come back as a new choice.
    m_debugRun->setChecked(m_session->debugging() == EmulatorSession::Debugging::On);
    refreshProfile();
    refreshWindowChoice();
}

void EmulatorPanel::clearReactions() {
    m_reactions->clear();
    m_rows->declared.clear();
}

void EmulatorPanel::refreshReactions() {
    clearReactions();
    emu::AddonRuntime* const runtime =
        m_session != nullptr && m_session->active() ? m_session->runtime() : nullptr;
    if (runtime != nullptr)
        m_rows->declared = runtime->declaredReactions();
    else if (m_documentRoot != nullptr)
        m_rows->declared = emu::declaredReactions(*m_documentRoot);
    // The row's index is what the item carries back in kReactionIndexRole, so
    // it comes out of the walk rather than being counted alongside it.
    for (const auto& [i, reaction] : std::views::enumerate(m_rows->declared)) {
        auto* const item = new QTreeWidgetItem(m_reactions);
        const QString owner = reaction.widget != nullptr && !reaction.widget->Name.empty()
                                  ? QString::fromStdString(reaction.widget->Name)
                                  : tr("(unnamed)");
        item->setText(0, owner);
        item->setText(1, inputLabel(reaction));
        item->setText(2, QString::fromStdString(reaction.name));
        item->setData(0, kReactionIndexRole, static_cast<int>(i));
        // Rows are live only while something can receive them: with no run, or
        // when nothing subscribed to that reaction, sending it would do
        // nothing -- which would otherwise look like a broken emulator.
        if (runtime == nullptr) {
            item->setDisabled(true);
            item->setToolTip(2, tr("Run the addon to send reactions"));
        } else if (!runtime->hasReactionHandlers(reaction.name)) {
            item->setDisabled(true);
            item->setToolTip(2, tr("No script is listening to this reaction"));
        }
    }
    refreshReactionHolds();
}

void EmulatorPanel::setDocumentRoot(const model::Widget* root) {
    m_documentRoot = root;
    if (m_session == nullptr || !m_session->active())
        refreshReactions();
}

void EmulatorPanel::invokeSelectedReaction() {
    const QTreeWidgetItem* const item = m_reactions->currentItem();
    emu::AddonRuntime* const runtime =
        m_session != nullptr && m_session->active() ? m_session->inputRuntime() : nullptr;
    if (item == nullptr || item->isDisabled() || runtime == nullptr)
        return;
    const int index = item->data(0, kReactionIndexRole).toInt();
    if (index < 0 || std::cmp_greater_equal(index, m_rows->declared.size()))
        return;
    // A debugger stop inside the handler rebuilds the list on stateChanged.
    // Keep the command and reaction names alive across that nested event loop.
    const emu::DeclaredReaction reaction = m_rows->declared.at(static_cast<std::size_t>(index));
    if (reaction.trigger == emu::ReactionTrigger::Bind) {
        // The journal needs the command, not the derived button reaction.
        if (runtime->pressBind(reaction.bindName))
            emit m_session->advanced(m_session->nowMs());
        return;
    }
    // A hover is a pair, so the list holds it rather than sending half of one:
    // the first ask puts the cursor "on" the widget and the tooltip appears,
    // the next takes it off again. Everything else is a single notification.
    if (reaction.trigger == emu::ReactionTrigger::Pointing) {
        static_cast<void>(runtime->togglePointing(reaction));
        refreshReactionHolds();
        return;
    }
    runtime->sendReaction(reaction, emu::ReactionParams{});
    refreshReactionHolds();
}

void EmulatorPanel::refreshReactionHolds() {
    emu::AddonRuntime* const runtime =
        m_session != nullptr && m_session->active() ? m_session->runtime() : nullptr;
    const auto check = runtime != nullptr ? runtime->vm().lastSpellInput() : std::nullopt;
    if (check)
        m_rows->spellCheck->setText(spellCheckLabel(*check));
    m_rows->spellCheck->setVisible(check.has_value());
    for (int i = 0; i < m_reactions->topLevelItemCount(); ++i) {
        QTreeWidgetItem* const item = m_reactions->topLevelItem(i);
        const int index = item->data(0, kReactionIndexRole).toInt();
        if (index < 0 || std::cmp_greater_equal(index, m_rows->declared.size()))
            continue;
        // `index` was just range-checked against the same list.
        const emu::DeclaredReaction& reaction =
            std::span{m_rows->declared}.subspan(static_cast<std::size_t>(index)).front();
        if (reaction.delivery == emu::BindDelivery::PushButton && runtime != nullptr &&
            reaction.widget != nullptr) {
            const auto& registry = runtime->binding().registry();
            const auto& widget = *reaction.widget;
            const std::string name{
                emu::reactionFor(widget, emu::ReactionTrigger::Click, registry.variantOf(widget))};
            const bool available =
                registry.alive(widget) && !name.empty() && runtime->hasReactionHandlers(name);
            item->setText(2, QString::fromStdString(name));
            item->setDisabled(!available);
            item->setToolTip(2, available ? QString() : tr("No active button reaction"));
            continue;
        }
        if (reaction.trigger != emu::ReactionTrigger::Pointing)
            continue;
        // Read back from the run rather than remembering here: the cursor can
        // take a held hover away at any moment, and a second copy of the answer
        // would start lying the first time it did.
        const bool holding = runtime != nullptr && reaction.widget != nullptr &&
                             runtime->isPointingHeld(*reaction.widget);
        const QString label = holding ? tr("hover — holding") : triggerLabel(reaction.trigger);
        if (item->text(1) != label)
            item->setText(1, label);
    }
}

void EmulatorPanel::exerciseAllReactions() {
    if (m_session != nullptr)
        m_session->exerciseAll();
}

void EmulatorPanel::focusChatLine() {
    m_chatLine->setFocus(Qt::ShortcutFocusReason);
}

void EmulatorPanel::refreshCrossings() {
    if (m_session == nullptr || !m_session->isSet()) {
        m_crossings->clear();
        return;
    }
    const auto crossings = m_session->crossings();
    if (std::cmp_less(crossings.size(), m_crossings->topLevelItemCount()))
        m_crossings->clear();
    int index = 0;
    for (const auto& crossing : crossings) {
        auto* row = m_crossings->topLevelItem(index++);
        if (!row)
            row = new QTreeWidgetItem(m_crossings);
        row->setText(0, crossing.event);
        row->setText(1, crossing.from);
        row->setText(2, crossing.to);
        row->setText(3, QString::number(crossing.times));
        if (row->text(4) != crossing.latest) {
            row->setText(4, crossing.latest);
            row->setToolTip(4, Qt::convertFromPlainText(crossing.latest));
        }
    }
}

void EmulatorPanel::sendEvent() {
    emu::AddonRuntime* const runtime = m_session != nullptr ? m_session->inputRuntime() : nullptr;
    const QString name = m_eventName->text().trimmed();
    if (runtime == nullptr || name.isEmpty())
        return;
    // Undocumented names are sent all the same -- an addon's own SCRIPT_* event
    // is not in any doc -- but a typo used to be perfectly silent: the bus
    // fires, nobody is subscribed, and nothing distinguishes that from an event
    // the addon simply ignores. Say which of the two it was.
    // (A live runtime means a live session; the null case returned above.)
    if (!isKnownEventName(name))
        m_session->note(tr("No event named “%1” is documented — sending it anyway.").arg(name));
    runtime->fireEvent(name.toStdString());
}

void EmulatorPanel::sendChatLine() {
    const QString line = m_chatLine->text();
    if (m_session == nullptr || !m_session->active() || line.trimmed().isEmpty())
        return;
    m_chatLine->clear();
    m_session->sendChatLine(line);
}

void EmulatorPanel::updateClock() {
    refreshDnd(); // the drag moves with the run, not with the world's knobs
    const bool active = m_session != nullptr && m_session->active();
    const double seconds =
        active ? static_cast<double>(m_session->nowMs()) / 1000.0 : 0.0;
    m_clock->setText(active ? tr("Virtual time: %1 s").arg(seconds, 0, 'f', 2)
                            : tr("Not running"));

    // How far into the fight, and how much of it is left to happen. A person
    // watching a boss mod wants to know whether the cast they are waiting for
    // has already been and gone.
    const emu::AddonRuntime* const runtime = active ? m_session->runtime() : nullptr;
    const emu::CombatDirector* const fight = runtime != nullptr ? runtime->combat() : nullptr;
    if (fight == nullptr || fight->script().steps.empty()) {
        m_fightPosition->clear();
        return;
    }
    m_fightPosition->setText(
        tr("%1 / %2 steps, %3 s")
            .arg(fight->done())
            .arg(fight->script().steps.size())
            .arg(static_cast<double>(fight->positionMs(m_session->nowMs())) / 1000.0, 0, 'f', 1));
}

} // namespace aoui::app
