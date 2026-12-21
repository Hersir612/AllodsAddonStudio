#include "emu/api_stubs.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QFile>
#include <QString>
#include <lua.hpp>

#include "emu/global_constants.h"
#include "emu/host_common.h"
#include "emu/indexing.h"
#include "emu/lua_vm.h"

// aoui_emu is a static library: nothing references the generated resource
// initializer, so a linker that drops unused objects drops the emulator's data
// with it. Calling it by hand is the documented fix. It must sit at file scope
// outside any namespace -- inside one, Q_INIT_RESOURCE declares the initializer
// in that namespace and the link fails. Both the API list and the world fixture
// live in this resource, so everyone who needs them comes through here. An
// unnamed namespace is no way out either: the macro's block-scope `extern`
// declaration would take that namespace's internal linkage and the link would
// fail looking for a symbol nobody defines (docs/guideline-exceptions.md#17).
// NOLINTNEXTLINE(misc-use-anonymous-namespace)
static void initEmuResources() {
    static const bool done = [] {
        Q_INIT_RESOURCE(emu);
        return true;
    }();
    static_cast<void>(done);
}

namespace aoui::emu {

void ensureEmuResources() { initEmuResources(); }
namespace {

constexpr const char* kNamesResource = ":/emu/api_names.txt";
constexpr std::array kKeyboardFlags{
    std::pair{"KBF_NONE", KeyboardFlag::None}, std::pair{"KBF_SHIFT", KeyboardFlag::Shift},
    std::pair{"KBF_ALT", KeyboardFlag::Alt}, std::pair{"KBF_CTRL", KeyboardFlag::Ctrl},
    std::pair{"KBF_ANY", KeyboardFlag::Any},
};

// The generated list is one row per name: a kind letter, a tab, the name.
enum class Row : char {
    Function = 'f',
    Method = 'm',
    Constant = 'c',
    Event = 'e',
};

[[nodiscard]] ApiNames parseNames(const QByteArray& text) {
    ApiNames out;
    for (const QByteArray& line : text.split('\n')) {
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        const qsizetype tab = line.indexOf('\t');
        if (tab != 1)
            continue; // not a row we wrote; ignore rather than guess
        const std::string name = line.mid(tab + 1).trimmed().toStdString();
        if (name.empty())
            continue;
        switch (static_cast<Row>(line.front())) {
            case Row::Function: out.functions.push_back(name); break;
            case Row::Method: out.methods.push_back(name); break;
            case Row::Constant: out.constants.push_back(name); break;
            case Row::Event: out.events.push_back(name); break;
        }
    }
    return out;
}

// Pushes the global table named `library`, creating it through the VM's own
// declaration path so the sandbox's global guard accepts it.
void pushLibraryTable(LuaVm& vm, std::string_view library) {
    lua_State* const L = vm.state();
    const std::string name(library);
    lua_getglobal(L, name.c_str());
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    vm.declareGlobal(name.c_str(), [](lua_State* state) { lua_newtable(state); });
    lua_getglobal(L, name.c_str());
}

// Both guards carry the mode as an upvalue rather than a file-scope flag: two
// runtimes can share a process, and one of them may be a test.
[[nodiscard]] ReadGuard modeAt(lua_State* L, int index) {
    // An upvalue this file wrote itself, so the number is one of ours; read as
    // the number it is all the same -- nothing on this boundary goes through
    // lua_tointeger (host_common.h says why).
    return enumAt(lua_tonumber(L, index), ReadGuard::Strict).value_or(ReadGuard::Report);
}

// Where the read happened, as " (Foo.lua:12)" -- empty when the caller has no
// source position, which is what stripped bytecode gives. Without this a report
// names a gap but not who wants it, and the answer is usually a client script
// the addon never mentions.
[[nodiscard]] QString readerLocation(lua_State* L) {
    lua_Debug ar;
    if (lua_getstack(L, 1, &ar) == 0 || lua_getinfo(L, "Sl", &ar) == 0)
        return {};
    QString where = QString::fromUtf8(ar.short_src);
    const qsizetype slash = std::max(where.lastIndexOf(u'/'), where.lastIndexOf(u'\\'));
    if (slash >= 0)
        where = where.mid(slash + 1);
    if (where.isEmpty())
        return {};
    return ar.currentline > 0 ? QStringLiteral(" (%1:%2)").arg(where).arg(ar.currentline)
                              : QStringLiteral(" (%1)").arg(where);
}

// __index on _G. The client raises here ("чтение необъявленного глобала" is an
// error), so anything this reports is a genuine difference from the game.
int guardGlobalRead(lua_State* L) {
    if (const auto constant = userGlobalConstant(L, 2)) {
        lua_pushinteger(L, *constant);
        return 1;
    }
    const char* const name = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : nullptr;
    if (name == nullptr || isGlobalDeclared(L, name)) {
        lua_pushnil(L);
        return 1;
    }
    if (modeAt(L, lua_upvalueindex(1)) == ReadGuard::Strict)
        return luaL_error(L, "read of undeclared global '%s'", name);
    if (firstSighting(L, QString::fromUtf8(name)))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::Unimplemented,
                           .subject = QString::fromUtf8(name),
                           .text = QStringLiteral(
                                       "undeclared global read: %1%2 -- the game raises here")
                                       .arg(QString::fromUtf8(name), readerLocation(L))});
    lua_pushnil(L);
    return 1;
}

