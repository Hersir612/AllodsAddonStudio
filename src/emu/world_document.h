#pragma once

#include <QByteArray>
#include <QString>

#include <expected>

namespace aoui::emu {

class WorldHost;

// A world file, with what somebody changed by hand written back into it.
//
// NOT a serializer for WorldFixture, and deliberately so. The fixture is 209
// structs and some 1765 fields, and the file's shape is not the struct's: 22
// objects in it (`zone`, `guild`, `battle`, `maps` ...) are flattened into
// fields by the parser, `_comment` keys carry the documentation that makes the
// shipped fixture readable, and even a leaf like FixtureUnit spells 18 of its
// keys differently from its members. A writer mirroring all of that would be a
// second copy of world_fixture_parse*.cpp -- four and a half thousand lines
// that a new field would have to be added to twice, and the copy that fell
// behind would be the one nobody runs.
//
// So the document is EDITED rather than regenerated: the file the run started
// from is re-read as JSON, the knobs the dock actually turns are written into
// the keys they came from, and everything else -- including the comments --
// comes out exactly as it went in. What a person changed is what gets saved,
// and the parser's shape is kept by construction.
//
// What that covers is the dock's own row of controls: the zone and its
// sub-zone, and the avatar's health, mana, rage, PvP flag and whether it is in
// combat. What it does not cover is said out loud by `unsaved()` below rather
// than lost quietly.
[[nodiscard]] std::expected<QByteArray, QString> withLiveKnobs(const QByteArray& document,
                                                               const WorldHost& world);

// What the run holds that the edit above cannot put back into the document, as
// a sentence for the log, or empty when there is nothing to say. Today that is
// the raid: turning a party into one fabricates groups and members that no
// document named, and writing them would mean serializing units after all.
[[nodiscard]] QString unsavedByWorldEdit(const QByteArray& document, const WorldHost& world);

} // namespace aoui::emu
