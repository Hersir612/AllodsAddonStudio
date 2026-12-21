#pragma once

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <lua.hpp>

#include "emu/lua_vm.h"

namespace aoui::emu {

class AddonRuntime;
struct TestInput;

struct FrameResult {
    int frame = 0;
    bool reached = false;
    std::optional<ScriptError> error;
};

struct TestReport {
    QString file;
    QJsonObject coverage;
    std::optional<ScriptError> loadError;
    std::vector<FrameResult> stages;

    [[nodiscard]] bool passed() const;
    [[nodiscard]] QJsonObject toJson() const;
};

// One schedule per run. Keep the closures alive independently of the table
// returned by the test, even when a stage edits that table or triggers GC.
class FrameTest {
public:
    FrameTest(AddonRuntime& runtime, const QString& file, const QByteArray& source);
    ~FrameTest();
    FrameTest(const FrameTest&) = delete ("the schedule owns its Lua registry references");
    FrameTest&
    operator=(const FrameTest&) = delete ("the schedule owns its Lua registry references");
    FrameTest(FrameTest&&) = delete ("the schedule stays with its Lua VM");
    FrameTest& operator=(FrameTest&&) = delete ("the schedule stays with its Lua VM");

    [[nodiscard]] bool runFrame(int frame);
    [[nodiscard]] TestReport finish() &&;

private:
    std::unique_ptr<TestInput> input_;
    lua_State* state_;
    struct Callback {
        int ref = LUA_NOREF;
        FrameResult result;
    };
    std::map<int, Callback> functions_;
    TestReport report_;
};

} // namespace aoui::emu
