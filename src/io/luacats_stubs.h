#pragma once

// The Allods Lua API as a LuaCATS stub library for lua-language-server.
//
// The editor embeds the result (resources/apidocs/allods_api.lua) for its own
// completion and hover, and the addons' lint gate (allods-lua-guidelines)
// vendors the same file to type-check calls: arity, fields of returned tables,
// nil. It replaced scripts/build-api-stubs.py, whose output let every
// parameter it could not read through as `any`, dropped the library of cards
// that did not repeat it, and took arity from the page title.

#include <map>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

namespace aoui::io {

struct ApiSymbolDoc;

// What the stubs are built from.
struct StubSources {
    std::vector<ApiSymbolDoc> cards; // ApiDocs::symbols(): functions, events, enums, types
    // Library members the running client answers, by library. A documented
    // function missing here is a card about something that is not a function
    // (common.OnEvent describes a handler) and is left out; a member no card
    // documents still gets a stub taking anything, so a call to it is not an
    // undefined field.
    std::vector<std::pair<QString, QStringList>> runtimeLibraries;
    QStringList constants; // numeric globals: the emulator's API list plus the enum cards
    // Event names beside the EVENT_* cards: ApiNames::builtin().events and the
    // Esc-sequence protocol's own (emu::kEscSequenceEvents).
    QStringList events;
    // ApiDocs::pagesByFile(): the widget pages, among them the effect
    // templates the effect cards take their parameters from.
    QHash<QString, QString> widgetPages;
};

// What the build found, for `--api-stubs --report`.
struct StubReport {
    int libraryFunctions = 0;
    int methods = 0;
    int globals = 0;
    int parameters = 0;
    // "owner.Name(param)" for each parameter the cards leave untyped: no line
    // documents it, or its type is prose. A documented "any type" is typed.
    QStringList untypedParameters;
    int arityFromTitle = 0;
    int resultClasses = 0;
    int recordTypes = 0;
    int runtimeOnly = 0;
    int events = 0;
    int constants = 0;
    int textEnums = 0;
    QStringList unreadCards;            // cards with no name or no signature
    QStringList droppedCards;           // documented, but not a member the client answers
    std::map<QString, int> unreadTypes; // type spellings read as `any`, by count
};

struct Stubs {
    QByteArray text;
    StubReport report;
};

// Deterministic: the same sources render the same bytes.
[[nodiscard]] Stubs renderLuaCatsStubs(const StubSources& sources);

} // namespace aoui::io
