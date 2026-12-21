#include "emu/api_coverage.h"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <expected>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QFile>
#include <QJsonArray>
#include <lua.hpp>

#include "emu/addon_runtime.h"
#include "emu/api_conformance.h"
#include "emu/api_stubs.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/load_report.h"
#include "emu/lua_vm.h"
#include "emu/reaction_bus.h"
#include "emu/reaction_map.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_roster.h"
#include "model/ref.h"
#include "model/sounds.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {

// What a documented name resolves to, once everything is installed.
[[nodiscard]] ApiState stateOfTop(lua_State* L) {
    if (isUnimplementedStub(L, -1))
        return ApiState::Stub;
    if (isPlaceholder(L, -1))
        return ApiState::Placeholder;
    // Anything that is not a function is not an implementation either. The wall
    // installs a stub for every documented name, so this only happens when the
    // API list and the build disagree -- and "missing" belongs with "stub".
    return lua_isfunction(L, -1) ? ApiState::Real : ApiState::Stub;
}

// The graph the walk runs against: one widget of every class whose methods are
// documented and whose model type this can build. The metatable a widget class
// gets is built once, on the first widget of that class pushed into Lua, so a
// class with no instance here has no metatable to read.
class SyntheticAddon {
public:
    SyntheticAddon() {
        form_ = std::make_unique<model::WidgetForm>();
        form_->Name = "MainForm";
        form_->Visible = true;
        form_->Enabled = true;
        addon_ = std::make_unique<model::UIAddon>();
        addon_->Name = "ApiCoverage";
        addon_->Form.target = form_.get();

        add<model::WidgetPanel>("Panel");
        add<model::WidgetButton>("Button");
        add<model::WidgetTextView>("TextView");
        add<model::WidgetControl3D>("Control3D");
        add<model::WidgetEditLine>("EditLine");
        add<model::WidgetEditBox>("EditBox");
        add<model::WidgetDiscreteSlider>("DiscreteSlider");
        add<model::WidgetScrollableContainer>("ScrollableContainer");
        add<model::WidgetTextContainer>("TextContainer");

        // The four resource groups, so that the four Related*LuaSafe classes
        // have something to be an instance OF. Each group needs one entry: a
        // group with none still answers a handle, but GetSound could then hand
        // out no Sound2DId and the sound object would stay unmeasurable.
        texts_ = std::make_unique<model::UIRelatedTexts>();
        texts_->items.push_back(model::UITextResource{.name = "CoverageText"});
        addon_->textsGroups.push_back(model::UIRelatedTextsGroup{
            .groupName = kGroupName, .texts = {.target = texts_.get(), .href = {}}});

        textures_ = std::make_unique<model::UIRelatedTextures>();
        textures_->Items.push_back(model::UITextureResource{.name = "CoverageTexture"});
        addon_->texturesGroups.push_back(model::UIRelatedTexturesGroup{
            .groupName = kGroupName, .textures = {.target = textures_.get(), .href = {}}});

        widgets_ = std::make_unique<model::UIRelatedWidgets>();
        widgets_->items.push_back(model::UIWidgetResource{
            .name = "CoverageWidget", .widget = {.target = form_.get(), .href = {}}});
        addon_->widgetGroups.push_back(model::UIRelatedWidgetsGroup{
            .groupName = kGroupName, .widgets = {.target = widgets_.get(), .href = {}}});

        // The sound needs its FMOD project too: CreateSound checks the event
        // exists whenever the project is there to check against, and a group
        // pointing at nothing would hand out an id nothing could play.
        project_ = std::make_unique<model::FMODProject>();
        project_->eventsInfo.push_back(model::EventInfo{.eventName = "/coverage/Sound"});
        sounds_ = std::make_unique<model::UIRelatedSounds>();
        sounds_->Items.push_back(model::UISoundResource{
            .name = "CoverageSound",
            .resource = model::Sound2D{.name = "coverage/Sound",
                                       .project = {.target = project_.get(), .href = {}}}});
        addon_->soundsGroups.push_back(model::UIRelatedSoundsGroup{
            .groupName = kGroupName, .sounds = {.target = sounds_.get(), .href = {}}});
    }

    // The name all four groups answer to, so the Lua below asks once.
    static constexpr const char* kGroupName = "ApiCoverage";

    [[nodiscard]] model::UIAddon& addon() { return *addon_; }

private:
    template <std::derived_from<model::Widget> T>
    void add(const char* name) {
        auto child = std::make_unique<T>();
        child->Name = name;
        child->Visible = true;
        child->Enabled = true;
        form_->Children.push_back(model::Ref<model::Widget>{child.get(), {}});
        children_.push_back(std::move(child));
    }

    std::unique_ptr<model::UIAddon> addon_;
    std::unique_ptr<model::WidgetForm> form_;
    std::vector<std::unique_ptr<model::Widget>> children_;
    std::unique_ptr<model::UIRelatedTexts> texts_;
    std::unique_ptr<model::UIRelatedTextures> textures_;
    std::unique_ptr<model::UIRelatedWidgets> widgets_;
    std::unique_ptr<model::UIRelatedSounds> sounds_;
    std::unique_ptr<model::FMODProject> project_;
};

// A runtime with `graph` loaded into it, which is where every walk below starts.
// The graph is the caller's so that it outlives the runtime's use of it. The
// transcript is dropped: these walks count gaps, they must not report them.
[[nodiscard]] std::expected<std::unique_ptr<AddonRuntime>, QString>
loadSynthetic(SyntheticAddon& graph, const RunOptions& options = {}) {
    std::expected<std::unique_ptr<AddonRuntime>, QString> runtime =
        AddonRuntime::create([](const LogLine&) {});
    if (!runtime.has_value())
        return runtime;
    const LoadReport load = (*runtime)->loadAddon(graph.addon(), options);
    if (!load.errors.empty())
        return std::unexpected(load.errors.front().message);
    return runtime;
}

