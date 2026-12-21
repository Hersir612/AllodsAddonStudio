#include "emu/valued_text.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QRegularExpression>
#include <QString>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <lua.hpp>

#include "emu/api_stubs.h"
#include "emu/host_common.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/valued_object.h"
#include "emu/wstring.h"
#include "model/value_types.h"
#include "render/text.h"
#include "render/text_line.h"

namespace aoui::emu {
namespace {

constexpr const char* kMetaKey = "aoui.valuedtext.meta";
constexpr const char* kMarkerField = "__aoui_valuedtext";

using Box = ValuedTextContents;

// Count repeated references as separate work. The Lua instruction hook cannot
// interrupt the native walk of a table with many shared subtrees.
constexpr int kMaxTextKeys = 4096;
constexpr qsizetype kMaxTextUnits = 1'048'576; // UTF-16 code units per operation

struct TextBudget {
    lua_State* state = nullptr;
    int keysLeft = kMaxTextKeys;
    qsizetype unitsLeft = kMaxTextUnits;

    void visit() {
        if (keysLeft == 0)
            luaL_error(state, "ValuedText substitution limit exceeded");
        --keysLeft;
    }

    void check(qsizetype size) const {
        if (size > unitsLeft)
            luaL_error(state, "ValuedText size limit exceeded");
    }

    void charge(qsizetype size) {
        check(size);
        unitsLeft -= size;
    }
};

[[nodiscard]] Box* boxAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_getmetatable(L, index) == 0)
        return nullptr;
    lua_getfield(L, -1, kMarkerField);
    const bool ours = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return ours ? static_cast<Box*>(lua_touserdata(L, index)) : nullptr;
}

[[nodiscard]] Box& checkBox(lua_State* L, int index) {
    Box* const box = boxAt(L, index);
    if (box == nullptr) {
        luaL_argerror(L, index, "ValuedText expected");
        std::unreachable();
    }
    return *box;
}

void pushMetatable(lua_State* L);

void pushValuedText(lua_State* L, Box value) {
    auto* const storage = static_cast<Box*>(lua_newuserdata(L, sizeof(Box)));
    std::construct_at(storage, std::move(value));
    pushMetatable(L);
    lua_setmetatable(L, -2); // the userdata, one below the metatable just pushed
}

// The same substitutions have two consumers. ToWString and the canvas read the
// visible text, while userMods.FromValuedText keeps tags and nested markup.
[[nodiscard]] QString resolved(const Box& box);

void appendFragment(QXmlStreamWriter& writer, const QString& fragment, const QString& output,
                    const TextBudget& budget) {
    QXmlStreamReader xml(fragment);
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement || token == QXmlStreamReader::EndElement ||
            token == QXmlStreamReader::Characters)
            writer.writeCurrentToken(xml);
        budget.check(output.size());
    }
}

enum class Output : std::uint8_t { Compact, Indented };

[[nodiscard]] QString expanded(const Box& box, Output mode, TextBudget& budget) {
    // Repeated input counts too, including comments stripped from the result.
    budget.charge(box.format.size());
    QString out;
    QXmlStreamWriter writer(&out);
    writer.setAutoFormatting(mode == Output::Indented);
    writer.setAutoFormattingIndent(2);
    QXmlStreamReader xml(box.format);
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto attrs = xml.attributes();
            const auto key = attrs.value(QStringLiteral("name")).toString();
            // Some formats use <rs name="key">, others <rs class="key">.
            const auto classKey =
                key.isEmpty() ? attrs.value(QStringLiteral("class")).toString() : key;
            const auto style = box.values.find(QStringLiteral("rs:") + classKey);
            const bool replaceClass = xml.name() == u"rs" && style != box.values.end();
            writer.writeStartElement(xml.name());
            for (const auto& attr : attrs)
                if (!replaceClass || attr.name() != u"class")
                    writer.writeAttribute(attr);
            if (replaceClass)
                writer.writeAttribute(QStringLiteral("class"), style->second);
            if (xml.name() == u"r") {
                if (const auto nested = box.markup.find(key); nested != box.markup.end())
                    appendFragment(writer, nested->second, out, budget);
                else if (const auto it = box.values.find(key); it != box.values.end())
                    writer.writeCharacters(it->second);
            }
        } else if (token == QXmlStreamReader::Characters || token == QXmlStreamReader::EndElement) {
            writer.writeCurrentToken(xml);
        }
        // Check incrementally, before another occurrence of a repeated
        // substitution or an indented element can grow the output.
        budget.check(out.size());
    }
    if (mode == Output::Compact)
        out.replace(u'\n', QStringLiteral("&#10;")).replace(u'\r', QStringLiteral("&#13;"));
    budget.charge(out.size());
    return out;
}

