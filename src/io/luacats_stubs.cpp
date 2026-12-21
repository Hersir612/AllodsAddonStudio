#include "io/luacats_stubs.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QStringView>

#include "io/api_card.h"
#include "io/api_docs.h"
#include "io/lua_type.h"

namespace aoui::io {
namespace {

// Lua's own libraries: lua-language-server defines them for the LuaJIT
// runtime, and a stub table of the same name would replace its definitions.
constexpr std::array<QStringView, 10> kStandardLibraries{
    u"bit", u"coroutine", u"debug", u"io", u"jit", u"math", u"os", u"package", u"string", u"table"};

constexpr std::array<QStringView, 21> kLuaKeywords{
    u"and", u"break",    u"do",     u"else", u"elseif", u"end",   u"false",
    u"for", u"function", u"if",     u"in",   u"local",  u"nil",   u"not",
    u"or",  u"repeat",   u"return", u"then", u"true",   u"until", u"while"};

// The widgets a returned widget may really be; see AnyWidget below.
constexpr QStringView kAnyWidget = u"AnyWidget";
constexpr QStringView kWidgetBase = u"WidgetSafe";
constexpr QStringView kResourceBase = u"ResourceId";

// The Lua class a type card declares: TypeWString documents WString.
[[nodiscard]] QString classOfTypeCard(const QString& card) {
    constexpr QStringView kPrefix = u"Type";
    if (card.size() > kPrefix.size() && card.startsWith(kPrefix) &&
        card.at(kPrefix.size()).isUpper())
        return card.mid(kPrefix.size());
    return card;
}

// Pages filed with the type cards that describe the runtime, not a type.
[[nodiscard]] bool isDocumentPage(const QString& card) {
    return card.startsWith(QStringLiteral("LuaApi"));
}

// The owner stem of a card: WidgetGetChildChecked -> Widget.
[[nodiscard]] QString stemOf(const ApiSymbolDoc& card) {
    return card.file.endsWith(card.name) ? card.file.chopped(card.name.size()) : QString();
}

// ResourceId's family: the *Id types that are handles to game resources.
// ObjectId is a number the engine hands out for world objects and UniqueId a
// player identity; neither answers GetInfo.
[[nodiscard]] bool isResourceId(const QString& name) {
    return name.endsWith(QStringLiteral("Id")) && name != kResourceBase &&
           name != QStringLiteral("ObjectId") && name != QStringLiteral("UniqueId");
}

// Card prose as `---` comment lines: links unwrapped, blank lines dropped.
void appendDoc(QByteArray& out, const QString& text) {
    static const QRegularExpression kLink(QStringLiteral(R"re(\[([^\]]+)\]\([^)]*\))re"));
    QString plain = text;
    plain.replace(kLink, QStringLiteral("\\1"));
    for (const QString& line : plain.split(u'\n')) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty())
            out += "---" + trimmed.toUtf8() + '\n';
    }
}

// A documented name as a Lua parameter: a keyword gets a trailing underscore,
// anything that is not an identifier is dropped.
[[nodiscard]] QString parameterName(const QString& name) {
    if (name == QStringLiteral("..."))
        return name;
    static const QRegularExpression kIdentifier(QStringLiteral(R"(^[A-Za-z_]\w*$)"));
    if (!kIdentifier.match(name).hasMatch())
        return {};
    if (std::ranges::contains(kLuaKeywords, QStringView(name)))
        return name + u'_';
    return name;
}

// A single line of doc text after a type, as LuaCATS wants it.
[[nodiscard]] QByteArray oneLine(const QString& doc) {
    return doc.simplified().toUtf8();
}

// A returned widget may really be any subclass: the union keeps a call of a
// subclass method on it (child:SetVariant()) off the warning list.
[[nodiscard]] QString returnedType(const LuaType& type) {
    LuaType copy = type;
    for (QString& alternative : copy.alternatives)
        if (alternative == kWidgetBase)
            alternative = kAnyWidget.toString();
    return copy.render();
}

[[nodiscard]] QString resultClassOf(const ApiFunction& function, std::size_t index) {
    return function.card + QStringLiteral("Result") +
           (index == 0 ? QString() : QString::number(index + 1));
}

void appendFields(QByteArray& out, const std::vector<ApiValue>& fields) {
    for (const ApiValue& field : fields) {
        out += "---@field " + field.name.toUtf8() + ' ' + field.type.render().toUtf8();
        if (const auto doc = oneLine(field.doc); !doc.isEmpty())
            out += ' ' + doc;
        out += '\n';
    }
}

