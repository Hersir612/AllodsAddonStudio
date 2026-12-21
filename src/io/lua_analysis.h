#pragma once

#include <expected>
#include <filesystem>
#include <vector>

#include <QByteArray>
#include <QSet>
#include <QString>
#include <QStringView>

namespace aoui::io::lua {

// Views borrow the original buffer. Comments are kept separately so a string
// containing a directive cannot suppress a diagnostic or change a build.
struct Token {
    QStringView text;
    int offset = 0;
    int line = 1;
    [[nodiscard]] QStringView literal() const;
};

struct Tokens {
    std::vector<Token> code;
    std::vector<Token> comments;
    [[nodiscard]] QStringView at(qsizetype index) const;
};

[[nodiscard]] Tokens tokenize(QStringView source);

struct Policy {
    bool game = true;
    QSet<int> pcallLines;
    QSet<int> xpcallLines;
    [[nodiscard]] bool permits(QStringView name, int line) const;
};

[[nodiscard]] Policy policyFor(const std::filesystem::path& file, QStringView source = {});
[[nodiscard]] std::vector<Token> violations(QStringView source, const Policy& policy);
[[nodiscard]] QString explanation(QStringView name);
[[nodiscard]] std::expected<QByteArray, QString> releaseSource(const QByteArray& bytes);

} // namespace aoui::io::lua
