#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace aoui::model {
class XdbObject; // resolved lazily through the callbacks below
}

namespace aoui::reflect::xml {

// Context threaded through (de)serialization so the engine can resolve the
// href object graph without depending on the filesystem/Project layer. When the
// context pointer is null the engine round-trips hrefs verbatim (pure in-memory
// use, e.g. the self-test); when present, these callbacks (installed by
// aoui::io::Project) do the cross-file work.

struct SaveCtx {
    std::filesystem::path referrerDir; // directory of the file being written
    // Compute the game-ready href for `target` relative to `referrerDir` and
    // recursively persist it. Returns the href string to emit.
    //
    // `stored` is the href this reference was read with, passed through so a
    // resource that is NOT ours to relocate -- an in-game "/Mods/..." path,
    // which resolves against the game's data root rather than the addon tree --
    // can be written back under the name the game knows it by, whatever the
    // target object's own location on this machine turns out to be.
    std::function<std::string(const std::filesystem::path&, model::XdbObject&,
                              std::string_view stored)>
        emitRef;
};

struct LoadCtx {
    std::filesystem::path referrerDir; // directory of the file being read
    // Resolve `href` (relative to `referrerDir`) to a loaded object, or null.
    std::function<model::XdbObject*(const std::filesystem::path&, const std::string&)> resolveRef;
    // Reported when a resolved ref's object is not of (or derived from) the type
    // the Ref<T> expects -- a type mismatch (href, expected type name, got).
    std::function<void(const std::string&, std::string_view, const model::XdbObject&)> onTypeMismatch;
    // Reported when a scalar's text is not a value of its type -- a number that
    // is not one, an enum name nobody declared (the field's XML name, the text).
    // The field keeps its default, which is also what the next save writes: said
    // out loud because otherwise the file's own word is lost without a trace.
    std::function<void(const QString&, const QString&)> onBadValue;
};

// Normalize an href as read from XDB: Windows path separators to POSIX (Allods
// addons are authored on Windows, so hrefs may use backslashes), and strip the
// XPointer fragment ("file.xdb#xpointer(...)" -> "file.xdb").
[[nodiscard]] constexpr std::string clearHref(std::string href) {
    for (char& c : href)
        if (c == '\\')
            c = '/';
    if (const auto hash = href.find('#'); hash != std::string::npos)
        href.erase(hash);
    return href;
}

} // namespace aoui::reflect::xml
