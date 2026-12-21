#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/BreakpointDialog.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/LuaHighlighter.h"
#include "app/OutputPane.h"
#include "app/emulator_panel_detail.h"
#include "app/issue.h"
#include "app/value_format.h"
#include "emu/debug_report.h" // breakKindLabel: the tooltip's "kind" row
#include "emu/debugger.h"
#include "emu/lua_vm.h"
#include "emu/report_labels.h"
#include "io/lua_text.h"

// EmulatorPanel, the Debugger tab: the stop, the stack and its variables, the
// watches and the breakpoint list.

namespace aoui::app {
namespace {

// The breakpoint table's columns, by name: two of them are edited in place.
constexpr int kBreakOnColumn = 0;
constexpr int kBreakWhereColumn = 1;
constexpr int kBreakConditionColumn = 2;
constexpr int kBreakSkipColumn = 3;
constexpr int kBreakHitsColumn = 4;
constexpr int kBreakNoteColumn = 5;
// The stack's columns.
constexpr int kStackLevelColumn = 0;
constexpr int kStackFunctionColumn = 1;
constexpr int kStackFileColumn = 2;
constexpr int kStackLineColumn = 3;
// The read-only viewer "Open All in a Window" makes.
constexpr int kViewerWidth = 520;
constexpr int kViewerHeight = 400;

// A value the debugger read out of the run, as text a person can read.
//
// Lua strings are byte strings and a .lua source is loaded UNTRANSCODED (see
// emu/script_loader.h), so a literal written in the Russian client arrives here
// as cp1251. Decoded by the same "decode once" rule the script editor and the
// global search share, rather than by assuming UTF-8 and showing mojibake.
[[nodiscard]] QString readable(const std::string& value) {
    return io::decodeLuaBytes(
               QByteArrayView(value.data(), static_cast<qsizetype>(value.size())))
        .text;
}

} // namespace

void EmulatorPanel::buildDebuggerTab(QTabWidget& tabs) {
    // --- the debugger ------------------------------------------------------
    auto* debugTab = new QWidget(&tabs);
    auto* debugColumn = new QVBoxLayout(debugTab);
    debugColumn->setContentsMargins(0, 0, 0, 0);

    buildDebugTransport(*debugColumn);
    buildDebugStackAndVars(*debugColumn);
    buildDebugWatches(*debugColumn);
    buildDebugBreakpoints(*debugColumn);
    tabs.addTab(debugTab, tr("Debugger"));
}

void EmulatorPanel::buildDebugTransport(QVBoxLayout& debugColumn) {
    auto* debugRow = new QHBoxLayout;
    m_debugRun = new QCheckBox(tr("Debug the run"), this);
    m_debugRun->setObjectName(QStringLiteral("emuDebugRun"));
    m_debugRun->setToolTip(
        tr("Stop the addon at breakpoints. Takes effect on the next Run: a breakpoint in a "
           "script's top-level code has to be armed before that script runs"));
    connect(m_debugRun, &QCheckBox::toggled, this, [this](bool on) {
        if (m_session != nullptr)
            m_session->setDebugging(on ? EmulatorSession::Debugging::On
                                       : EmulatorSession::Debugging::Off);
    });
    debugRow->addWidget(m_debugRun);
    m_continue = new QPushButton(tr("Continue"), this);
    m_stepInto = new QPushButton(tr("Step In"), this);
    m_stepOver = new QPushButton(tr("Step Over"), this);
    m_stepOut = new QPushButton(tr("Step Out"), this);
    const auto answer = [this](emu::DebugCommand command) {
        if (m_session != nullptr)
            m_session->resumeWith(command);
    };
    connect(m_continue, &QPushButton::clicked, this,
            [answer] { answer(emu::DebugCommand::Continue); });
    connect(m_stepInto, &QPushButton::clicked, this,
            [answer] { answer(emu::DebugCommand::StepInto); });
    connect(m_stepOver, &QPushButton::clicked, this,
            [answer] { answer(emu::DebugCommand::StepOver); });
    connect(m_stepOut, &QPushButton::clicked, this,
            [answer] { answer(emu::DebugCommand::StepOut); });
    for (QPushButton* const button : {m_continue, m_stepInto, m_stepOver, m_stepOut}) {
        button->setEnabled(false); // nothing to answer until the run stops
        debugRow->addWidget(button);
    }
    debugRow->addStretch(1);
    debugColumn.addLayout(debugRow);

    m_debugWhere->setText(tr("not stopped"));
    debugColumn.addWidget(m_debugWhere);
}

void EmulatorPanel::buildDebugStackAndVars(QVBoxLayout& debugColumn) {
    auto* debugSplit = new QHBoxLayout;
    m_stack->setObjectName(QStringLiteral("emuStack"));
    m_stack->setRootIsDecorated(false);
    m_stack->setUniformRowHeights(true);
    m_stack->setColumnCount(4);
    m_stack->setHeaderLabels({tr("Level"), tr("Function"), tr("File"), tr("Line")});
    m_stack->setToolTip(tr("Where the run is stopped, innermost first. Click a frame to see what "
                           "it holds; double-click to open it in the script editor. Frames of "
                           "the emulator's own C functions fold into one row"));
    m_stack->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_stack, &QTreeWidget::customContextMenuRequested, this, &EmulatorPanel::showStackMenu);
    connect(m_stack, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* item, QTreeWidgetItem*) {
                if (item == nullptr)
                    return;
                const int frame = item->data(0, kFrameIndexRole).toInt();
                showFrame(frame);
                // A console line and the watches are asked in the frame being
                // looked at, so both follow the selection.
                if (m_session != nullptr)
                    m_session->setInspectedFrame(frame);
                if (m_stopped != nullptr && frame != m_watchedFrame)
                    refreshWatches();
            });
    connect(m_stack, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        if (item == nullptr)
            return;
        const QString path = item->data(0, kProfilePathRole).toString();
        if (!path.isEmpty())
            emit openScriptRequested(path, item->data(0, kProfileLineRole).toInt());
    });
    debugSplit->addWidget(m_stack, 1);

    m_vars->setObjectName(QStringLiteral("emuVars"));
    m_vars->setUniformRowHeights(true);
    m_vars->setColumnCount(3);
    m_vars->setHeaderLabels({tr("Name"), tr("Type"), tr("Value")});
    m_vars->setToolTip(tr("The frame's locals, its arguments and the values it captured. "
                          "A table opens on the arrow, one level at a time; the right-click "
                          "menu copies values and switches how numbers and strings read"));
    connect(m_vars, &QTreeWidget::itemExpanded, this, &EmulatorPanel::expandVariable);
    m_vars->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_vars, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& where) { showVariableMenu(m_vars, where); });
    debugSplit->addWidget(m_vars, 2);
    debugColumn.addLayout(debugSplit, 1);
}

