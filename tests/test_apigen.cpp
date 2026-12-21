// The API cards read as LuaCATS stubs: what lua-language-server checks every
// addon call against. A type read as `any` is a check that silently never
// happens; a method hung on the wrong class is a false "undefined field" in
// every addon that calls it; arity taken from the page title instead of the
// declaration flags correct calls as redundant.

#include <cstddef>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <QByteArrayView>
#include <QtTest/QtTest>
#include <lua.hpp>

#include "emu/api_coverage.h"
#include "emu/api_stubs.h"
#include "emu/esc_sequence.h"
#include "emu/lint_std.h"
#include "io/api_card.h"
#include "io/api_docs.h"
#include "io/lua_type.h"
#include "io/luacats_stubs.h"

using namespace aoui;

namespace {

// Budget of parameters the real docs leave untyped. The Python generator this
// replaces left 428 of 1486; what remains is prose in the type column, listed
// by `--api-stubs --report`.
constexpr int kUntypedParameterBudget = 60;

[[nodiscard]] io::TypeVocabulary vocabulary() {
    io::TypeVocabulary types;
    for (const char* name : {"ObjectId", "WString", "ValuedText", "TextureId", "WidgetSafe"})
        types.add(QString::fromLatin1(name));
    return types;
}

[[nodiscard]] io::ApiSymbolDoc functionCard(const QString& file, const QString& name,
                                            const QString& sig, const QString& lib,
                                            const QString& block) {
    return io::ApiSymbolDoc{.kind = io::ApiSymbolDoc::Kind::Function,
                            .name = name,
                            .qual = lib.isEmpty() ? name : lib + u'.' + name,
                            .sig = sig,
                            .brief = QStringLiteral("brief"),
                            .md = QStringLiteral("# ") + sig + QStringLiteral("\n\n```text\n") +
                                  block + QStringLiteral("\n```\n"),
                            .lib = lib,
                            .file = file,
                            .values = {}};
}

[[nodiscard]] io::CardContext context() {
    io::CardContext context;
    context.types = vocabulary();
    context.libraries = {QStringLiteral("avatar"), QStringLiteral("mount"),
                         QStringLiteral("userMods")};
    context.valueClasses = {QStringLiteral("Sound2DLua"), QStringLiteral("WString")};
    context.types.add(QStringLiteral("Sound2DLua"));
    return context;
}

[[nodiscard]] bool compiles(const QByteArray& chunk, QString& error) {
    const std::unique_ptr<lua_State, decltype(&lua_close)> state(luaL_newstate(), &lua_close);
    lua_State* const L = state.get();
    if (luaL_loadbuffer(L, chunk.constData(), static_cast<std::size_t>(chunk.size()), "=stubs") ==
        0)
        return true;
    error = QString::fromUtf8(lua_tostring(L, -1));
    return false;
}

// The stubs of the embedded docs against what the emulator's client answers:
// the same sources `--api-stubs` renders the shipped file from.
[[nodiscard]] io::StubSources realSources() {
    const io::ApiDocs& docs = io::ApiDocs::instance();
    io::StubSources sources;
    sources.cards = docs.symbols();
    if (const auto surface = emu::readGlobalSurface(); surface.has_value())
        for (const emu::GlobalSurface::Library& library : surface->libraries) {
            QStringList members;
            for (const std::string& member : library.members)
                members.append(QString::fromStdString(member));
            sources.runtimeLibraries.emplace_back(QString::fromStdString(library.name), members);
        }
    for (const std::string& constant : emu::ApiNames::builtin().constants)
        sources.constants.append(QString::fromStdString(constant));
    for (const std::string& constant : emu::documentedEnumConstants(docs.symbols()))
        sources.constants.append(QString::fromStdString(constant));
    for (const std::string& event : emu::ApiNames::builtin().events)
        sources.events.append(QString::fromStdString(event));
    for (const std::string_view event : emu::kEscSequenceEvents)
        sources.events.append(QString::fromUtf8(event));
    sources.widgetPages = docs.pagesByFile();
    return sources;
}

class TestApiGen : public QObject {
    Q_OBJECT

private slots:
    void readsTheSpellingsTheCardsUse_data();
    void readsTheSpellingsTheCardsUse();
    void refusesProseInTheTypeColumn();
    void arityComesFromTheDeclaration();
    void aValueClassKeepsItsMethods();
    void aCardForEveryWidgetGoesOnTheBase();
    void aCardThatLostItsLibraryFindsIt();
    void aReturnedTableKeepsItsFields();
    void anAbsentReturnIsNoReturn();
    void aHandlerCardTheClientLacksIsLeftOut();
    void aKeywordParameterIsRenamed();
    void aCardTakesWhatItDefersToFromTheTemplate();
    void anArgumentTheCardMisnamesIsTakenByPosition();
    void aLineThatStartsWithItsTypeIsNotAName();
    void aNilFirstReturnIsOneOptionalValue();
    void anEventNameIsAClosedSet();
    void aCardThatListsOnlyFieldsAnswersOneTable();
    void theTitleWinsWhenItNamesMoreOfTheDocumentedParameters();
    void theRealDocsCompileAndMeetTheBar();
    void rendersTheSameBytesTwice();
};

void TestApiGen::readsTheSpellingsTheCardsUse_data() {
    QTest::addColumn<QString>("spelling");
    QTest::addColumn<QString>("lua");
    QTest::newRow("not nil") << "ObjectId (not nil)" << "ObjectId";
    QTest::newRow("integer remark") << "number (integer)" << "integer";
    QTest::newRow("int or nil") << "Number(int) or nil" << "integer?";
    QTest::newRow("slash") << "string/WString" << "string|WString";
    QTest::newRow("table of") << "table of ObjectId" << "ObjectId[]";
    QTest::newRow("capitalised builtin") << "Boolean" << "boolean";
    QTest::newRow("folded class") << "wstring" << "WString";
    QTest::newRow("or nil") << "ValuedText or nil" << "ValuedText?";
    QTest::newRow("russian or") << "number или nil" << "number?";
    QTest::newRow("two or nil") << "string or WString or nil" << "(string|WString)?";
    QTest::newRow("table prose") << "таблица с полями" << "table";
    QTest::newRow("trailing colon") << "table or nil:" << "table?";
    QTest::newRow("nil remark") << "ObjectId (or nil)" << "ObjectId?";
    QTest::newRow("unknown class") << "GamePosition" << "GamePosition";
    QTest::newRow("any") << "any" << "any";
    QTest::newRow("documented any") << "any type" << "any";
    QTest::newRow("int64") << "int64" << "integer";
    QTest::newRow("array") << "массив number" << "number[]";
    QTest::newRow("range") << "number (float) [ 0, 1 ] or nil" << "number?";
    QTest::newRow("prose after comma") << "number (int), millisec" << "integer";
    QTest::newRow("cards' misspelling") << "boolen" << "boolean";
    QTest::newRow("literal false") << "FormSafe or false or nil" << "(FormSafe|false)?";
}

void TestApiGen::readsTheSpellingsTheCardsUse() {
    QFETCH(const QString, spelling);
    QFETCH(const QString, lua);
    const std::expected<io::LuaType, io::TypeError> type = io::parseLuaType(spelling, vocabulary());
    QVERIFY2(type.has_value(), qPrintable(spelling));
    QCOMPARE(type->render(), lua);
}

void TestApiGen::refusesProseInTheTypeColumn() {
    // A lower-case word nobody declares is a leaked name or a sentence, not a
    // class: declaring it would type-check calls against nothing.
    const auto prose = io::parseLuaType(u"если есть маунт", vocabulary());
    QVERIFY(!prose.has_value());
    QCOMPARE(prose.error().reason, io::TypeError::Reason::Unknown);
    const auto empty = io::parseLuaType(u"  (not nil) ", vocabulary());
    QVERIFY(!empty.has_value());
    QCOMPARE(empty.error().reason, io::TypeError::Reason::Empty);
}

void TestApiGen::arityComesFromTheDeclaration() {
    // The title says SetFollowTarget(); the declaration takes isFollow.
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("AvatarSetFollowTarget"), QStringLiteral("SetFollowTarget"),
        QStringLiteral("avatar.SetFollowTarget()"), QStringLiteral("avatar"),
        QStringLiteral("-- библиотека:\navatar\n\n-- объявление:\nfunction SetFollowTarget( "
                       "isFollow )\n\n-- параметры:\nisFollow: Boolean - если true - включить\n\n"
                       "-- возвращаемые значения:\nнет"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->arity, io::ArityOrigin::Declaration);
    QCOMPARE(function->ownerKind, io::OwnerKind::Library);
    QCOMPARE(function->owner, QStringLiteral("avatar"));
    QCOMPARE(function->params.size(), std::size_t{1});
    QCOMPARE(function->params.front().name, QStringLiteral("isFollow"));
    QCOMPARE(function->params.front().type.render(), QStringLiteral("boolean"));
    QVERIFY(function->returns.empty());
}

void TestApiGen::aValueClassKeepsItsMethods() {
    // Sound2DLua is a value, not a widget: no `Safe`, and `self` is no parameter.
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("Sound2DLuaPlay"), QStringLiteral("Play"), QStringLiteral("Play( self )"),
        QString(),
        QStringLiteral("-- класс\nSound\n\n-- семантика\nfunction Play( self )\n\n-- входные "
                       "параметры\nself - Sound2DLua - экземпляр\n\n-- возвращаемое значение "
                       "отсутствует"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->ownerKind, io::OwnerKind::Class);
    QCOMPARE(function->owner, QStringLiteral("Sound2DLua"));
    QVERIFY(function->params.empty());
    QVERIFY(function->returns.empty());
}

void TestApiGen::aCardForEveryWidgetGoesOnTheBase() {
    const io::ApiSymbolDoc widget = functionCard(
        QStringLiteral("WidgetGetChildChecked"), QStringLiteral("GetChildChecked"),
        QStringLiteral("GetChildChecked( self, name, recursive )"), QString(),
        QStringLiteral("-- класс\nметод всех типов виджетов\n\n-- семантика\nfunction "
                       "GetChildChecked( self, name, recursive )\n\n-- входные параметры\nname: "
                       "string - имя\nrecursive: boolean - искать глубже\n\n-- выходное "
                       "значение\nWidgetSafe - найденный виджет"));
    const auto function = io::parseFunctionCard(widget, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->owner, QStringLiteral("WidgetSafe"));
    QCOMPARE(function->params.size(), std::size_t{2});
    QCOMPARE(function->returns.size(), std::size_t{1});
    QCOMPARE(function->returns.front().type.render(), QStringLiteral("WidgetSafe"));

    // A subclass method: the stem names the class.
    const io::ApiSymbolDoc button =
        functionCard(QStringLiteral("ButtonSetVal"), QStringLiteral("SetVal"),
                     QStringLiteral("SetVal( self, name, value )"), QString(),
                     QStringLiteral("-- семантика\nfunction SetVal( self, name, value )"));
    const auto method = io::parseFunctionCard(button, context());
    QVERIFY(method.has_value());
    QCOMPARE(method->owner, QStringLiteral("ButtonSafe"));
}

void TestApiGen::aCardThatLostItsLibraryFindsIt() {
    // No `lib`, no "-- библиотека": the file stem still names userMods.
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("UserModsGetGlobalConfigSection"), QStringLiteral("GetGlobalConfigSection"),
        QStringLiteral("GetGlobalConfigSection( name )"), QString(),
        QStringLiteral("-- объявление\nfunction GetGlobalConfigSection( name )\n\n-- "
                       "параметры\nname: string - раздел\n\n-- возвращаемые значения\ntable or "
                       "nil - сохранённое"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->ownerKind, io::OwnerKind::Library);
    QCOMPARE(function->owner, QStringLiteral("userMods"));
    QCOMPARE(function->returns.size(), std::size_t{1});
    QCOMPARE(function->returns.front().type.render(), QStringLiteral("table?"));
}

void TestApiGen::aReturnedTableKeepsItsFields() {
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("MountGetInfo"), QStringLiteral("GetInfo"),
        QStringLiteral("mount.GetInfo( mountId )"), QStringLiteral("mount"),
        QStringLiteral("-- объявление:\nfunction GetInfo( mountId )\n\n-- параметры:\nmountId: "
                       "ObjectId (not nil) -- идентификатор\n\n-- возвращаемые значения -\ntable "
                       "or nil - если есть маунт, то таблица с полями:\n  id: ObjectId - "
                       "идентификатор\n  grade: number (integer) - грейд\n  description: "
                       "ValuedText or nil - описание\n  currentLevelStats: table - "
                       "характеристики\n    speed: number - скорость\n\n  hasLender: boolean - "
                       "выдано другом\n  timeLeftMs: number (int) - время жизни, иначе nil\n  "
                       "timeLeft: boolean or nil - сколько осталось. Поля:\n    h, m, s: integer "
                       "- часов, минут, секунд\n--{ часть таблицы, реализованная только для UI\n  "
                       "image: TextureId - иконка\n--}"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->params.front().type.render(), QStringLiteral("ObjectId"));
    QCOMPARE(function->returns.size(), std::size_t{1});
    const io::ApiReturn& info = function->returns.front();
    QCOMPARE(info.type.optionality, io::Optionality::Optional);
    QStringList fields;
    for (const io::ApiValue& field : info.fields)
        fields.append(field.name + u':' + field.type.render());
    // `speed` is a field of currentLevelStats, one level down: not the
    // result's. "иначе nil" in a description widens the type; a "boolean"
    // with fields of its own is a table; the "--{ ... --}" bracket of UI-only
    // fields is not a section header.
    QCOMPARE(fields, (QStringList{
                         QStringLiteral("id:ObjectId"), QStringLiteral("grade:integer"),
                         QStringLiteral("description:ValuedText?"),
                         QStringLiteral("currentLevelStats:table"),
                         QStringLiteral("hasLender:boolean"), QStringLiteral("timeLeftMs:integer?"),
                         QStringLiteral("timeLeft:table?"), QStringLiteral("image:TextureId")}));

    io::StubSources sources;
    sources.cards = {card};
    const QByteArray text = io::renderLuaCatsStubs(sources).text;
    QVERIFY(text.contains("---@return MountGetInfoResult? # если есть маунт"));
    QVERIFY(text.contains("---@class MountGetInfoResult\n---@field id ObjectId"));
    QVERIFY(text.contains("function mount.GetInfo(mountId) end"));
}

void TestApiGen::anAbsentReturnIsNoReturn() {
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("AvatarStopMoving"), QStringLiteral("StopMoving"),
        QStringLiteral("avatar.StopMoving()"), QStringLiteral("avatar"),
        QStringLiteral("-- объявление\nfunction StopMoving()\n\n-- возвращаемые значения\nнет"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QVERIFY(function->returns.empty());
}

void TestApiGen::aHandlerCardTheClientLacksIsLeftOut() {
    // common.OnEvent documents a handler an addon writes, not a function the
    // client has: a stub would make `common.OnEvent(...)` look callable.
    io::StubSources sources;
    sources.cards = {
        functionCard(QStringLiteral("CommonOnEvent"), QStringLiteral("OnEvent"),
                     QStringLiteral("common.OnEvent( params )"), QStringLiteral("common"),
                     QStringLiteral("-- объявление\nfunction OnEvent( params )")),
        functionCard(QStringLiteral("CommonGetAddonName"), QStringLiteral("GetAddonName"),
                     QStringLiteral("common.GetAddonName()"), QStringLiteral("common"),
                     QStringLiteral("-- объявление\nfunction GetAddonName()"))};
    sources.runtimeLibraries = {
        {QStringLiteral("common"), {QStringLiteral("GetAddonName"), QStringLiteral("LogInfo")}}};
    const io::Stubs stubs = io::renderLuaCatsStubs(sources);
    QCOMPARE(stubs.report.droppedCards, QStringList{QStringLiteral("CommonOnEvent")});
    QVERIFY(!stubs.text.contains("common.OnEvent"));
    QVERIFY(stubs.text.contains("function common.GetAddonName() end"));
    // LogInfo has no card, and still is not an undefined field.
    QVERIFY(stubs.text.contains("function common.LogInfo(...) end"));
    QCOMPARE(stubs.report.runtimeOnly, 1);
}

void TestApiGen::aKeywordParameterIsRenamed() {
    io::StubSources sources;
    sources.cards = {functionCard(
        QStringLiteral("AvatarRunTo"), QStringLiteral("RunTo"),
        QStringLiteral("avatar.RunTo( end )"), QStringLiteral("avatar"),
        QStringLiteral("-- объявление\nfunction RunTo( end )\n\n-- параметры\nend: number"))};
    const QByteArray text = io::renderLuaCatsStubs(sources).text;
    QVERIFY(text.contains("---@param end_ number"));
    QVERIFY(text.contains("function avatar.RunTo(end_) end"));
    QString error;
    QVERIFY2(compiles(text, error), qPrintable(error));
}

void TestApiGen::aCardTakesWhatItDefersToFromTheTemplate() {
    // PlayFadeEffect types start/finish itself and points at the template for
    // the rest; the link's own words are Russian, which a `\w` without
    // Unicode properties does not match.
    io::CardContext templated = context();
    templated.pages.insert(
        QStringLiteral("sEffectsPlayEffectTemplate"),
        QStringLiteral("```text\n-- Семантика\nfunction PlayEffect( self, start, finish, timeMs "
                       ")\n\n-- Входные параметры\nself: WidgetSafe - виджет\nstart: (тип зависит "
                       "от типа эффекта) or nil - начало\nfinish: (тип зависит от типа эффекта) "
                       "or nil - конец\ntimeMs: number (int) or nil - длительность\n\n-- "
                       "Возвращаемые значения\nНет\n```\n"));
    io::ApiSymbolDoc card = functionCard(
        QStringLiteral("WidgetPlayFadeEffect"), QStringLiteral("PlayFadeEffect"),
        QStringLiteral("PlayFadeEffect( self, start, finish, timeMs )"), QString(),
        QStringLiteral("-- Класс\nWidgetSafe\n\n-- Типы шаблонных аргументов\nstart: number "
                       "(float) [ 0, 1 ] or nil - начальная\nfinish: number (float) [ 0, 1 ] or "
                       "nil - конечная"));
    card.md.prepend(QStringLiteral("Соответствует шаблону [PlayEffect( self, start, finish, "
                                   "timeMs )](../widgets/sEffectsPlayEffectTemplate.md)\n\n"));
    const auto function = io::parseFunctionCard(card, templated);
    QVERIFY(function.has_value());
    QCOMPARE(function->arity, io::ArityOrigin::Title);
    QStringList params;
    for (const io::ApiValue& param : function->params)
        params.append(param.name + u':' + param.type.render());
    QCOMPARE(params, (QStringList{QStringLiteral("start:number?"), QStringLiteral("finish:number?"),
                                  QStringLiteral("timeMs:integer?")}));
    QVERIFY(function->returns.empty());
}

void TestApiGen::anArgumentTheCardMisnamesIsTakenByPosition() {
    // Declared `SpellId`, documented `id`: one argument, one line.
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("SpellLibGetCooldown"), QStringLiteral("GetCooldown"),
        QStringLiteral("spellLib.GetCooldown( SpellId )"), QStringLiteral("spellLib"),
        QStringLiteral("-- объявление:\nfunction GetCooldown( SpellId )\n\n-- параметры\nid: "
                       "SpellId - Id умения"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->params.front().type.render(), QStringLiteral("SpellId"));

    // Two arguments, one documented line: position proves nothing.
    const io::ApiSymbolDoc uneven = functionCard(
        QStringLiteral("AvatarSwap"), QStringLiteral("Swap"), QStringLiteral("avatar.Swap( a, b )"),
        QStringLiteral("avatar"),
        QStringLiteral("-- объявление:\nfunction Swap( a, b )\n\n-- параметры\nslot: number"));
    const auto swap = io::parseFunctionCard(uneven, context());
    QVERIFY(swap.has_value());
    QVERIFY(swap->params.front().type.isUnknown());
    QVERIFY(swap->params.back().type.isUnknown());
}

void TestApiGen::aLineThatStartsWithItsTypeIsNotAName() {
    const io::ApiSymbolDoc clip = functionCard(
        QStringLiteral("WidgetSetClipContent"), QStringLiteral("SetClipContent"),
        QStringLiteral("SetClipContent( self, clipContent )"), QString(),
        QStringLiteral("-- класс\nметод имеется у всех типов виджетов\n\n-- семантика\nfunction "
                       "SetClipContent( self, clipContent )\n\n-- входные параметры "
                       "отсутствуют\nboolean - true, если обрезать"));
    const auto function = io::parseFunctionCard(clip, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->params.front().type.render(), QStringLiteral("boolean"));

    // "uniqueId: WString": a name spelled like a class, then a colon. The name
    // stays a name, and the type is the one after the colon.
    const io::ApiSymbolDoc named = functionCard(
        QStringLiteral("UnitGetPlayer"), QStringLiteral("GetPlayer"),
        QStringLiteral("unit.GetPlayer( name, objectId )"), QStringLiteral("unit"),
        QStringLiteral("-- объявление:\nfunction GetPlayer( name, objectId )\n\n-- "
                       "параметры:\nobjectId: WString - идентификатор\nname: WString - имя"));
    const auto player = io::parseFunctionCard(named, context());
    QVERIFY(player.has_value());
    QCOMPARE(player->params.back().name, QStringLiteral("objectId"));
    QCOMPARE(player->params.back().type.render(), QStringLiteral("WString"));
}

void TestApiGen::aNilFirstReturnIsOneOptionalValue() {
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("SpellLibGetCooldown"), QStringLiteral("GetCooldown"),
        QStringLiteral("spellLib.GetCooldown( id )"), QStringLiteral("spellLib"),
        QStringLiteral("-- объявление:\nfunction GetCooldown( id )\n\n-- возвращаемые "
                       "значения\nnil, если такого умения нет\ntable, если действие в слоте "
                       "есть\n\n-- поля возвращаемой таблицы\ndurationMs: number (int) - "
                       "всего\nremainingMs: number (int) - осталось"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->returns.size(), std::size_t{1});
    QCOMPARE(function->returns.front().type.render(), QStringLiteral("table?"));
    QCOMPARE(function->returns.front().fields.size(), std::size_t{2});

    // "(not nil)" in the type column outweighs a TODO about nil in the prose.
    const io::ApiSymbolDoc id = functionCard(
        QStringLiteral("AvatarGetId"), QStringLiteral("GetId"), QStringLiteral("avatar.GetId()"),
        QStringLiteral("avatar"),
        QStringLiteral("-- объявление:\nfunction GetId()\n\n-- возвращаемое значение\nid: ObjectId "
                       "(not nil) -- идентификатор (TODO: при старте скриптов может быть nil)"));
    const auto getId = io::parseFunctionCard(id, context());
    QVERIFY(getId.has_value());
    QCOMPARE(getId->returns.front().type.render(), QStringLiteral("ObjectId"));
}

void TestApiGen::anEventNameIsAClosedSet() {
    io::StubSources sources;
    sources.cards = {functionCard(
        QStringLiteral("CommonUnRegisterEvent"), QStringLiteral("UnRegisterEvent"),
        QStringLiteral("common.UnRegisterEvent( sysEventName )"), QStringLiteral("common"),
        QStringLiteral("-- объявление\nfunction UnRegisterEvent( sysEventName )\n\n-- "
                       "параметры\nsysEventName: string - название события"))};
    const QByteArray text = io::renderLuaCatsStubs(sources).text;
    QVERIFY(text.contains("---@param sysEventName EventName название события\n"));
}

void TestApiGen::aCardThatListsOnlyFieldsAnswersOneTable() {
    // cartographer.GetSosInfo lists `name: TYPE` lines and no value line: the
    // fields of the one table it answers, not seven return values.
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("CartographerGetSosInfo"), QStringLiteral("GetSosInfo"),
        QStringLiteral("cartographer.GetSosInfo( id )"), QStringLiteral("cartographer"),
        QStringLiteral("-- объявление:\nfunction GetSosInfo( id )\n\n-- параметры:\nid: ObjectId "
                       "- объект\n\n-- возвращаемые значения\nid: ObjectId - объект\nzonesMapId: "
                       "ObjectId or nil - карта\nposition: GamePosition - позиция"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->returns.size(), std::size_t{1});
    QCOMPARE(function->returns.front().type.render(), QStringLiteral("table"));
    QStringList fields;
    for (const io::ApiValue& field : function->returns.front().fields)
        fields.append(field.name + u':' + field.type.render());
    QCOMPARE(fields,
             (QStringList{QStringLiteral("id:ObjectId"), QStringLiteral("zonesMapId:ObjectId?"),
                          QStringLiteral("position:GamePosition")}));

    // "-- возвращаемые значения - таблица:" names the table on the header,
    // then its fields at the left margin.
    const io::ApiSymbolDoc speed = functionCard(
        QStringLiteral("AvatarGetMainhandSpeed"), QStringLiteral("GetMainhandSpeed"),
        QStringLiteral("avatar.GetMainhandSpeed()"), QStringLiteral("avatar"),
        QStringLiteral("-- объявление:\nfunction GetMainhandSpeed()\n\n-- возвращаемые значения - "
                       "таблица:\nbase: number(float) -- базовое\neffective: number(float) -- "
                       "текущее"));
    const auto mainhand = io::parseFunctionCard(speed, context());
    QVERIFY(mainhand.has_value());
    QCOMPARE(mainhand->returns.size(), std::size_t{1});
    QCOMPARE(mainhand->returns.front().fields.size(), std::size_t{2});
}

void TestApiGen::theTitleWinsWhenItNamesMoreOfTheDocumentedParameters() {
    // object.GetBuffs: the declaration lost `ignoreInvisible`; the title and
    // the parameter list both have it.
    const io::ApiSymbolDoc card = functionCard(
        QStringLiteral("ObjectGetBuffs"), QStringLiteral("GetBuffs"),
        QStringLiteral("object.GetBuffs( objectId, ignoreInvisible )"), QStringLiteral("object"),
        QStringLiteral("-- объявление\nfunction GetBuffs( objectId )\n\n-- параметры\nobjectId: "
                       "ObjectId - объект\nignoreInvisible: boolean or nil - без невидимых"));
    const auto function = io::parseFunctionCard(card, context());
    QVERIFY(function.has_value());
    QCOMPARE(function->arity, io::ArityOrigin::Title);
    QCOMPARE(function->params.size(), std::size_t{2});
    QCOMPARE(function->params.back().type.render(), QStringLiteral("boolean?"));
}

void TestApiGen::theRealDocsCompileAndMeetTheBar() {
    QVERIFY(io::ApiDocs::instance().loaded());
    const auto* online = io::ApiDocs::instance().symbol(QStringLiteral("AvatarOnlineStatus"));
    QVERIFY(online);
    QCOMPARE(online->values.size(), 4);
    QVERIFY(online->values.contains(QStringLiteral("ENUM_AvatarOnlineStatus_Shadow")));
    const auto* revival =
        io::ApiDocs::instance().symbol(QStringLiteral("CreateRevivalRollResultStatus"));
    QVERIFY(revival);
    QCOMPARE(revival->values.size(), 9);
    const io::Stubs stubs = io::renderLuaCatsStubs(realSources());
    QString error;
    QVERIFY2(compiles(stubs.text, error), qPrintable(error));

    const io::StubReport& report = stubs.report;
    QVERIFY2(report.untypedParameters.size() <= kUntypedParameterBudget,
             qPrintable(report.untypedParameters.join(u' ')));
    QVERIFY2(report.unreadCards.isEmpty(), qPrintable(report.unreadCards.join(u' ')));
    QCOMPARE_GT(report.libraryFunctions, 1000);
    QCOMPARE_GT(report.methods, 200);
    QCOMPARE_GT(report.events, 500);
    QCOMPARE_GT(report.resultClasses, 100);

    // The cards the fixtures above imitate, as the real docs render them.
    QVERIFY(stubs.text.contains("---@alias EventName\n"));
    QVERIFY(stubs.text.contains("---| \"EVENT_OBJECT_HEALTH_CHANGED\"\n"));
    // The Esc manager's own protocol, in no event card.
    QVERIFY(stubs.text.contains("---| \"SCRIPT_ESCSEQUENCE_CLOSE\"\n"));
    QVERIFY(stubs.text.contains("function avatar.SetFollowTarget(isFollow) end"));
    QVERIFY(stubs.text.contains("function Sound2DLua:Play() end"));
    QVERIFY(stubs.text.contains("function WidgetSafe:GetChildChecked("));
    QVERIFY(stubs.text.contains("function userMods.GetGlobalConfigSection("));
    for (const char* signature : {"avatar.GetItemClassList(", "itemLib.GetDressConditions(",
                                  "itemLib.GetDressToSlotConditions(", "raid.MapVarsSaveResponse(",
                                  "object.SetControl3DForProjected(", "TextContainerSafe:PopFront(",
                                  "WidgetSafe:RotateWithChildren("})
        QVERIFY2(stubs.text.contains(QByteArray("function ") + signature), signature);
    QVERIFY(!stubs.text.contains("function AvatarSafe:GetItemClassList("));
    QVERIFY(stubs.text.contains("---@class MountGetInfoResult\n"));
    QVERIFY(!stubs.text.contains("function common.OnEvent("));
    QVERIFY(stubs.text.contains("---@param sysEventName EventName"));
    QVERIFY(stubs.text.contains("function apitype(value) end"));
    QVERIFY(stubs.text.contains("function HasGlobalConst(name) end"));
    QVERIFY(stubs.text.contains("---@param winnerId ObjectId|UniqueId "));
    QVERIFY(stubs.text.contains("---@alias ObjectId integer"));
    QVERIFY(stubs.text.contains("---@class UniqueId"));
    QVERIFY(stubs.text.contains("---@field categorySysName string?"));
    QVERIFY(!stubs.text.contains("ItemLibGetSlotFullInfoResult2"));
    QVERIFY(stubs.text.contains("---@param uniqueId UniqueId? уникальный идентификатор персонажа"));
    QVERIFY(stubs.text.contains("---@return CommonGetDelayedCallsResult[] #"));
    QVERIFY(stubs.text.contains(
        "---@class CommonGetDelayedCallsResult\n---@field executeTimestamp integer"));
    QVERIFY(stubs.text.contains("---@return SpellLibGetDescriptionParamsResult[]? #"));
    QVERIFY(stubs.text.contains("---@return SpellLibGetRequiredBuffsResult[] #"));
    const auto classBlock = [&stubs](QByteArrayView header) {
        const QByteArrayView text{stubs.text};
        const auto start = text.indexOf(header);
        if (start < 0)
            return QByteArrayView{};
        const auto block = text.sliced(start);
        const auto end = block.indexOf("\n\n");
        return end < 0 ? block : block.first(end);
    };
    const auto spellRow = classBlock("---@class SpellLibGetDescriptionParamsResult\n");
    QVERIFY(spellRow.contains("---@field key WString "));
    QVERIFY(spellRow.contains("---@field value ValuedText|number "));
    // Event types are string values. The client publishes the start schedule as a separate list.
    const auto eventInfo = classBlock("---@class MatchMakingGetEventInfoResult\n");
    QVERIFY(eventInfo.contains("---@field eventType string "));
    QVERIFY(eventInfo.contains("---@field startTimes table? "));
    const auto buttonGetter = stubs.text.indexOf("function ButtonSafe:GetValuedText()");
    QVERIFY(buttonGetter >= 0);
    const auto precedingReturn = stubs.text.lastIndexOf("---@return ", buttonGetter);
    QVERIFY(precedingReturn >= 0);
    QVERIFY(stubs.text.sliced(precedingReturn, buttonGetter - precedingReturn)
                .startsWith("---@return ValuedText #"));
}

void TestApiGen::rendersTheSameBytesTwice() {
    const io::StubSources sources = realSources();
    const QByteArray first = io::renderLuaCatsStubs(sources).text;
    QCOMPARE(io::renderLuaCatsStubs(sources).text, first);
}

} // namespace

QTEST_MAIN(TestApiGen)
#include "test_apigen.moc"
