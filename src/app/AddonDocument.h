#pragma once

#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <QByteArray>
#include <QObject>
#include <QString>

#include "io/save_result.h"

class QTemporaryDir;

namespace aoui::io {
class Project;
}
namespace aoui::model {
class XdbObject;
class Widget;
}

namespace aoui::app {

// Owns the open addon's object graph (the io::Project, its root, in-editor-created
// objects and any archive extraction dir) plus the widget clipboard. It performs
// the pure-model operations -- load / save / Save-As, deep-copy of a widget
// subtree, clipboard serialize/materialize -- and holds no UI. MainWindow drives
// it and refreshes the views after each change (there is no view coupling here).
class AddonDocument : public QObject {
    Q_OBJECT

public:
    explicit AddonDocument(QObject* parent = nullptr);
    ~AddonDocument() override; // out-of-line: unique_ptr members hold incomplete types

    // Sole owner of the open addon's graph (and a QObject): copying/moving is meaningless.
    AddonDocument(const AddonDocument&) = delete("the document owns the open addon graph");
    AddonDocument& operator=(const AddonDocument&) = delete("the document owns the open addon graph");
    AddonDocument(AddonDocument&&) = delete("the document owns the open addon graph");
    AddonDocument& operator=(AddonDocument&&) = delete("the document owns the open addon graph");

    [[nodiscard]] io::Project* project() const { return m_project.get(); }
    [[nodiscard]] model::XdbObject* root() const { return m_root; }
    [[nodiscard]] bool isOpen() const { return m_project != nullptr && m_root != nullptr; }

    // Replace the graph by loading `rootFile` from `location`. Afterwards
    // project()/root() reflect the new graph (root() is null on failure);
    // categorized failures live on project()->diagnostics().
    void load(const std::filesystem::path& location, const std::filesystem::path& rootFile);
    void adoptProject(std::unique_ptr<io::Project> project, model::XdbObject* root);
    // Show an already-built in-memory graph (demo hooks); drops any project.
    void setInMemoryRoot(model::XdbObject* root);
    // Keep an archive's extraction dir alive while its addon stays open (replacing
    // it frees the previous one).
    void adoptArchive(std::unique_ptr<QTemporaryDir> dir);
    [[nodiscard]] bool isTemporary() const { return m_archiveDir != nullptr; }
    [[nodiscard]] bool inExtractionDir(const std::filesystem::path& path) const;
    // Load an extra file into the current graph (Ref / "Add from file…").
    [[nodiscard]] model::XdbObject* loadInto(const std::filesystem::path& file);
    // Take ownership of an object created in the editor (kept alive with the graph).
    void own(std::unique_ptr<model::XdbObject> obj);

    // Save the reachable graph in place -- the files whose objects changed.
    // The result counts what was written, what was left alone and the NEW
    // write errors (each also a diagnostic appended to project()).
    [[nodiscard]] io::SaveResult saveTree();
    // Copy the graph into `target`, rebasing every path -- the objects made in
    // the editor and not yet written included. On a refusal the document is
    // where it was, with the changes it had (see io::SaveAsRefusal).
    [[nodiscard]] std::expected<io::SaveResult, io::SaveAsRefusal>
    saveTreeAs(const std::filesystem::path& target);

    // Quick-add ("Add Widget", Ctrl+Return): a blank widget of type `tag` with
    // the default placement and a grey placeholder layer, both given free file
    // names in <root>/Widgets (every widget and layer is its own XDB file --
    // a file-less object in the graph cannot be saved) and kept alive here.
    // The caller attaches the result (normally via AttachWidgetCommand); the
    // files are written by the next saveTree() that reaches it.
    [[nodiscard]] std::expected<model::Widget*, QString> quickAddWidget(std::string_view tag);

    // Deep-copy a widget subtree: fresh objects with free "_copy" file names,
    // shared layers/textures, Children cloned recursively. The clones are kept
    // alive here (written by the next saveTree). Null for an unsaved widget.
    // A clone's file is its source's file with the differences made in it --
    // the author's comments and layout are copied with the widget.
    [[nodiscard]] model::Widget* cloneTree(model::Widget& src);

    // Widget clipboard: the copied subtree as XDB XML (hrefs into files on disk),
    // so it survives deletion of the original.
    void copyToClipboard(model::Widget& w); // non-const: serialization writes through Project
    [[nodiscard]] bool hasClipboard() const { return !m_clipXml.isEmpty(); }
    // Materialize the clipboard against the live graph (null if it no longer
    // loads); the caller typically cloneTree()s the result before attaching.
    [[nodiscard]] std::unique_ptr<model::XdbObject> materializeClipboard() const;
    // The clipboard as a fresh subtree, ready to attach: materialized, then
    // deep-copied the way cloneTree does. The copy's file is written from the
    // text the copied widget's file had WHEN IT WAS COPIED, so the comments
    // come along even if the original is gone by now (its children are copied
    // from their files as they are at the paste). Null if the clipboard is
    // empty or no longer loads.
    [[nodiscard]] model::Widget* pasteClipboard();

    // Property clipboard: a detached Widget holding the Widget-base "style" of a
    // copied widget (Placement, layers, flags...), for Paste Properties.
    void copyProperties(const model::Widget& w);
    [[nodiscard]] bool hasPropertyClipboard() const { return m_propClip != nullptr; }
    [[nodiscard]] const model::Widget* propertyClipboard() const { return m_propClip.get(); }

    // Name claiming for in-editor objects whose files are written on Ctrl+S,
    // not immediately: an fs::exists probe alone would hand the same free name
    // out twice. Lower-cased full paths; cleared on load(). A name stays
    // claimed after undo — the next add takes N+1, which keeps one file per
    // live object through undo/redo cycles. Callers creating file-backed
    // objects outside this class (prototype insert) probe with fileTaken and
    // claimFile the name they settle on.
    [[nodiscard]] bool fileTaken(const std::filesystem::path& p) const;
    void claimFile(const std::filesystem::path& p);

private:
    // cloneTree, with the author's text the clone's file is to be made from
    // (nothing: the editor's own spelling).
    [[nodiscard]] model::Widget* cloneTreeFrom(model::Widget& src,
                                               std::optional<QByteArray> authored);

    std::unique_ptr<io::Project> m_project;
    model::XdbObject* m_root = nullptr;                     // owned by m_project
    std::vector<std::unique_ptr<model::XdbObject>> m_owned; // widgets created in-editor
    std::unordered_set<std::string> m_claimedFiles;
    // Extraction dir of an addon opened from an archive; lives while that addon
    // stays open, auto-removed when replaced or on exit.
    std::unique_ptr<QTemporaryDir> m_archiveDir;
    QString m_clipXml;
    std::filesystem::path m_clipDir;
    std::string m_clipFile; // the source widget's file name (for the copy's name)
    // The source widget's file as its author wrote it, at the time of the copy.
    std::optional<QByteArray> m_clipAuthored;
    std::unique_ptr<model::Widget> m_propClip; // detached style for Paste Properties
};

} // namespace aoui::app
