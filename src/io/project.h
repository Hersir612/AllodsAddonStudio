#pragma once

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDomDocument>
#include <QFile>
#include <QIODevice>
#include <QSaveFile>
#include <QString>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/game_resources.h"
#include "io/save_result.h"
#include "io/xml_patch.h"
#include "io/xml_repair.h"
#include "model/registry.h"
#include "model/serialize_context.h"
#include "model/xdb_object.h"
#include "model/xml.h"

// The filesystem / href-graph layer: the C++ port of the C# Project + the
// XdbObject.loadedObjects cache. Loads an addon as a graph of shared objects
// wired through href links, and saves the whole graph back, each object to its
// own file with game-ready relative hrefs.
namespace aoui::io {

namespace fs = std::filesystem;

class Project {
    friend class ProjectSnapshot;

public:
    // A categorized load failure, surfaced in the Output log (mirrors the C#
    // Logger.LogError categories + ErrorCount).
    struct Diagnostic {
        enum class Kind : std::uint8_t {
            MissingFile,
            ParseError,
            UnknownType,
            TypeMismatch,
            SaveError,
            // A "/Mods/..." reference the editor could not follow: no game data
            // folder is configured, or the file is not under the one that is.
            // Not the addon's fault and not fatal -- the graph loads without it,
            // exactly as it did before game resources were resolvable at all.
            IngameUnresolved,
            // The file was read, but only after xml_repair.h respelled a
            // mismatched closing tag. The object is whole; the file deserves
            // a hand on it. Warning, not error: the client reads such a file.
            RepairedMarkup,
            // A field whose text is not a value of its type (`<Priority>high`,
            // an enum name nobody declared, a number the field cannot hold).
            // The field took its default. A save keeps the file's own word for
            // as long as the field is left alone (it changes only what
            // changed); it is replaced by the default when the field is
            // edited, or when the file has to be written whole -- a warning
            // for that reason: the object is whole, the file deserves a look.
            BadValue,
        };
        Kind kind;
        std::string detail; // the offending path / tag (+ referrer context)

        // Whether this diagnostic says the addon is broken. Only in-game
        // resources, which live outside it, are excused.
        [[nodiscard]] static constexpr bool isError(Kind kind) {
            return kind != Kind::IngameUnresolved && kind != Kind::RepairedMarkup &&
                   kind != Kind::BadValue;
        }
    };

    // Whether a reference is being followed into the game's resources.
    enum class IngameFlag : std::uint8_t { No, Yes };

    explicit Project(fs::path location, LoadedDocuments loaded = LoadedDocuments::Forget)
        : location_{std::move(location)}, remember_{loaded} {}

    [[nodiscard]] const fs::path& location() const { return location_; }

    // Where "/..." hrefs resolve. Unset (the default) keeps the historical
    // behaviour: in-game references stay unresolved, and say so.
    void setGameResources(std::optional<GameResources> resources) {
        gameResources_ = std::move(resources);
    }
    [[nodiscard]] const std::optional<GameResources>& gameResources() const {
        return gameResources_;
    }

    // Failures collected during the last load() (and its transitive href graph).
    [[nodiscard]] const std::vector<Diagnostic>& diagnostics() const { return diagnostics_; }
    [[nodiscard]] int errorCount() const {
        return static_cast<int>(std::ranges::count_if(
            diagnostics_, [](const Diagnostic& d) { return Diagnostic::isError(d.kind); }));
    }

