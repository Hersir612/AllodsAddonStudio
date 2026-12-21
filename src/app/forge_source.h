#pragma once
#include <expected>

#include <QString>

#include "base/job.h"
#include "io/pak.h"

namespace aoui::app::deps {
inline constexpr auto github = "github.com";
inline constexpr auto gitlab = "gitlab.timurlyashev.su";
enum class AccessMode : std::uint8_t { Local, Network };
[[nodiscard]] bool validName(const QString& name);
[[nodiscard]] bool validRevision(const QString& sha);
struct Source {
    QString host{};
    QString project{};
    [[nodiscard]] bool valid() const;
    [[nodiscard]] std::expected<QString, QString> resolve(const QString& tag, base::Job& job) const;
    [[nodiscard]] std::expected<QString, QString> latest(base::Job& job) const;
    [[nodiscard]] std::expected<io::PakArchive, QString>
    archive(const QString& sha, AccessMode mode, base::Job& job) const;
};
} // namespace aoui::app::deps