void validateExpansion(const Box& box, TextBudget& budget) {
    // The writer enforces the limit incrementally. Only the check is needed
    // here, since an editable ValuedText retains its unexpanded format.
    static_cast<void>(expanded(box, Output::Compact, budget));
}

void setNested(Box& box, const QString& key, const Box& child, TextBudget& budget) {
    // SetPlainText carries literal data. Re-parsing its synthetic <html>
    // wrapper as a template would collapse spaces and embedded newlines.
    if (child.plain) {
        budget.charge(child.plain->size());
        box.values[key] = *child.plain;
        box.markup.erase(key);
        return;
    }
    // Limit expansion before resolving the same substitutions to visible text.
    auto markup = expanded(child, Output::Compact, budget);
    box.values[key] = resolved(child);
    box.markup[key] = std::move(markup);
}

void setValue(lua_State* L, Box& box, const QString& key, int index, TextBudget& budget) {
    if (const auto* child = boxAt(L, index)) {
        setNested(box, key, *child, budget);
        return;
    }
    auto value = textValueArgument(L, index);
    budget.charge(value.size());
    box.values[key] = std::move(value);
    box.markup.erase(key);
}

void assignPlainText(Box& box, const QString& text) {
    box.format = QStringLiteral("<html>%1</html>").arg(text.toHtmlEscaped());
    box.plain = text;
}

void assignFormat(Box& box, const QString& text) {
    QXmlStreamReader xml(text);
    while (!xml.atEnd())
        xml.readNext();
    if (xml.hasError()) {
        assignPlainText(box, text);
    } else {
        box.format = text;
        box.plain.reset();
    }
}

// A plain string in SetTextValues supplies a CSS class. A WString supplies
// text. SetVal, by contrast, accepts either spelling for a text substitution.
void fillNested(lua_State* L, int tableIndex, Box& box, std::vector<const void*>& ancestors,
                TextBudget& budget) {
    constexpr auto kMaxLevels = 16U;
    if (!lua_istable(L, tableIndex) || ancestors.size() >= kMaxLevels || lua_checkstack(L, 8) == 0)
        return;
    const auto* identity = lua_topointer(L, tableIndex);
    if (std::ranges::contains(ancestors, identity))
        return;
    ancestors.push_back(identity);
    lua_pushliteral(L, "format");
    lua_rawget(L, tableIndex);
    if (const auto* source = boxAt(L, -1)) {
        box.format = source->format;
        box.plain = source->plain;
    } else if (const auto text = asText(L, -1)) {
        budget.check(text->size());
        assignFormat(box, *text);
    }
    lua_pop(L, 1);

    lua_pushnil(L);
    while (lua_next(L, tableIndex) != 0) {
        budget.visit();
        if (lua_type(L, -2) == LUA_TSTRING) {
            const auto key = textArgument(L, -2);
            budget.charge(key.size());
            if (key != u"format") {
                if (lua_type(L, -1) == LUA_TSTRING) {
                    auto style = textArgument(L, -1);
                    budget.charge(style.size());
                    box.values[QStringLiteral("rs:") + key] = std::move(style);
                } else if (lua_istable(L, -1)) {
                    Box child;
                    fillNested(L, lua_gettop(L), child, ancestors, budget);
                    setNested(box, key, child, budget);
                } else if (lua_type(L, -1) == LUA_TNUMBER || asWString(L, -1) ||
                           boxAt(L, -1) != nullptr || valuedObjectAt(L, -1)) {
                    setValue(L, box, key, -1, budget);
                }
            }
        }
        lua_pop(L, 1);
    }
    ancestors.pop_back();
}

void fillFromTable(lua_State* L, int tableIndex, Box& box) {
    std::vector<const void*> ancestors;
    TextBudget budget{.state = L};
    fillNested(L, tableIndex, box, ancestors, budget);
    validateExpansion(box, budget);
}

