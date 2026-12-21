#pragma once

// The emulator's API name list -- resources/emu/api_names.txt -- rendered from
// the API cards.
//
// The list is what the wall stands behind: a self-announcing stub for every
// documented library function and method, a distinct number for every enum
// constant, and the event names the dock offers. It used to come out of a
// Python script (scripts/build-emu-api-names.py) that only took ALL-CAPS
// constants, so the mixed-case half of the enums (ENUM_InterfaceToggle_Target_All,
// the whole of ENUM_UIBuffPriority, ...) never reached the wall: an addon that
// read one got nil and a gap that was not a gap of its own.
//
// The rules the script used are kept exactly -- the committed file is the
// oracle, and rendering the same cards gives the same bytes -- and the names the
// card lines list that those rules missed are appended as a block of their own
// at the END. Appended rather than merged, because the wall numbers a constant
// by its position in the list: sorting the newcomers in would renumber every
// constant after them, and a run replayed against an older journal would see
// different values.

#include <vector>

#include <QByteArray>

namespace aoui::io {
struct ApiSymbolDoc;
}

namespace aoui::emu {

[[nodiscard]] QByteArray renderApiNames(const std::vector<io::ApiSymbolDoc>& cards);

} // namespace aoui::emu