    // Load a single XDB file (and, transitively, everything it references).
    // Identical paths resolve to one shared instance ("same file == same
    // object").
    model::XdbObject* load(const fs::path& requested, IngameFlag ingame = IngameFlag::No) {
        if (base::canceled())
            return nullptr;
        // Allods addons are authored on Windows (case-insensitive); hrefs often
        // disagree in case with the file on disk (e.g. "warrior.(UITexture).xdb"
        // vs "Warrior.(UITexture).xdb"). Resolve case-insensitively so they load
        // on a case-sensitive filesystem the way the game would.
        const fs::path fullPath = resolveCaseInsensitive(requested);
        const std::string key = pathToUtf8(normalize(fullPath));
        if (const auto it = loaded_.find(key); it != loaded_.end())
            return it->second.get();

        if (base::currentJob())
            base::progress(toQString(fullPath.filename()), static_cast<int>(loaded_.size()));
        QFile file{toQString(fullPath)};
        if (!file.open(QIODevice::ReadOnly)) {
            recordOnce(key, Diagnostic::Kind::MissingFile, pathToUtf8(requested));
            return nullptr;
        }
        QDomDocument doc;
        const QByteArray bytes = file.readAll();
        bool markupRepaired = false;
        if (const QDomDocument::ParseResult parsed = doc.setContent(bytes); !parsed) {
            // One narrow class of authored damage the client tolerates and we
            // therefore must: a closing tag whose name matches nothing open
            // (StatManager's `<Name>BuildNameEdit</Text>`). Anything past that
            // stays a parse error -- xml_repair.h draws the line.
            const std::optional<QString> repaired =
                repairMismatchedClosers(QString::fromUtf8(bytes));
            if (!repaired.has_value() || !doc.setContent(*repaired)) {
                // Where the parser stopped in the file AS AUTHORED, in the
                // compiler's own spelling, so the line can be gone to.
                recordOnce(key, Diagnostic::Kind::ParseError,
                           pathToUtf8(fullPath) + ":" + std::to_string(parsed.errorLine) + ":" +
                               std::to_string(parsed.errorColumn) + ": " +
                               parsed.errorMessage.toStdString());
                return nullptr;
            }
            recordOnce(key, Diagnostic::Kind::RepairedMarkup, pathToUtf8(fullPath));
            markupRepaired = true;
        }

        const QDomElement root = doc.documentElement();
        std::unique_ptr<model::XdbObject> obj = model::createByTag(root.tagName().toStdString());
        if (!obj) {
            recordOnce(key, Diagnostic::Kind::UnknownType,
                       root.tagName().toStdString() + " (" + pathToUtf8(fullPath) + ")");
            return nullptr;
        }

        obj->file = pathToUtf8(fullPath.filename());
        obj->directory = fullPath.parent_path();
        // Everything reached from a game resource is one too, however it is
        // referenced: the prototype's own layers and textures are named
        // relatively, from inside the game's tree, and they are no more the
        // addon's to save, export or validate than the prototype itself.
        const bool asIngame = ingame == IngameFlag::Yes || loadingIngame_;
        obj->isIngame = asIngame;
        model::XdbObject* raw = obj.get();
        loaded_.emplace(key, std::move(obj)); // insert before reading body so cycles resolve

        reflect::xml::LoadCtx ctx = loadContext();
        ctx.referrerDir = raw->directory;
        // This file is the referrer while reading its body (for child diagnostics).
        const std::string prevParent =
            std::exchange(currentParent_, pathToUtf8(fullPath.filename()));
        const bool prevIngame = std::exchange(loadingIngame_, asIngame);
        raw->readBody(root, &ctx);
        loadingIngame_ = prevIngame;
        currentParent_ = prevParent;
        // What a save would write for this object as it was READ. A save
        // compares against it and leaves the file alone when the object still
        // says the same thing (see SaveScope::Changed). Taken after the body,
        // so every reference it spells already has its target's path.
        // Not for a file that was read only after its markup was repaired:
        // that file is NOT this object, and the next save has always been
        // what put a well-formed one in its place.
        if (!asIngame && !markupRepaired && remember_ == LoadedDocuments::Remember)
            loadedAs_.insert_or_assign(key, documentBytes(*raw));
        return raw;
    }

    // Persist `root` and everything reachable from it. Each failed write is
    // also a SaveError in diagnostics(), with the path and the reason.
    [[nodiscard]] SaveResult saveTree(model::XdbObject& root,
                                      SaveScope scope = SaveScope::Changed) {
        SavePass pass{.scope = scope, .writeRoot = {}, .result = {}, .saved = {}};
        save(root, pass);
        return std::move(pass.result);
    }

    // Write what saveTree() WOULD write, somewhere else, without touching the
    // graph or the addon.
    //
    // This is not Save As. Save As is a move: it copies the whole tree, rebases
    // every object's directory and leaves the project pointing at the new place
    // -- exactly wrong for a draft, which has to be written from under the
    // user's feet and leave no trace in what they are editing. Here only the
    // DESTINATION changes: each file lands at the same path relative to
    // `mirrorRoot` that it has relative to location(), and because the mirror
    // keeps the relative structure, the relative hrefs written into it (still
    // computed from each object's own directory) stay correct within it.
    //
    // An object outside location() is counted and skipped rather than written
    // to a guessed place -- there is normally none, and inventing a path for
    // one would put a file where nothing looks for it.
    //
    // The mirror is always whole: a draft that held only the changed files
    // would be a draft of nothing once the addon under it moved on.
    [[nodiscard]] SaveResult snapshotTree(model::XdbObject& root, const fs::path& mirrorRoot) {
        SavePass pass{.scope = SaveScope::Everything,
                      .writeRoot = normalize(mirrorRoot),
                      .result = {},
                      .saved = {}};
        save(root, pass);
        return std::move(pass.result);
    }

