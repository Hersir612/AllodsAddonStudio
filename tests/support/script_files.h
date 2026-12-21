#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#include <QByteArray>
#include <QFile>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"

// On-disk script fixtures for the emulator suites: a file under a temporary
// root, declared to an addon the way a real AddonDesc declares its scripts.
// Lived as private copies in test_emu_perf until a second suite needed them.
namespace aoui::testsupport {

inline void writeScriptFile(const std::filesystem::path& path, const QByteArray& content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    QFile file(io::toQString(path));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}

inline void declareScript(model::UIAddon& addon, const std::filesystem::path& root,
                          const std::string& href) {
    model::TextRef ref;
    ref.href = href;
    const std::filesystem::path full = root / std::filesystem::path(href);
    ref.file = io::pathToUtf8(full.filename());
    ref.directory = full.parent_path();
    addon.ScriptFileRefs.push_back(ref);
}

} // namespace aoui::testsupport
