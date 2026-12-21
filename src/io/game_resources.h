#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/fs_util.h"

// Where an in-game href points on THIS machine.
//
// An addon may reference resources that belong to the game rather than to
// itself, and it names them absolutely: "/Mods/SampleCommon/Elements/Corks/
// EmptyScalingLayer.(WidgetLayerSimpleTexture).xdb". The client resolves that
// against its own data root; the editor has no such root of its own, so it is a
// setting -- and everything here is about turning one of those names into a file
// on disk, safely, or saying honestly that it cannot.
//
// Deliberately free of the object graph: this layer answers "which file" and
// nothing else, so it is testable without a Project, a document or a window.
namespace aoui::io {

namespace fs = std::filesystem;

// Something that can turn an in-game name into a file when no disk holds one
// -- in practice the client's .pak archives, injected rather than included so
// this header stays free of them (and of zlib, and of a 45 MB index).
//
// `materialize` may WRITE: a pak entry becomes a real file in a per-user cache
// directory, and a texture entry additionally gets the descriptor the resource
// compiler stripped. That is deliberate. Everything downstream of resolve()
// opens an fs::path -- the loader, the renderer, the emulator's script reader,
// the export planner -- and the graph itself is file-shaped (XdbObject carries
// a directory and a file name, and hrefs are computed with fs::relative). A
// byte-serving resolve() would mean teaching all of that about virtual files;
// materialising costs one temp file per resource actually used.
class ResourceFallback {
public:
    virtual ~ResourceFallback() = default;
    ResourceFallback(const ResourceFallback&) = delete("a polymorphic base: a copy would slice it");
    ResourceFallback& operator=(const ResourceFallback&) = delete("a polymorphic base: a copy would slice it");
    ResourceFallback(ResourceFallback&&) = delete("a polymorphic base: a copy would slice it");
    ResourceFallback& operator=(ResourceFallback&&) = delete("a polymorphic base: a copy would slice it");

    // The file `rel` names, made real, or nothing if this layer has no such
    // resource. `rel` is already normalised and known not to escape.
    [[nodiscard]] virtual std::optional<fs::path> materialize(const fs::path& rel) const = 0;

protected:
    ResourceFallback() = default;
};

class GameResources {
public:
    // Why an href did not become a path. `NotIngame` is a programming error
    // (the caller should have asked isIngameHref first); the other two are
    // ordinary answers about data and configuration.
    enum class Error : std::uint8_t {
        NotIngame, // does not start with '/'
        Escapes,   // ".." (or an empty/absurd name) would leave the root
        NotFound,  // nothing on disk under either layout
    };

    explicit GameResources(fs::path root) : root_{std::move(root)} {
        std::error_code ec;
        if (fs::is_directory(root_ / "data" / "Mods", ec))
            root_ /= "data";
    }

    [[nodiscard]] const fs::path& root() const { return root_; }

    // Where "/..." names that no disk holds come from. Null clears it.
    void setFallback(std::shared_ptr<const ResourceFallback> fallback) {
        fallback_ = std::move(fallback);
    }

    // The file `href` names, if it exists. Two layouts are accepted, because
    // both are what people actually have:
    //
    //   <root>/Mods/SampleCommon/...   the game's data folder, or a dump of it
    //   <root>/SampleCommon/...        the official sample package, which IS
    //                                  the content of the game's Mods/ folder
    //
    // Case is resolved the way the loader does it (addons are authored on
    // Windows), and the result is guaranteed to be inside the root: an href is
    // untrusted input from a file, so ".." is refused rather than followed.
    [[nodiscard]] std::expected<fs::path, Error> resolve(std::string_view href) const {
        if (!href.starts_with('/'))
            return std::unexpected(Error::NotIngame);
        const std::optional<fs::path> rel = relativeOf(href);
        if (!rel.has_value())
            return std::unexpected(Error::Escapes);

        std::error_code ec;
        // Not const: it is returned, and const would copy the path instead of
        // moving it into the expected.
        fs::path direct = resolveCaseInsensitive(root_ / *rel);
        if (fs::exists(direct, ec))
            return direct;
        // The sample-package layout: the root IS the Mods folder, so drop that
        // first component and try again.
        if (const std::optional<fs::path> inner = withoutModsPrefix(*rel); inner.has_value()) {
            fs::path nested = resolveCaseInsensitive(root_ / *inner); // returned: see above
            if (fs::exists(nested, ec))
                return nested;
        }
        // Nothing loose on disk. The client keeps most of its interface inside
        // .pak archives instead, so ask that layer before giving up.
        if (fallback_ != nullptr) {
            if (const std::optional<fs::path> made = fallback_->materialize(*rel))
                return *made;
            if (const std::optional<fs::path> inner = withoutModsPrefix(*rel))
                if (const std::optional<fs::path> made = fallback_->materialize(*inner))
                    return *made;
        }
        return std::unexpected(Error::NotFound);
    }