// Names the client's own scripts PROBE rather than call: they guard the read
// with `if x then`, so nil is an answer the game itself expects and reporting
// one would be crying wolf. Each entry names the prober, because that is the
// only evidence that the read is optional.
//   common.Assert -- AddonBase.lua:186, `if common.Assert then common.Assert(…) end`
constexpr std::array kOptionalProbes{std::string_view{"common.Assert"}};

// These are *known* absent in client 18. Even in strict mode a feature probe
// reads nil. Calling that nil still raises in Lua, with the addon's location.
constexpr auto kRemovedIn18 = std::to_array<std::string_view>(
    {"avatar.GetAbilityReplacementSpell", "changeRoom.GetCosts", "options.GetOptionByCustomId",
     "options.GetOptionsByCustomType", "options.SetOptionCurrentIndex", "spellLib.GetDurationBuff",
     "spellLib.HasDurationBuff", "unit.GetMana", "unit.GetManaPercentage", "unit.GetPetName",
     "userMods.SendEvent"});

// __index on a library table: upvalue 1 is the mode, upvalue 2 the library's
// name, so the report reads like the wall's ("table.nkeys").
int guardLibraryRead(lua_State* L) {
    const char* const member = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : nullptr;
    if (member == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const char* const library = lua_tostring(L, lua_upvalueindex(2));
    lua_pushfstring(L, "%s.%s", library != nullptr ? library : "?", member);
    const char* const qualified = lua_tostring(L, -1);
    if (std::ranges::contains(kRemovedIn18, std::string_view(qualified))) {
        const QString name = QString::fromUtf8(qualified);
        if (firstSighting(L, name))
            logLine(L, LogLine{.level = LogLine::Level::Info,
                               .kind = LogLine::Kind::Remark,
                               .subject = name,
                               .text = QStringLiteral("removed in client 18: %1").arg(name)});
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    if (std::ranges::contains(kOptionalProbes, std::string_view(qualified))) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    if (modeAt(L, lua_upvalueindex(1)) == ReadGuard::Strict)
        return luaL_error(L, "not implemented by the emulator: %s", qualified);
    if (firstSighting(L, QString::fromUtf8(qualified)))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::Unimplemented,
                           .subject = QString::fromUtf8(qualified),
                           .text = QStringLiteral("not implemented by the emulator: %1%2")
                                       .arg(QString::fromUtf8(qualified), readerLocation(L))});
    lua_pop(L, 1);
    lua_pushnil(L);
    return 1;
}

// Puts `__index` on the table at the top of the stack, keeping whatever
// metatable it already has. Pops the table.
void guardTableReads(lua_State* L, const char* library, ReadGuard mode) {
    if (lua_getmetatable(L, -1) == 0) {
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setmetatable(L, -3);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(mode));
    if (library == nullptr) {
        lua_pushcclosure(L, guardGlobalRead, 1);
    } else {
        lua_pushstring(L, library);
        lua_pushcclosure(L, guardLibraryRead, 2);
    }
    lua_setfield(L, -2, "__index");
    lua_pop(L, 2); // metatable, table
}

} // namespace

std::vector<std::string> ApiNames::methodsOf(std::string_view safeTypeName) const {
    // "WidgetSafe" is the base every widget class extends, so its methods are
    // everyone's; the type's own come on top.
    constexpr std::string_view kBase = "WidgetSafe";
    std::vector<std::string> out;
    for (const std::string& qualified : methods) {
        const std::size_t colon = qualified.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string_view klass = std::string_view(qualified).substr(0, colon);
        if (klass == kBase || klass == safeTypeName)
            out.push_back(qualified.substr(colon + 1));
    }
    return out;
}