// The string keys of the table on top of the stack, sorted. Keys of any other
// type are skipped: nothing can reach them as `library.member`.
[[nodiscard]] std::vector<std::string> memberNames(lua_State* L) {
    std::vector<std::string> names;
    const int table = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, table) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            std::size_t length = 0;
            const char* const text = lua_tolstring(L, -2, &length);
            names.emplace_back(text, length);
        }
        lua_pop(L, 1);
    }
    std::ranges::sort(names);
    return names;
}

// Reads the state of one member of a library table.
//
// The member is fetched with lua_rawget on purpose. Not for the reason it looks
// like -- the wall pre-fills every documented member, so __index would not fire
// anyway -- but because the read guards and the wall share ONE "already
// reported" table (firstSighting). A walk that ever did trip a guard would mark
// that name as seen and silence it for the rest of the process, which is a
// measuring instrument corrupting what it measures. Raw access makes that
// impossible by construction rather than by luck.
[[nodiscard]] ApiState memberState(lua_State* L, const std::string& library,
                                   const std::string& member) {
    lua_getglobal(L, library.c_str());
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return ApiState::Stub; // no such library in this build's API list
    }
    lua_pushlstring(L, member.data(), member.size());
    lua_rawget(L, -2);
    const ApiState state = stateOfTop(L);
    lua_pop(L, 2);
    return state;
}

// Splits "avatar.GetId" / "ButtonSafe:SetVal" into its two halves.
[[nodiscard]] std::pair<std::string, std::string> split(const std::string& qualified,
                                                        char separator) {
    const std::size_t at = qualified.find(separator);
    if (at == std::string::npos)
        return {std::string(), qualified};
    return {qualified.substr(0, at), qualified.substr(at + 1)};
}

void tally(std::map<QString, ApiTally>& into, const QString& key, ApiState state) {
    ApiTally& row = into[key];
    switch (state) {
        case ApiState::Stub: ++row.stub; break;
        case ApiState::Placeholder: ++row.placeholder; break;
        case ApiState::Real: ++row.real; break;
    }
}

[[nodiscard]] QJsonObject tallyJson(const std::map<QString, ApiTally>& rows) {
    QJsonObject out;
    for (const auto& [name, row] : rows)
        out.insert(name, QJsonObject{{QStringLiteral("real"), row.real},
                                     {QStringLiteral("placeholder"), row.placeholder},
                                     {QStringLiteral("stub"), row.stub},
                                     {QStringLiteral("documented"), row.documented()}});
    return out;
}

} // namespace

int ApiCoverage::count(ApiState state) const {
    return static_cast<int>(std::ranges::count(functions, state, &ApiEntry::state));
}

int ApiCoverage::methodCount(ApiState state) const {
    return static_cast<int>(std::ranges::count(methods, state, &ApiEntry::state));
}

std::map<QString, ApiTally> ApiCoverage::byLibrary() const {
    std::map<QString, ApiTally> rows;
    for (const ApiEntry& entry : functions)
        tally(rows, entry.qualified.section(QLatin1Char('.'), 0, 0), entry.state);
    return rows;
}

std::map<QString, ApiTally> ApiCoverage::byWidgetClass() const {
    std::map<QString, ApiTally> rows;
    for (const ApiEntry& entry : methods)
        tally(rows, entry.qualified.section(QLatin1Char(':'), 0, 0), entry.state);
    return rows;
}

QJsonObject ApiCoverage::toJson() const {
    QJsonArray unmeasured;
    for (const QString& name : unmeasuredClasses)
        unmeasured.append(name);
    return QJsonObject{
        {QStringLiteral("functions"),
         QJsonObject{{QStringLiteral("documented"), static_cast<int>(functions.size())},
                     {QStringLiteral("real"), count(ApiState::Real)},
                     {QStringLiteral("placeholder"), count(ApiState::Placeholder)},
                     {QStringLiteral("stub"), count(ApiState::Stub)}}},
        {QStringLiteral("methods"),
         QJsonObject{{QStringLiteral("documented"), static_cast<int>(methods.size())},
                     {QStringLiteral("real"), methodCount(ApiState::Real)},
                     {QStringLiteral("placeholder"), methodCount(ApiState::Placeholder)},
                     {QStringLiteral("stub"), methodCount(ApiState::Stub)}}},
        {QStringLiteral("byLibrary"), tallyJson(byLibrary())},
        {QStringLiteral("byWidgetClass"), tallyJson(byWidgetClass())},
        {QStringLiteral("unmeasuredClasses"), unmeasured}};
}