// A named placeholder supplied by an addon is not an object link on 18.0
// (api-errata.md, ValuedText:HasObjects).
[[nodiscard]] bool carriesObjectTag(const QString& markup) {
    QXmlStreamReader xml(markup);
    while (!xml.atEnd()) {
        if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"o" &&
            !xml.attributes().hasAttribute(QStringLiteral("name")))
            return true;
    }
    return false;
}

// The finished line: the same parse and the same substitution a TextView goes
// through, so `<r name="x"/>` means here what it means there.
[[nodiscard]] QString resolved(const Box& box) {
    if (box.plain)
        return *box.plain;
    // `auto`, not the Substitute alias: that one is a function_ref, and binding
    // it to a temporary lambda would dangle (the same trap render/text.h warns
    // about at resolveText).
    const auto substitute = [&box](QStringView name) -> QString {
        const auto it = box.values.find(name.toString());
        return it == box.values.end() ? QString() : it->second;
    };
    const render::ClassLookup classFor = [&box](QStringView name) -> std::optional<QString> {
        const auto it = box.values.find(QStringLiteral("rs:") + name.toString());
        return it == box.values.end() ? std::nullopt : std::optional{it->second};
    };
    const render::TextContext ctx;
    return render::resolveFormatMarkup(box.format, substitute, model::WidgetTextStyle{}, ctx,
                                       classFor)
        .text;
}

int vtSetFormat(lua_State* L) {
    auto& box = checkBox(L, 1);
    auto next = box;
    next.format = textArgument(L, 2);
    next.plain.reset();
    TextBudget budget{.state = L};
    validateExpansion(next, budget);
    box = std::move(next);
    return 0;
}

// SetPlainText -- "текст будет выводиться как есть, без попытки парсинга". The
// resolver is an XML parser, so the way to make it output text verbatim is to
// hand it no markup at all: the format becomes the escaped text inside the root
// the parser expects.
int vtSetPlainText(lua_State* L) {
    Box& box = checkBox(L, 1);
    // Wrapped in a root element, and that is not decoration: the resolver is an
    // XML parser and a document with no root resolves to nothing at all, so
    // bare escaped text here would make "выводиться как есть" mean "не
    // выводиться вовсе". Escaped first, so the text cannot BE markup.
    const auto text = textArgument(L, 2);
    const TextBudget budget{.state = L};
    budget.check(text.size());
    Box next;
    assignPlainText(next, text);
    budget.check(next.format.size());
    box = std::move(next);
    return 0;
}

int vtSetVal(lua_State* L) {
    auto& box = checkBox(L, 1);
    if (boxAt(L, 3) == &box)
        return 0;
    TextBudget budget{.state = L};
    auto next = box;
    setValue(L, next, textArgument(L, 2), 3, budget);
    validateExpansion(next, budget);
    box = std::move(next);
    return 0;
}

// ---- editing the markup's own tags -----------------------------------------
//
// SetTagAttributes( isRTag, tagName, tagAttributes ) rewrites the attributes of
// tags already in the format, which is a string transformation and nothing more:
// the format is markup, ToWString resolves it, and an attribute changed here is
// an attribute the resolver reads next time.

// One attribute to write, or to take away. `remove` is what a `false` value in
// the table means; anything that is neither a string nor `false` is an error the
// card asks for out loud.
struct TagEdit {
    QString name{};
    QString value{};
    bool remove = false;
};

// "Таблица tagAttributes должна состоять из пар ключ - значение... Пары
// ключ-значение не соответствующие этим критериям считаются ошибочными и, при
// их наличии, функция выбросит исключение." Read WHOLE before anything is
// written, so a bad pair leaves the text untouched rather than half-edited.
[[nodiscard]] std::vector<TagEdit> tagEdits(lua_State* L, int index, TextBudget& budget) {
    std::vector<TagEdit> edits;
    if (lua_istable(L, index) == 0) {
        luaL_argerror(L, index, "a table of attributes is expected");
        std::unreachable();
    }
    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        budget.visit();
        const std::optional<QString> key = asWString(L, -2);
        if (!key.has_value() || key->isEmpty()) {
            luaL_error(L, "SetTagAttributes: an attribute name must be a WString");
            std::unreachable();
        }
        budget.charge(key->size());
        if (lua_type(L, -1) == LUA_TBOOLEAN) {
            if (lua_toboolean(L, -1) != 0) {
                luaL_error(L, "SetTagAttributes: only `false` removes an attribute");
                std::unreachable();
            }
            edits.push_back(TagEdit{.name = *key, .remove = true});
        } else if (const std::optional<QString> value = asText(L, -1); value.has_value()) {
            budget.charge(value->size());
            edits.push_back(TagEdit{.name = *key, .value = *value});
        } else {
            luaL_error(L, "SetTagAttributes: an attribute value must be a string or false");
            std::unreachable();
        }
        lua_pop(L, 1);
    }
    return edits;
}