void EmulatorPanel::buildDebugWatches(QVBoxLayout& debugColumn) {
    auto* watchRow = new QHBoxLayout;
    watchRow->addWidget(new QLabel(tr("Watch:"), this));
    m_watchInput->setObjectName(QStringLiteral("emuWatch"));
    m_watchInput->setPlaceholderText(tr("a Lua expression, evaluated in the stopped frame"));
    connect(m_watchInput, &QLineEdit::returnPressed, this, &EmulatorPanel::addWatch);
    watchRow->addWidget(m_watchInput, 1);
    auto* addWatchButton = new QPushButton(tr("Add"), this);
    connect(addWatchButton, &QPushButton::clicked, this, &EmulatorPanel::addWatch);
    watchRow->addWidget(addWatchButton);
    auto* clearWatches = new QPushButton(tr("Clear"), this);
    connect(clearWatches, &QPushButton::clicked, this, [this] {
        m_watchList.clear();
        refreshWatches();
    });
    watchRow->addWidget(clearWatches);
    debugColumn.addLayout(watchRow);

    // Decorated, unlike the lists above it: a watch that answers with a table
    // opens the same way the variables do, through the same handle.
    m_watches->setRootIsDecorated(true);
    m_watches->setUniformRowHeights(true);
    m_watches->setColumnCount(2);
    m_watches->setHeaderLabels({tr("Expression"), tr("Value")});
    connect(m_watches, &QTreeWidget::itemExpanded, this, &EmulatorPanel::expandVariable);
    m_watches->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_watches, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& where) { showVariableMenu(m_watches, where); });
    debugColumn.addWidget(m_watches);
}

void EmulatorPanel::buildDebugBreakpoints(QVBoxLayout& debugColumn) {
    auto* breakRow = new QHBoxLayout;
    breakRow->addWidget(new QLabel(tr("Breakpoints:"), this));
    breakRow->addStretch();
    auto* addBreak = new QPushButton(tr("Add…"), this);
    addBreak->setObjectName(QStringLiteral("emuAddBreak"));
    addBreak->setToolTip(tr("Arm a breakpoint of any kind: a line, a seam of the run, "
                            "a call to an API function, or any error"));
    connect(addBreak, &QPushButton::clicked, this, &EmulatorPanel::addBreakpoint);
    breakRow->addWidget(addBreak);
    auto* clearBreaks = new QPushButton(tr("Remove all"), this);
    clearBreaks->setObjectName(QStringLiteral("emuClearBreaks"));
    connect(clearBreaks, &QPushButton::clicked, this, &EmulatorPanel::removeAllBreakpoints);
    breakRow->addWidget(clearBreaks);
    debugColumn.addLayout(breakRow);

    m_breakpoints->setObjectName(QStringLiteral("emuBreakpoints"));
    m_breakpoints->setRootIsDecorated(false);
    m_breakpoints->setUniformRowHeights(true);
    m_breakpoints->setColumnCount(6);
    m_breakpoints->setHeaderLabels(
        {tr("On"), tr("Breakpoint"), tr("Condition"), tr("Skip"), tr("Hits"), tr("Note")});
    m_breakpoints->setToolTip(
        tr("Armed breakpoints. Untick one to keep it without letting it fire; edit the "
           "condition and the hits to skip in place, double-click the rest. A line "
           "breakpoint in a script that ships as stripped bytecode can never fire, and says "
           "so here rather than waiting silently"));
    m_breakpoints->setContextMenuPolicy(Qt::CustomContextMenu);
    // Only the two editable columns open an editor on double-click; the rest
    // of the row opens the dialog, as it always did.
    m_breakpoints->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(m_breakpoints, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int cell) {
                if (cell == kBreakConditionColumn || cell == kBreakSkipColumn)
                    m_breakpoints->editItem(item, cell);
                else
                    editBreakpoint(item);
            });
    connect(m_breakpoints, &QTreeWidget::itemChanged, this, &EmulatorPanel::breakpointCellChanged);
    connect(m_breakpoints, &QTreeWidget::customContextMenuRequested, this,
            &EmulatorPanel::showBreakpointMenu);
    debugColumn.addWidget(m_breakpoints);
}