    // Save As: write the whole addon to a new root directory, self-contained.
    // Bulk-copies the source tree (binaries / texts / scripts), rebases every
    // object's and TextRef's directory old->new, then writes the XDBs of the
    // changed objects over the copy, with correct relative hrefs. On success
    // the project's location is newRoot, and the result is ok().
    //
    // `unsaved` are the objects of this graph the project never loaded (made
    // in the editor, not yet written): they move with it. Without them a new
    // widget kept its directory in the SOURCE, was written there, and the copy
    // referred to it by a path leading back out.
    //
    // The copy carries the untouched XDBs over byte for byte, and they stay
    // that way: what each object was loaded as moves to its new path with it.
    //
    // A refusal leaves the project where it was. When the copy was made but a
    // changed file could not be written into it (WriteFailed), the graph is
    // moved BACK: the editor goes on editing the source, with the changes it
    // has, instead of living in a folder that holds only part of them.
    [[nodiscard]] std::expected<SaveResult, SaveAsRefusal>
    saveTreeAs(model::XdbObject& root, const fs::path& newRoot,
               std::span<model::XdbObject* const> unsaved = {}) {
        const fs::path oldN = normalize(location_);
        const fs::path newN = normalize(newRoot);
        if (oldN == newN) { // same directory -> just an in-place save
            SaveResult inPlace = saveTree(root);
            if (!inPlace.ok())
                return std::unexpected(SaveAsRefusal::WriteFailed);
            return inPlace;
        }
        // Refuse a target inside the source (the recursive copy would loop).
        std::error_code ec;
        if (const fs::path rel = fs::relative(newN, oldN, ec); !ec && !rel.empty()) {
            const std::string s = pathToUtf8Generic(rel);
            if (s != ".." && !s.starts_with("../"))
                return std::unexpected(SaveAsRefusal::InsideSource);
        }

        fs::create_directories(newN, ec);
        if (ec)
            return std::unexpected(SaveAsRefusal::CopyFailed);
        // Note: a copy failure partway through may leave a partial tree at
        // newRoot; we report it and keep the project at the old location.
        fs::copy(oldN, newN,
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec)
            return std::unexpected(SaveAsRefusal::CopyFailed);

        // What the SOURCE files are remembered as, for the way back.
        const std::unordered_map<std::string, QByteArray> rememberedAtSource = loadedAs_;
        // A copy's borrowed text is dropped once its file is written; a pass
        // that then fails has to give it back along with the rest.
        const auto lentAtSource = lent_;
        moveGraph(root, unsaved, oldN, newN);
        location_ = newN;
        SaveResult written = saveTree(root); // relative hrefs recompute at the new paths
        if (written.ok())
            return written;

        moveGraph(root, unsaved, newN, oldN);
        location_ = oldN;
        loadedAs_ = rememberedAtSource;
        lent_ = lentAtSource;
        return std::unexpected(SaveAsRefusal::WriteFailed);
    }

    // Serialize an object to its XDB XML without touching the disk (children
    // stay hrefs to their existing files). Used by the editor's copy/paste.
    [[nodiscard]] QString objectToXml(model::XdbObject& src) {
        reflect::xml::SaveCtx ctx = spellingContext(src);
        return reflect::xml::writeDocument(src, &ctx);
    }

    // Materialize an object from XDB XML authored against `dir` (hrefs resolve
    // through the normal loader, so referenced files come back as shared
    // objects). The caller owns the result and must assign it a file name
    // before the next save. Returns null on parse/unknown-type failure.
    [[nodiscard]] std::unique_ptr<model::XdbObject> objectFromXml(const QString& xml,
                                                                  const fs::path& dir) {
        QDomDocument doc;
        if (!doc.setContent(xml))
            return nullptr;
        std::unique_ptr<model::XdbObject> obj =
            model::createByTag(doc.documentElement().tagName().toStdString());
        if (!obj)
            return nullptr;
        obj->directory = dir;
        reflect::xml::LoadCtx ctx = loadContext();
        ctx.referrerDir = dir;
        obj->readBody(doc.documentElement(), &ctx);
        return obj;
    }

