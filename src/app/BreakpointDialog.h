#pragma once

// The breakpoint editor: one form with four faces.
//
// Its own pair of files rather than a fifth dialog in Dialogs.h, which is about
// creating addons and widgets and drags io/prototypes.h in with it -- linking
// that into the emulator dock's suite would mean building the prototype catalog
// to assert that a combo box has four entries.
//
// Modal, and that is not a detail: this opens over a run that is stopped inside
// Lua, where the panel's transport is locked and the canvas is detached. A
// modeless editor would leave a window that outlives the stop it belongs to.

#include <QDialog>

#include "emu/debugger.h"

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QSpinBox;

namespace aoui::app {

class BreakpointDialog : public QDialog {
    Q_OBJECT

public:
    // Edits a COPY. Whether the answer is kept is the caller's business: the
    // armed set belongs to the session, and this dialog knows nothing of runs.
    explicit BreakpointDialog(emu::Breakpoint start, QWidget* parent = nullptr);
    ~BreakpointDialog() override = default;

    // A QDialog with live child pointers: copying/moving is meaningless.
    BreakpointDialog(const BreakpointDialog&) = delete("dialogs are not copyable");
    BreakpointDialog& operator=(const BreakpointDialog&) = delete("dialogs are not copyable");
    BreakpointDialog(BreakpointDialog&&) = delete("dialogs are not copyable");
    BreakpointDialog& operator=(BreakpointDialog&&) = delete("dialogs are not copyable");

    [[nodiscard]] emu::Breakpoint breakpoint() const;

    // Refuses what cannot be armed -- a line breakpoint without a file, an API
    // breakpoint without a name -- rather than accepting a breakpoint that
    // could only ever answer with a refusal.
    void accept() override;

private:
    void showFieldsFor(emu::BreakKind kind);
    // What is still missing, said on the button and beside it -- never in a
    // second modal window over this one.
    void updateAcceptable();

    emu::Breakpoint m_start;
    QComboBox* m_kind = nullptr;
    QLineEdit* m_chunk = nullptr;
    QSpinBox* m_line = nullptr;
    QComboBox* m_seam = nullptr;
    QLineEdit* m_subject = nullptr;
    QLineEdit* m_member = nullptr;
    QLineEdit* m_condition = nullptr;
    QLineEdit* m_logMessage = nullptr;
    QSpinBox* m_ignoreBefore = nullptr;
    QCheckBox* m_armed = nullptr;
    QLabel* m_chunkLabel = nullptr;
    QLabel* m_lineLabel = nullptr;
    QLabel* m_seamLabel = nullptr;
    QLabel* m_subjectLabel = nullptr;
    QLabel* m_memberLabel = nullptr;
    QLabel* m_hint = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
};

} // namespace aoui::app