void EmulatorPanel::showDebuggerTab() {
    auto* const tabs = findChild<QTabWidget*>(QStringLiteral("emuTabs"));
    if (tabs == nullptr)
        return;
    tabs->setCurrentWidget(m_stack->parentWidget());
    refreshBreakpoints();
}

void EmulatorPanel::showStop(const emu::StopEvent& stop) {
    // The frames are COPIED. The event is alive only while the run is stopped,
    // and this panel is repainted long after that.
    m_frames = stop.frames;
    m_stopped = stop.debugger;

    m_debugWhere->setText(
        m_frames.empty()
            ? tr("stopped: %1").arg(QString::fromStdString(stop.detail))
            : tr("stopped at %1:%2 — %3")
                  .arg(QString::fromStdString(m_frames.front().chunk))
                  .arg(m_frames.front().line)
                  .arg(QString::fromStdString(stop.detail)));

    m_stack->clear();
    for (int at = 0; std::cmp_less(at, m_frames.size()); ++at) {
        const emu::StackFrame& frame = m_frames.at(static_cast<std::size_t>(at));
        // A run of the emulator's own C frames folds into one row: they are
        // not the addon's, and a stack that is half host functions hides the
        // addon's frames among them. The row stands for the first of them.
        if (frame.what == "C") {
            int span = 1;
            while (
                std::cmp_less(at + span, m_frames.size()) &&
                m_frames.at(static_cast<std::size_t>(at) + static_cast<std::size_t>(span)).what ==
                    "C")
                ++span;
            auto* folded = new QTreeWidgetItem(m_stack);
            folded->setText(kStackLevelColumn, QString::number(at));
            folded->setText(kStackFunctionColumn, tr("<%n frame(s) of the emulator>", "", span));
            folded->setForeground(kStackFunctionColumn, palette().placeholderText());
            folded->setData(0, kFrameIndexRole, at);
            at += span - 1;
            continue;
        }
        auto* item = new QTreeWidgetItem(m_stack);
        const QString chunk = QString::fromStdString(frame.chunk);
        item->setText(kStackLevelColumn, QString::number(at));
        item->setText(kStackFunctionColumn,
                      frame.name.empty()
                          ? QStringLiteral("(%1)").arg(QString::fromStdString(frame.what))
                          : QString::fromStdString(frame.name));
        item->setText(kStackFileColumn,
                      QFileInfo(chunk).fileName().isEmpty() ? chunk : QFileInfo(chunk).fileName());
        item->setToolTip(kStackFileColumn, chunk);
        item->setText(kStackLineColumn, frame.line > 0 ? QString::number(frame.line) : QString());
        item->setData(0, kFrameIndexRole, at);
        // Only a frame that names a line is worth opening: a C frame has none,
        // and stripped bytecode answers zero.
        if (frame.line > 0) {
            item->setData(0, kProfilePathRole, chunk);
            item->setData(0, kProfileLineRole, frame.line);
        }
    }
    for (int column = 0; column < m_stack->columnCount(); ++column)
        m_stack->resizeColumnToContents(column);
    // The row a stop opens on is the innermost frame the author WROTE -- the
    // same one the editor opens. A stop on an API call or on an error raised
    // by the host has the emulator's own C frames on top, and those hold
    // nothing to look at, watch or ask a console line in.
    QTreeWidgetItem* opened = m_stack->topLevelItem(0);
    for (int row = 0; row < m_stack->topLevelItemCount(); ++row) {
        QTreeWidgetItem* const candidate = m_stack->topLevelItem(row);
        if (candidate->data(0, kProfileLineRole).isValid()) {
            opened = candidate;
            break;
        }
    }
    if (opened != nullptr) {
        // Named before the selection moves, so the selection does not ask the
        // watches and the end of this function ask them again.
        m_watchedFrame = opened->data(0, kFrameIndexRole).toInt();
        m_stack->setCurrentItem(opened);
    } else {
        showFrame(0);
    }

    refreshWatches();
    refreshBreakpoints();
    for (QPushButton* const button : {m_continue, m_stepInto, m_stepOver, m_stepOut})
        button->setEnabled(true);
    showDebuggerTab();
}

void EmulatorPanel::clearStop() {
    // Everything here points into a run that has moved on, so it all goes at
    // once -- the same discipline the reaction rows keep when a run ends.
    m_frames.clear();
    m_stopped = nullptr;
    m_stack->clear();
    m_vars->clear();
    m_debugWhere->setText(tr("not stopped"));
    for (QPushButton* const button : {m_continue, m_stepInto, m_stepOver, m_stepOut})
        button->setEnabled(false);
    refreshWatches();
    refreshBreakpoints();
}