// The engine's events are a closed set: a parameter that takes one of their
// names (common.RegisterEventHandler, UnRegisterEvent, the personal-event
// pair) is typed by the EVENT_* alias, so a misspelt literal is a type error.
// lua-language-server holds only literals to it: a `string` variable passes.
[[nodiscard]] QString parameterType(const ApiValue& parameter) {
    if (parameter.name != u"sysEventName" ||
        parameter.type.alternatives != QStringList{QStringLiteral("string")})
        return parameter.type.render();
    LuaType event = parameter.type;
    event.alternatives = {QStringLiteral("EventName")};
    return event.render();
}

// How a call names the function: "avatar.GetId", "WidgetSafe:Show", "apitype".
[[nodiscard]] QString qualifiedName(const ApiFunction& function) {
    switch (function.ownerKind) {
    case OwnerKind::Library:
        return function.owner + u'.' + function.name;
    case OwnerKind::Class:
        return function.owner + u':' + function.name;
    case OwnerKind::Global:
        return function.name;
    }
    return function.name;
}

void appendFunction(QByteArray& out, const ApiFunction& function, StubReport& report) {
    appendDoc(out, function.brief);
    if (function.deprecated)
        out += "---@deprecated\n";
    QStringList names;
    for (const ApiValue& parameter : function.params) {
        const QString name = parameterName(parameter.name);
        if (name.isEmpty())
            continue;
        names.append(name);
        ++report.parameters;
        if (parameter.type.isUnknown())
            report.untypedParameters.append(qualifiedName(function) + u'(' + name + u')');
        out += "---@param " + name.toUtf8() + ' ' + parameterType(parameter).toUtf8();
        if (!parameter.doc.isEmpty())
            out += ' ' + oneLine(parameter.doc);
        out += '\n';
    }
    for (std::size_t index = 0; index < function.returns.size(); ++index) {
        const ApiReturn& value = function.returns.at(index);
        QString type = returnedType(value.type);
        if (!value.fields.empty()) {
            QString name = resultClassOf(function, index);
            if (value.type.alternatives.contains(QStringLiteral("table[]")))
                name += QStringLiteral("[]"); // the fields describe each element
            const LuaType record{.alternatives = {name}, .optionality = value.type.optionality};
            type = record.render();
        }
        out += "---@return " + type.toUtf8();
        if (!value.doc.isEmpty())
            out += " # " + oneLine(value.doc);
        out += '\n';
    }
    const QByteArray arguments = names.join(QStringLiteral(", ")).toUtf8();
    out += "function " + qualifiedName(function).toUtf8();
    out += '(' + arguments + ") end\n\n";
}

void appendRuntimeOnly(QByteArray& out, const QString& library, const QString& member) {
    out += "---Answered by the client, documented by no card.\n"
           "---@param ... any\n"
           "function " +
           library.toUtf8() + '.' + member.toUtf8() + "(...) end\n\n";
}

// Every class a rendered type names, so the ones nobody declares can be.
void collectNames(const LuaType& type, std::set<QString>& into) {
    for (const QString& alternative : type.alternatives) {
        QString name = alternative;
        if (name.endsWith(QStringLiteral("[]")))
            name.chop(2);
        if (!name.isEmpty() && name.front().isUpper())
            into.insert(name);
    }
}

struct Built {
    std::map<QString, std::vector<ApiFunction>> byLibrary;
    std::map<QString, std::vector<ApiFunction>> byClass;
    std::vector<ApiFunction> globals;
    std::map<QString, std::vector<ApiValue>> types; // declared type -> fields (none: opaque)
    QSet<QString> valueClasses;
    QStringList events;
    std::map<QString, QStringList> textEnums;
};

