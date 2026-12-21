#pragma once

#include <expected>
#include <string>
#include <vector>

#include <QByteArray>
#include <QString>

#include "io/archive_write.h"

namespace aoui::io {
[[nodiscard]] bool debugModule(const QByteArray& bytes);

// Removes scripts marked --@debug-module and their descriptor references.
[[nodiscard]] std::expected<void, QString> stripDebugModules(std::vector<ZipEntry>& entries,
                                                             const std::string& prefix);
} // namespace aoui::io
