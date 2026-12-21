#include "plugin/command_registry.h"

#include <algorithm>
#include <array>
#include <expected>
#include <span>
#include <utility>

namespace aoui::plugin {

namespace {

constexpr std::array kAddWidgetFields{
    Field{.name = QLatin1StringView("parent"),
          .type = QLatin1StringView("string"),
          .summary = QLatin1StringView("name of the widget to add under"),
          .required = Required::Yes},
    Field{.name = QLatin1StringView("tag"),
          .type = QLatin1StringView("string"),
          .summary = QLatin1StringView("widget class, as in the palette"),
          .required = Required::Yes},
    Field{.name = QLatin1StringView("name"),
          .type = QLatin1StringView("string"),
          .summary = QLatin1StringView("name for the new widget; generated when absent"),
          .required = Required::No}};

constexpr std::array kWidgetOnlyFields{Field{.name = QLatin1StringView("widget"),
                                             .type = QLatin1StringView("string"),
                                             .summary = QLatin1StringView("widget name"),
                                             .required = Required::Yes}};

constexpr std::array kRenameFields{Field{.name = QLatin1StringView("widget"),
                                         .type = QLatin1StringView("string"),
                                         .summary = QLatin1StringView("widget name"),
                                         .required = Required::Yes},
                                   Field{.name = QLatin1StringView("name"),
                                         .type = QLatin1StringView("string"),
                                         .summary = QLatin1StringView("the new name"),
                                         .required = Required::Yes}};

constexpr std::array kPropertyFields{
    Field{.name = QLatin1StringView("widget"),
          .type = QLatin1StringView("string"),
          .summary = QLatin1StringView("widget name"),
          .required = Required::Yes},
    Field{.name = QLatin1StringView("property"),
          .type = QLatin1StringView("string"),
          .summary = QLatin1StringView("property name, as the inspector spells it"),
          .required = Required::Yes},
    Field{.name = QLatin1StringView("value"),
          .type = QLatin1StringView("text"),
          .summary = QLatin1StringView("the new value; a number is taken as its text"),
          .required = Required::Yes}};

constexpr std::array kSelectFields{Field{.name = QLatin1StringView("widget"),
                                         .type = QLatin1StringView("string"),
                                         .summary = QLatin1StringView("widget to select"),
                                         .required = Required::Yes}};

constexpr std::array kRunStartFields{
    Field{.name = QLatin1StringView("fixture"),
          .type = QLatin1StringView("string"),
          .summary = QLatin1StringView("world fixture path; the current one when absent"),
          .required = Required::No}};

// A command with no arguments still needs a span to point at.
constexpr std::array<Field, 0> kNoFields{};

constexpr std::array kTreeFields{
    Field{.name = QLatin1StringView("root"),
          .type = QLatin1StringView("string"),
          .summary = QLatin1StringView("widget to start from; the form when absent"),
          .required = Required::No},
    Field{.name = QLatin1StringView("depth"),
          .type = QLatin1StringView("number"),
          .summary = QLatin1StringView("how deep to go; a node cut short says so"),
          .required = Required::No}};

constexpr std::array kEvalFields{Field{.name = QLatin1StringView("lua"),
                                       .type = QLatin1StringView("string"),
                                       .summary = QLatin1StringView("one line to evaluate"),
                                       .required = Required::Yes}};

constexpr std::array kLogFields{Field{.name = QLatin1StringView("limit"),
                                      .type = QLatin1StringView("number"),
                                      .summary = QLatin1StringView("how many of the last lines"),
                                      .required = Required::No}};

// The catalog. Ids are `group.verb`, and the group is the Lua table the command
// is reached through.
constexpr std::array kCatalog{
    CommandSpec{.id = QLatin1StringView("document.info"),
                .summary = QLatin1StringView("What is open: path, name, unsaved work"),
                .fields = kNoFields,
                .effect = Effect::Read},
    CommandSpec{.id = QLatin1StringView("document.tree"),
                .summary = QLatin1StringView("The widget tree, as the object tree shows it"),
                .fields = kTreeFields,
                .effect = Effect::Read},
    CommandSpec{.id = QLatin1StringView("document.properties"),
                .summary = QLatin1StringView("One widget's properties, as the inspector shows "
                                             "them"),
                .fields = kWidgetOnlyFields,
                .effect = Effect::Read},
    CommandSpec{.id = QLatin1StringView("document.addWidget"),
                .summary = QLatin1StringView("Add a widget under another one"),
                .fields = kAddWidgetFields,
                .effect = Effect::Document},
    CommandSpec{.id = QLatin1StringView("document.deleteWidget"),
                .summary = QLatin1StringView("Delete a widget and its children"),
                .fields = kWidgetOnlyFields,
                .effect = Effect::Document},
    CommandSpec{.id = QLatin1StringView("document.renameWidget"),
                .summary = QLatin1StringView("Rename a widget, script references included"),
                .fields = kRenameFields,
                .effect = Effect::Document},
    CommandSpec{.id = QLatin1StringView("document.setProperty"),
                .summary = QLatin1StringView("Set one property of one widget"),
                .fields = kPropertyFields,
                .effect = Effect::Document},
    CommandSpec{.id = QLatin1StringView("document.save"),
                .summary = QLatin1StringView("Save the open addon"),
                .fields = kNoFields,
                .effect = Effect::Document},
    CommandSpec{.id = QLatin1StringView("canvas.select"),
                .summary = QLatin1StringView("Select a widget in the tree and on the canvas"),
                .fields = kSelectFields,
                .effect = Effect::Session},
    CommandSpec{.id = QLatin1StringView("canvas.selectNone"),
                .summary = QLatin1StringView("Clear the selection"),
                .fields = kNoFields,
                .effect = Effect::Session},
    CommandSpec{.id = QLatin1StringView("canvas.selection"),
                .summary = QLatin1StringView("The selected widgets, primary first"),
                .fields = kNoFields,
                .effect = Effect::Read},
    CommandSpec{.id = QLatin1StringView("run.start"),
                .summary = QLatin1StringView("Start the emulator on the open addon"),
                .fields = kRunStartFields,
                .effect = Effect::Session},
    CommandSpec{.id = QLatin1StringView("run.stop"),
                .summary = QLatin1StringView("Stop the run"),
                .fields = kNoFields,
                .effect = Effect::Session},
    CommandSpec{.id = QLatin1StringView("run.stepFrame"),
                .summary = QLatin1StringView("Advance the run by one frame"),
                .fields = kNoFields,
                .effect = Effect::Session},
    CommandSpec{.id = QLatin1StringView("run.status"),
                .summary = QLatin1StringView("Whether a run is going, and where its clock is"),
                .fields = kNoFields,
                .effect = Effect::Read},
    CommandSpec{.id = QLatin1StringView("run.eval"),
                .summary = QLatin1StringView("Evaluate one line in the running addon"),
                .fields = kEvalFields,
                .effect = Effect::Session},
    CommandSpec{.id = QLatin1StringView("run.log"),
                .summary = QLatin1StringView("The last lines the run wrote"),
                .fields = kLogFields,
                .effect = Effect::Read},
};

// The declared type, checked by what the value IS rather than by what it could
// be turned into.
//
// `canConvert<QString>()` is true of a number, of a bool and of very nearly
// everything else -- a check written with it accepts `tag = 7` and hands the
// editor the widget class "7". The refusal a caller wants there names the
// field, and it can only do that if the check is exact.
[[nodiscard]] bool valueMatches(const QVariant& value, QLatin1StringView type) {
    if (type == QLatin1StringView("string"))
        return value.typeId() == QMetaType::QString;
    if (type == QLatin1StringView("number"))
        switch (value.typeId()) {
        case QMetaType::Int:
        case QMetaType::UInt:
        case QMetaType::LongLong:
        case QMetaType::ULongLong:
        case QMetaType::Float:
        case QMetaType::Double:
            return true;
        default:
            return false;
        }
    if (type == QLatin1StringView("boolean"))
        return value.typeId() == QMetaType::Bool;
    // "text" is the one place a number is welcome where a string is wanted: a
    // property value is whatever the inspector would show, and refusing
    // `value = 120` there would be pedantry rather than a check.
    if (type == QLatin1StringView("text"))
        return value.typeId() == QMetaType::QString || value.typeId() == QMetaType::Bool ||
               valueMatches(value, QLatin1StringView("number"));
    return false;
}

} // namespace

std::span<const CommandSpec> commandCatalog() {
    return kCatalog;
}

const CommandSpec* findCommand(QStringView id) {
    const auto found = std::ranges::find_if(
        kCatalog, [id](const CommandSpec& command) { return id == command.id; });
    return found == kCatalog.end() ? nullptr : &*found;
}

std::expected<void, QString> checkArguments(const CommandSpec& command, const QVariantMap& args) {
    for (const Field& field : command.fields) {
        const auto given = args.find(QString(field.name));
        if (given == args.end()) {
            if (field.required == Required::No)
                continue;
            return std::unexpected(QStringLiteral("%1: \"%2\" is required")
                                       .arg(QString(command.id), QString(field.name)));
        }
        if (!valueMatches(*given, field.type))
            return std::unexpected(
                QStringLiteral("%1: \"%2\" must be a %3")
                    .arg(QString(command.id), QString(field.name), QString(field.type)));
    }
    // An argument nobody declared is a typo, and the caller is looking at their
    // own line: better named than dropped.
    for (auto given = args.cbegin(); given != args.cend(); ++given) {
        const bool known = std::ranges::any_of(
            command.fields, [&given](const Field& field) { return given.key() == field.name; });
        if (!known)
            return std::unexpected(QStringLiteral("%1: \"%2\" is not an argument of this command")
                                       .arg(QString(command.id), given.key()));
    }
    return {};
}

bool CommandRegistry::addHandler(QStringView id, Handler handler) {
    if (findCommand(id) == nullptr)
        return false;
    handlers_.insert_or_assign(id.toString(), std::move(handler));
    return true;
}

bool CommandRegistry::has(QStringView id) const {
    return handlers_.contains(id.toString());
}

std::expected<QVariant, QString> CommandRegistry::run(QStringView id, const QVariantMap& args) {
    const CommandSpec* const command = findCommand(id);
    if (command == nullptr)
        return std::unexpected(QStringLiteral("there is no command \"%1\"").arg(id.toString()));
    const auto handler = handlers_.find(id.toString());
    if (handler == handlers_.end())
        return std::unexpected(QStringLiteral("\"%1\" is not available here").arg(id.toString()));
    if (auto checked = checkArguments(*command, args); !checked)
        return std::unexpected(checked.error());

    ++depth_;
    std::expected<QVariant, QString> answer = handler->second(args);
    --depth_;
    // Recorded only when it worked and only when it moved something: a macro of
    // refusals replays to a different list of refusals, and a macro of questions
    // replays to nothing at all.
    if (answer && command->effect != Effect::Read && recorder_)
        recorder_(id.toString(), args);
    return answer;
}

} // namespace aoui::plugin