[[nodiscard]] Built build(const StubSources& sources, StubReport& report) {
    std::vector<const ApiSymbolDoc*> cards;
    cards.reserve(sources.cards.size());
    for (const ApiSymbolDoc& card : sources.cards)
        cards.push_back(&card);
    std::ranges::sort(cards, {}, [](const ApiSymbolDoc* card) { return card->file; });

    Built built;
    CardContext context;
    for (const ApiSymbolDoc* card : cards) {
        if (card->kind == ApiSymbolDoc::Kind::Type && !isDocumentPage(card->name)) {
            const QString name = classOfTypeCard(card->name);
            built.types.try_emplace(name);
            context.types.add(name);
        }
        if (card->kind == ApiSymbolDoc::Kind::Function) {
            if (!card->lib.isEmpty())
                context.libraries.insert(card->lib);
            context.pages.insert(card->file, card->md);
        }
    }
    for (const auto& [file, markdown] : sources.widgetPages.asKeyValueRange())
        if (!context.pages.contains(file))
            context.pages.insert(file, markdown);
    for (const ApiSymbolDoc* card : cards) {
        if (card->kind != ApiSymbolDoc::Kind::Function)
            continue;
        const QString stem = stemOf(*card);
        if (!stem.isEmpty() && (built.types.contains(stem) || stem.endsWith(QStringLiteral("Lua"))))
            context.valueClasses.insert(stem);
    }
    built.valueClasses = context.valueClasses;
    for (const QString& value : std::as_const(context.valueClasses))
        context.types.add(value);

    QHash<QString, QSet<QString>> runtime;
    for (const auto& [library, members] : sources.runtimeLibraries)
        if (!std::ranges::contains(kStandardLibraries, QStringView(library)))
            runtime.insert(library, QSet<QString>(members.begin(), members.end()));

    QSet<QString> seen;
    for (const ApiSymbolDoc* card : cards) {
        switch (card->kind) {
        case ApiSymbolDoc::Kind::Event:
            if (!card->name.contains(u'*'))
                built.events.append(card->name);
            continue;
        case ApiSymbolDoc::Kind::Enum:
            if (QStringList values = textEnumValues(*card); !values.isEmpty())
                built.textEnums.insert_or_assign(card->file, std::move(values));
            continue;
        case ApiSymbolDoc::Kind::Type:
            if (!isDocumentPage(card->name))
                built.types.insert_or_assign(classOfTypeCard(card->name),
                                             recordFields(*card, context.types));
            continue;
        case ApiSymbolDoc::Kind::Function:
            break;
        }
        std::expected<ApiFunction, CardError> parsed = parseFunctionCard(*card, context);
        if (!parsed.has_value()) {
            report.unreadCards.append(card->file);
            continue;
        }
        ApiFunction& function = *parsed;
        if (function.ownerKind == OwnerKind::Library) {
            const auto answered = runtime.constFind(function.owner);
            if (answered != runtime.constEnd() && !answered->contains(function.name)) {
                report.droppedCards.append(card->file);
                continue;
            }
        }
        const QString key = function.owner + u'.' + function.name;
        if (seen.contains(key))
            continue;
        seen.insert(key);
        for (const QString& spelling : std::as_const(function.unreadTypes))
            ++report.unreadTypes.try_emplace(spelling, 0).first->second;
        if (function.arity == ArityOrigin::Title)
            ++report.arityFromTitle;
        switch (function.ownerKind) {
        case OwnerKind::Library: {
            const QString owner = function.owner;
            built.byLibrary.try_emplace(owner).first->second.push_back(std::move(function));
            break;
        }
        case OwnerKind::Class: {
            const QString owner = function.owner;
            built.byClass.try_emplace(owner).first->second.push_back(std::move(function));
            break;
        }
        case OwnerKind::Global:
            built.globals.push_back(std::move(function));
            break;
        }
    }
    for (auto& [library, functions] : built.byLibrary)
        std::ranges::sort(functions, {}, &ApiFunction::name);
    for (auto& [owner, methods] : built.byClass)
        std::ranges::sort(methods, {}, &ApiFunction::name);
    std::ranges::sort(built.globals, {}, &ApiFunction::name);
    built.events.append(sources.events);
    built.events.sort();
    built.events.removeDuplicates();
    return built;
}

} // namespace