    // The text `obj`'s file has, in its author's spelling: the file itself, or
    // the text lent to an object that has no file yet. Nothing when neither.
    [[nodiscard]] std::optional<QByteArray> spellingOf(const model::XdbObject& obj) const {
        if (const auto lent = lent_.find(&obj); lent != lent_.end())
            return lent->second;
        QFile file{toQString(obj.fullPath())};
        if (!file.open(QIODevice::ReadOnly))
            return std::nullopt;
        return file.readAll();
    }

    // Give `copy` -- an object made from another, not yet written -- the text
    // of the file it was copied from. Its own file is then that text with the
    // differences made in it, comments and all, instead of the editor's
    // spelling of the copy. Forgotten once the file is written: from then on
    // the file is the text.
    void lendSpelling(const model::XdbObject& copy, QByteArray text) {
        lent_.insert_or_assign(&copy, std::move(text));
    }
    void lendSpelling(const model::XdbObject&&, QByteArray) =
        delete ("the copy's address is the key: it has to outlive the project");

    // ---- path helpers (mirror C# Project) ---------------------------------

    [[nodiscard]] static std::string gameReadyRelative(const fs::path& referrerDir,
                                                       const fs::path& target) {
        return pathToUtf8Generic(fs::relative(target, referrerDir)); // forward slashes
    }

    [[nodiscard]] static fs::path resolveFull(const fs::path& referrerDir, const std::string& href) {
        return normalize(referrerDir / utf8ToPath(href));
    }

    [[nodiscard]] static constexpr bool isIngameHref(std::string_view href) {
        return href.starts_with('/');
    }

private:
    static fs::path normalize(const fs::path& p) { return p.lexically_normal(); }

    // One save pass: what it was asked to write, where, what it has done so
    // far and which objects it has been through. It lives on the stack of the
    // call that started the pass and is handed down by reference -- save()
    // recurses through the references it spells -- so no pass leaves anything
    // of itself in the project for the next one to find.
    struct SavePass {
        SaveScope scope = SaveScope::Changed;
        // Non-empty for snapshotTree(): the mirror this pass writes to.
        fs::path writeRoot;
        SaveResult result;
        std::unordered_set<std::string> saved; // dedup + cycle guard
        [[nodiscard]] bool isDraft() const { return !writeRoot.empty(); }
    };

    // The one spelling of "which file is this object" that loaded_, a pass's
    // `saved` and loadedAs_ agree on.
    [[nodiscard]] static std::string keyOf(const model::XdbObject& obj) {
        return pathToUtf8(normalize(obj.fullPath()));
    }

    // A save context that spells references and follows none: the document of
    // `obj` alone, with the same hrefs a save pass would write.
    [[nodiscard]] static reflect::xml::SaveCtx spellingContext(const model::XdbObject& obj) {
        reflect::xml::SaveCtx ctx;
        ctx.emitRef = [](const fs::path& referrerDir, model::XdbObject& target,
                         std::string_view stored) -> std::string {
            if (isIngameHref(stored))
                return std::string{stored}; // the game's own name, not ours to rewrite
            return gameReadyRelative(referrerDir, target.fullPath());
        };
        ctx.referrerDir = obj.directory;
        return ctx;
    }

    // Move every object of the graph from under `from` to the same place under
    // `to`, and both maps with them: an object is found by its path, and what
    // it was loaded as is remembered by its path.
    void moveGraph(model::XdbObject& root, std::span<model::XdbObject* const> unsaved,
                   const fs::path& from, const fs::path& to) {
        std::unordered_set<model::XdbObject*> done;
        std::unordered_map<std::string, QByteArray> remembered;
        const auto moveOne = [&](model::XdbObject& obj) {
            if (!done.insert(&obj).second)
                return;
            const std::string oldKey = keyOf(obj);
            obj.rebasePaths(from, to);
            if (const auto was = loadedAs_.find(oldKey); was != loadedAs_.end())
                remembered.insert_or_assign(keyOf(obj), std::move(was->second));
        };
        std::unordered_map<std::string, std::unique_ptr<model::XdbObject>> rekeyed;
        for (auto& obj : loaded_ | std::views::values) {
            moveOne(*obj);
            std::string key = keyOf(*obj);
            rekeyed.insert_or_assign(std::move(key), std::move(obj));
        }
        for (model::XdbObject* const obj : unsaved)
            if (obj != nullptr)
                moveOne(*obj);
        moveOne(root); // built in memory, if it was not loaded
        loaded_ = std::move(rekeyed);
        loadedAs_ = std::move(remembered);
    }