QTreeWidgetItem* EmulatorPanel::addVariableRow(QTreeWidgetItem* parent, QTreeWidget* tree,
                                               const emu::Variable& value) {
    // A watch row lives in a two-column tree and a variable row in a three-
    // column one; the value therefore goes in the LAST column of whichever
    // tree this is, not in a fixed one.
    auto* row = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
    const QTreeWidget* const owner = row->treeWidget();
    const int columns = owner != nullptr ? owner->columnCount() : 3;
    row->setText(0, QString::fromStdString(value.name));
    if (columns > 2)
        row->setText(1, QString::fromStdString(value.type));
    row->setText(columns - 1, renderValue(value));
    // What the cell was rendered from, for a change of display format later.
    if (value.number)
        row->setData(0, kVarNumberRole, *value.number);
    row->setData(0, kVarBytesRole, QByteArray::fromStdString(value.bytes));
    row->setData(0, kVarTypeRole, QString::fromStdString(value.type));
    row->setData(0, kVarRawRole, QString::fromStdString(value.value));
    if (value.ref > 0) {
        constexpr int kMaxLevels = 16;
        int depth = 0;
        for (const auto* at = parent; at; at = at->parent()) {
            const bool cycle = at->data(0, kVarRefRole).toInt() == value.ref;
            if (cycle || ++depth >= kMaxLevels) {
                // Keep the marker when switching number or string formats.
                row->setData(0, kVarTypeRole, {});
                row->setText(columns - 1,
                             cycle ? tr("↩ %1 (cycle)").arg(at->text(0)) : tr("… (depth limit)"));
                return row;
            }
        }
        // An arrow without children: what is behind it is read on the click
        // that opens it, and not before.
        row->setData(0, kVarRefRole, value.ref);
        row->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    }
    return row;
}

void EmulatorPanel::expandVariable(QTreeWidgetItem* item) {
    if (item == nullptr)
        return;
    if (item->data(0, kVarFilledRole).toBool())
        return; // already read: a second read would mint handles for nothing
    const int ref = item->data(0, kVarRefRole).toInt();
    if (ref <= 0)
        return; // a group header, or a value that is not a table
    // Marked before the read, not after: an empty table must not come back
    // here on every click.
    item->setData(0, kVarFilledRole, true);
    if (m_stopped == nullptr) {
        // The handle named a table of a run that has since resumed; the
        // debugger would answer emptiness, and emptiness alone would read as
        // "the table is empty".
        auto* gone = new QTreeWidgetItem(item);
        gone->setText(0, tr("(the run has moved on)"));
        gone->setFirstColumnSpanned(true);
        return;
    }
    const std::vector<emu::Variable> values = m_stopped->expand(ref);
    if (values.empty()) {
        item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
        return; // an arrow that opens onto nothing is a promise not kept
    }
    for (const emu::Variable& value : values)
        static_cast<void>(addVariableRow(item, item->treeWidget(), value));
    if (std::cmp_equal(values.size(), emu::Debugger::kMaxTableEntries)) {
        auto* cut = new QTreeWidgetItem(item);
        cut->setText(0, tr("…first %1 entries only").arg(emu::Debugger::kMaxTableEntries));
        cut->setFirstColumnSpanned(true);
    }
}

void EmulatorPanel::showFrame(int index) {
    m_vars->clear();
    if (index < 0 || static_cast<std::size_t>(index) >= m_frames.size())
        return;
    const emu::StackFrame& frame = m_frames.at(static_cast<std::size_t>(index));
    const auto addGroup = [this](const QString& title,
                                 const std::vector<emu::Variable>& values) {
        if (values.empty())
            return;
        auto* group = new QTreeWidgetItem(m_vars);
        group->setText(0, title);
        group->setFirstColumnSpanned(true);
        for (const emu::Variable& value : values)
            static_cast<void>(addVariableRow(group, m_vars, value));
        group->setExpanded(true);
    };
    addGroup(tr("Locals"), frame.locals);
    addGroup(tr("Captured"), frame.upvalues);
    emit frameShown(frame);
}

int EmulatorPanel::selectedFrame() const {
    const QTreeWidgetItem* const current = m_stack->currentItem();
    const int index = current != nullptr ? current->data(0, kFrameIndexRole).toInt() : 0;
    return index < 0 ? 0 : index;
}

QString EmulatorPanel::renderValue(const emu::Variable& value) const {
    return app::renderValue(value, m_formats,
                            [](const std::string& rendered) { return readable(rendered); });
}

std::optional<QString> EmulatorPanel::hoverValue(const QString& absPath, int /*line*/,
                                                 const QString& identifier) {
    if (m_stopped == nullptr || m_frames.empty() || identifier.isEmpty())
        return std::nullopt;
    const int index = selectedFrame();
    if (index < 0 || std::cmp_greater_equal(index, m_frames.size()))
        return std::nullopt;
    const auto at = static_cast<std::size_t>(index);
    const emu::StackFrame& frame = m_frames.at(at);
    // The frame's own file only: the same name in another file is another
    // frame's, or nobody's.
    if (QDir::cleanPath(QString::fromStdString(frame.chunk))
            .compare(QDir::cleanPath(absPath), Qt::CaseInsensitive) != 0)
        return std::nullopt;
    const auto describe = [this, &identifier](const emu::Variable& value) {
        return QStringLiteral("%1 = %2  (%3)")
            .arg(identifier, renderValue(value), QString::fromStdString(value.type));
    };
    // The root of the name has to be something the frame holds: the snapshot
    // answers a plain name for free, and only a path off such a name is worth
    // evaluating -- a global hovered by accident must not run code in the run.
    const QString root = identifier.section(u'.', 0, 0);
    const std::string rootName = root.toStdString();
    const emu::Variable* held = nullptr;
    for (const std::vector<emu::Variable>* group : {&frame.locals, &frame.upvalues})
        for (const emu::Variable& value : *group)
            if (value.name == rootName)
                held = &value;
    if (held == nullptr)
        return std::nullopt;
    if (root == identifier)
        return describe(*held);
    return describe(m_stopped->evaluate(static_cast<int>(at), identifier.toStdString()));
}

