#pragma once

#include <filesystem>
#include <system_error>

#include <QByteArray>
#include <QFile>
#include <QtTest/QtTest>

#include "base/fs_util.h"

// Temp-tree plumbing shared by the packaging suites. Import and export used to
// carry a byte-identical writeBytes each.
namespace aoui::testsupport {

// Writes `bytes` to `p`, creating the directories above it; asserts (with the
// caller's QtTest context) that the file opened and took every byte.
inline void writeBytes(const std::filesystem::path& p, const QByteArray& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    QFile f(io::toQString(p));
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(bytes), bytes.size());
}

} // namespace aoui::testsupport
