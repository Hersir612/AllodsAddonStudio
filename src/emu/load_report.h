#pragma once

#include <cstddef>
#include <vector>

#include <QStringList>

#include "emu/lua_vm.h" // ScriptError

namespace aoui::emu {

// What one load pass produced. Script failures are collected rather than
// fatal: a broken third script must not hide what the first two reported.
//
// In a header of its own because the EDITOR keeps one: a report is asked for
// long after the load, by a tab somebody opens. Reaching it through
// addon_runtime.h would drag the whole runtime -- and with it the model layer --
// into a moc'd header, where a second declaration of a model metatype is a hard
// error (see the note in app/ObjectTreePanel.h). One small header instead.
struct LoadReport {
    int scriptsRun = 0;
    int commonScriptsRun = 0;
    // Whether the descriptor asked for the client's CoreScripts. False is the
    // ordinary case for a published addon: none of the four in the corpus
    // declare the flag, and the client then gives them the native layer only.
    bool commonScriptsUsed = false;
    int scriptsMissing = 0;
    // Widgets the sandbox had to duplicate because the document referenced one
    // file from several parents (see GraphSnapshot::instantiate).
    std::size_t widgetsUnshared = 0;
    std::vector<ScriptError> errors;
    QString setupError{};
    QStringList mixedEncodingFiles{};

    [[nodiscard]] bool ok() const { return errors.empty() && scriptsMissing == 0; }
};

} // namespace aoui::emu