void EmulatorPanel::addWatch() {
    const QString expression = m_watchInput->text().trimmed();
    if (expression.isEmpty())
        return;
    if (!m_watchList.contains(expression))
        m_watchList.append(expression);
    m_watchInput->clear();
    refreshWatches();
}

void EmulatorPanel::refreshWatches() {
    m_watches->clear();
    const int frame = m_stack->currentItem() != nullptr
                          ? m_stack->currentItem()->data(0, kFrameIndexRole).toInt()
                          : 0;
    m_watchedFrame = frame;
    for (const QString& expression : m_watchList) {
        // Only while the run is actually stopped: evaluating an expression is
        // running Lua, and running Lua outside a stop would be poking a run
        // nobody asked to poke.
        if (m_stopped == nullptr) {
            auto* row = new QTreeWidgetItem(m_watches);
            row->setText(0, expression);
            row->setText(1, tr("(not stopped)"));
            continue;
        }
        emu::Variable value = m_stopped->evaluate(frame, expression.toStdString());
        value.name = expression.toStdString(); // the row is titled by what was asked
        static_cast<void>(addVariableRow(nullptr, m_watches, value));
    }
}

void EmulatorPanel::refreshBreakpoints() {
    // The table is filled from the ARMED set, not from the running debugger's
    // copy: the armed set is what a person edits here, and a breakpoint added
    // while a run is going is in it but not in that run. The run only annotates
    // the rows -- with the hits it has counted and the refusals it has learned.
    const QSignalBlocker quiet(m_breakpoints); // filling must not read as ticking
    m_breakpoints->clear();
    if (m_session == nullptr)
        return;
    const std::vector<emu::Breakpoint> live = m_session->liveBreakpoints();
    const std::vector<emu::Breakpoint> armed = m_session->breakpoints();
    for (int at = 0; std::cmp_less(at, armed.size()); ++at) {
        const emu::Breakpoint& breakpoint = armed.at(static_cast<std::size_t>(at));
        auto* row = new QTreeWidgetItem(m_breakpoints);
        row->setData(0, kBreakIndexRole, at);
        row->setFlags(row->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
        row->setCheckState(kBreakOnColumn, breakpoint.armed == emu::Breakpoint::Armed::Yes
                                               ? Qt::Checked
                                               : Qt::Unchecked);
        row->setText(kBreakConditionColumn, QString::fromStdString(breakpoint.condition));
        row->setText(kBreakSkipColumn, breakpoint.ignoreBefore > 0
                                           ? QString::number(breakpoint.ignoreBefore)
                                           : QString());
        QString where;
        switch (breakpoint.kind) {
            case emu::BreakKind::Line:
                where = QStringLiteral("%1:%2")
                            .arg(QString::fromStdString(breakpoint.chunk))
                            .arg(breakpoint.line);
                row->setData(0, kProfilePathRole, QString::fromStdString(breakpoint.chunk));
                row->setData(0, kProfileLineRole, breakpoint.line);
                break;
            case emu::BreakKind::Seam:
                where = QStringLiteral("%1:%2")
                            .arg(emu::siteKindLabel(breakpoint.seam),
                                 QString::fromStdString(breakpoint.subject));
                break;
            case emu::BreakKind::ApiCall:
                where = QString::fromStdString(breakpoint.member);
                break;
            case emu::BreakKind::Error:
                where = tr("any error");
                break;
        }
        // A logpoint is part of what a breakpoint IS: a person scanning the
        // list must see which one only logs. (The condition and the skip have
        // columns of their own now.)
        if (!breakpoint.logMessage.empty())
            where += tr(" — logs “%1”").arg(QString::fromStdString(breakpoint.logMessage));
        row->setText(kBreakWhereColumn, where);

        // The run's own numbers, matched to this breakpoint by what it names.
        const auto same = [&breakpoint](const emu::Breakpoint& other) {
            return other.kind == breakpoint.kind && other.chunk == breakpoint.chunk &&
                   other.line == breakpoint.line && other.seam == breakpoint.seam &&
                   other.subject == breakpoint.subject && other.member == breakpoint.member;
        };
        const auto inRun = std::ranges::find_if(live, same);
        const emu::Breakpoint* const running = inRun != live.end() ? &*inRun : nullptr;
        if (running != nullptr) {
            row->setText(kBreakHitsColumn, QString::number(running->hits));
            row->setText(kBreakNoteColumn, !running->refusal.empty()
                                               ? QString::fromStdString(running->refusal)
                                               : QString::fromStdString(running->resolved));
        } else if (m_session->runningTogether()) {
            // Several addons in one world are not watched at all, and "the next
            // run" would promise a stop that the next such run will not make.
            row->setText(kBreakNoteColumn, tr("a set of addons is not debugged"));
        } else if (m_session->active()) {
            // Said rather than left blank: the debugger goes up with the run, so
            // a breakpoint armed mid-run belongs to the next one.
            row->setText(kBreakNoteColumn, tr("armed for the next run"));
        }
        // Requested against obtained, side by side: what was asked for, and
        // what the run made of it -- the way a breakpoint bound to the wrong
        // file, or never bound at all, is caught.
        const auto cell = [](const QString& text) { return text.toHtmlEscaped(); };
        QString tip = QStringLiteral("<table cellspacing='0' cellpadding='2'>");
        const auto pair = [&tip, &cell](const QString& what, const QString& asked,
                                        const QString& got) {
            tip += QStringLiteral("<tr><td><b>%1</b></td><td>%2</td><td>%3</td></tr>")
                       .arg(cell(what), cell(asked), cell(got));
        };
        pair(tr("Kind"), emu::breakKindLabel(breakpoint.kind), QString());
        pair(tr("Where"), where,
             running != nullptr ? QString::fromStdString(running->resolved) : QString());
        if (!breakpoint.condition.empty())
            pair(tr("Condition"), QString::fromStdString(breakpoint.condition), QString());
        if (breakpoint.ignoreBefore > 0)
            pair(tr("Skip"), QString::number(breakpoint.ignoreBefore), QString());
        pair(tr("Hits"), QString(), running != nullptr ? QString::number(running->hits) : tr("—"));
        if (running != nullptr && !running->refusal.empty())
            pair(tr("Refused"), QString(), QString::fromStdString(running->refusal));
        tip += QStringLiteral("</table>");
        for (int column = 0; column < m_breakpoints->columnCount(); ++column)
            row->setToolTip(column, tip);
    }
}

void EmulatorPanel::setAllArmed(emu::Breakpoint::Armed armed) {
    if (m_session == nullptr)
        return;
    const std::size_t count = m_session->breakpoints().size();
    for (std::size_t at = 0; at < count; ++at)
        m_session->setArmedAt(at, armed); // through the same door the box uses
    refreshBreakpoints();
    emit breakpointsChanged();
}

void EmulatorPanel::removeBreakpointsOf(const QString& chunk) {
    if (m_session == nullptr)
        return;
    const std::string file = chunk.toStdString();
    std::vector<emu::Breakpoint> armed = m_session->breakpoints();
    std::erase_if(armed, [&file](const emu::Breakpoint& breakpoint) {
        return breakpoint.kind == emu::BreakKind::Line && breakpoint.chunk == file;
    });
    m_session->setBreakpoints(std::move(armed));
    refreshBreakpoints();
    emit breakpointsChanged();
}

void EmulatorPanel::addBreakpoint() {
    if (m_session == nullptr)
        return;
    BreakpointDialog dialog(emu::Breakpoint::onError(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    std::vector<emu::Breakpoint> armed = m_session->breakpoints();
    armed.push_back(dialog.breakpoint());
    m_session->setBreakpoints(std::move(armed));
    refreshBreakpoints();
    emit breakpointsChanged();
}

void EmulatorPanel::editBreakpoint(QTreeWidgetItem* item) {
    if (m_session == nullptr || item == nullptr)
        return;
    std::vector<emu::Breakpoint> armed = m_session->breakpoints();
    const auto at = static_cast<std::size_t>(item->data(0, kBreakIndexRole).toInt());
    if (at >= armed.size())
        return;
    BreakpointDialog dialog(armed.at(at), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    armed.at(at) = dialog.breakpoint();
    m_session->setBreakpoints(std::move(armed));
    if (m_session->active())
        m_session->note(tr("The breakpoint was changed; the change takes effect on the next Run."));
    refreshBreakpoints();
    emit breakpointsChanged();
}

void EmulatorPanel::removeBreakpoint(QTreeWidgetItem* item) {
    if (m_session == nullptr || item == nullptr)
        return;
    std::vector<emu::Breakpoint> armed = m_session->breakpoints();
    const auto at = static_cast<std::size_t>(item->data(0, kBreakIndexRole).toInt());
    if (at >= armed.size())
        return;
    armed.erase(armed.begin() + static_cast<std::ptrdiff_t>(at));
    m_session->setBreakpoints(std::move(armed));
    refreshBreakpoints();
    emit breakpointsChanged();
}

void EmulatorPanel::removeAllBreakpoints() {
    if (m_session == nullptr || m_session->breakpoints().empty())
        return;
    m_session->setBreakpoints({});
    refreshBreakpoints();
    emit breakpointsChanged();
}

void EmulatorPanel::breakpointCellChanged(QTreeWidgetItem* item, int column) {
    if (m_session == nullptr || item == nullptr)
        return;
    const auto at = static_cast<std::size_t>(item->data(0, kBreakIndexRole).toInt());
    if (column == kBreakOnColumn) {
        const auto armed = item->checkState(kBreakOnColumn) == Qt::Checked
                               ? emu::Breakpoint::Armed::Yes
                               : emu::Breakpoint::Armed::No;
        // The one edit a RUNNING debugger accepts: switching a breakpoint off
        // is the answer to "stop stopping here", and it would be no answer at
        // all if it only took effect next time.
        m_session->setArmedAt(at, armed);
        emit breakpointsChanged();
        return;
    }
    if (column != kBreakConditionColumn && column != kBreakSkipColumn)
        return;
    std::vector<emu::Breakpoint> armed = m_session->breakpoints();
    if (at >= armed.size())
        return;
    emu::Breakpoint& breakpoint = armed.at(at);
    if (column == kBreakConditionColumn) {
        breakpoint.condition = item->text(column).trimmed().toStdString();
    } else {
        // Untrusted text from a cell: anything that is not a count is zero.
        bool numeric = false;
        const qlonglong skip = item->text(column).trimmed().toLongLong(&numeric);
        breakpoint.ignoreBefore = numeric && skip > 0 ? skip : 0;
    }
    m_session->setBreakpoints(std::move(armed));
    if (m_session->active())
        m_session->note(tr("The breakpoint was changed; the change takes effect on the next Run."));
    refreshBreakpoints();
    emit breakpointsChanged();
}

void EmulatorPanel::showBreakpointMenu(const QPoint& where) {
    QTreeWidgetItem* const item = m_breakpoints->itemAt(where);
    QMenu menu(this);
    const QAction* edit = nullptr;
    const QAction* toggle = nullptr;
    const QAction* remove = nullptr;
    const QAction* removeOfFile = nullptr;
    bool on = false;
    QString chunk;
    if (item != nullptr) {
        edit = menu.addAction(tr("Edit…"));
        on = item->checkState(kBreakOnColumn) == Qt::Checked;
        toggle = menu.addAction(on ? tr("Disable") : tr("Enable"));
        remove = menu.addAction(tr("Remove"));
        chunk = item->data(0, kProfilePathRole).toString();
        if (!chunk.isEmpty())
            removeOfFile =
                menu.addAction(tr("Remove Breakpoints of %1").arg(QFileInfo(chunk).fileName()));
        menu.addSeparator();
    }
    const bool any = m_session != nullptr && !m_session->breakpoints().empty();
    QAction* const enableAll = menu.addAction(tr("Enable All"));
    QAction* const disableAll = menu.addAction(tr("Disable All"));
    QAction* const removeAll = menu.addAction(tr("Remove All"));
    for (QAction* const action : {enableAll, disableAll, removeAll})
        action->setEnabled(any);
    const QAction* const chosen = menu.exec(m_breakpoints->viewport()->mapToGlobal(where));
    if (chosen == nullptr)
        return;
    if (chosen == edit)
        editBreakpoint(item);
    else if (chosen == toggle)
        item->setCheckState(kBreakOnColumn, on ? Qt::Unchecked : Qt::Checked); // same door
    else if (chosen == remove)
        removeBreakpoint(item);
    else if (chosen == removeOfFile)
        removeBreakpointsOf(chunk);
    else if (chosen == enableAll)
        setAllArmed(emu::Breakpoint::Armed::Yes);
    else if (chosen == disableAll)
        setAllArmed(emu::Breakpoint::Armed::No);
    else if (chosen == removeAll)
        removeAllBreakpoints();
}

void EmulatorPanel::showStackMenu(const QPoint& where) {
    if (m_frames.empty())
        return;
    QMenu menu(this);
    const QAction* const copy = menu.addAction(tr("Copy Stack"));
    const QAction* const asIssues = menu.addAction(tr("Save Stack as Problems"));
    const QAction* const chosen = menu.exec(m_stack->viewport()->mapToGlobal(where));
    if (chosen == copy) {
        QApplication::clipboard()->setText(stackAsText());
        return;
    }
    if (chosen != asIssues)
        return;
    // One finding per addon frame, so the Problems dock's F6 walks the stack
    // and its double-click opens each frame -- what a person wants from a
    // stack they are about to fix rather than read.
    std::vector<validate::Issue> issues;
    for (std::size_t at = 0; at < m_frames.size(); ++at) {
        const emu::StackFrame& frame = m_frames.at(at);
        if (frame.what == "C")
            continue;
        issues.push_back(validate::Issue{
            .severity = validate::Issue::Severity::Warning,
            .category = tr("Debugger"),
            .message = tr("frame %1: %2 at %3")
                           .arg(at)
                           .arg(frame.name.empty()
                                    ? QStringLiteral("(%1)").arg(QString::fromStdString(frame.what))
                                    : QString::fromStdString(frame.name),
                                m_debugWhere->text()),
            .target = QString::fromStdString(frame.chunk),
            .line = frame.line});
    }
    emit stackIssuesRequested(issues);
}

QString EmulatorPanel::stackAsText() const {
    QString out;
    for (std::size_t at = 0; at < m_frames.size(); ++at) {
        const emu::StackFrame& frame = m_frames.at(at);
        out += QStringLiteral("#%1 %2:%3")
                   .arg(at)
                   .arg(QString::fromStdString(frame.chunk))
                   .arg(frame.line);
        if (!frame.name.empty())
            out += QStringLiteral(" in %1").arg(QString::fromStdString(frame.name));
        out += u'\n';
    }
    return out;
}

QString EmulatorPanel::variablesAsText(const QTreeWidget* tree) const {
    QString out;
    const int columns = tree->columnCount();
    const auto walk = [&out, columns](this auto&& self, const QTreeWidgetItem* item,
                                      int depth) -> void {
        QString line(static_cast<qsizetype>(depth) * 2, u' ');
        line += item->text(0);
        if (columns > 2 && !item->text(1).isEmpty())
            line += QStringLiteral(" : %1").arg(item->text(1));
        if (!item->text(columns - 1).isEmpty() && item->text(columns - 1) != item->text(0))
            line += QStringLiteral(" = %1").arg(item->text(columns - 1));
        out += line + u'\n';
        for (int child = 0; child < item->childCount(); ++child)
            self(item->child(child), depth + 1);
    };
    for (int top = 0; top < tree->topLevelItemCount(); ++top)
        walk(tree->topLevelItem(top), 0);
    return out;
}

void EmulatorPanel::setFormats(ValueFormats formats) {
    if (m_formats == formats)
        return;
    m_formats = formats;
    // Re-render what is shown from what each row remembers -- no trip into
    // the run, which may not even be stopped any more.
    const auto rerender = [this](QTreeWidget* tree) {
        const int columns = tree->columnCount();
        const auto walk = [this, columns](this auto&& self, QTreeWidgetItem* item) -> void {
            if (item->data(0, kVarTypeRole).isValid()) {
                emu::Variable value;
                value.type = item->data(0, kVarTypeRole).toString().toStdString();
                value.value = item->data(0, kVarRawRole).toString().toStdString();
                value.bytes = item->data(0, kVarBytesRole).toByteArray().toStdString();
                if (const QVariant number = item->data(0, kVarNumberRole); number.isValid())
                    value.number = number.toDouble();
                item->setText(columns - 1, renderValue(value));
            }
            for (int child = 0; child < item->childCount(); ++child)
                self(item->child(child));
        };
        for (int top = 0; top < tree->topLevelItemCount(); ++top)
            walk(tree->topLevelItem(top));
    };
    rerender(m_vars);
    rerender(m_watches);
}

void EmulatorPanel::showVariableMenu(QTreeWidget* tree, const QPoint& where) {
    const QTreeWidgetItem* const item = tree->itemAt(where);
    const int columns = tree->columnCount();
    QMenu menu(this);
    QAction* const copyValue = menu.addAction(tr("Copy Value"));
    QAction* const copyPair = menu.addAction(tr("Copy Name and Value"));
    copyValue->setEnabled(item != nullptr);
    copyPair->setEnabled(item != nullptr);
    const QAction* const copyAll = menu.addAction(tr("Copy All"));
    const QAction* const openAll = menu.addAction(tr("Open All in a Window"));
    // One watch goes without taking the rest with it. A top-level row IS a
    // watch, in the list's own order; what hangs under it is a table's entry.
    const QModelIndex under = tree->indexAt(where);
    const int watchAt =
        tree == m_watches && under.isValid() && !under.parent().isValid() ? under.row() : -1;
    const QAction* const removeWatch =
        watchAt >= 0 ? menu.addAction(tr("Remove This Watch")) : nullptr;
    menu.addSeparator();
    QMenu* const numbers = menu.addMenu(tr("Numbers"));
    QAction* const decimal = numbers->addAction(tr("Decimal"));
    QAction* const hexadecimal = numbers->addAction(tr("Hexadecimal"));
    for (QAction* const action : {decimal, hexadecimal})
        action->setCheckable(true);
    decimal->setChecked(m_formats.number == NumberFormat::Decimal);
    hexadecimal->setChecked(m_formats.number == NumberFormat::Hexadecimal);
    QMenu* const strings = menu.addMenu(tr("Strings"));
    QAction* const raw = strings->addAction(tr("As Text"));
    QAction* const escaped = strings->addAction(tr("With Escapes"));
    QAction* const hexBytesAction = strings->addAction(tr("As Hexadecimal Bytes"));
    for (QAction* const action : {raw, escaped, hexBytesAction})
        action->setCheckable(true);
    raw->setChecked(m_formats.string == StringFormat::Raw);
    escaped->setChecked(m_formats.string == StringFormat::Escaped);
    hexBytesAction->setChecked(m_formats.string == StringFormat::Hex);

    const QAction* const chosen = menu.exec(tree->viewport()->mapToGlobal(where));
    if (chosen == nullptr)
        return;
    if (removeWatch != nullptr && chosen == removeWatch) {
        if (watchAt < m_watchList.size())
            m_watchList.removeAt(watchAt);
        refreshWatches();
        return;
    }
    ValueFormats formats = m_formats;
    if (chosen == copyValue) {
        QApplication::clipboard()->setText(item->text(columns - 1));
    } else if (chosen == copyPair) {
        QApplication::clipboard()->setText(
            QStringLiteral("%1 = %2").arg(item->text(0), item->text(columns - 1)));
    } else if (chosen == copyAll) {
        QApplication::clipboard()->setText(variablesAsText(tree));
    } else if (chosen == openAll) {
        // Modeless and read-only: text to keep beside the run, or to paste into
        // a bug report, that outlives this stop.
        auto* viewer = new QPlainTextEdit(variablesAsText(tree));
        new LuaHighlighter(viewer->document());
        viewer->setAttribute(Qt::WA_DeleteOnClose);
        viewer->setWindowTitle(tree == m_watches ? tr("Watches") : tr("Variables"));
        viewer->setReadOnly(true);
        viewer->setLineWrapMode(QPlainTextEdit::NoWrap);
        viewer->setMinimumSize(kViewerWidth, kViewerHeight);
        viewer->show();
    } else if (chosen == decimal) {
        formats.number = NumberFormat::Decimal;
    } else if (chosen == hexadecimal) {
        formats.number = NumberFormat::Hexadecimal;
    } else if (chosen == raw) {
        formats.string = StringFormat::Raw;
    } else if (chosen == escaped) {
        formats.string = StringFormat::Escaped;
    } else if (chosen == hexBytesAction) {
        formats.string = StringFormat::Hex;
    }
    setFormats(formats);
}

QStringList EmulatorPanel::watches() const {
    return m_watchList;
}

void EmulatorPanel::setWatches(QStringList watches) {
    m_watchList = std::move(watches);
    refreshWatches();
}

} // namespace aoui::app