    // The bytes a save would put in `obj`'s file, as the object stands.
    [[nodiscard]] static QByteArray documentBytes(const model::XdbObject& obj) {
        reflect::xml::SaveCtx ctx = spellingContext(obj);
        return reflect::xml::writeDocument(obj, &ctx).toUtf8(); // toUtf8 emits no byte-order mark
    }

    // Record a failure once per offending key, tagging the referrer file when
    // one is being read (so the user can find the bad reference).
    void recordOnce(const std::string& key, Diagnostic::Kind kind, std::string detail) {
        if (!failed_.insert(key).second)
            return;
        if (!currentParent_.empty())
            detail += " (referenced by " + currentParent_ + ")";
        diagnostics_.push_back({.kind = kind, .detail = std::move(detail)});
    }

    // Follow a "/Mods/..." reference into the game's resources. Without a data
    // root there is nothing to follow it to, and that is worth saying once per
    // href rather than silently dropping the reference the way this did for
    // every in-game href before.
    model::XdbObject* loadIngame(const std::string& href) {
        if (!gameResources_.has_value()) {
            recordOnce("IG:" + href, Diagnostic::Kind::IngameUnresolved,
                       href + " (no game resources folder is set)");
            return nullptr;
        }
        const std::expected<fs::path, GameResources::Error> resolved =
            gameResources_->resolve(href);
        if (!resolved.has_value()) {
            recordOnce("IG:" + href, Diagnostic::Kind::IngameUnresolved,
                       href + (resolved.error() == GameResources::Error::NotFound
                                   ? " (not under " + pathToUtf8(gameResources_->root()) + ")"
                                   : " (not a usable game resource name)"));
            return nullptr;
        }
        return load(*resolved, IngameFlag::Yes);
    }

    // Where this pass writes `obj`: its own file, or the mirror of it under
    // the pass's writeRoot. Nothing when a snapshot pass reaches an object from
    // outside the addon (see snapshotTree).
    [[nodiscard]] std::optional<fs::path> writePathFor(const model::XdbObject& obj,
                                                       const SavePass& pass) const {
        fs::path full = obj.fullPath();
        if (!pass.isDraft())
            return full;
        std::error_code ec;
        const fs::path rel = fs::relative(normalize(full), normalize(location_), ec);
        if (ec || rel.empty())
            return std::nullopt;
        const std::string spelled = pathToUtf8Generic(rel);
        if (spelled == ".." || spelled.starts_with("../"))
            return std::nullopt;
        return pass.writeRoot / rel;
    }

    // One failed write. Counted in the pass's result either way; named in
    // diagnostics_ only for a real save: a draft that could not be written is
    // not an error of the addon, and putting it there would inflate the error
    // count the window shows.
    // `reason` is what went wrong when it is not simply "the file system said
    // no" -- the one case so far being text the document could not carry.
    void recordWriteFailure(SavePass& pass, const fs::path& full, const QString& reason = {}) {
        const std::string said =
            reason.isEmpty() ? pathToUtf8(full) : pathToUtf8(full) + ": " + reason.toStdString();
        if (!pass.isDraft())
            diagnostics_.push_back({.kind = Diagnostic::Kind::SaveError, .detail = said});
        if (pass.result.firstError.empty())
            pass.result.firstError = said;
        ++pass.result.errors;
    }

