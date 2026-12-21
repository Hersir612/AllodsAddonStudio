#pragma once

#include <algorithm>

#include <QCompleter>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QStringListModel>

#include "emu/api_stubs.h"
#include "io/api_docs.h"

// Completion for the emulator dock's "Event:" field.
//
// The list is the documented one -- the same names the API wall stubs and the
// run reports gaps against -- so what the field offers and what a run can
// actually deliver are the same set by construction. Typing an event name from
// memory is otherwise a coin flip: there are 800-odd of them, they differ by a
// word in the middle, and a misspelling is silent (the bus fires it, nothing is
// listening, nothing says so).
namespace aoui::app {

// Every documented event name, sorted. Parsed once per process.
[[nodiscard]] inline const QStringList& knownEventNames() {
    static const QStringList names = [] {
        QStringList out;
        const std::vector<std::string>& events = emu::ApiNames::builtin().events;
        out.reserve(static_cast<qsizetype>(events.size()));
        for (const std::string& name : events)
            out.append(QString::fromStdString(name));
        out.sort();
        return out;
    }();
    return names;
}

// Whether the docs know this name. A run may legitimately be sent an undeclared
// one -- an addon's own SCRIPT_* event is not in any doc -- so this is grounds
// for saying so, never for refusing to send.
[[nodiscard]] inline bool isKnownEventName(const QString& name) {
    return std::ranges::binary_search(knownEventNames(), name);
}

// The first paragraph of the event's documentation card, or an empty string.
[[nodiscard]] inline QString eventBrief(const QString& name) {
    const io::ApiSymbolDoc* const doc = io::ApiDocs::instance().symbol(name);
    return doc != nullptr ? doc->brief : QString();
}

// Every documented library FUNCTION, qualified ("avatar.GetId"), sorted.
//
// Functions only, and deliberately: a breakpoint on an API call is armed by
// name, and the index a run builds walks _G and one level of library tables
// (emu/api_index.cpp), so a method on a widget's metatable -- "ButtonSafe:SetVal"
// -- can never be found there. Offering one would be offering a breakpoint that
// answers with a refusal.
[[nodiscard]] inline const QStringList& knownApiNames() {
    static const QStringList names = [] {
        QStringList out;
        const std::vector<std::string>& functions = emu::ApiNames::builtin().functions;
        out.reserve(static_cast<qsizetype>(functions.size()));
        for (const std::string& name : functions)
            out.append(QString::fromStdString(name));
        out.sort();
        return out;
    }();
    return names;
}

// A completer over those names, owned by `parent`.
//
// Substring matching, not prefix: every name begins with the same six
// characters, so a prefix completer would offer all 800 until the seventh
// keystroke. With MatchContains "zone" reaches EVENT_AVATAR_CLIENT_ZONE_CHANGED
// in four.
[[nodiscard]] inline QCompleter* makeEventCompleter(QObject* parent) {
    // Tall enough that a substring match shows its whole family -- the six
    // names with ZONE in them, the eleven with BUFF -- without the popup
    // covering the dock it is standing on.
    constexpr int kVisibleRows = 15;
    auto* completer = new QCompleter(parent);
    completer->setModel(new QStringListModel(knownEventNames(), completer));
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setMaxVisibleItems(kVisibleRows);
    return completer;
}

// The same, over the API function names -- for the field that arms a breakpoint
// on a call. Substring matching for the same reason: a person remembers
// "GetItem", not which of the twelve libraries it lives in.
[[nodiscard]] inline QCompleter* makeApiCompleter(QObject* parent) {
    constexpr int kVisibleRows = 15;
    auto* completer = new QCompleter(parent);
    completer->setModel(new QStringListModel(knownApiNames(), completer));
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setMaxVisibleItems(kVisibleRows);
    return completer;
}

} // namespace aoui::app