namespace {

// Defined below, beside the audits that compare with it: a value as one line.
[[nodiscard]] QString describe(lua_State* L, int index, int depth = 0);

// The documented record shapes, parsed once from the embedded list.
[[nodiscard]] const std::map<std::string, QStringList>& documentedShapes() {
    static const std::map<std::string, QStringList> kShapes = [] {
        ensureEmuResources();
        std::map<std::string, QStringList> out;
        QFile file(QStringLiteral(":/emu/api_shapes.txt"));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return out;
        while (!file.atEnd()) {
            const QByteArray line = file.readLine().trimmed();
            if (line.isEmpty() || line.startsWith('#'))
                continue;
            const qsizetype tab = line.indexOf('\t');
            if (tab <= 0)
                continue;
            out.emplace(QString::fromUtf8(line.left(tab)).toStdString(),
                        QString::fromUtf8(line.mid(tab + 1))
                            .split(QLatin1Char(','), Qt::SkipEmptyParts));
        }
        return out;
    }();
    return kShapes;
}

// The parameter kinds each function's card names, for the ones whose parameters
// a run can all produce (scripts/build-emu-api-params.py). Empty for everything
// else, which is how a function stays uncalled rather than called with nils.
[[nodiscard]] const std::map<std::string, QStringList>& documentedParameters() {
    static const std::map<std::string, QStringList> kParams = [] {
        ensureEmuResources();
        std::map<std::string, QStringList> out;
        QFile file(QStringLiteral(":/emu/api_params.txt"));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return out;
        while (!file.atEnd()) {
            const QByteArray line = file.readLine().trimmed();
            if (line.isEmpty() || line.startsWith('#'))
                continue;
            const qsizetype tab = line.indexOf('\t');
            if (tab <= 0)
                continue;
            out.emplace(QString::fromUtf8(line.left(tab)).toStdString(),
                        QString::fromUtf8(line.mid(tab + 1))
                            .split(QLatin1Char(','), Qt::SkipEmptyParts));
        }
        return out;
    }();
    return kParams;
}

// One creature the audit asks about, held in the registry so it survives the
// stack winding between calls.
using Subject = int;

// Everybody this world holds, avatar first.
//
// Every creature, not two: asking about two is only as sharp as the difference
// between those two, and a fixture's avatar and its training dummy agree about
// a great many things for perfectly good reasons. A function that answers the
// same about EVERY creature in the world is the one worth looking at.
[[nodiscard]] std::vector<Subject> collectSubjects(lua_State* L) {
    constexpr std::size_t kMaxSubjects = 40; // enough to differ; a probe, not a census
    std::vector<Subject> subjects;
    QStringList seen;
    const int base = lua_gettop(L);
    const auto keep = [&](int index) {
        if (lua_isnil(L, index) || subjects.size() >= kMaxSubjects)
            return;
        lua_pushvalue(L, index);
        const QString identity = describe(L, -1);
        if (seen.contains(identity)) {
            lua_pop(L, 1);
            return;
        }
        seen << identity;
        subjects.push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    };
    const auto call = [L](const char* library, const char* member) {
        lua_getglobal(L, library);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            return false;
        }
        lua_getfield(L, -1, member);
        lua_remove(L, -2);
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 1);
            return false;
        }
        return lua_pcall(L, 0, 1, 0) == 0;
    };
    if (call("avatar", "GetId"))
        keep(-1);
    lua_settop(L, base);
    if (call("avatar", "GetTarget"))
        keep(-1);
    lua_settop(L, base);
    if (call("avatar", "GetUnitList") && lua_istable(L, -1)) {
        const int list = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, list) != 0) {
            keep(-1);
            lua_pop(L, 1);
        }
    }
    lua_settop(L, base);
    // The avatar's ITEMS too. Forty-eight of the recorded constants were item
    // readers handed a CREATURE id -- api_params.txt types an itemId as a bare
    // ObjectId, so the probe fed every one of them subjects that could only
    // miss, and every miss agreed with every other. A mixed pool lets each
    // reader pick its own kind: the wrong-kind answers are nil and nil is
    // dropped (auditConstants), so a creature reader still measures creatures
    // and an item reader finally measures items. Slots are walked by index,
    // not lua_next: the bag's table has holes, and a hash-part walk would put
    // WHICH subjects made the cap at the allocator's mercy.
    const auto keepItemsOf = [&](const char* container) {
        lua_getglobal(L, "containerLib");
        if (!lua_istable(L, -1)) {
            lua_settop(L, base);
            return;
        }
        lua_getfield(L, -1, "GetItems");
        lua_remove(L, -2);
        if (!lua_isfunction(L, -1)) {
            lua_settop(L, base);
            return;
        }
        lua_getglobal(L, container);
        if (lua_pcall(L, 1, 1, 0) != 0 || !lua_istable(L, -1)) {
            lua_settop(L, base);
            return;
        }
        constexpr int kSlotsWorthAsking = 30; // any real bag page fits
        const int list = lua_gettop(L);
        for (int slot = 0; slot < kSlotsWorthAsking; ++slot) {
            lua_rawgeti(L, list, slot);
            keep(-1);
            lua_pop(L, 1);
        }
        lua_settop(L, base);
    };
    keepItemsOf("ITEM_CONT_INVENTORY");
    keepItemsOf("ITEM_CONT_EQUIPMENT");

    // An ordinary ObjectId is not a usable device. Include the active ship
    // and its devices so that a fallback for other ids cannot hide their types.
    if (call("hangar", "GetActiveShip") && !lua_isnil(L, -1)) {
        const int ship = lua_gettop(L);
        keep(ship);
        lua_getglobal(L, "transport");
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "GetDevices");
            lua_pushvalue(L, ship);
            if (lua_pcall(L, 1, 1, 0) == 0 && lua_istable(L, -1)) {
                const auto count = static_cast<int>(lua_objlen(L, -1));
                for (int i = 1; i <= count; ++i) {
                    lua_rawgeti(L, -1, i);
                    keep(-1);
                    lua_pop(L, 1);
                }
            }
        }
    }
    lua_settop(L, base);
    return subjects;
}

void releaseSubjects(lua_State* L, const std::vector<Subject>& subjects) {
    for (const Subject subject : subjects)
        luaL_unref(L, LUA_REGISTRYINDEX, subject);
}

// Whether a name is a question rather than an instruction.
//
// The probe calls hundreds of functions in one world, in alphabetical order, so
// a WRITER among them moves the world under everything after it. That is not a
// hypothesis: the first version of this probe called them all, and by the time
// it reached unit.GetLevel the roster it had collected its creatures from was
// gone -- every unit.* question after "o" answered about nobody, and the
// answers were tallied as constants. The findings were an artefact of the
// alphabet.
//
// The API's own naming is what separates them, and it is strict about it:
// Get/Is/Has/Can/Calc/Find ask, Set/Use/Start/Create/Accept/Send tell. A writer
// that hides behind an asking name would still be a bug caught by the world
// check after the loop, which is why that check exists as well as this rule.
[[nodiscard]] bool asksRatherThanTells(const std::string& member) {
    static constexpr std::array kAsking{"Get", "Is", "Has", "Can", "Calc", "Find"};
    return std::ranges::any_of(kAsking, [&member](const char* prefix) {
        return member.starts_with(prefix);
    });
}

