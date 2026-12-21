#pragma once

#include <cstdint>
#include <string>
#include <vector>

// What a save pass is asked to write and what it answers -- apart from
// io/project.h so that a header can name the answer without the loader.
namespace aoui::io {

// Whether a project remembers what each object it loads would be saved as.
//
// Remembering is what lets a save tell a changed object from an untouched one
// (SaveScope::Changed). It costs one serialization per loaded file -- on the
// largest addon of the corpus, 797 files, 58 ms on top of a 79 ms load -- so
// it is asked for by the one loader that goes on to save what a person edited
// (the editor's document), and not by the readers: validation, the emulator,
// a screenshot, a corpus run.
enum class LoadedDocuments : std::uint8_t { Forget, Remember };

// Which files a save pass writes.
enum class SaveScope : std::uint8_t {
    // Only the objects that no longer serialize to what they did when they
    // were loaded (or last saved), plus those the project has no such memory
    // of -- never loaded, or loaded under LoadedDocuments::Forget -- and those
    // whose file is gone. An untouched file keeps its bytes. A changed one
    // keeps its author's text too -- formatting, comments, tags the model has
    // no field for -- with the changes made in it (io/xml_patch.h), under a
    // project that remembers (LoadedDocuments::Remember); it is written whole,
    // in the editor's spelling, only where that cannot be done, and the
    // result names each such file.
    Changed,
    // Every reachable object, the way every save used to: the whole addon
    // comes out in the editor's own spelling.
    Everything,
};

// Why a changed file -- or a list in it -- was written in the editor's
// spelling instead of having the changes made in its author's text.
enum class WhyRespelled : std::uint8_t {
    NotUtf8,    // the file is in another encoding
    Markup,     // a declaration, or markup the patcher does not take apart
    NotRead,    // the file as it stands is not well-formed (read after repair, or not at all)
    OtherType,  // the file holds an object of another type
    Unverified, // the file with the changes made did not read back as the object
    // Not the file, a list in it: its Items could not be told apart (one of
    // them reads as nothing, or there are too many to align), and the list
    // alone was written whole. The rest of the file is its author's.
    ListOnly,
};

struct RespelledFile {
    std::string path{};
    WhyRespelled why = WhyRespelled::Markup;
};

// What a save pass did.
struct SaveResult {
    int written = 0;
    int unchanged = 0; // objects whose file was left as it is (SaveScope::Changed)
    // Of the written: files that had a text of their author's, and how that
    // went -- kept, with the changes made in it, or replaced by the editor's
    // own spelling of the whole document. A new file is neither.
    int patched = 0;
    int rewritten = 0;
    // The rewritten files, and why the text of each was not kept -- and the
    // patched ones in which a list was written whole (WhyRespelled::ListOnly).
    std::vector<RespelledFile> respelled{};
    int errors = 0;
    int outside = 0; // Project::snapshotTree(): objects that do not live under location()
    // The first failed write of the pass, in words: the path, and what the
    // file system (or the document) said. Empty when ok().
    std::string firstError;
    [[nodiscard]] constexpr bool ok() const { return errors == 0; }
};

// Why a Save As did not happen. In every case the project is where it was and
// the graph is what it was; only WriteFailed leaves anything behind -- a copy
// at the target that lacks the files named in the diagnostics.
enum class SaveAsRefusal : std::uint8_t {
    InsideSource, // the target is the source or a folder inside it
    CopyFailed,   // the tree could not be copied to the target
    WriteFailed,  // the copy is there, some of the changed files are not in it
};

} // namespace aoui::io