    // Put `bytes` in `full`; on failure, what the file system said.
    //
    // A real save goes through a temporary file renamed over the old one, so a
    // write that cannot finish (a full disk, a kill) leaves the file that was
    // there. The price is the rename: a hard link to the old file is cut and
    // the new file belongs to whoever saved it. Where no temporary can be made
    // (a directory that takes no new files) the write falls back to in place,
    // and THERE a write that cannot finish does leave a torn file -- which is
    // why save() forgets what the file was before it calls this.
    //
    // A draft is written in place: it is every file of the addon on a timer,
    // and the fsync a QSaveFile commits with, once per file on the interface
    // thread, is a price nothing there pays for. A draft file that did not
    // reach the disk is counted, and the store then does not offer the draft.
    [[nodiscard]] static std::expected<void, QString>
    writeFile(const SavePass& pass, const fs::path& full, const QByteArray& bytes) {
        if (!pass.isDraft()) {
            QSaveFile file{toQString(full)};
            file.setDirectWriteFallback(true);
            // binary: LF preserved, no BOM
            if (!file.open(QIODevice::WriteOnly))
                return std::unexpected(file.errorString());
            if (file.write(bytes) != bytes.size()) {
                const QString said = file.errorString();
                file.cancelWriting();
                return std::unexpected(said);
            }
            if (!file.commit())
                return std::unexpected(file.errorString());
            return {};
        }
        QFile file{toQString(full)};
        if (!file.open(QIODevice::WriteOnly))
            return std::unexpected(file.errorString());
        // The write lands in QFile's buffer; whether it reached the disk is
        // what flush() answers.
        if (file.write(bytes) != bytes.size() || !file.flush())
            return std::unexpected(file.errorString());
        return {};
    }

    void save(model::XdbObject& obj, SavePass& pass) {
        if (base::canceled() || obj.isIngame || !obj.shouldSave())
            return;
        const std::string key = keyOf(obj);
        if (!pass.saved.insert(key).second)
            return; // already written this pass (dedup + cycle guard)

        const std::optional<fs::path> target = writePathFor(obj, pass);
        if (!target.has_value()) {
            ++pass.result.outside;
            return;
        }
        const fs::path& full = *target;
        if (base::currentJob())
            base::progress(toQString(full.filename()), static_cast<int>(pass.saved.size()));

        reflect::xml::SaveCtx ctx = saveContext(pass);
        ctx.referrerDir = obj.directory;
        const reflect::xml::WrittenDocument document =
            reflect::xml::writeDocumentChecked(obj, &ctx);
        // A file that is not what the model holds is not written at all: the
        // one on disk stays as it was, and the diagnostic says which character
        // class the text could not carry. Saving a silently shortened string
        // would look like success and read back as a different document.
        // A draft is the exception: it is a copy for after a
        // crash, a shortened string in it beats no draft at all, and refusing
        // would leave the mirror without this file under a manifest that says
        // the draft is whole.
        if (!document.loss.isEmpty() && !pass.isDraft()) {
            recordWriteFailure(pass, full, document.loss);
            return;
        }

        const QByteArray bytes = document.xml.toUtf8(); // toUtf8 emits no byte-order mark
        // The object says what it said when it was read, and the file it was
        // read from is still there: that file is already this object, in its
        // author's own spelling, and stays untouched. (The references of an
        // unchanged object were still followed above -- its children are
        // judged each on their own.)
        if (pass.scope == SaveScope::Changed) {
            std::error_code ec;
            if (const auto was = loadedAs_.find(key);
                was != loadedAs_.end() && was->second == bytes && fs::exists(full, ec)) {
                ++pass.result.unchanged;
                return;
            }
        }

        if (!stage_ && full.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(full.parent_path(), ec);
            if (ec) {
                recordWriteFailure(pass, full);
                return;
            }
        }
        const Spelled spelled = spelledFor(obj, key, bytes, pass);
        if (spelled.how == Spelled::How::AsItIs) {
            // The file already reads as this object, word for word of its own
            // -- the project had no memory of it, or the file was changed on
            // disk into what the object says. It is remembered as that now.
            ++pass.result.unchanged;
            loadedAs_.insert_or_assign(key, bytes);
            return;
        }
        // Until the write is known to have succeeded the file is not known to
        // be anything: an in-place write that fails leaves it torn, and the
        // object taken back to what it was must not pass for "unchanged" then.
        if (!pass.isDraft())
            loadedAs_.erase(key);
        if (const std::expected<void, QString> wrote =
                stage_ ? stage_(full, spelled.text) : writeFile(pass, full, spelled.text);
            !wrote) {
            recordWriteFailure(pass, full, wrote.error());
            return;
        }
        // Counted once the file is there: what is said of a written file is
        // not said of one that was not written.
        ++pass.result.written;
        if (spelled.how == Spelled::How::Patched)
            ++pass.result.patched;
        if (spelled.how == Spelled::How::Whole)
            ++pass.result.rewritten;
        if (spelled.why.has_value())
            pass.result.respelled.push_back(
                {.path = pathToUtf8(obj.fullPath()), .why = *spelled.why});
        // From here on the file IS this object, whichever spelling it was
        // written in -- what is remembered is what the object says, not the
        // text. A draft is not the file.
        if (!pass.isDraft()) {
            lent_.erase(&obj);
            if (remember_ == LoadedDocuments::Remember)
                loadedAs_.insert_or_assign(key, bytes);
        }
    }