// Pushes one live argument of `kind`, or answers false for a kind this run
// cannot produce a value of.
//
// Everything comes out of the RUNNING world rather than out of thin air: an
// ObjectId minted by hand would be a number the world has never heard of, and
// the answer to a question about it would say nothing about the implementation.
[[nodiscard]] bool pushArgument(lua_State* L, const QString& kind, Subject subject) {
    if (kind == QLatin1String("ObjectId") || kind == QLatin1String("UniqueId")) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, subject);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            return false;
        }
        if (kind == QLatin1String("UniqueId")) {
            const auto id = objectIdUnitAt(L, -1);
            lua_pop(L, 1);
            const auto* slot = id ? worldOf(L).roster().find(*id) : nullptr;
            if (slot == nullptr || !slot->unit.player)
                return false;
            pushUniqueId(L, slot->id);
        }
        return !lua_isnil(L, -1);
    }
    if (kind == QLatin1String("WString")) {
        lua_getglobal(L, "userMods");
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            return false;
        }
        lua_getfield(L, -1, "ToWString");
        lua_remove(L, -2);
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 1);
            return false;
        }
        lua_pushstring(L, "");
        return lua_pcall(L, 1, 1, 0) == 0;
    }
    // The first of everything is 1 in this API, and the enums are numbers; the
    // empty string is a legal sysName and a legal miss.
    if (kind == QLatin1String("number")) {
        lua_pushinteger(L, 1);
        return true;
    }
    if (kind == QLatin1String("string")) {
        lua_pushstring(L, "");
        return true;
    }
    if (kind == QLatin1String("boolean")) {
        lua_pushboolean(L, 0);
        return true;
    }
    return false;
}

// Calls `library.member` with the arguments its card asks for, leaving its one
// answer on the stack. False means it could not be called at all -- a missing
// function, an argument this run cannot produce, or a raise -- and a raise is
// skipped rather than reported: a function refusing an argument it does not
// like is not a finding about its answer.
[[nodiscard]] bool callWithArguments(lua_State* L, const std::string& library,
                                     const std::string& member, const QStringList& kinds,
                                     Subject subject) {
    const int base = lua_gettop(L);
    lua_getglobal(L, library.c_str());
    if (!lua_istable(L, -1)) {
        lua_settop(L, base);
        return false;
    }
    lua_pushlstring(L, member.data(), member.size());
    lua_rawget(L, -2);
    lua_remove(L, -2);
    if (!lua_isfunction(L, -1)) {
        lua_settop(L, base);
        return false;
    }
    for (const QString& kind : kinds)
        if (!pushArgument(L, kind, subject)) {
            lua_settop(L, base);
            return false;
        }
    if (lua_pcall(L, static_cast<int>(kinds.size()), 1, 0) != 0) {
        lua_settop(L, base); // the error message goes with it
        return false;
    }
    return true;
}

// Whether a function takes no arguments, decided by CALLING it and seeing
// whether it raises. A card's parameter block is prose, and trusting it would
// mean trusting the same text this tool exists to check; a protected call is
// the only thing that knows for sure. Anything that raises is "needs an
// argument" and gets skipped rather than reported -- it is not a finding.
[[nodiscard]] bool callWithNoArguments(lua_State* L, const std::string& library,
                                       const std::string& member) {
    lua_getglobal(L, library.c_str());
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    lua_pushlstring(L, member.data(), member.size());
    lua_rawget(L, -2);
    lua_remove(L, -2);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    if (lua_pcall(L, 0, 1, 0) != 0) {
        lua_pop(L, 1); // the error message
        return false;
    }
    return true;
}


// Whether the table on top of the stack is a LIST of records rather than a
// record itself -- and if it is, pushes its first row and answers true.
//
// Several cards open with a bare "table or nil" and then indent the fields of
// one ELEMENT under it, with no word the shape generator could read as
// "список". Rather than teaching the generator to guess, the auditor looks at
// what came back: a table whose keys are all numbers and whose values are all
// tables is the list, and the row is what the card describes.
[[nodiscard]] bool pushFirstRowOfList(lua_State* L) {
    const int table = lua_gettop(L);
    bool anyEntry = false;
    lua_pushnil(L);
    while (lua_next(L, table) != 0) {
        anyEntry = true;
        if (lua_type(L, -2) != LUA_TNUMBER || !lua_istable(L, -1)) {
            lua_pop(L, 2); // the value and the key: this is a record, not a list
            return false;
        }
        lua_pop(L, 1);
    }
    if (!anyEntry)
        return false; // an empty list has no row, and no fields are missing from one
    // Indexed from 0 or from 1, depending on the card; both are in the API.
    for (const int first : {0, 1}) {
        lua_rawgeti(L, table, first);
        if (lua_istable(L, -1))
            return true;
        lua_pop(L, 1);
    }
    return false;
}

// Records whose missing fields are correct, each with the reason it is.
//
// Small and hand-written on purpose: an allowlist that grows without argument
// is a way of turning the audit off. Every entry names why the docs' own
// wording makes the omission right, and anything not here is a finding.
[[nodiscard]] bool omissionIsCorrect(const std::string& qualified, const QString& field) {
    // A record whose author has no guild has no guild to name: the card writes
    // "guild: WString - название гильдии персонажа (если есть)", and the fixture
    // has one poster in a guild and one not. Named FIELD BY FIELD, because the
    // other two the auditor found missing from this same record -- level and
    // zoneName -- carry no such caveat and were genuine.
    if (qualified == "bulletinBoard.GetPost")
        return field == QLatin1String("guild");
    // avatar.GetMetaUpgradeResults gates its own record with canUpgrade, the way
    // unit.GetFairyInfo gates its own with isExist: every other field describes
    // an upgrade that would happen, and the audit asks it about three creatures
    // standing in for three items, which is not an upgrade anybody can do. What
    // the flag is false about, the rest of the record has nothing to say about.
    if (qualified == "avatar.GetMetaUpgradeResults")
        return field != QLatin1String("canUpgrade");
    // unit.GetFairyInfo gates its own record: "isExist: boolean - true, если у
    // игрока есть покровитель", and the dozen fields after it describe a patron
    // the default fixture's avatar does not have. The card never writes "or
    // nil" on them because the flag already says when they are there.
    if (qualified == "unit.GetFairyInfo")
        return field != QLatin1String("isExist");
    // mentor.GetManagerInfo carries THREE ids for three seats at the same table
    // -- the mentor one is apprenticed to, the subject one is as a mentor, and
    // the subject one is as an apprentice -- and almost nobody holds all three.
    // The card's own example branches on their absence ("if info.mentorId then
    // LogInfo( 'Я - Учитель' ) end"), which is the same argument
    // unit.GetFairyInfo makes with a flag.
    if (qualified == "mentor.GetManagerInfo")
        return true;
    return false;
}

