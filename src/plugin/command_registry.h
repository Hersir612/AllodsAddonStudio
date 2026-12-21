#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <span>

#include <QLatin1StringView>
#include <QString>
#include <QStringView>
#include <QVariant>
#include <QVariantMap>

// The editor's scriptable commands, as data.
//
// One catalog with four readers -- the Lua API that offers them, the dispatcher
// that runs them, the macro recorder that writes them down, and the guide that
// documents them. It is the same argument the MCP tool catalog makes
// (src/mcp/tool_catalog.h) and the same one kCliModes makes (src/cli/dispatch.cpp): a list
// that only the code reads is a list the documentation drifts away from.
//
// **A command's id is its Lua path.** `document.addWidget` is reached from a
// plugin as `aoui.document.addWidget{...}`. That is not a coincidence kept up by
// hand, it is what lets a recorded macro be written out as a plugin without a
// translation table in between -- and a translation table is exactly where the
// two would drift.
namespace aoui::plugin {

// What a command does, which is also what decides whether it may run.
enum class Effect : std::uint8_t {
    Read,     // answers a question, changes nothing; never recorded
    Session,  // moves the editor (selection, the run) but writes no file
    Document, // changes the open addon -- refused without Capability::DocumentWrite
};

enum class Required : std::uint8_t { No, Yes };

struct Field {
    QLatin1StringView name{};
    // "string" | "number" | "boolean" | "text" (a string, or a number or bool
    // taken as its text -- see valueMatches)
    QLatin1StringView type{};
    QLatin1StringView summary{};
    Required required = Required::No;
};

struct CommandSpec {
    QLatin1StringView id{};
    QLatin1StringView summary{};
    std::span<const Field> fields{};
    Effect effect = Effect::Read;
};

[[nodiscard]] std::span<const CommandSpec> commandCatalog();
[[nodiscard]] const CommandSpec* findCommand(QStringView id);

// The handlers behind the catalog, plus the one observer that turns a run into
// a recorded step.
class CommandRegistry {
public:
    using Handler = std::function<std::expected<QVariant, QString>(const QVariantMap&)>;
    // Called after a command that changed something actually succeeded. Reads
    // are not offered: a macro of questions replays to nothing.
    using Recorder = std::function<void(const QString& id, const QVariantMap& args)>;

    // False when `id` is in no catalog entry: the catalog is the contract, and
    // a handler for a name nobody documented would be a door with no sign.
    [[nodiscard]] bool addHandler(QStringView id, Handler handler);
    [[nodiscard]] bool has(QStringView id) const;

    // Checks the arguments against the catalog, then dispatches. The refusal
    // names the field, because that is what the caller typed.
    [[nodiscard]] std::expected<QVariant, QString> run(QStringView id, const QVariantMap& args);

    void setRecorder(Recorder recorder) { recorder_ = std::move(recorder); }

    // True while a handler is running. A command's own side effects are not
    // separate steps: adding a widget selects it, and a recording that wrote
    // that selection down as a step of its own would replay a list twice as
    // long as the work it was made from.
    [[nodiscard]] bool dispatching() const noexcept { return depth_ > 0; }

private:
    std::map<QString, Handler> handlers_{};
    Recorder recorder_{};
    int depth_ = 0;
};

// The argument check on its own, so the tests can reach it and so a caller that
// wants to refuse early (the Lua binding, before it touches the editor) does
// not have to reimplement it.
[[nodiscard]] std::expected<void, QString> checkArguments(const CommandSpec& command,
                                                          const QVariantMap& args);

} // namespace aoui::plugin