// The value of one attribute inside an opening tag's attribute text.
[[nodiscard]] QRegularExpression attributePattern(const QString& name) {
    return QRegularExpression(QStringLiteral(R"((\s*)\b%1\s*=\s*"[^"]*")")
                                  .arg(QRegularExpression::escape(name)));
}

// `attributes` is what stands between the element name and the closing bracket.
[[nodiscard]] QString editedAttributes(QString attributes, const std::vector<TagEdit>& edits) {
    for (const TagEdit& edit : edits) {
        const QRegularExpression pattern = attributePattern(edit.name);
        const QRegularExpressionMatch found = pattern.match(attributes);
        if (edit.remove) {
            if (found.hasMatch())
                attributes.remove(found.capturedStart(), found.capturedLength());
            continue;
        }
        const QString written =
            QStringLiteral(" %1=\"%2\"").arg(edit.name, edit.value.toHtmlEscaped());
        if (found.hasMatch())
            attributes.replace(found.capturedStart(), found.capturedLength(), written);
        else
            attributes.append(written);
    }
    return attributes;
}

int vtSetTagAttributes(lua_State* L) {
    Box& box = checkBox(L, 1);
    auto next = box;
    next.format = rewriteTagAttributes(L, box.format, 2);
    TextBudget budget{.state = L};
    validateExpansion(next, budget);
    box = std::move(next);
    return 0;
}

// SetClassVal( key, value ) -- which CSS class a named <rs> span shows. Stored
// under the same "rs:"-prefixed key the widget binding uses, because both ends
// are read by the same resolver.
int vtSetClassVal(lua_State* L) {
    Box& box = checkBox(L, 1);
    auto next = box;
    const auto key = QStringLiteral("rs:") + textArgument(L, 2);
    const auto style = textArgument(L, 3);
    TextBudget budget{.state = L};
    budget.charge(key.size());
    budget.charge(style.size());
    next.values[key] = style;
    validateExpansion(next, budget);
    box = std::move(next);
    return 0;
}

// SetTextValues( textValues ) -- "заполняет ValuedText переданными в textValues
// значениями", i.e. a whole table of substitutions at once.
int vtSetTextValues(lua_State* L) {
    auto& box = checkBox(L, 1);
    auto next = box;
    fillFromTable(L, 2, next);
    box = std::move(next);
    return 0;
}

int vtClearValues(lua_State* L) {
    auto& box = checkBox(L, 1);
    box.values.clear();
    box.markup.clear();
    return 0;
}

int vtToWString(lua_State* L) {
    pushWString(L, resolved(checkBox(L, 1)));
    return 1;
}

int vtIsEmpty(lua_State* L) {
    lua_pushboolean(L, resolved(checkBox(L, 1)).isEmpty() ? 1 : 0);
    return 1;
}

// Check only the fragments referenced by the current format. An unused
// substitution can also contain an object, but does not put it in this line.
int vtHasObjects(lua_State* L) {
    TextBudget budget{.state = L};
    const auto markup = expanded(checkBox(L, 1), Output::Compact, budget);
    lua_pushboolean(L, carriesObjectTag(markup) ? 1 : 0);
    return 1;
}

int vtCreateCopy(lua_State* L) {
    pushValuedText(L, checkBox(L, 1));
    return 1;
}

int vtToString(lua_State* L) {
    pushLuaText(L, resolved(checkBox(L, 1)));
    return 1;
}

int vtCollect(lua_State* L) {
    static_cast<Box*>(lua_touserdata(L, 1))->~Box();
    return 0;
}

void pushMetatable(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kMetaKey);
    if (!lua_isnil(L, -1))
        return;
    lua_pop(L, 1);

    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, kMarkerField);
    lua_pushstring(L, "ValuedText");
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, vtToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, vtCollect);
    lua_setfield(L, -2, "__gc");

    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"SetFormat", vtSetFormat},         {"SetPlainText", vtSetPlainText},
             {"SetVal", vtSetVal},               {"SetClassVal", vtSetClassVal},
             {"SetTextValues", vtSetTextValues}, {"ClearValues", vtClearValues},
             {"ToWString", vtToWString},         {"IsEmpty", vtIsEmpty},
             {"HasObjects", vtHasObjects},       {"CreateCopy", vtCreateCopy},
             {"SetTagAttributes", vtSetTagAttributes}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    // Whatever the docs name and this does not implement answers as a stub that
    // says its own name once -- the same wall every other type stands behind.
    // Nothing is left for it now that SetTagAttributes is above, but the wall
    // stays: it is what makes a method added to the docs announce itself
    // instead of dying as a nil call.
    for (const std::string& name : ApiNames::builtin().methodsOf("ValuedTextSafe")) {
        lua_getfield(L, -1, name.c_str());
        const bool already = lua_type(L, -1) != LUA_TNIL;
        lua_pop(L, 1);
        if (already)
            continue;
        pushUnimplementedStub(L, QStringLiteral("ValuedTextSafe:%1")
                                     .arg(QString::fromStdString(name)));
        lua_setfield(L, -2, name.c_str());
    }
    lua_setfield(L, -2, "__index");

    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kMetaKey);
}