// One value as a line, so that two answers can be compared and a reader can see
// what they were.
//
// Tables are described by their SORTED pairs: two answers that differ only in
// the order pairs() walked them are the same answer, and pairs() walks by hash.
// Userdata is described by its api type and its address, which is what makes an
// id about one creature different from an id about another WITHIN one state --
// interning is exactly the property being leaned on.
QString describe(lua_State* L, int index, int depth) {
    constexpr int kMaxDepth = 4; // deep enough to tell answers apart, not a dump
    const int at = index > 0 ? index : lua_gettop(L) + index + 1;
    switch (lua_type(L, at)) {
        case LUA_TNIL: return QStringLiteral("nil");
        case LUA_TBOOLEAN:
            return lua_toboolean(L, at) != 0 ? QStringLiteral("true") : QStringLiteral("false");
        // Enough digits that two answers differing in the fourth decimal are two
        // answers, and few enough that the last bit of a double is not the thing
        // being compared.
        case LUA_TNUMBER: {
            constexpr int kSignificantDigits = 12;
            return QString::number(lua_tonumber(L, at), 'g', kSignificantDigits);
        }
        case LUA_TSTRING: return QStringLiteral("'%1'").arg(QString::fromUtf8(lua_tostring(L, at)));
        case LUA_TTABLE: break;
        default: {
            QString type = QString::fromUtf8(lua_typename(L, lua_type(L, at)));
            if (lua_getmetatable(L, at) != 0) {
                lua_getfield(L, -1, "apitype");
                if (lua_isstring(L, -1) != 0)
                    type = QString::fromUtf8(lua_tostring(L, -1));
                lua_pop(L, 2);
            }
            // Printed as a pointer rather than cast to an integer: what is
            // wanted is an IDENTITY to compare two answers by, and %p gives one
            // without pretending an address is a number.
            return QStringLiteral("%1@%2").arg(type,
                                               QString::asprintf("%p", lua_topointer(L, at)));
        }
    }
    if (depth >= kMaxDepth)
        return QStringLiteral("{...}");
    // A key and a value per level, asked for rather than assumed: a C function
    // is guaranteed LUA_MINSTACK slots and this walks a record it did not write.
    constexpr int kSlotsPerLevel = 2;
    if (lua_checkstack(L, kSlotsPerLevel) == 0)
        return QStringLiteral("{too deep to read}");
    QStringList pairs;
    lua_pushnil(L);
    while (lua_next(L, at) != 0) {
        pairs << QStringLiteral("%1=%2").arg(describe(L, -2, depth + 1), describe(L, -1, depth + 1));
        lua_pop(L, 1);
    }
    pairs.sort();
    return QStringLiteral("{%1}").arg(pairs.join(QLatin1Char(',')));
}

} // namespace

std::expected<ConstantAudit, QString> auditConstants() {
    SyntheticAddon graph;
    const std::expected<std::unique_ptr<AddonRuntime>, QString> runtime = loadSynthetic(graph);
    if (!runtime.has_value())
        return std::unexpected(runtime.error());

    lua_State* const L = (*runtime)->vm().state();
    ConstantAudit audit;
    const std::vector<Subject> subjects = collectSubjects(L);
    // One creature is nobody to compare with, so that is established first and
    // reported either way rather than left to be inferred from a clean run.
    audit.twoSubjects = subjects.size() >= 2;
    audit.subjects = static_cast<int>(subjects.size());
    if (!audit.twoSubjects) {
        releaseSubjects(L, subjects);
        return audit;
    }

    for (const auto& [qualified, kinds] : documentedParameters()) {
        const auto [library, member] = split(qualified, '.');
        if (library.empty())
            continue;
        // Only functions that are ABOUT a creature: everything else takes the
        // same arguments every time, so "the same answer" would mean nothing.
        if (!kinds.contains(QStringLiteral("ObjectId"))
            && !kinds.contains(QStringLiteral("UniqueId"))) {
            ++audit.notProbed;
            continue;
        }
        if (!asksRatherThanTells(member)) {
            ++audit.notProbed;
            continue;
        }
        if (memberState(L, library, member) != ApiState::Real) {
            ++audit.notProbed;
            continue;
        }
        QStringList answers;
        for (const Subject subject : subjects) {
            const int base = lua_gettop(L);
            if (callWithArguments(L, library, member, kinds, subject))
                answers << describe(L, -1);
            lua_settop(L, base);
        }
        // A nil is not an answer to compare: it is this function declining to
        // say anything about that creature, which every one of them does about
        // the ones it is not for (a ship function asked about a merchant). What
        // is left is what it DID answer -- and a function that says one thing
        // about everybody it answers about is the finding. Writers fall out
        // here too: they return no value at all.
        answers.removeAll(QStringLiteral("nil"));
        if (answers.size() < 2) {
            ++audit.notProbed;
            continue;
        }
        ++audit.checked;
        if (std::ranges::all_of(answers,
                                [&](const QString& answer) { return answer == answers.front(); }))
            audit.findings.push_back(ConstantFinding{.qualified = QString::fromStdString(qualified),
                                                     .answer = answers.front()});
    }
    // Did the world sit still while it was being asked? The probe is only worth
    // anything if the creatures it asked about are the creatures it collected,
    // so this re-collects them and compares. A mismatch means something it
    // called was a writer after all, and the run says so instead of reporting
    // findings it cannot stand behind.
    const std::vector<Subject> after = collectSubjects(L);
    audit.worldHeldStill = after.size() == subjects.size();
    for (std::size_t at = 0; audit.worldHeldStill && at < after.size(); ++at) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, subjects.at(at));
        lua_rawgeti(L, LUA_REGISTRYINDEX, after.at(at));
        audit.worldHeldStill = describe(L, -2) == describe(L, -1);
        lua_pop(L, 2);
    }
    releaseSubjects(L, after);
    releaseSubjects(L, subjects);
    std::ranges::sort(audit.findings, {}, &ConstantFinding::qualified);
    return audit;
}

