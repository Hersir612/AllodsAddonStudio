#pragma once

#include <QCheckBox>
#include <QString>
#include <QWidget>

// Finding a control by its label, for the dock suites. Two of them carried a
// byte-identical copy of this, which is how copies drift.
namespace aoui::testsupport {

// The checkbox labelled `text` anywhere under `parent`, or null.
[[nodiscard]] inline QCheckBox* switchNamed(const QWidget& parent, const QString& text) {
    for (QCheckBox* box : parent.findChildren<QCheckBox*>())
        if (box->text() == text)
            return box;
    return nullptr;
}

} // namespace aoui::testsupport
