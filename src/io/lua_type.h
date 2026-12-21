#pragma once

// A type as the API cards spell it, turned into a LuaCATS type expression.
//
// The cards write types for people: "ObjectId (not nil)", "number( int )",
// "Number(int) or nil", "string/WString", "table of ObjectId". The Python stub
// generator this replaces took those nearly verbatim, and 428 of its 1486
// parameters came out as `any` -- which lua-language-server reads as "anything
// goes", i.e. no check at all. This is the one place the spellings are read.

#include <cstdint>
#include <expected>
#include <optional>

#include <QHash>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace aoui::io {

enum class Optionality : std::uint8_t { Required, Optional };

// The documented type of one value.
struct LuaType {
    // LuaCATS names, no duplicates. Empty: the card did not say, or said it in
    // words nothing reads -- rendered `any`, but unlike a documented "any
    // type" it is a gap the report counts.
    QStringList alternatives;
    Optionality optionality = Optionality::Required;

    [[nodiscard]] bool isUnknown() const { return alternatives.isEmpty(); }
    // "integer", "string|WString", "table?", "(ObjectId|number)?", "any".
    [[nodiscard]] QString render() const;
};

// The class names a card may use, spelled as the stubs declare them. Cards
// write "objectId" and "wstring" about as often as the canonical spelling, so
// the lookup folds case.
class TypeVocabulary {
public:
    void add(const QString& name);
    [[nodiscard]] std::optional<QString> find(QStringView spelling) const;

private:
    QHash<QString, QString> byFoldedName_;
};

struct TypeError {
    enum class Reason : std::uint8_t { Empty, Unknown };
    Reason reason = Reason::Empty;
    QString spelling;
};

// Reads one documented type.
//
// Parenthesised remarks qualify rather than name: "(not nil)" keeps it
// required, "(or nil)" makes it optional, "(int)" narrows a number to an
// integer, "(enum ...)" and "(double)" say nothing the stubs can use. An
// unknown lower-case word is an error, not a class: it is a parameter name or
// prose that leaked into the type column, and declaring it would make calls
// "type-check" against a class nobody has. An unknown capitalised word IS
// taken as a class -- the cards name engine types the type list lacks.
// "Table of tables" alone says nothing about its keys. A card can establish
// numeric indexing in a parenthesised remark or in the description beside it.
[[nodiscard]] std::expected<LuaType, TypeError>
parseLuaType(QStringView spelling, const TypeVocabulary& vocabulary, QStringView description = {});

} // namespace aoui::io
