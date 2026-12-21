#pragma once

#include <filesystem>
#include <functional>
#include <optional>

#include <QDateTime>
#include <QString>

namespace aoui::io {
class Project;
}
namespace aoui::model {
class XdbObject;
}

// The draft: what the editor would have lost.
//
// Everything else in this program is recoverable. The undo stack is not
// persisted, the canvas edits live only in the graph and the script buffer
// lives only in a QPlainTextEdit -- so a power cut, a segfault or a closed lid
// costs exactly the work since the last Ctrl+S. This writes that work down on a
// timer, somewhere the addon never sees it, and offers it back on the next
// open.
//
// TWO KINDS OF DRAFT, RESTORED DIFFERENTLY, and the asymmetry is real rather
// than an oversight:
//
//  * The SCRIPT draft is text, and text can be handed back through the editor's
//    buffer -- restoring it touches no file, marks the document modified and
//    leaves the decision (save or discard) where it was when the editor died.
//    That is what an autosave means everywhere else, and it costs nothing.
//
//  * The GRAPH draft is a tree of XDB files, and there is no buffer to put it
//    in: the editor edits objects, and objects are their files. Restoring it
//    therefore WRITES, so it writes the current state into a backup first and
//    the window offers to undo the restore. A destructive step announced and
//    reversible beats a draft that cannot be handed back at all.
namespace aoui::app {

// What lies in the draft folder of one addon.
struct Draft {
    bool exists = false;
    QDateTime written;      // when the draft was taken
    int xdbFiles = 0;       // objects in the graph mirror
    QString scriptPath;     // absolute path of the .lua it carries, empty for none
    QString addonLocation;  // the addon it is a draft OF, as the manifest spells it
    bool hasBackup = false; // a restore happened and can still be undone
};

// The draft folder of one addon and everything done to it. Cheap to construct
// (it only spells paths); nothing is created until write() is called.
class DraftStore {
public:
    explicit DraftStore(std::filesystem::path addonLocation);

    [[nodiscard]] const std::filesystem::path& dir() const { return m_dir; }

    // What is on disk for this addon, without loading any of it. `exists` stays
    // false for a folder without a readable manifest -- a half-written draft is
    // no draft.
    [[nodiscard]] Draft peek() const;

    struct Written {
        int xdbFiles = 0;
        bool script = false;
        bool ok = false;
    };
    // Take a draft. `project`/`root` null means the graph is clean and its
    // mirror is not refreshed (the previous one, if any, is dropped); an empty
    // `scriptPath` means no script buffer is dirty. Writing nothing at all
    // discards the draft, because a draft of nothing is what a saved document
    // has.
    [[nodiscard]] Written write(io::Project* project, model::XdbObject* root,
                                const QString& scriptPath, const QString& scriptText) const;

    // The script the draft carries, as it was typed. Nothing when it holds none.
    [[nodiscard]] std::optional<QString> scriptText() const;

    struct Restored {
        int files = 0; // put in place
        int same = 0;  // already there, byte for byte: left alone
        bool ok = false;
    };
    // Put the graph mirror over the addon's own files, keeping what was there
    // in the draft's backup folder. Only the files the draft holds are touched,
    // and of those only the ones that differ: the mirror carries every file of
    // the addon, the untouched ones as they are on disk, and a restore that
    // rewrote those would be a change to a file nobody edited.
    [[nodiscard]] Restored restoreGraph(std::function_ref<void()> verify = [] {}) const;
    // Put the backup back where it came from -- the undo of the line above.
    [[nodiscard]] Restored undoRestore(std::function_ref<void()> verify = [] {}) const;

    // Drop everything (including a backup): the document was saved, or the
    // person said they do not want it.
    void discard() const;

private:
    [[nodiscard]] Written writeContents(io::Project* project, model::XdbObject* root,
                                        const QString& scriptPath, const QString& scriptText) const;
    [[nodiscard]] std::filesystem::path graphDir() const { return m_dir / "graph"; }
    [[nodiscard]] std::filesystem::path backupDir() const { return m_dir / "before-restore"; }
    [[nodiscard]] std::filesystem::path manifestFile() const { return m_dir / "draft.json"; }
    [[nodiscard]] std::filesystem::path scriptFile() const { return m_dir / "script.txt"; }

    std::filesystem::path m_addon;
    std::filesystem::path m_dir;
};

// The newest modification time among the addon's own XDB files, or an invalid
// QDateTime when there are none. What a draft is compared against: a draft
// older than the addon was superseded by a save (possibly from another window)
// and offering it would hand back work that was already redone.
[[nodiscard]] QDateTime addonNewestWrite(const std::filesystem::path& addonLocation);

} // namespace aoui::app