std::expected<ShapeAudit, QString> auditShapes() {
    SyntheticAddon graph;
    const std::expected<std::unique_ptr<AddonRuntime>, QString> runtime = loadSynthetic(graph);
    if (!runtime.has_value())
        return std::unexpected(runtime.error());

    lua_State* const L = (*runtime)->vm().state();
    ShapeAudit audit;
    // The properties reader requests its record on a cold world. Check the
    // record after the virtual response so the audit still exercises its fields.
    const int baseTop = lua_gettop(L);
    static_cast<void>(callWithNoArguments(L, "auction", "GetProperties")); // warm the cache
    lua_settop(L, baseTop);
    (*runtime)->step(1);
    // The avatar is who the shapes are asked about: one subject is enough here
    // (this audit compares an answer with its CARD, not with another answer),
    // and the avatar is the creature a fixture describes most fully.
    const std::vector<Subject> subjects = collectSubjects(L);
    if (subjects.empty())
        return std::unexpected(QStringLiteral("the probe world holds no creature to ask about"));
    const Subject avatar = subjects.front();
    for (const auto& [qualified, documented] : documentedShapes()) {
        const auto [library, member] = split(qualified, '.');
        if (library.empty())
            continue;
        if (memberState(L, library, member) != ApiState::Real) {
            ++audit.notReal;
            continue;
        }
        const int base = lua_gettop(L);
        // With the arguments its card asks for, when it asks for any this run
        // can produce (api_params.txt) -- and with none otherwise, which is
        // what this audit could do at all before those existed.
        const auto& parameters = documentedParameters();
        const auto wants = parameters.find(qualified);
        const bool called = wants == parameters.end()
                                ? callWithNoArguments(L, library, member)
                                : callWithArguments(L, library, member, wants->second, avatar);
        if (!called) {
            lua_settop(L, base);
            ++audit.skipped;
            continue;
        }
        // A function that answered nil answered its documented "or nil"; there
        // is no record to compare, and calling that a finding would report
        // every honestly-absent answer in the world.
        if (!lua_istable(L, -1)) {
            lua_settop(L, base);
            ++audit.skipped;
            continue;
        }
        // A list answers with rows, and the card describes the row: when what
        // came back is a list, the row is what gets compared. The stack is
        // wound back to `base` below either way.
        static_cast<void>(pushFirstRowOfList(L));
        QStringList missing;
        for (const QString& field : documented) {
            const QByteArray utf8 = field.toUtf8();
            lua_pushlstring(L, utf8.constData(), static_cast<std::size_t>(utf8.size()));
            lua_rawget(L, -2);
            const bool present = !lua_isnil(L, -1);
            lua_pop(L, 1);
            if (!present)
                missing << field;
        }
        lua_settop(L, base);
        ++audit.checked;
        missing.removeIf(
            [&qualified](const QString& field) { return omissionIsCorrect(qualified, field); });
        if (!missing.isEmpty())
            audit.findings.push_back(
                ShapeFinding{.qualified = QString::fromStdString(qualified),
                             .missing = std::move(missing)});
    }
    releaseSubjects(L, subjects);
    std::ranges::sort(audit.findings, {}, &ShapeFinding::qualified);
    return audit;
}

namespace {

// Drive the same actions as the emulator dock. The script observes the resulting
// changes through public API calls and handlers, without injecting any events.
[[nodiscard]] bool driveAction(AddonRuntime& runtime, const QString& action) {
    if (action.startsWith(u"step")) {
        const int elapsed = action == u"step" ? 1 : action.sliced(4).toInt();
        if (elapsed <= 0)
            return false;
        runtime.step(elapsed);
    } else if (action == u"pressW") {
        runtime.pressKeyStroke(QStringLiteral("W"), QStringLiteral("w"),
                               InputEntry::KeyRepeat::First);
    } else if (action == u"reaction") {
        runtime.sendReaction(
            DeclaredReaction{.widget = runtime.sandboxForm(), .name = "api_sample"},
            ReactionParams{});
    } else if (action == u"resize") {
        constexpr float kWidth = 1280;
        constexpr float kHeight = 720;
        runtime.resizeScreen(kWidth, kHeight);
    } else {
        using Kind = InputEntry::PokeKind;
        const std::map<QString, Kind> kinds{{QStringLiteral("hit"), Kind::Hit},
                                            {QStringLiteral("heal"), Kind::Heal},
                                            {QStringLiteral("buff"), Kind::Buff},
                                            {QStringLiteral("stack"), Kind::Stack}};
        const auto found = kinds.find(action);
        if (found == kinds.end())
            return false;
        runtime.poke(found->second, runtime.world()->roster().avatarId(), action);
    }
    return true;
}

} // namespace