// common.CreateValuedText( textValues ) -- "создает и возвращает новый
// экземпляр ValuedText". The argument is the same table SetTextValues takes,
// and every caller in the corpus passes nothing at all.
int commonCreateValuedText(lua_State* L) {
    // Filled BEFORE it is pushed. Calling the method's own C function here
    // would have it read the ValuedText off stack index 1 -- where the caller's
    // table is sitting -- and raise "ValuedText expected" on the one call form
    // that passes a table.
    Box box;
    fillFromTable(L, 1, box);
    pushValuedText(L, std::move(box));
    return 1;
}

int commonIsValuedText(lua_State* L) {
    lua_pushboolean(L, boxAt(L, 1) != nullptr ? 1 : 0);
    return 1;
}

int commonIsEmptyValuedText(lua_State* L) {
    const Box* const box = boxAt(L, 1);
    lua_pushboolean(L, box == nullptr || resolved(*box).isEmpty() ? 1 : 0);
    return 1;
}

int userModsFromValuedText(lua_State* L) {
    const bool oneLine = lua_isnoneornil(L, 2) || lua_toboolean(L, 2) != 0;
    TextBudget budget{.state = L};
    pushLuaText(L, expanded(checkBox(L, 1), oneLine ? Output::Compact : Output::Indented, budget));
    return 1;
}

// common.ExtractWStringFromValuedText -- the same substitution, handed back as
// a WString rather than as a plain string.
//
// Undocumented and real: HelpAura calls it on a live path without a guard (see
// api_names_extra.txt), and the client answers. It is `:ToWString()` under
// another name, which is why it is the same resolver and not a second one --
// two spellings of one substitution could not be allowed to differ.
int commonExtractWStringFromValuedText(lua_State* L) {
    pushWString(L, resolved(checkBox(L, 1)));
    return 1;
}

void installInto(lua_State* L, const char* library,
                 std::initializer_list<std::pair<const char*, lua_CFunction>> functions) {
    lua_getglobal(L, library);
    if (lua_type(L, -1) != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setglobal(L, library);
    }
    for (const auto& [name, fn] : functions) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_pop(L, 1);
}

} // namespace

