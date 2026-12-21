#pragma once

#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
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
    bool common = false;
};

// The client's common scripts, in dependency order: AddonBase's globals come
// first, then the class system, then WidgetCore (which turns `mainForm` into
// its TWidget tree), then the base classes and the event/reaction dispatch
// built on them. Kept as an explicit list rather than a directory scan so a
// client update cannot silently reorder the bootstrap.
inline constexpr std::array kCommonScriptManifest{
    "CoreScripts/AddonBase.lua",
    "CoreScripts/AddonBaseUserMods.lua",
    "CoreScripts/ClassesImplementation.lua",
    "CoreScripts/WidgetCoreUserMods.lua",
    "CoreScripts/WidgetBaseClasses.lua",
    "CoreScripts/AdvancedHandlersUserMods.lua",
    "Scripts/EscapeSequencePlugInUserMods.lua",
    "Scripts/WidgetFactory.lua",
    "Scripts/WidgetDynamicList.lua",
};

// A client href is not a host absolute path. Follow links only within the configured
// SampleCommon directory, including when the game data comes from a second volume.
[[nodiscard]] inline fs::path commonScriptPath(const fs::path& dir, std::string_view name) {
    if (dir.empty() || name.empty() || name.find_first_of(":\\") != std::string_view::npos ||
        name.contains('\0'))
        return {};
    const auto relative = io::utf8ToPath(name);
    if (relative.has_root_path() || std::ranges::contains(relative, fs::path{".."}) ||
        !io::hasExtension(relative, ".lua"))
        return {};
    std::error_code ec;
    const auto root = fs::canonical(dir, ec);
    if (ec)
        return {};
    auto path = fs::canonical(io::resolveCaseInsensitive(root / relative), ec);
    if (ec || !fs::is_regular_file(path, ec))
        return {};
    const auto within = path.lexically_relative(root);
    if (within.empty() || *within.begin() == "..")
        return {};
    return path;
}

// Explicit common scripts participate in ScriptFileRefs order even without
// automatic bootstrap. Skip only resources already provided by that bootstrap.
[[nodiscard]] inline std::vector<ScriptFile> scriptsOf(const model::UIAddon& addon,
                                                       const fs::path& commonDir) {
    constexpr std::string_view prefix = "/mods/samplecommon/";
    std::vector<ScriptFile> out;
    out.reserve(addon.ScriptFileRefs.size());
    for (const model::TextRef& ref : addon.ScriptFileRefs) {
        ScriptFile entry{.href = ref.href, .path = {}, .kind = ChunkKind::Auto};
        if (ref.isIngame) {
            if (!io::lowerAscii(ref.href).starts_with(prefix))
                continue;
            const auto name = std::string_view(ref.href).substr(prefix.size());
            entry.path = commonScriptPath(commonDir, name);
            if (!entry.path.empty() && addon.userAddonInfo.useCommonScripts.value_or(false) &&
                std::ranges::any_of(kCommonScriptManifest, [&](const char* path) {
                    return commonScriptPath(commonDir, path) == entry.path;
                }))
                continue;
            entry.common = true;
            entry.kind = ChunkKind::Source;
            out.push_back(std::move(entry));
            continue;
        }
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
