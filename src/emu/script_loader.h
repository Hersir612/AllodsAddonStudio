#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <QFile>

#include "base/fs_util.h"
#include "emu/lua_vm.h"
#include "io/script_path.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"

// Turning an addon's declared script list into loadable bytes.
//
// Two rules come from the client and neither is obvious from the descriptor:
// scripts run in the order `ScriptFileRefs` lists them (not sorted, not
// directory order), and an entry that names `Foo.lua` is satisfied by a
// compiled `Foo.luac` when the source is absent -- that is how Universe,
// UniverseMeter and most published addons ship. Bytes are handed to the VM
// verbatim: Lua strings are byte strings and the client reads scripts as
// bytes, so transcoding a cp1251 source here would change string literals.
namespace aoui::emu {

namespace fs = std::filesystem;

// One entry of the addon's load order, resolved against the disk.
struct ScriptFile {
    std::string href;    // as written in ScriptFileRefs
    fs::path path;       // empty when nothing on disk satisfies the entry
    ChunkKind kind = ChunkKind::Auto;
};

// The addon's scripts in load order. Entries pointing at in-game resources are
// skipped (they live outside the addon tree); entries with nothing on disk are
// returned with an empty path so the caller can report them.
[[nodiscard]] inline std::vector<ScriptFile> scriptsOf(const model::UIAddon& addon) {
    std::vector<ScriptFile> out;
    out.reserve(addon.ScriptFileRefs.size());
    for (const model::TextRef& ref : addon.ScriptFileRefs) {
        if (ref.isIngame)
            continue;
        ScriptFile entry{.href = ref.href, .path = {}, .kind = ChunkKind::Auto};
        if (const auto resolved = io::resolveScriptPath(ref.fullPath())) {
            entry.path = *resolved;
            // Naming the kind rather than sniffing it turns a mislabelled file
            // into a clear message instead of a puzzling syntax error.
            entry.kind = io::isCompiledScript(*resolved) ? ChunkKind::Bytecode : ChunkKind::Source;
        }
        out.push_back(std::move(entry));
    }
    return out;
}

// Raw bytes of a script, unmodified. Fails only on an unreadable file.
[[nodiscard]] inline std::optional<std::vector<char>> readScriptBytes(const fs::path& path) {
    QFile file(io::toQString(path));
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray data = file.readAll();
    return std::vector<char>(data.begin(), data.end());
}

} // namespace aoui::emu