    // What the serializer writes for the object `xml` reads into, or nothing
    // when it is not a document the loader reads. A reading, not a load: a
    // reference is followed only to an object this project already holds, so
    // no file is read (the path of a reference is looked up, for its case),
    // nothing joins the graph and nothing is reported. (A reference to
    // anything else keeps the href it was written with -- which is what a
    // save writes for it too.) It relies on a loaded object keeping its file
    // name: the editor renames widgets, never their files.
    [[nodiscard]] std::optional<QByteArray> reading(const QByteArray& xml,
                                                    const fs::path& dir) const {
        QDomDocument doc;
        if (!doc.setContent(xml))
            return std::nullopt;
        const QDomElement root = doc.documentElement();
        const std::unique_ptr<model::XdbObject> obj =
            model::createByTag(root.tagName().toStdString());
        if (!obj)
            return std::nullopt;
        obj->directory = dir;
        reflect::xml::LoadCtx ctx;
        ctx.referrerDir = dir;
        ctx.resolveRef = [this](const fs::path& referrerDir,
                                const std::string& href) -> model::XdbObject* {
            if (href.empty() || isIngameHref(href))
                return nullptr;
            const auto held = loaded_.find(
                pathToUtf8(normalize(resolveCaseInsensitive(resolveFull(referrerDir, href)))));
            return held == loaded_.end() ? nullptr : held->second.get();
        };
        obj->readBody(root, &ctx);
        return documentBytes(*obj);
    }

    [[nodiscard]] static constexpr WhyRespelled whyNotKept(const NotKept& refusal) {
        switch (refusal.why) {
        case KeepRefusal::BaseNotRead:
            return WhyRespelled::NotRead;
        case KeepRefusal::Unverified:
            return WhyRespelled::Unverified;
        case KeepRefusal::NoPlan:
            break;
        }
        if (refusal.plan == PatchRefusal::Encoding)
            return WhyRespelled::NotUtf8;
        if (refusal.plan == PatchRefusal::RootDiffers)
            return WhyRespelled::OtherType;
        return WhyRespelled::Markup;
    }

    // The text to put in `obj`'s file for the document `bytes`.
    //
    // Where the object has a text of its author's -- its file, or the one
    // lent to a copy -- that text with the changes made in it; `bytes`, the
    // editor's own spelling of the whole document, where there is none or
    // where the changes could not be made in it (and the result then says
    // which file and why). Only under a project that remembers, and never
    // for a pass asked to write everything out: that one is asked for the
    // editor's spelling.
    //
    // A draft mirrors what a save WOULD leave: an object that still says what
    // its file says is the file, byte for byte.
    //
    // The answer says which it was; nothing is counted here -- the file is
    // not written yet.
    struct Spelled {
        enum class How : std::uint8_t {
            AsItIs,  // the file already is the text it would get: nothing to write
            Plain,   // the editor's spelling, of an object with no author's text (or not asked to
                     // keep it)
            Patched, // the author's text with the changes made in it
            Whole,   // the editor's spelling, over an author's text that could not be kept
        };
        QByteArray text{};
        How how = How::Plain;
        // Whole: why. Patched: ListOnly when a list in it was written whole.
        std::optional<WhyRespelled> why{};
    };

    [[nodiscard]] Spelled spelledFor(const model::XdbObject& obj, const std::string& key,
                                     const QByteArray& bytes, const SavePass& pass) const {
        if (remember_ != LoadedDocuments::Remember ||
            (pass.scope != SaveScope::Changed && !pass.isDraft()))
            return {.text = bytes};
        std::optional<QByteArray> base = spellingOf(obj);
        if (!base.has_value())
            return {.text = bytes};
        const bool lent = lent_.contains(&obj);
        if (const auto was = loadedAs_.find(key);
            pass.isDraft() && was != loadedAs_.end() && was->second == bytes && !lent)
            return {.text = std::move(*base)};
        const fs::path& dir = obj.directory;
        std::expected<Kept, NotKept> kept = keepSpelling(
            *base, bytes, [this, &dir](const QByteArray& xml) { return reading(xml, dir); });
        if (!kept.has_value())
            return {.text = bytes, .how = Spelled::How::Whole, .why = whyNotKept(kept.error())};
        if (!pass.isDraft() && kept->text == *base && !lent)
            return {.how = Spelled::How::AsItIs};
        return {.text = std::move(kept->text),
                .how = Spelled::How::Patched,
                .why = kept->listsRespelled > 0 ? std::optional{WhyRespelled::ListOnly}
                                                : std::nullopt};
    }