    // A root to start from when the setting is empty: the folder that holds the
    // client's shared resources, found by walking up from the addon. Both
    // layouts above are recognised -- an ancestor literally named "Mods" (the
    // game's own tree: <data>/Mods/Addons/<Addon>), or one that contains a
    // SampleCommon folder (the sample package, unpacked anywhere).
    [[nodiscard]] static std::optional<fs::path> autoDetect(const fs::path& addonDir) {
        std::error_code ec;
        for (fs::path dir = addonDir; !dir.empty() && dir != dir.parent_path();
             dir = dir.parent_path()) {
            if (dir.filename() == "Mods")
                return dir.parent_path();
            if (fs::is_directory(dir / "SampleCommon", ec))
                return dir;
        }
        return std::nullopt;
    }

    // The folder the client's resource archives live in, given a root. The
    // same two layouts as everywhere else, and it matters which: autoDetect
    // returns the PARENT of Mods -- i.e. the client's data folder -- so the
    // paks are at <root>/Packs, while a root pointed at the client's install
    // folder has them one level down.
    [[nodiscard]] static std::optional<fs::path> packsIn(const fs::path& root) {
        std::error_code ec;
        for (const fs::path& candidate : {root / "Packs", root / "data" / "Packs"})
            if (fs::is_directory(candidate, ec))
                return candidate;
        return std::nullopt;
    }

    // The folder the client's common scripts live in (CoreScripts/, Scripts/),
    // given a root: the emulator needs the same answer the canvas does, and
    // there is no second place to configure it.
    [[nodiscard]] static std::optional<fs::path> commonScriptsIn(const fs::path& root) {
        std::error_code ec;
        for (const fs::path& candidate : {root / "Mods" / "SampleCommon", root / "SampleCommon",
                                         root / "data" / "Mods" / "SampleCommon"})
            if (fs::is_directory(candidate, ec))
                return candidate;
        return std::nullopt;
    }

private:
    // The href as a relative path, or nothing if it would leave the root.
    // Backslashes are normalised like the loader's clearHref does, since these
    // strings come from Windows-authored XDB.
    [[nodiscard]] static std::optional<fs::path> relativeOf(std::string_view href) {
        std::string cleaned{href.substr(1)};
        for (char& c : cleaned)
            if (c == '\\')
                c = '/';
        if (cleaned.empty())
            return std::nullopt;
        fs::path rel = utf8ToPath(cleaned).lexically_normal();
        if (rel.is_absolute() || rel.empty())
            return std::nullopt;
        for (const fs::path& part : rel)
            if (part == "..")
                return std::nullopt;
        return rel;
    }

    // "Mods/SampleCommon/x" -> "SampleCommon/x"; nothing if it does not start
    // there (only the Mods folder has a second spelling).
    [[nodiscard]] static std::optional<fs::path> withoutModsPrefix(const fs::path& rel) {
        auto it = rel.begin();
        if (it == rel.end() || *it != "Mods")
            return std::nullopt;
        fs::path inner;
        for (++it; it != rel.end(); ++it)
            inner /= *it;
        return inner.empty() ? std::nullopt : std::optional{inner};
    }

    fs::path root_;
    // Shared, because a GameResources is copied by value into every Project.
    std::shared_ptr<const ResourceFallback> fallback_;
};

} // namespace aoui::io
