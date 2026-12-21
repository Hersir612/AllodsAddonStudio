#pragma once

#include <filesystem>
#include <string>

#include "base/fs_util.h"

namespace aoui::model {

// A typeless href reference to an external text/script file (.lua/.txt) -- the
// port of the C# TextObject. Like Ref, but it has no XDB type and is never
// written back (the text file already exists on disk); only its href is
// (re)serialized.
struct TextRef {
    std::filesystem::path directory; // resolved absolute directory (addon files)
    std::string file;                // filename
    std::string href;                // raw href as stored in XDB
    bool isIngame = false;           // href begins with '/'

    [[nodiscard]] bool empty() const { return href.empty() && file.empty(); }

    // `file` is UTF-8; io::utf8ToPath keeps non-ASCII names intact on Windows.
    [[nodiscard]] std::filesystem::path fullPath() const {
        return isIngame ? io::utf8ToPath(file) : directory / io::utf8ToPath(file);
    }
};

} // namespace aoui::model
