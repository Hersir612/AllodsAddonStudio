#pragma once

// One API card, read the way the LuaCATS stubs need it: whose function it is,
// what it takes, what it answers.
//
// Every card carries the same machine-readable block -- the page's <pre>, kept
// in api.json as a ```text fence -- under a handful of spellings of the same
// headers: "-- библиотека", "-- объявление" or "-- семантика", "-- параметры"
// or "-- входные параметры", "-- возвращаемые значения", "-- возвращаемое
// значение", "-- выходное значение". The title above the block is written for
// people and disagrees with the declaration on 78 cards (avatar.SetFollowTarget()
// takes `isFollow`), so arity comes from the declaration whenever there is one.

#include <cstdint>
#include <expected>
#include <vector>

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

#include "io/lua_type.h"

namespace aoui::io {

struct ApiSymbolDoc;

// A named, typed value: a parameter, or a field of a returned table.
struct ApiValue {
    QString name;
    LuaType type;
    QString doc;
};

struct ApiReturn {
    LuaType type;
    QString doc;
    std::vector<ApiValue> fields; // when the card lists the returned table's fields
};

enum class OwnerKind : std::uint8_t { Library, Class, Global };
enum class ArityOrigin : std::uint8_t { Declaration, Title };

struct ApiFunction {
    QString card; // the card's file stem: unique, so it also names a result class
    OwnerKind ownerKind = OwnerKind::Global;
    QString owner; // the library or class; empty for a global
    QString name;
    QString brief;
    std::vector<ApiValue> params;
    ArityOrigin arity = ArityOrigin::Title;
    std::vector<ApiReturn> returns;
    bool deprecated = false;
    QStringList unreadTypes; // spellings parseLuaType refused, for the report
};

struct CardError {
    enum class Reason : std::uint8_t { NoName, NoSignature };
    Reason reason = Reason::NoName;
    QString card;
};

// What a card is read against.
//   types         the class names a type may resolve to
//   libraries     the libraries the other cards name: a card that lost its
//                 own is recognised by its file stem ("AvatarGetItemClassList")
//   valueClasses  the method owners that are values, not widgets (WString,
//                 ResourceId, Sound2DLua); any other owner stem is a widget,
//                 `<Stem>Safe`
//   pages         Markdown by file stem -- the function cards and the widget
//                 pages -- for a card that defers its parameters to another
//                 ("соответствует шаблону [...](../widgets/sEffectsPlayEffectTemplate.md)",
//                 "полностью идентичны [SetTagAttributes](ValuedTextSetTagAttributes.md)")
struct CardContext {
    TypeVocabulary types;
    QSet<QString> libraries;
    QSet<QString> valueClasses;
    QHash<QString, QString> pages;
};

[[nodiscard]] std::expected<ApiFunction, CardError> parseFunctionCard(const ApiSymbolDoc& card,
                                                                      const CardContext& context);

// The fields a type card documents ("Таблица, имеющая следующие поля:");
// empty for an opaque type.
[[nodiscard]] std::vector<ApiValue> recordFields(const ApiSymbolDoc& card,
                                                 const TypeVocabulary& types);

// The quoted values of a text enum card; empty for a numeric one.
[[nodiscard]] QStringList textEnumValues(const ApiSymbolDoc& card);

} // namespace aoui::io
