#include "emu/frame_test.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <inplace_vector>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QSet>
#include <lua.hpp>

#include "base/contracts.h"
#include "emu/addon_runtime.h"
#include "emu/api_stubs.h"
#include "emu/dnd.h"
#include "emu/host_common.h"
#include "emu/input_journal.h"
#include "emu/lua_vm.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/wstring.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "render/layout.h"

namespace aoui::emu {

namespace {
using Counts = std::map<QString, qint64>;

[[nodiscard]] Counts counts(const AddonRuntime& runtime) {
    Counts result;
    if (runtime.profiler()) {
        for (const auto& entry : runtime.profiler()->apiFunctions())
            result[QString::fromStdString(entry.name)] = entry.cost.calls;
    }
    result["created"] = result["CreateChildByDesc"] + result["CreateWidgetByDesc"];
    result["destroyed"] = result["DestroyWidget"];
    result["writes"] =
        result["userMods.SetGlobalConfigSection"] + result["userMods.SetAvatarConfigSection"];
    return result;
}

[[nodiscard]] QString pathOf(const model::Widget* widget, const WidgetRegistry& registry) {
    QStringList parts;
    while (widget) {
        const auto generated = registry.runtimeNameOf(*widget);
        parts.prepend(
            generated.empty()
                ? QString::fromStdString(widget->Name)
                : QString::fromUtf8(generated.data(), static_cast<qsizetype>(generated.size())));
        const auto* record = registry.find(*widget);
        widget = record ? record->parent : nullptr;
    }
    return parts.join('/');
}

struct Target {
    std::uint32_t instance = 0;
    QString path;
    float x = 0, y = 0;
    render::Rect rect;
    bool hit = false;
};

void visitTargets(AddonRuntime& runtime, const QString& query,
                  std::optional<const model::Widget&> exact,
                  std::function_ref<bool(Target)> visit) {
    auto& layout = runtime.layout();
    const auto& registry = runtime.binding().registry();
    const render::Rect screen{
        .x = 0, .y = 0, .w = layout.screenWidth(), .h = layout.screenHeight()};
    for (const auto& pick : layout.layout().picks) {
        if (!pick.widget || !layout.isShown(*pick.widget) || (exact && pick.widget != &*exact) ||
            (!exact && !pick.pickable && query.isEmpty()))
            continue;
        auto area = render::intersect(screen, pick.rect);
        if (pick.clip)
            area = render::intersect(area, *pick.clip);
        if (render::isEmptyRect(area))
            continue;
        const auto path = pathOf(pick.widget, registry);
        if (!query.isEmpty() && query != path && !path.endsWith("/" + query))
            continue;
        const float x = area.x + area.w * 0.5F;
        const float y = area.y + area.h * 0.5F;
        auto* hit = layout.pickAt(x, y);
        while (hit && hit != pick.widget && !dynamic_cast<const model::WidgetButton*>(hit)) {
            const auto* record = registry.find(*hit);
            hit = record ? record->parent : nullptr;
        }
        const auto* record = registry.find(*pick.widget);
        if (!record)
            continue;
        if (!visit(Target{.instance = record->id,
                          .path = path,
                          .x = x,
                          .y = y,
                          .rect = pick.rect,
                          .hit = hit == pick.widget}))
            break;
    }
}

// One match is sufficient to act; two prove ambiguity even in a very large form.
[[nodiscard]] auto targets(AddonRuntime& runtime, const QString& query,
                           std::optional<const model::Widget&> exact) AOUI_PRE(!query.isEmpty()) {
    std::inplace_vector<Target, 2> matches;
    visitTargets(runtime, query, exact, [&](Target candidate) {
        matches.push_back(std::move(candidate));
        return matches.size() < matches.capacity();
    });
    return matches;
}
} // namespace

struct TestInput {
    explicit TestInput(AddonRuntime& owner) : runtime(&owner) {}