Stubs renderLuaCatsStubs(const StubSources& sources) {
    Stubs stubs;
    StubReport& report = stubs.report;
    const Built built = build(sources, report);

    // The classes that hold widget methods, for the AnyWidget union.
    QStringList widgets;
    for (const auto& [owner, methods] : built.byClass)
        if (!built.valueClasses.contains(owner))
            widgets.append(owner);
    if (widgets.isEmpty())
        widgets.append(kWidgetBase.toString());

    QByteArray out;
    out += "---@meta\n"
           "-- The Allods Online Lua API, as LuaCATS stubs for lua-language-server.\n"
           "-- Generated by `aas --api-stubs` from resources/apidocs/api.json:\n"
           "-- regenerate it, do not edit it.\n\n";

    out += "---@alias " + kAnyWidget.toUtf8() + ' ' + widgets.join(u'|').toUtf8() + "\n\n";

    out += "---The name of an engine event (the EVENT_* cards).\n---@alias EventName\n";
    for (const QString& event : built.events)
        out += "---| \"" + event.toUtf8() + "\"\n";
    out += '\n';
    report.events = static_cast<int>(built.events.size());

    for (const auto& [card, values] : built.textEnums) {
        out += "---@alias Enum" + card.toUtf8() + '\n';
        for (const QString& value : values)
            out += "---| \"" + value.toUtf8() + "\"\n";
        out += '\n';
        ++report.textEnums;
    }

    // Types: the opaque handles, the documented records, and every class a
    // method hangs on.
    std::set<QString> declared;
    std::set<QString> referenced;
    std::set<QString> classes;
    for (const auto& [name, fields] : built.types)
        classes.insert(name);
    for (const auto& [owner, methods] : built.byClass)
        classes.insert(owner);
    for (const QString& name : classes) {
        if (name == QStringLiteral("ObjectId")) {
            out += "---@alias ObjectId integer\n\n";
            declared.insert(name);
            continue;
        }
        QByteArray parent;
        if (built.byClass.contains(name) && !built.valueClasses.contains(name) &&
            name != kWidgetBase)
            parent = " : " + kWidgetBase.toUtf8();
        else if (isResourceId(name))
            parent = " : " + kResourceBase.toUtf8();
        out += "---@class " + name.toUtf8() + parent + '\n';
        if (const auto record = built.types.find(name); record != built.types.end()) {
            appendFields(out, record->second);
            if (!record->second.empty())
                ++report.recordTypes;
            for (const ApiValue& field : record->second)
                collectNames(field.type, referenced);
        }
        declared.insert(name);
        const auto methods = built.byClass.find(name);
        if (methods == built.byClass.end()) {
            out += '\n';
            continue;
        }
        out += "local " + name.toUtf8() + " = {}\n\n";
        for (const ApiFunction& method : methods->second) {
            appendFunction(out, method, report);
            ++report.methods;
        }
    }

    // The tables functions answer with, field by field.
    std::vector<const ApiFunction*> all;
    for (const auto& [library, functions] : built.byLibrary)
        for (const ApiFunction& function : functions)
            all.push_back(&function);
    for (const auto& [owner, methods] : built.byClass)
        for (const ApiFunction& method : methods)
            all.push_back(&method);
    for (const ApiFunction& function : built.globals)
        all.push_back(&function);
    for (const ApiFunction* function : all) {
        for (const ApiValue& parameter : function->params)
            collectNames(parameter.type, referenced);
        for (std::size_t index = 0; index < function->returns.size(); ++index) {
            const ApiReturn& value = function->returns.at(index);
            collectNames(value.type, referenced);
            if (value.fields.empty())
                continue;
            out += "---@class " + resultClassOf(*function, index).toUtf8() + '\n';
            appendFields(out, value.fields);
            out += '\n';
            declared.insert(resultClassOf(*function, index));
            ++report.resultClasses;
            for (const ApiValue& field : value.fields)
                collectNames(field.type, referenced);
        }
    }

    // Libraries, with a stub for what the client answers and no card names.
    QHash<QString, QStringList> runtimeOnly;
    for (const auto& [library, members] : sources.runtimeLibraries) {
        if (std::ranges::contains(kStandardLibraries, QStringView(library)))
            continue;
        const auto documented = built.byLibrary.find(library);
        QStringList undocumented;
        for (const QString& member : members) {
            const bool known =
                documented != built.byLibrary.end() &&
                std::ranges::contains(documented->second, member, &ApiFunction::name);
            if (!known)
                undocumented.append(member);
        }
        runtimeOnly.insert(library, undocumented);
    }
    std::set<QString> libraries;
    for (const auto& [library, functions] : built.byLibrary)
        libraries.insert(library);
    for (const auto& [library, members] : runtimeOnly.asKeyValueRange())
        libraries.insert(library);
    for (const QString& library : libraries) {
        out += "---@class " + library.toUtf8() + "Lib\n" + library.toUtf8() + " = {}\n\n";
        if (const auto functions = built.byLibrary.find(library);
            functions != built.byLibrary.end())
            for (const ApiFunction& function : functions->second) {
                appendFunction(out, function, report);
                ++report.libraryFunctions;
            }
        QStringList extra = runtimeOnly.value(library);
        extra.sort();
        for (const QString& member : std::as_const(extra)) {
            appendRuntimeOnly(out, library, member);
            ++report.runtimeOnly;
        }
    }

    for (const ApiFunction& function : built.globals) {
        appendFunction(out, function, report);
        ++report.globals;
    }

    // Classes the cards name that no card declares.
    for (const QString& name : referenced)
        if (!declared.contains(name) && name != kAnyWidget && !libraries.contains(name))
            out += "---@class " + name.toUtf8() + '\n';
    out += '\n';

    out += "-- Numeric engine constants; the values are the engine's, 0 is a placeholder.\n";
    QStringList constants = sources.constants;
    constants.sort();
    constants.removeDuplicates();
    for (const QString& constant : std::as_const(constants))
        out += constant.toUtf8() + " = 0\n";
    report.constants = static_cast<int>(constants.size());

    out += "\n-- The form every addon script sees.\n"
           "---@type AnyWidget\nmainForm = nil\n\n"
           "---@type FormSafe\nstateMainForm = nil\n";
    stubs.text = std::move(out);
    return stubs;
}

} // namespace aoui::io