    // The context is the pass's: it refers to `pass`, and is made and dropped
    // inside one save() of it.
    reflect::xml::SaveCtx saveContext(SavePass& pass) {
        reflect::xml::SaveCtx ctx;
        ctx.emitRef = [this, &pass](const fs::path& referrerDir, model::XdbObject& target,
                                    std::string_view stored) -> std::string {
            if (isIngameHref(stored)) {
                // A game resource: written back under the game's own name, and
                // never persisted -- save() refuses in-game objects anyway.
                return std::string{stored};
            }
            const std::string href = gameReadyRelative(referrerDir, target.fullPath());
            save(target, pass); // recurse
            return href;
        };
        return ctx;
    }

    reflect::xml::LoadCtx loadContext() {
        reflect::xml::LoadCtx ctx;
        ctx.resolveRef =
            [this](const fs::path& referrerDir, const std::string& href) -> model::XdbObject* {
            if (href.empty())
                return nullptr;
            if (isIngameHref(href))
                return loadIngame(href); // lives outside the addon, if anywhere
            return load(resolveFull(referrerDir, href));
        };
        ctx.onTypeMismatch = [this](const std::string& href, std::string_view expected,
                                    const model::XdbObject& got) {
            recordOnce("TM:" + href + ":" + std::string(expected), Diagnostic::Kind::TypeMismatch,
                       std::string(expected) + " expected, got " + std::string(got.xdbType()) +
                           " (" + href + ")");
        };
        // currentParent_ is read when the report is made, not when the context
        // is: it names the file whose body is being read at that moment.
        ctx.onBadValue = [this](const QString& field, const QString& text) {
            // The game's own files are not the author's to fix, and are never
            // saved -- there is no word of theirs for a save to overwrite.
            if (loadingIngame_)
                return;
            const std::string said = field.toStdString() + " = \"" + text.toStdString() + "\"";
            // Not through recordOnce: that tags "referenced by <file>", and the
            // file here is the one that holds the value, not one that refers to it.
            if (!failed_.insert("BV:" + currentParent_ + ":" + said).second)
                return;
            diagnostics_.push_back(
                {.kind = Diagnostic::Kind::BadValue,
                 .detail = (currentParent_.empty() ? std::string() : currentParent_ + ": ") +
                           said + " is not a value of the field; the default is used"});
        };
        return ctx;
    }

    std::function<std::expected<void, QString>(const fs::path&, const QByteArray&)> stage_;
    fs::path location_;
    LoadedDocuments remember_ = LoadedDocuments::Forget;
    std::unordered_map<std::string, std::unique_ptr<model::XdbObject>> loaded_;
    // The document each object serialized to when it was read, or when it was
    // last written -- by its path, the way loaded_ is keyed (moveGraph keeps
    // the two in step). Empty under
    // LoadedDocuments::Forget, and every save then writes everything.
    std::unordered_map<std::string, QByteArray> loadedAs_;
    // The author's text of the file an object was COPIED from, for an object
    // that has no file of its own yet (lendSpelling). By the object, not by
    // its path: a copy is renamed and moved before it is ever written. The
    // pointer is a key and is never followed -- and it has to outlive this
    // project, which the one lender sees to: AddonDocument keeps every copy
    // it makes until it replaces the project. A copy that is never saved
    // keeps its text here until then.
    std::unordered_map<const model::XdbObject*, QByteArray> lent_;
    std::vector<Diagnostic> diagnostics_; // load failures for the Output log
    std::unordered_set<std::string> failed_; // dedup key for diagnostics_
    std::string currentParent_;              // file being read (referrer context)
    std::optional<GameResources> gameResources_; // where "/..." hrefs resolve, if anywhere
    bool loadingIngame_ = false;                 // inside a game resource's own subtree
};

} // namespace aoui::io
