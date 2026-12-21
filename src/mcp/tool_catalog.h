#pragma once

// Every tool the editor offers an agent, as data.
//
// One table, four readers: `tools/list` on the wire, the dispatcher that finds
// a handler, the table of checkboxes in Options, and the chapter in the user
// guide. Of those four the one that would rot unnoticed is the documentation
// -- nothing rebuilds to check it -- which is the same argument kCliModes
// (src/cli/dispatch.cpp) makes for the headless modes.
//
// The descriptions are English and NOT translated, for the reason the
// emulator's log lines are: an agent reads them, a person does not, and a tool
// whose meaning shifts with the UI language is a tool an agent cannot rely on.
//
// The input schemas are built from `Field` rather than written as JSON text.
// A hand-written schema drifts from the handler that reads it; a field list
// can be checked by the suite (every tool has a description, every name is
// unique, every choice list is non-empty).

#include <cstdint>
#include <span>

#include <QJsonObject>
#include <QLatin1StringView>
#include <QStringView>

namespace aoui::mcp {

// What a tool does to the editor. Three states rather than a bool because the
// middle one is the interesting one: starting a run or opening an addon
// changes plenty, but never the addon on disk.
enum class ToolEffect : std::uint8_t {
    Read,     // changes nothing at all
    Session,  // changes the run, the selection, or what the window shows
    Document, // changes the addon's widget graph or its files
};

// MCP's destructiveHint: whether the change may lose something a person
// wanted. Deleting a widget does; adding one does not.
enum class Destructive : std::uint8_t { No, Yes };

enum class Required : std::uint8_t { No, Yes };

// One input field of a tool.
struct Field {
    QLatin1StringView name;
    QLatin1StringView type;    // "string" | "integer" | "boolean"
    QLatin1StringView summary; // what it means, for the agent
    Required required = Required::No;
    // Comma-separated allowed values, empty when anything of the type will do.
    // Spelled here so the schema and the handler's switch cannot disagree.
    QLatin1StringView choices = QLatin1StringView("");
};

struct ToolSpec {
    QLatin1StringView name;
    QLatin1StringView summary;
    std::span<const Field> fields;
    ToolEffect effect = ToolEffect::Read;
    Destructive destructive = Destructive::No;
};

[[nodiscard]] std::span<const ToolSpec> toolCatalog();

// Nothing when no tool goes by that name.
[[nodiscard]] const ToolSpec* findTool(QStringView name);

// One entry of a `tools/list` answer: name, description, inputSchema and the
// annotations MCP defines.
[[nodiscard]] QJsonObject toolDescription(const ToolSpec& spec);

// The `inputSchema` half on its own -- the suite checks it, and so does the
// dispatcher when it refuses arguments that do not fit.
[[nodiscard]] QJsonObject inputSchema(const ToolSpec& spec);

} // namespace aoui::mcp
