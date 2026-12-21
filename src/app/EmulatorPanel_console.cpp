#include <algorithm>
#include <utility>

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>

#include "app/BreakpointDialog.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/LuaHighlighter.h"
#include "app/OutputPane.h"
#include "app/output_filter.h"
#include "emu/lua_vm.h"

// EmulatorPanel, the Console tab: the Lua line, its history and the two panes.

namespace aoui::app {

void EmulatorPanel::buildConsoleTab(QTabWidget& tabs) {
    // The console: two panes and a line. Left, what the person said -- the Lua
    // typed below and the debugger commands given anywhere; right, the whole
    // traffic of the run, the same lines the Output dock shows, with its links
    // and its filter (an OutputPane under its own settings group, so the two
    // keep separate filters). Qt Creator's debugger log has the same two
    // halves for the same reason: a question and its answer are read side by
    // side, but the answer arrives among everything else the run says.
    m_consoleTab = new QWidget(&tabs);
    auto* consoleColumn = new QVBoxLayout(m_consoleTab);
    consoleColumn->setContentsMargins(0, 0, 0, 0);
    auto* panes = new QSplitter(Qt::Horizontal, m_consoleTab);
    m_mine->setObjectName(QStringLiteral("emuConsoleMine"));
    m_mine->setReadOnly(true);
    new LuaHighlighter(m_mine->document());
    constexpr int kMineKeptLines = 2000; // the traffic pane has output/maxLines of its own
    m_mine->setMaximumBlockCount(kMineKeptLines);
    m_mine->setPlaceholderText(
        tr("What you tell the run: Lua from the line below, debugger commands from anywhere"));
    panes->addWidget(m_mine);
    m_traffic->setObjectName(QStringLiteral("emuConsoleTraffic"));
    panes->addWidget(m_traffic);
    panes->setStretchFactor(0, 1);
    panes->setStretchFactor(1, 2);
    consoleColumn->addWidget(panes, 1);

    // Lua, inside the run. Asking the live addon a question is how most of the
    // debugging here actually gets done; until the console that took a
    // throwaway test case and a rebuild. A chunk is typed a line at a time, as
    // the client's console and any REPL take it -- an open `if` keeps the
    // prompt at "…" and the next line joins the chunk.
    auto* consoleRow = new QHBoxLayout;
    consoleRow->addWidget(m_consolePrompt);
    m_console->setObjectName(QStringLiteral("emuConsole"));
    resetConsolePrompt();
    m_console->setToolTip(tr("Evaluate Lua inside the running addon. Enter runs a whole chunk "
                             "and keeps an unfinished one going (Esc drops it); ↑ and ↓ walk "
                             "the history; Ctrl+R runs the last chunk again"));
    m_console->installEventFilter(this);
    connect(m_console, &QLineEdit::returnPressed, this, &EmulatorPanel::evaluateConsole);
    consoleRow->addWidget(m_console, 1);
    auto* run = new QPushButton(tr("Run"), this);
    connect(run, &QPushButton::clicked, this, &EmulatorPanel::evaluateConsole);
    consoleRow->addWidget(run);
    auto* repeat = new QPushButton(tr("Repeat"), this);
    repeat->setObjectName(QStringLiteral("emuConsoleRepeat"));
    repeat->setToolTip(tr("Run the last chunk again (Ctrl+R)"));
    connect(repeat, &QPushButton::clicked, this, &EmulatorPanel::repeatLastCommand);
    consoleRow->addWidget(repeat);
    consoleColumn->addLayout(consoleRow);
    auto* repeatKey = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), m_consoleTab);
    repeatKey->setContext(Qt::WidgetWithChildrenShortcut);
    connect(repeatKey, &QShortcut::activated, this, &EmulatorPanel::repeatLastCommand);
    tabs.addTab(m_consoleTab, tr("Console"));
}