    AddonRuntime* runtime;
    std::map<std::uint32_t, QString> visible;
    QSet<std::uint32_t> used;
    Counts start;

    [[nodiscard]] QString checkLimit(lua_State* L, const QString& name) const {
        const int maximum = intFromStack(L, 2);
        if (start.empty() || name.isEmpty() || lua_type(L, 2) != LUA_TNUMBER || maximum < 0 ||
            lua_tonumber(L, 2) != maximum)
            return "Expected mark() followed by limit(counter, nonnegative integer)";
        // Profiler reports omit functions with no calls. Resolve a zero against
        // the index built before scripts ran, so a typo cannot satisfy a budget.
        const auto now = counts(*runtime);
        const auto* index = runtime->apiIndex();
        if (!now.contains(name)) {
            const auto key = name.toStdString();
            // The global API index has no metatable methods. The profiler
            // reports these by their bare name when first called.
            if ((!index || index->addressesOf(key).empty()) &&
                !std::ranges::contains(ApiNames::builtin().everyWidgetMethod(), key))
                return "Unknown performance counter: " + name;
        }
        const auto calls = [&name](const Counts& values) {
            const auto it = values.find(name);
            return it == values.end() ? qint64{0} : it->second;
        };
        const auto delta = calls(now) - calls(start);
        if (delta > maximum)
            return QStringLiteral("%1: %2 calls, limit %3").arg(name).arg(delta).arg(maximum);
        return {};
    }

    void inspect() {
        visitTargets(*runtime, {}, std::nullopt, [this](Target target) {
            if (target.hit)
                visible[target.instance] = std::move(target.path);
            return true;
        });
    }

    [[nodiscard]] QString execute(lua_State* L, QStringView command) {
        using Button = AddonRuntime::MouseButton;
        using Kind = AddonRuntime::ClickKind;
        using Wheel = AddonRuntime::WheelDirection;
        const bool gesture =
            command == u"click" || command == u"rightClick" || command == u"middleClick" ||
            command == u"wheel" || command == u"position" || command == u"drag" ||
            command == u"beginDrag" || command == u"press" || command == u"release";
        std::optional<const model::Widget&> exact;
        if (gesture && lua_type(L, 1) == LUA_TUSERDATA && !asWString(L, 1))
            exact.emplace(WidgetBinding::check(L, 1));
        const auto name = exact ? pathOf(&*exact, runtime->binding().registry())
                                : asText(L, 1).value_or(QString{});
        if (command == u"mark") {
            start = counts(*runtime);
        } else if (command == u"limit") {
            return checkLimit(L, name);
        } else if (command == u"escape") {
            runtime->pressControlKey(InputEntry::ControlKey::Escape);
        } else if (command == u"cancel") {
            runtime->cancelPointerGesture();
        } else if (command == u"chat") {
            if (name.isEmpty())
                return "Expected a chat line";
            runtime->sendChatLine(name);
        } else if (command == u"type") {
            runtime->typeText(name);
        } else {
            if (name.isEmpty())
                return "Expected a widget name";
            const auto found = targets(*runtime, name, exact);
            if (found.size() != 1)
                return "Expected one visible widget: " + name;
            const auto& t = found.front();
            if (command == u"position") {
                lua_pushnumber(L, double{t.rect.x});
                lua_pushnumber(L, double{t.rect.y});
                return {};
            }
            if (!t.hit)
                return "Widget centre misses " + name;
            const bool drag = command == u"drag" || command == u"beginDrag";
            const int flagIndex = drag ? 4 : 2;
            if ((drag && (lua_isnumber(L, 2) == 0 || lua_isnumber(L, 3) == 0)) ||
                (!lua_isnoneornil(L, flagIndex) && lua_isnumber(L, flagIndex) == 0))
                return "Expected numeric gesture arguments";
            const int flags = intFromStack(L, flagIndex);
            const auto button = command == u"rightClick"    ? Button::Right
                                : command == u"middleClick" ? Button::Middle
                                                            : Button::Left;
            // Moving even by zero can turn LibDnD's prepared click into a drag.
            if (command != u"release")
                runtime->moveCursor(t.x, t.y, CursorOutside::No, flags);
            const auto hovered = targets(*runtime, name, exact);
            if (hovered.size() != 1 || hovered.front().instance != t.instance ||
                !hovered.front().hit || hovered.front().x != t.x || hovered.front().y != t.y)
                return "Widget moved or was covered during hover: " + name;
            if (drag) {
                const auto x = t.x + static_cast<float>(intArgument(L, 2));
                const auto y = t.y + static_cast<float>(intArgument(L, 3));
                static_cast<void>(runtime->press(t.x, t.y, button, Kind::Single, flags));
                // DragOnly confirms the pick on the first motion. A subsequent
                // motion delivers EVENT_DND_DRAG_TO to LibDnD.
                runtime->moveCursor(std::midpoint(t.x, x), std::midpoint(t.y, y), CursorOutside::No,
                                    flags);
                if (!runtime->dnd().dragging()) {
                    runtime->release(x, y, button, flags);
                    return "Drag was not accepted: " + name;
                }
                runtime->moveCursor(x, y, CursorOutside::No, flags);
                if (command == u"drag")
                    runtime->release(x, y, button, flags);
            } else if (command == u"press") {
                // A gesture may be consumed only on release.
                static_cast<void>(runtime->press(t.x, t.y, button, Kind::Single, flags));
            } else if (command == u"release") {
                runtime->release(t.x, t.y, button, flags);
            } else if (command == u"wheel") {
                if (!runtime->wheel(t.x, t.y, flags < 0 ? Wheel::Down : Wheel::Up))
                    return "Unhandled wheel: " + name;
            } else {
                static_cast<void>(runtime->click(t.x, t.y, button, Kind::Single, flags));
            }
            visible[t.instance] = t.path;
            used.insert(t.instance);
        }
        return {};
    }