std::expected<void, QString> checkApiContract(const QByteArray& source, const QString& name,
                                              const QJsonObject& spec) {
    ensureEmuResources();
    const QString fixture = spec.value(QStringLiteral("fixture")).toString();
    const auto actions = fixture.split(u'+').mid(1);
    QFile file(QStringLiteral(":/emu/world_%1.json").arg(fixture.section(u'+', 0, 0)));
    if (!file.open(QIODevice::ReadOnly))
        return std::unexpected(file.errorString());
    auto world = WorldFixture::fromJson(file.readAll());
    if (!world)
        return std::unexpected(world.error());
    SyntheticAddon graph;
    auto runtime = loadSynthetic(graph, {.world = std::move(*world)});
    if (!runtime)
        return std::unexpected(runtime.error());
    const auto failureText = [&spec, &name](const ScriptError& error) {
        if (error.line <= 0)
            return error.message;
        auto chunk = QString::fromStdString(error.chunk);
        int line = error.line;
        if (chunk == name && spec.contains(QStringLiteral("file"))) {
            chunk = spec.value(QStringLiteral("file")).toString();
            line += spec.value(QStringLiteral("line")).toInt(1) - 1;
        }
        return QStringLiteral("%1:%2: %3").arg(chunk).arg(line).arg(error.message);
    };
    const auto ran = (*runtime)->vm().run(std::span<const char>(source), name.toStdString());
    if (!ran)
        return std::unexpected(failureText(ran.error()));
    if (const auto event = spec.value(QStringLiteral("event")).toString(); !event.isEmpty()) {
        // EventPayload borrows the key bytes until fire() returns.
        const auto fields = spec.value(QStringLiteral("fields")).toObject();
        std::vector<QByteArray> keys;
        keys.reserve(static_cast<std::size_t>(fields.size()));
        EventPayload payload;
        constexpr double kSampleNumber = 17;
        const SlotId avatar = (*runtime)->world()->roster().avatarId();
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            const auto kind = it.value().toString();
            const auto* key = keys.emplace_back(it.key().toUtf8()).constData();
            if (kind == u"number")
                payload.set(key, kSampleNumber);
            else if (kind == u"boolean")
                payload.set(key, false);
            else if (kind == u"string")
                payload.set(key, Ascii{QStringLiteral("sample")});
            else if (kind == u"WString")
                payload.set(key, Wide{QStringLiteral("sample")});
            else if (kind == u"ObjectId")
                payload.set(key, ObjectRef{.unit = avatar});
            else if (kind == u"UniqueId")
                payload.set(key, UniqueRef{.unit = avatar});
            else
                return std::unexpected(QStringLiteral("Unknown payload type: ") + kind);
        }
        (*runtime)->bus().fire(event.toStdString(), payload);
        constexpr std::string_view kVerify = "assert(AouiDeliveries == 1)";
        const auto delivered = (*runtime)->vm().run(std::span<const char>(kVerify), "delivery");
        if (!delivered)
            return std::unexpected(failureText(delivered.error()));
    }
    for (const auto& action : actions) {
        if (!driveAction(**runtime, action))
            return std::unexpected(QStringLiteral("Unknown contract action: ") + action);
        // Assert from outside the scheduler. A dropped callback must fail
        // the check even if the scheduler itself is what broke.
        constexpr std::string_view kAfter = "AouiAfterStep()";
        const auto verified = (*runtime)->vm().run(std::span<const char>(kAfter), "after-step");
        if (!verified)
            return std::unexpected(failureText(verified.error()));
    }
    if (const auto errors = (*runtime)->handlerErrors(); !errors.empty())
        return std::unexpected(failureText(errors.front()));
    return {};
}

std::expected<ApiCoverage, QString> measureCoverage() {
    return measureCoverage(WorldFixture::builtin());
}