std::vector<std::string> ApiNames::everyWidgetMethod() const {
    // The widget classes, as LuaApiTypes names them (the docs' own AnyWidget
    // alias is exactly this list). Named here rather than derived, because
    // "ends with Safe" would also sweep in WString, ObjectId and ValuedText,
    // which are not widgets and whose methods would be nonsense on one.
    static constexpr std::array<std::string_view, 11> kWidgetClasses{
        "WidgetSafe",   "ButtonSafe",         "Control3DSafe",  "DiscreteSliderSafe",
        "EditBoxSafe",  "EditLineSafe",       "FormSafe",       "PanelSafe",
        "TextViewSafe", "TextContainerSafe",  "ScrollableContainerSafe"};
    std::vector<std::string> out;
    for (const std::string& qualified : methods) {
        const std::size_t colon = qualified.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string_view klass = std::string_view(qualified).substr(0, colon);
        if (std::ranges::contains(kWidgetClasses, klass))
            out.push_back(qualified.substr(colon + 1));
    }
    return out;
}

const ApiNames& ApiNames::builtin() {
    // Parsed once: the list is the same for every run in the process, and the
    // parse is pure (no Lua state, no addon).
    static const ApiNames names = [] {
        ensureEmuResources();
        QFile file(QString::fromUtf8(kNamesResource));
        if (!file.open(QIODevice::ReadOnly))
            return ApiNames{};
        QByteArray text = file.readAll();
        // And the hand-written list of names the client has that the docs do
        // not mention. Appended rather than merged into the generated file,
        // which regenerating would overwrite. Without them the wall cannot
        // stand behind these names at all, and a published addon that calls one
        // is reported as having made a mistake it did not make.
        // Not const: it is one of the two `return`s of this lambda, and const
        // would turn the move into a copy of the whole name table.
        ApiNames documented = parseNames(text);
        QFile extra(QStringLiteral(":/emu/api_names_extra.txt"));
        if (!extra.open(QIODevice::ReadOnly))
            return documented;
        text.append('\n');
        text.append(extra.readAll());
        ApiNames all = parseNames(text);
        all.undocumentedFunctions =
            static_cast<int>(all.functions.size() - documented.functions.size());
        return all;
    }();
    return names;
}

void installApiWall(LuaVm& vm, const ApiNames& names) {
    lua_State* const L = vm.state();

    for (const std::string& qualified : names.functions) {
        const std::size_t dot = qualified.find('.');
        if (dot == std::string::npos)
            continue;
        const std::string_view library = std::string_view(qualified).substr(0, dot);
        const std::string member = qualified.substr(dot + 1);

        pushLibraryTable(vm, library);
        lua_getfield(L, -1, member.c_str());
        const bool taken = !lua_isnil(L, -1); // a real implementation is there
        lua_pop(L, 1);
        if (!taken) {
            pushUnimplementedStub(L, QString::fromStdString(qualified));
            lua_setfield(L, -2, member.c_str());
        }
        lua_pop(L, 1); // the library table
    }

    // Keyboard flags are combined with bit operations by addons.
    for (const auto& [name, flag] : kKeyboardFlags)
        vm.declareGlobal(name, [flag](lua_State* state) {
            lua_pushinteger(state, std::to_underlying(flag));
        });

    // Give the remaining constants stable comparison values.
    lua_Integer value = 0;
    for (const std::string& constant : names.constants) {
        ++value;
        lua_getglobal(L, constant.c_str());
        const bool taken = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (taken)
            continue;
        vm.declareGlobal(constant.c_str(),
                         [value](lua_State* state) { lua_pushinteger(state, value); });
    }
}

void installReadGuards(LuaVm& vm, const ApiNames& names, ReadGuard mode) {
    lua_State* const L = vm.state();

    lua_pushvalue(L, LUA_GLOBALSINDEX);
    guardTableReads(L, nullptr, mode);

    // The built-ins first: this is the class of gap that hid table.nkeys.
    for (const char* const library : {LUA_TABLIBNAME, LUA_STRLIBNAME, LUA_MATHLIBNAME,
                                      LUA_BITLIBNAME}) {
        lua_getglobal(L, library);
        if (lua_istable(L, -1))
            guardTableReads(L, library, mode);
        else
            lua_pop(L, 1);
    }

    // Then every API library the wall knows, so an undocumented member of a
    // documented library is reported instead of arriving as a bare nil.
    std::vector<std::string_view> libraries;
    for (const std::string& qualified : names.functions) {
        const std::size_t dot = qualified.find('.');
        if (dot == std::string::npos)
            continue;
        const std::string_view library = std::string_view(qualified).substr(0, dot);
        if (std::ranges::find(libraries, library) == libraries.end())
            libraries.push_back(library);
    }
    for (const std::string_view library : libraries) {
        const std::string name(library);
        lua_getglobal(L, name.c_str());
        if (lua_istable(L, -1))
            guardTableReads(L, name.c_str(), mode);
        else
            lua_pop(L, 1);
    }
}

} // namespace aoui::emu