    static int invoke(lua_State* L) {
        lua_getfield(L, LUA_REGISTRYINDEX, "aoui.testInput");
        auto* input = static_cast<TestInput*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (!input)
            return luaL_error(L, "test input outside a frame test");
        const int base = lua_gettop(L);
        {
            const auto error =
                input->execute(L, QString::fromLatin1(lua_tostring(L, lua_upvalueindex(1))));
            if (error.isEmpty())
                return lua_gettop(L) - base;
            lua_pushstring(L, error.toUtf8().constData());
        }
        return lua_error(L);
    }

    void push(lua_State* L) {
        lua_pushlightuserdata(L, this);
        lua_setfield(L, LUA_REGISTRYINDEX, "aoui.testInput");
        lua_newtable(L);
        for (const auto* command :
             {"click", "rightClick", "middleClick", "wheel", "type", "escape", "drag", "beginDrag",
              "press", "release", "cancel", "chat", "position", "mark", "limit"}) {
            lua_pushstring(L, command);
            lua_pushcclosure(L, invoke, 1);
            lua_setfield(L, -2, command);
        }
    }
};

bool TestReport::passed() const {
    return !loadError && !stages.empty() &&
           std::ranges::all_of(
               stages, [](const FrameResult& stage) { return stage.reached && !stage.error; });
}

QJsonObject TestReport::toJson() const {
    const auto errorJson = [](const ScriptError& error) {
        return QJsonObject{{QStringLiteral("chunk"), QString::fromStdString(error.chunk)},
                           {QStringLiteral("line"), error.line},
                           {QStringLiteral("message"), error.message},
                           {QStringLiteral("traceback"), error.traceback}};
    };
    QJsonArray results;
    for (const auto& stage : stages) {
        const QString status = !stage.reached ? QStringLiteral("unreached")
                               : stage.error  ? QStringLiteral("failed")
                                              : QStringLiteral("passed");
        QJsonObject row{{QStringLiteral("frame"), stage.frame}, {QStringLiteral("status"), status}};
        if (stage.error)
            row.insert(QStringLiteral("error"), errorJson(*stage.error));
        results.append(row);
    }
    QJsonObject result{{QStringLiteral("file"), file},
                       {QStringLiteral("passed"), passed()},
                       {QStringLiteral("stages"), results}};
    result.insert(QStringLiteral("coverage"), coverage);
    if (loadError)
        result.insert(QStringLiteral("loadError"), errorJson(*loadError));
    return result;
}

FrameTest::FrameTest(AddonRuntime& runtime, const QString& file, const QByteArray& source)
    : input_(std::make_unique<TestInput>(runtime)), state_(runtime.vm().state()) {
    auto& vm = runtime.vm();
    report_.file = file;
    const auto chunk = file.toStdString();
    constexpr auto key = "aoui.frameTest";
    if (auto loaded =
            vm.installRegistryModule(key, std::span<const char>(source), chunk, ModuleEnv::Globals);
        !loaded) {
        report_.loadError = std::move(loaded.error());
        return;
    }

    lua_State* const L = state_;
    const int base = lua_gettop(L);
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    lua_pushnil(L);
    lua_setfield(L, LUA_REGISTRYINDEX, key);
    bool valid = lua_istable(L, -1);
    if (valid) {
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            const int index = intFromStack(L, -2);
            if (lua_type(L, -2) != LUA_TNUMBER || index < 0 || lua_tonumber(L, -2) != index ||
                !lua_isfunction(L, -1)) {
                valid = false;
                break;
            }
            functions_.emplace(
                index,
                Callback{.ref = luaL_ref(L, LUA_REGISTRYINDEX),
                         .result = {.frame = index, .reached = false, .error = std::nullopt}});
        }
    }
    lua_settop(L, base);
    if (!valid || functions_.empty()) {
        report_.loadError =
            ScriptError{.chunk = chunk,
                        .line = 0,
                        .message = QStringLiteral("test must return a non-empty table of functions "
                                                  "keyed by non-negative integer frames"),
                        .traceback = {}};
    }
}

