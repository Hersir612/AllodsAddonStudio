#pragma once

#include <cstdint>

#include <QString>

// The validator's finding record, split out of validator.h so UI headers
// (IssuesPanel.h) can carry it without dragging the whole model layer into
// moc's translation unit (see the metatype note in ObjectTreePanel.h).
namespace aoui::app::validate {

struct Issue {
    // Info is neither an error nor a warning and is counted as neither: the
    // TODO scanner's rows live in the same list without inflating the badge.
    enum class Severity : std::uint8_t { Error, Warning, Info };
    Severity severity = Severity::Error;
    QString category{};
    QString message{};
    // Navigation hint for the Problems panel: an absolute file path (.xdb
    // selects the loaded object, .lua opens in the script editor) or a bare
    // widget name to reveal in the tree. Empty = not navigable.
    QString target{};
    bool mandatory = false;
    int line = 0; // 1-based script line when target is a .lua
};

} // namespace aoui::app::validate
