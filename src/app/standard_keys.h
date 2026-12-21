#pragma once

#include <QKeySequence>
#include <QList>

namespace aoui::app {

// A standard key, plus the sequence the user guide promises for it when the
// platform's own table leaves it out. Qt binds QKeySequence::Quit to nothing
// under the Windows keyboard scheme -- the platform this editor's users play
// on, and the scheme the offscreen platform uses too -- so the menu offered
// "Exit" without the Ctrl+Q the guide lists. (SaveAs has Ctrl+Shift+S there
// already; it goes through here as well, so that no table can drop it.) The
// platform's own sequences stay first: the first is the one the menu shows and
// the shortcut overrides page edits.
//
// Not for a key the editor's text views handle themselves (Undo, Redo, Copy):
// a sequence the platform does not call Redo is not claimed by a text view's
// ShortcutOverride, and the window's action would answer it instead -- redoing
// a widget edit while the user types in a script.
[[nodiscard]] inline QList<QKeySequence> standardKeyOr(QKeySequence::StandardKey key,
                                                       const QKeySequence& documented) {
    QList<QKeySequence> keys = QKeySequence::keyBindings(key);
    if (!keys.contains(documented))
        keys.append(documented);
    return keys;
}

} // namespace aoui::app
