#include "app/BreakpointDialog.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "app/event_completer.h"
#include "emu/debugger.h"       // Breakpoint and its four kinds
#include "emu/profiler.h"       // SiteKind and how many there are
#include "emu/report_labels.h"  // one spelling of a seam, shared with the CLI

namespace aoui::app {

namespace {

// How many hits a person can ask to let through. Not unbounded: the field is a
// spin box, and a loop that has run four billion times is not what anybody is
// skipping past by hand.
constexpr int kMaxIgnoreBefore = 1'000'000;

[[nodiscard]] int kindRow(emu::BreakKind kind) {
    switch (kind) {
    case emu::BreakKind::Line: return 0;
    case emu::BreakKind::Seam: return 1;
    case emu::BreakKind::ApiCall: return 2;
    case emu::BreakKind::Error: return 3;
    }
    return 0;
}

[[nodiscard]] emu::BreakKind kindOfRow(int row) {
    switch (row) {
    case 1: return emu::BreakKind::Seam;
    case 2: return emu::BreakKind::ApiCall;
    case 3: return emu::BreakKind::Error;
    default: return emu::BreakKind::Line;
    }
}

} // namespace

BreakpointDialog::BreakpointDialog(emu::Breakpoint start, QWidget* parent)
    : QDialog(parent), m_start(std::move(start)), m_kind(new QComboBox(this)),
      m_chunk(new QLineEdit(this)), m_line(new QSpinBox(this)), m_seam(new QComboBox(this)),
      m_subject(new QLineEdit(this)), m_member(new QLineEdit(this)),
      m_condition(new QLineEdit(this)), m_logMessage(new QLineEdit(this)),
      m_ignoreBefore(new QSpinBox(this)), m_armed(new QCheckBox(tr("Enabled"), this)) {
    setWindowTitle(tr("Breakpoint"));
    setObjectName(QStringLiteral("breakpointDialog"));

    auto* column = new QVBoxLayout(this);
    auto* form = new QFormLayout;

    m_kind->setObjectName(QStringLiteral("breakKind"));
    m_kind->addItems({tr("On a line of a script"), tr("On a seam of the run"),
                      tr("On a call to an API function"), tr("On any error")});
    m_kind->setCurrentIndex(kindRow(m_start.kind));
    form->addRow(tr("Stop:"), m_kind);

    m_chunk->setObjectName(QStringLiteral("breakChunk"));
    m_chunk->setPlaceholderText(tr("Scripts/Main.lua"));
    m_chunk->setToolTip(tr("The script, matched by the end of its path — what you see in "
                           "the editor is enough"));
    m_chunk->setText(QString::fromStdString(m_start.chunk));
    m_chunkLabel = new QLabel(tr("Script:"), this);
    form->addRow(m_chunkLabel, m_chunk);

    m_line->setObjectName(QStringLiteral("breakLine"));
    m_line->setRange(1, 1'000'000);
    m_line->setValue(m_start.line > 0 ? m_start.line : 1);
    m_lineLabel = new QLabel(tr("Line:"), this);
    form->addRow(m_lineLabel, m_line);

    m_seam->setObjectName(QStringLiteral("breakSeam"));
    // The same six words the CLI takes and the reports print -- read from the
    // one table, so a person can copy what a profile showed them.
    for (std::size_t at = 0; at < emu::kSiteKindCount; ++at)
        m_seam->addItem(emu::siteKindLabel(static_cast<emu::SiteKind>(at)));
    m_seam->setCurrentIndex(static_cast<int>(m_start.seam));
    m_seamLabel = new QLabel(tr("Seam:"), this);
    form->addRow(m_seamLabel, m_seam);

    m_subject->setObjectName(QStringLiteral("breakSubject"));
    m_subject->setPlaceholderText(tr("any"));
    m_subject->setToolTip(tr("The event, reaction or script this seam is for. "
                             "Empty means every one of that kind"));
    m_subject->setText(QString::fromStdString(m_start.subject));
    m_subjectLabel = new QLabel(tr("Subject:"), this);
    form->addRow(m_subjectLabel, m_subject);

    m_member->setObjectName(QStringLiteral("breakMember"));
    m_member->setPlaceholderText(QStringLiteral("avatar.GetId"));
    m_member->setCompleter(makeApiCompleter(m_member));
    m_member->setToolTip(tr("A documented library function. The list is the documented one, "
                            "but a name outside it is still armed — the run says so if it "
                            "cannot find it"));
    m_member->setText(QString::fromStdString(m_start.member));
    m_memberLabel = new QLabel(tr("API call:"), this);
    form->addRow(m_memberLabel, m_member);

    m_condition->setObjectName(QStringLiteral("breakCondition"));
    m_condition->setPlaceholderText(tr("a Lua expression, e.g. count > 3"));
    m_condition->setToolTip(tr("Stops only when this is true. It runs in the stopped frame, "
                               "which means the run is no longer only its own inputs"));
    m_condition->setText(QString::fromStdString(m_start.condition));
    form->addRow(tr("Condition:"), m_condition);

    m_logMessage->setObjectName(QStringLiteral("breakLog"));
    m_logMessage->setPlaceholderText(tr("count={count} — writes a line and never stops"));
    m_logMessage->setToolTip(tr("Filled in, this becomes a logpoint: it writes one line into "
                                "the run's log and carries on. {expr} is evaluated in the "
                                "stopped frame"));
    m_logMessage->setText(QString::fromStdString(m_start.logMessage));
    form->addRow(tr("Logpoint:"), m_logMessage);

    m_ignoreBefore->setObjectName(QStringLiteral("breakSkip"));
    m_ignoreBefore->setRange(0, kMaxIgnoreBefore);
    m_ignoreBefore->setSpecialValueText(tr("stop on the first hit"));
    m_ignoreBefore->setValue(static_cast<int>(
        std::min<std::int64_t>(m_start.ignoreBefore, kMaxIgnoreBefore)));
    form->addRow(tr("Skip first:"), m_ignoreBefore);

    m_armed->setObjectName(QStringLiteral("breakArmed"));
    m_armed->setChecked(m_start.armed == emu::Breakpoint::Armed::Yes);
    m_armed->setToolTip(tr("An unticked breakpoint is kept but never fires — the way to put "
                           "one aside without losing its condition"));
    form->addRow(QString(), m_armed);

    column->addLayout(form);

    m_hint = new QLabel(this);
    m_hint->setObjectName(QStringLiteral("breakHint"));
    m_hint->setWordWrap(true);
    column->addWidget(m_hint);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &BreakpointDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &BreakpointDialog::reject);
    column->addWidget(m_buttons);