QString rewriteTagAttributes(lua_State* L, const QString& markup, int firstArgument) {
    luaL_checktype(L, firstArgument, LUA_TBOOLEAN);
    const bool bySubstitution = lua_toboolean(L, firstArgument) != 0;
    const auto tagName = asWString(L, firstArgument + 1);
    if (!tagName) {
        luaL_argerror(L, firstArgument + 1, "WString expected");
        std::unreachable();
    }
    const QString& wanted = *tagName;
    TextBudget budget{.state = L};
    budget.check(markup.size());
    const std::vector<TagEdit> edits = tagEdits(L, firstArgument + 2, budget);
    if (edits.empty())
        return markup;

    // Every opening tag: the element name, then whatever attributes it carries,
    // then an optional slash for a self-closing one.
    static const QRegularExpression kTag(
        QStringLiteral(R"(<([A-Za-z_][\w:-]*)((?:[^<>"]|"[^"]*")*?)(/?)>)"));
    QString out;
    qsizetype from = 0;
    QRegularExpressionMatchIterator each = kTag.globalMatch(markup);
    while (each.hasNext()) {
        const QRegularExpressionMatch tag = each.next();
        const QString element = tag.captured(1);
        QString attributes = tag.captured(2);
        // Which tags this call is about.
        //
        // "Если isRTag == true, то тег ищется по имени подстановки. Именем
        // подстановки обладают теги <r>, <rs>" -- so the name being matched is
        // the tag's own `name` attribute, not the element.
        bool matches = false;
        if (bySubstitution) {
            if (element == QLatin1String("r") || element == QLatin1String("rs")) {
                const QRegularExpressionMatch named =
                    attributePattern(QStringLiteral("name")).match(attributes);
                matches = named.hasMatch() &&
                          named.captured(0).section(QLatin1Char('"'), 1, 1) == wanted;
            }
        } else {
            // "Если tagName является пустой строкой, то будут затронуты все теги".
            matches = wanted.isEmpty() || element == wanted;
        }
        if (!matches)
            continue;
        out += markup.mid(from, tag.capturedStart() - from);
        out += QStringLiteral("<%1%2%3>")
                   .arg(element, editedAttributes(std::move(attributes), edits),
                        tag.captured(3));
        budget.check(out.size());
        from = tag.capturedEnd();
    }
    // "Тег не проверяется на существование, если искомый тег не будет найден,
    // то функция не возымеет эффекта (без вывода ошибок)."
    if (from == 0)
        return markup;
    out += markup.mid(from);
    budget.check(out.size());
    return out;
}

std::optional<render::TextLine> valuedLineAt(lua_State* L, int index) {
    const auto* box = boxAt(L, index);
    if (!box)
        return std::nullopt;
    TextBudget budget{.state = L};
    auto markup = box->plain ? QString{} : expanded(*box, Output::Compact, budget);
    return render::TextLine{.text = resolved(*box), .markup = std::move(markup)};
}

std::optional<QString> resolvedValuedTextAt(lua_State* L, int index) {
    const auto* box = boxAt(L, index);
    return box ? std::optional{resolved(*box)} : std::nullopt;
}

QString textValueArgument(lua_State* L, int index) {
    if (const auto text = resolvedValuedTextAt(L, index))
        return *text;
    if (!valuedObjectAt(L, index))
        return textArgument(L, index);
    lua_pushvalue(L, index);
    lua_getfield(L, -1, "GetText");
    lua_insert(L, -2);
    const int status = lua_pcall(L, 1, 1, 0);
    const auto result = status == 0 ? textArgument(L, -1) : QString();
    lua_pop(L, 1);
    return result;
}

ValuedTextContents readTextValue(lua_State* L, const QString& tag, int index) {
    TextBudget budget{.state = L};
    Box box;
    setValue(L, box, tag, index, budget);
    return box;
}

ValuedTextContents readTextValues(lua_State* L, int index) {
    Box box;
    fillFromTable(L, index, box);
    return box;
}

std::optional<ValuedTextContents> valuedTextAt(lua_State* L, int index) {
    const Box* const box = boxAt(L, index);
    if (box == nullptr)
        return std::nullopt;
    return *box;
}

void pushValuedTextContents(lua_State* L, ValuedTextContents contents) {
    pushValuedText(L, std::move(contents));
}

void pushPlainValuedText(lua_State* L, const QString& text) {
    // Escaped and wrapped in a root element, for the reason vtSetPlainText
    // states: the resolver is an XML parser, and a document with no root
    // element resolves to nothing at all.
    Box box;
    assignPlainText(box, text);
    pushValuedText(L, std::move(box));
}

void installValuedTextType(LuaVm& vm) {
    lua_State* const L = vm.state();
    pushMetatable(L);
    lua_pop(L, 1);
    installInto(L, "common",
                {{"CreateValuedText", commonCreateValuedText},
                 {"IsValuedText", commonIsValuedText},
                 {"IsEmptyValuedText", commonIsEmptyValuedText},
                 {"ExtractWStringFromValuedText", commonExtractWStringFromValuedText}});
    installInto(L, "userMods", {{"FromValuedText", userModsFromValuedText}});
}

} // namespace aoui::emu