FrameTest::~FrameTest() {
    for (const auto& [frame, callback] : functions_)
        luaL_unref(state_, LUA_REGISTRYINDEX, callback.ref);
}

bool FrameTest::runFrame(int frame) {
    input_->inspect();
    if (report_.loadError)
        return false;
    const auto found = functions_.find(frame);
    if (found == functions_.end())
        return true;
    lua_rawgeti(state_, LUA_REGISTRYINDEX, found->second.ref);
    input_->push(state_);
    auto error = callWithHandler(state_, 1, report_.file.toStdString(), ErrorLocation::Wherever);
    lua_pushnil(state_);
    lua_setfield(state_, LUA_REGISTRYINDEX, "aoui.testInput");
    // Include controls revealed by the final stage, even without another tick.
    input_->inspect();
    if (error && report_.file.endsWith(QString::fromStdString(error->chunk)))
        error->chunk = report_.file.toStdString(); // undo LuaJIT's path truncation
    found->second.result.reached = true;
    found->second.result.error = std::move(error);
    return !found->second.result.error;
}

TestReport FrameTest::finish() && {
    if (!report_.loadError) {
        for (auto& [frame, callback] : functions_)
            report_.stages.push_back(std::move(callback.result));
    }
    QStringList remaining;
    for (const auto& [id, path] : input_->visible)
        if (!input_->used.contains(id))
            remaining.append(path);
    std::ranges::sort(remaining);
    report_.coverage = QJsonObject{{"visible", static_cast<qint64>(input_->visible.size())},
                                   {"used", input_->used.size()},
                                   {"untested", QJsonArray::fromStringList(remaining)}};
    return std::move(report_);
}

} // namespace aoui::emu