std::expected<ApiCoverage, QString> measureCoverage(const WorldFixture& fixture) {
    SyntheticAddon graph;
    const std::expected<std::unique_ptr<AddonRuntime>, QString> runtime =
        loadSynthetic(graph, {.world = fixture});
    if (!runtime.has_value())
        return std::unexpected(runtime.error());

    lua_State* const L = (*runtime)->vm().state();
    const ApiNames& names = ApiNames::builtin();
    ApiCoverage coverage;

    for (const std::string& qualified : names.functions) {
        const auto [library, member] = split(qualified, '.');
        if (library.empty())
            continue; // a bare global, not a library function
        coverage.functions.push_back(ApiEntry{.qualified = QString::fromStdString(qualified),
                                              .state = memberState(L, library, member)});
    }

    // One metatable per widget class, built on the first push of that class.
    // Reading it back is how a method's state is asked, so the classes with no
    // instance in the synthetic graph are named as unmeasured rather than
    // counted as gaps -- they are neither.
    //
    // The widgets walked are the SANDBOX's, not the ones built above: loadAddon
    // deep-copies the graph into a private arena (GraphSnapshot::clone), and the
    // registry only knows the copies. Pushing an original would bind a widget
    // the run has never seen.
    std::map<std::string, int> methodTables; // safe class name -> stack index of __index
    std::vector<model::Widget*> widgets;
    // `form` stays a pointer-to-mutable: `widgets` is a
    // std::vector<model::Widget*> and its push_back does not accept a
    // const model::Widget* (см. docs/guideline-exceptions.md#20).
    // NOLINTNEXTLINE(misc-const-correctness)
    if (model::Widget* const form = (*runtime)->sandboxForm(); form != nullptr) {
        widgets.push_back(form);
        for (const model::Ref<model::Widget>& child : form->Children)
            if (auto* const widget = dynamic_cast<model::Widget*>(child.target); widget != nullptr)
                widgets.push_back(widget);
    }
    const int base = lua_gettop(L);
    for (model::Widget* const widget : widgets) {
        pushWidget(L, *widget);
        if (lua_getmetatable(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_getfield(L, -1, "__index");
        if (lua_istable(L, -1)) {
            methodTables.emplace(safeTypeName(widget->xdbType()), lua_gettop(L));
            // WidgetSafe is the base every widget class carries rather than a
            // class anything can be an instance of: safeTypeName never returns
            // it for a real widget, and install(kMethods) puts its 86 methods on
            // every metatable. Any widget can answer for it, so the first one does.
            methodTables.emplace("WidgetSafe", lua_gettop(L));
        }
        // The widget, its metatable and the __index table stay on the stack:
        // the recorded index has to keep pointing at the table.
    }

    // The classes that are not widgets: a WString, a ValuedText, a wrapped
    // object, a sound and the four resource groups.
    //
    // Each is asked for THE WAY AN ADDON WOULD ask, through the library call
    // that hands it out, rather than built here by hand. That matters: the
    // metatable a method hangs on is built by the code that hands the value
    // over, so constructing one directly would be measuring a table nothing
    // else in the run uses -- and would keep answering after the real path
    // stopped working. Nine classes and 45 methods used to be reported as
    // "unmeasured" for want of these eight lines.
    // One source of truth for both halves: the expression that makes an
    // instance, and the class name its methods are documented under.
    struct ValueClass {
        const char* safeName;
        const char* expression;
    };
    static constexpr std::array<ValueClass, 8> kValueClasses{{
        {.safeName = "WStringSafe", .expression = "userMods.ToWString( 'coverage' )"},
        {.safeName = "ValuedTextSafe", .expression = "common.CreateValuedText()"},
        {.safeName = "ValuedObjectSafe",
         .expression = "common.CreateValuedObject( userMods.ToWString( 'coverage' ), {} )"},
        {.safeName = "RelatedTextsLuaSafe", .expression = "texts"},
        {.safeName = "RelatedTexturesLuaSafe", .expression = "textures"},
        {.safeName = "RelatedWidgetsLuaSafe", .expression = "widgets"},
        {.safeName = "RelatedSoundsLuaSafe", .expression = "sounds"},
        {.safeName = "Sound2DLuaSafe",
         .expression = "sounds and common.CreateSound( sounds:GetSound( 'CoverageSound' ) )"},
    }};

    std::string chunk = std::string("local g = '") + SyntheticAddon::kGroupName +
                        "'\n"
                        "local texts = common.GetAddonRelatedTextGroup( g )\n"
                        "local textures = common.GetAddonRelatedTextureGroup( g )\n"
                        "local widgets = common.GetAddonRelatedWidgetGroup( g )\n"
                        "local sounds = common.GetAddonRelatedSoundGroup( g )\n"
                        "return {\n";
    for (const ValueClass& one : kValueClasses)
        chunk += std::string("  ") + one.safeName + " = " + one.expression + ",\n";
    chunk += "}\n";

    if (luaL_loadbuffer(L, chunk.data(), chunk.size(), "=api coverage") == 0 &&
        lua_pcall(L, 0, 1, 0) == 0 && lua_istable(L, -1)) {
        // Absolute, because everything below pushes on top of it.
        const int instances = lua_gettop(L);
        for (const ValueClass& one : kValueClasses) {
            lua_getfield(L, instances, one.safeName);
            if (lua_getmetatable(L, -1) == 0) {
                // The call answered nil, or a value with no metatable at all --
                // which leaves the class unmeasured, exactly as before.
                lua_pop(L, 1);
                continue;
            }
            lua_getfield(L, -1, "__index");
            if (lua_istable(L, -1))
                methodTables.emplace(one.safeName, lua_gettop(L));
            // The value, its metatable and the __index table stay on the stack
            // for the same reason the widgets' do: the recorded index has to
            // keep pointing at the table until the loop below has read it.
        }
    } else {
        lua_pop(L, 1); // the error, or whatever came back instead of a table
    }

    for (const std::string& qualified : names.methods) {
        const auto [className, member] = split(qualified, ':');
        const auto at = methodTables.find(className);
        if (at == methodTables.end()) {
            const QString name = QString::fromStdString(className);
            if (!coverage.unmeasuredClasses.contains(name))
                coverage.unmeasuredClasses.push_back(name);
            continue;
        }
        lua_pushlstring(L, member.data(), member.size());
        lua_rawget(L, at->second);
        coverage.methods.push_back(ApiEntry{.qualified = QString::fromStdString(qualified),
                                            .state = stateOfTop(L)});
        lua_pop(L, 1);
    }
    lua_settop(L, base);

    std::ranges::sort(coverage.functions, {}, &ApiEntry::qualified);
    std::ranges::sort(coverage.methods, {}, &ApiEntry::qualified);
    std::ranges::sort(coverage.unmeasuredClasses);
    return coverage;
}

std::expected<GlobalSurface, QString> readGlobalSurface() {
    SyntheticAddon graph;
    const std::expected<std::unique_ptr<AddonRuntime>, QString> runtime = loadSynthetic(graph);
    if (!runtime.has_value())
        return std::unexpected(runtime.error());

    lua_State* const L = (*runtime)->vm().state();
    const int base = lua_gettop(L);
    GlobalSurface surface;
    lua_pushnil(L);
    while (lua_next(L, LUA_GLOBALSINDEX) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            std::size_t length = 0;
            const char* const text = lua_tolstring(L, -2, &length);
            std::string name(text, length);
            // _G is a table like any library, but its members are the globals
            // themselves: listing them under it would say everything twice.
            lua_pushvalue(L, LUA_GLOBALSINDEX);
            const bool isGlobals = lua_rawequal(L, -1, -2) != 0;
            lua_pop(L, 1);
            if (lua_istable(L, -1) && !isGlobals)
                surface.libraries.push_back({.name = std::move(name), .members = memberNames(L)});
            else
                surface.values.push_back(std::move(name));
        }
        lua_pop(L, 1);
    }
    lua_settop(L, base);

    std::ranges::sort(surface.values);
    std::ranges::sort(surface.libraries, {}, &GlobalSurface::Library::name);
    return surface;
}

} // namespace aoui::emu
