#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

#include <QString>

#include "emu/profiler.h" // SiteKind and its machine-readable spelling

// The names a report prints for the run's own vocabulary.
//
// Its own header because two reports need them -- what a run cost and where it
// was stopped -- and a second copy of a label is a second chance for the two
// documents to spell the same seam differently.
namespace aoui::emu {

[[nodiscard]] inline QString siteKindLabel(SiteKind kind) {
    const std::string_view name = siteKindName(kind);
    return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

// The seam that label names, or nothing. The inverse belongs beside the label
// for the same reason the label is here at all: --break-seam, the dock's
// breakpoint editor and the stored set all have to spell a seam one way.
[[nodiscard]] inline std::optional<SiteKind> siteKindFrom(const QString& label) {
    for (std::size_t at = 0; at < kSiteKindCount; ++at) {
        const auto kind = static_cast<SiteKind>(at);
        if (label == siteKindLabel(kind))
            return kind;
    }
    return std::nullopt;
}

} // namespace aoui::emu