void EmulatorPanel::evaluateConsole() {
    if (m_session == nullptr)
        return;
    const QString line = m_console->text();
    if (line.trimmed().isEmpty() && m_consolePending.isEmpty())
        return;
    m_consolePending += m_consolePending.isEmpty() ? line : u'\n' + line;
    m_console->clear();
    // Not whole yet (an open block, an unclosed string): keep collecting. The
    // run is asked, not guessed at -- it is the run's own parser that will
    // read the chunk, so it is the one to say whether it ends.
    if (m_session->consoleChunkStatus(m_consolePending) == emu::ChunkStatus::Incomplete) {
        m_consolePrompt->setText(QStringLiteral("…"));
        m_console->setPlaceholderText(tr("the chunk continues — Esc drops it"));
        return;
    }
    const QString chunk = std::exchange(m_consolePending, QString());
    resetConsolePrompt();
    // The same chunk twice running is one history entry: the arrows walk
    // commands, not keystrokes.
    if (m_consoleHistory.isEmpty() || m_consoleHistory.constLast() != chunk)
        m_consoleHistory.append(chunk);
    m_consoleHistoryAt = m_consoleHistory.size();
    m_mine->appendPlainText(QStringLiteral("> ") + chunk);
    m_session->evaluate(chunk);
}

void EmulatorPanel::repeatLastCommand() {
    if (m_session == nullptr || m_consoleHistory.isEmpty())
        return;
    const QString& chunk = m_consoleHistory.constLast();
    m_mine->appendPlainText(QStringLiteral("> ") + chunk);
    m_session->evaluate(chunk);
}

void EmulatorPanel::walkConsoleHistory(int step) {
    if (m_consoleHistory.isEmpty())
        return;
    const qsizetype target =
        std::clamp<qsizetype>(m_consoleHistoryAt + step, 0, m_consoleHistory.size());
    if (target == m_consoleHistoryAt)
        return;
    m_consoleHistoryAt = target;
    // A chunk of several lines comes back on one: a line edit holds one line,
    // and Lua reads a space where the newline was.
    m_console->setText(target == m_consoleHistory.size()
                           ? QString()
                           : QString(m_consoleHistory.at(target)).replace(u'\n', u' '));
}

void EmulatorPanel::resetConsolePrompt() {
    m_consolePrompt->setText(QStringLiteral("Lua:"));
    m_console->setPlaceholderText(
        tr("mainForm:GetChildChecked('Slot1', true):GetRealRect().sizeX"));
}

void EmulatorPanel::noteCommand(const QString& text) {
    const QString said = QString::fromUtf8("▸ ") + text;
    m_mine->appendPlainText(said);
    m_traffic->append(
        {.text = said, .level = output::Level::Info, .category = output::Category::Emulator});
}

void EmulatorPanel::appendTraffic(const OutputLine& line) {
    m_traffic->append(line, m_session ? m_session->logSource() : QString{});
}

QString EmulatorPanel::consoleMineText() const {
    return m_mine->toPlainText();
}

void EmulatorPanel::showConsoleTab() {
    auto* const tabs = findChild<QTabWidget*>(QStringLiteral("emuTabs"));
    if (tabs == nullptr)
        return;
    tabs->setCurrentWidget(m_consoleTab);
    m_console->setFocus();
}

bool EmulatorPanel::eventFilter(QObject* watched, QEvent* event) {
    const auto* const key = dynamic_cast<const QKeyEvent*>(event);
    if (watched == m_console && key != nullptr && key->type() == QEvent::KeyPress) {
        switch (key->key()) {
        case Qt::Key_Up:
            walkConsoleHistory(-1);
            return true;
        case Qt::Key_Down:
            walkConsoleHistory(+1);
            return true;
        case Qt::Key_Escape:
            if (m_consolePending.isEmpty() && m_console->text().isEmpty())
                break;
            m_consolePending.clear();
            m_console->clear();
            resetConsolePrompt();
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace aoui::app