    connect(m_kind, &QComboBox::currentIndexChanged, this, [this](int row) {
        showFieldsFor(kindOfRow(row));
        updateAcceptable();
    });
    // What cannot be armed says so where the eye already is -- on the button --
    // rather than in a second window on top of this one. This dialog opens over
    // a run stopped inside Lua; one modal layer there is enough.
    connect(m_chunk, &QLineEdit::textChanged, this, &BreakpointDialog::updateAcceptable);
    connect(m_member, &QLineEdit::textChanged, this, &BreakpointDialog::updateAcceptable);
    showFieldsFor(m_start.kind);
    updateAcceptable();
}

void BreakpointDialog::updateAcceptable() {
    const emu::BreakKind kind = kindOfRow(m_kind->currentIndex());
    QString missing;
    if (kind == emu::BreakKind::Line && m_chunk->text().trimmed().isEmpty())
        missing = tr("A line breakpoint needs a script to stop in.");
    else if (kind == emu::BreakKind::ApiCall && m_member->text().trimmed().isEmpty())
        missing = tr("An API breakpoint needs the name of a function.");
    m_hint->setText(missing);
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(missing.isEmpty());
}

void BreakpointDialog::showFieldsFor(emu::BreakKind kind) {
    const bool line = kind == emu::BreakKind::Line;
    const bool seam = kind == emu::BreakKind::Seam;
    const bool api = kind == emu::BreakKind::ApiCall;
    // Every kind carries a condition, a logpoint and a skip count; what differs
    // is only WHERE it stops, so only those rows come and go.
    m_chunk->setVisible(line);
    m_chunkLabel->setVisible(line);
    m_line->setVisible(line);
    m_lineLabel->setVisible(line);
    m_seam->setVisible(seam);
    m_seamLabel->setVisible(seam);
    m_subject->setVisible(seam);
    m_subjectLabel->setVisible(seam);
    m_member->setVisible(api);
    m_memberLabel->setVisible(api);
}

emu::Breakpoint BreakpointDialog::breakpoint() const {
    const emu::BreakKind kind = kindOfRow(m_kind->currentIndex());
    emu::Breakpoint out;
    switch (kind) {
    case emu::BreakKind::Line:
        out = emu::Breakpoint::onLine(m_chunk->text().trimmed().toStdString(), m_line->value());
        break;
    case emu::BreakKind::Seam:
        out = emu::Breakpoint::onSeam(static_cast<emu::SiteKind>(m_seam->currentIndex()),
                                      m_subject->text().trimmed().toStdString());
        break;
    case emu::BreakKind::ApiCall:
        out = emu::Breakpoint::onApi(m_member->text().trimmed().toStdString());
        break;
    case emu::BreakKind::Error:
        out = emu::Breakpoint::onError();
        break;
    }
    out.condition = m_condition->text().trimmed().toStdString();
    out.logMessage = m_logMessage->text().toStdString(); // a logpoint's spaces are its own
    out.ignoreBefore = m_ignoreBefore->value();
    out.armed = m_armed->isChecked() ? emu::Breakpoint::Armed::Yes
                                     : emu::Breakpoint::Armed::No;
    // The measured fields stay with the breakpoint being edited: editing a
    // condition does not un-hit the hits it already had.
    out.hits = m_start.hits;
    out.refusal = m_start.refusal;
    return out;
}

void BreakpointDialog::accept() {
    // The button is already disabled while this is true; the guard is here
    // because Return in a line edit reaches accept() without it.
    const emu::BreakKind kind = kindOfRow(m_kind->currentIndex());
    if (kind == emu::BreakKind::Line && m_chunk->text().trimmed().isEmpty()) {
        m_chunk->setFocus();
        return;
    }
    if (kind == emu::BreakKind::ApiCall && m_member->text().trimmed().isEmpty()) {
        m_member->setFocus();
        return;
    }
    QDialog::accept();
}

} // namespace aoui::app
