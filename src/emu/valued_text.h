#pragma once

#include <map>
#include <optional>

#include <QString>

#include "render/text_line.h"

struct lua_State;

namespace aoui::emu {

class LuaVm;

// ValuedText -- a format plus the values substituted into it, as a value that
// lives on its own rather than on a widget.
//
// A TextView carries the same two things (SetFormat / SetVal), and everything
// the docs give ValuedText it also gives the widget. The difference is that
// this one is not attached to anything: an addon builds one, fills it in and
// asks for the finished WString, which is how Universe strips markup out of a
// string it received (`removeHtmlFromWString`) -- and, before this existed, how
// 800 lines of its helper module died on the first call, taking initTimeAbbr
// and everything downstream with them.
//
// Substitution goes through the SAME resolver the renderer uses for a widget's
// text, so a format that reads one way on a TextView cannot read another way
// here.
void installValuedTextType(LuaVm& vm);

// A ValuedText carrying nothing but finished text.
//
// The docs type a dozen description fields as "ValuedText or nil" -- an item's
// card, a talent's rank, a mount's blurb -- and a caller that gets a WString
// instead calls `:ToWString()` on it and dies on a method a WString does not
// have. The fixture has no markup behind those descriptions, so the format IS
// the finished line; what matters is that the TYPE is the documented one.
void pushPlainValuedText(lua_State* L, const QString& text);

// What a ValuedText carries, for the widget methods that hand one over
// (TextViewSafe:SetValuedText) or hand one back (GetValuedText).
//
// Keep the visible strings and the markup of nested substitutions together.
struct ValuedTextContents {
    QString format{};
    std::map<QString, QString> values{};
    std::map<QString, QString> markup{};
    std::optional<QString> plain{};
};

[[nodiscard]] ValuedTextContents readTextValue(lua_State* L, const QString& tag, int index);

// Snapshot both representations before the caller can mutate the Lua object.
[[nodiscard]] std::optional<render::TextLine> valuedLineAt(lua_State* L, int index);

// Read the visible label of a ValuedText, or the value of a SetVal argument.
[[nodiscard]] std::optional<QString> resolvedValuedTextAt(lua_State* L, int index);
[[nodiscard]] QString textValueArgument(lua_State* L, int index);
// A null format means the table leaves the widget's current format unchanged.
[[nodiscard]] ValuedTextContents readTextValues(lua_State* L, int index);

// Rewrites the attributes of the tags in `markup`, as
// ValuedText:SetTagAttributes does -- and as EditLineSafe:SetTextAttributes
// does, whose card says outright that "параметры, возвращаемые значения,
// механизм работы, рекомендации и ограничения полностью идентичны". One
// implementation because it is one operation described twice.
//
// The three arguments (isRTag, tagName, tagAttributes) are read from the stack
// starting at `firstArgument`. Raises for a tagAttributes table that is not
// pairs of name to string-or-false, which the card asks for out loud; answers
// `markup` unchanged when no tag matched.
[[nodiscard]] QString rewriteTagAttributes(lua_State* L, const QString& markup,
                                           int firstArgument);

// The contents of the ValuedText at `index`, or nothing when the value is not one.
[[nodiscard]] std::optional<ValuedTextContents> valuedTextAt(lua_State* L, int index);

// A ValuedText carrying exactly those contents.
void pushValuedTextContents(lua_State* L, ValuedTextContents contents);

} // namespace aoui::emu
