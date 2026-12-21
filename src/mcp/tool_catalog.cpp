#include "mcp/tool_catalog.h"

#include <algorithm>
#include <array>
#include <span>

#include <QJsonArray>
#include <QString>

namespace aoui::mcp {

using namespace Qt::Literals::StringLiterals; // "text"_L1 for the catalog's own strings

namespace {

using F = Field;
constexpr Required kReq = Required::Yes;

// --- the editor and the open document ---------------------------------------

constexpr std::array kOpenAddonFields{
    F{.name = "path"_L1,
      .type = "string"_L1,
      .summary = "Path to AddonDesc.(UIAddon).xdb, to an addon folder, or to an archive."_L1,
      .required = kReq}};

constexpr std::array kWidgetTreeFields{
    F{.name = "root"_L1,
      .type = "string"_L1,
      .summary = "Name of the widget to start from. Omit for the addon's form."_L1},
    F{.name = "depth"_L1,
      .type = "integer"_L1,
      .summary = "How many levels below the root to include; 0 means all of them."_L1}};

constexpr std::array kWidgetFields{F{.name = "widget"_L1,
                                     .type = "string"_L1,
                                     .summary = "The widget's name in the tree."_L1,
                                     .required = kReq}};

constexpr std::array kValidateFields{
    F{.name = "strict"_L1,
      .type = "boolean"_L1,
      .summary = "Count warnings as failures, as --validate --strict does."_L1}};

constexpr std::array kSearchFields{
    F{.name = "query"_L1, .type = "string"_L1, .summary = "What to look for."_L1, .required = kReq},
    F{.name = "regex"_L1,
      .type = "boolean"_L1,
      .summary = "Read the query as a regular expression."_L1},
    F{.name = "match_case"_L1, .type = "boolean"_L1, .summary = "Case-sensitive search."_L1},
    F{.name = "limit"_L1, .type = "integer"_L1, .summary = "Most matches to return."_L1}};

// --- editing the document ----------------------------------------------------

constexpr std::array kWidgetAddFields{
    F{.name = "parent"_L1,
      .type = "string"_L1,
      .summary = "Name of the widget to add under."_L1,
      .required = kReq},
    F{.name = "tag"_L1,
      .type = "string"_L1,
      .summary = "Class of the new widget, as the XDB spells it (Widget, Button, TextView...)."_L1,
      .required = kReq},
    F{.name = "name"_L1,
      .type = "string"_L1,
      .summary = "Name for the new widget. Omitted, the editor picks a free one."_L1}};

constexpr std::array kWidgetRenameFields{
    F{.name = "widget"_L1,
      .type = "string"_L1,
      .summary = "The widget to rename."_L1,
      .required = kReq},
    F{.name = "name"_L1, .type = "string"_L1, .summary = "Its new name."_L1, .required = kReq}};

constexpr std::array kPropertySetFields{
    F{.name = "widget"_L1,
      .type = "string"_L1,
      .summary = "The widget to change."_L1,
      .required = kReq},
    F{.name = "property"_L1,
      .type = "string"_L1,
      .summary = "Property path as the inspector shows it, dotted for nested rows."_L1,
      .required = kReq},
    F{.name = "value"_L1,
      .type = "string"_L1,
      .summary = "The new value, written the way the inspector accepts it."_L1,
      .required = kReq}};

// --- the emulator ------------------------------------------------------------

constexpr std::array kRunStartFields{
    F{.name = "fixture"_L1,
      .type = "string"_L1,
      .summary = "Path to a world JSON for this run. Omit to use the configured one."_L1},
    F{.name = "profiling"_L1,
      .type = "boolean"_L1,
      .summary = "Measure the run. Read when it starts; a running one cannot be told later."_L1},
    F{.name = "debugging"_L1,
      .type = "boolean"_L1,
      .summary = "Arm the debugger, so breakpoints can fire in top-level script code."_L1}};

constexpr std::array kRunStepFields{
    F{.name = "unit"_L1,
      .type = "string"_L1,
      .summary = "Step by one 33 ms frame, or by a whole virtual second frame by frame."_L1,
      .choices = "frame,second"_L1},
    F{.name = "count"_L1, .type = "integer"_L1, .summary = "How many of them; default 1."_L1}};

constexpr std::array kRunEvalFields{
    F{.name = "lua"_L1,
      .type = "string"_L1,
      .summary = "One chunk of Lua, run inside the live addon. This taints the run: the "
                 "answer, run_status and the debug report say touchedTheRun from here on."_L1,
      .required = kReq}};

constexpr std::array kRunChatFields{
    F{.name = "line"_L1,
      .type = "string"_L1,
      .summary = "What the player types into the chat box, e.g. \"/mui lock\". A slash command "
                 "the client does not know reaches every addon as "
                 "EVENT_UNKNOWN_SLASH_COMMAND."_L1,
      .required = kReq}};

constexpr std::array kRunResizeFields{
    F{.name = "width"_L1,
      .type = "integer"_L1,
      .summary = "The game window's new width in real pixels."_L1,
      .required = kReq},
    F{.name = "height"_L1,
      .type = "integer"_L1,
      .summary = "Its new height in real pixels."_L1,
      .required = kReq}};

constexpr std::array kRunLogFields{
    F{.name = "since"_L1,
      .type = "integer"_L1,
      .summary = "Skip this many lines from the start of the run's log."_L1},
    F{.name = "level"_L1,
      .type = "string"_L1,
      .summary = "Lowest level to return."_L1,
      .choices = "info,warning,error"_L1},
    F{.name = "limit"_L1, .type = "integer"_L1, .summary = "Most lines to return."_L1}};

// --- the debugger ------------------------------------------------------------

constexpr std::array kBreakAddFields{
    F{.name = "kind"_L1,
      .type = "string"_L1,
      .summary = "What to break on. Only 'line' needs line numbers, and published addons "
                 "ship stripped bytecode -- the other three work on those too."_L1,
      .required = kReq,
      .choices = "line,seam,api,error"_L1},
    F{.name = "chunk"_L1,
      .type = "string"_L1,
      .summary = "kind=line: the script, matched by suffix ('Scripts/Init.lua')."_L1},
    F{.name = "line"_L1, .type = "integer"_L1, .summary = "kind=line: 1-based line number."_L1},
    F{.name = "seam"_L1,
      .type = "string"_L1,
      .summary = "kind=seam: which seam of the run to stop at."_L1,
      .choices = "script,event,reaction,delayed,frame,console"_L1},
    F{.name = "subject"_L1,
      .type = "string"_L1,
      .summary = "kind=seam: whose seam. Empty means any subject of that kind."_L1},
    F{.name = "member"_L1,
      .type = "string"_L1,
      .summary = "kind=api: the documented name, e.g. 'avatar.GetId'."_L1},
    F{.name = "condition"_L1,
      .type = "string"_L1,
      .summary = "Lua expression evaluated in the stopped frame; stops only when true."_L1},
    F{.name = "log_message"_L1,
      .type = "string"_L1,
      .summary = "Makes this a logpoint: it writes a line and never stops. {expr} is "
                 "evaluated in the frame."_L1},
    F{.name = "ignore_before"_L1,
      .type = "integer"_L1,
      .summary = "Hits to let through before the first stop."_L1}};

constexpr std::array kBreakIndexFields{
    F{.name = "index"_L1,
      .type = "integer"_L1,
      .summary = "The breakpoint's index, as break_add and break_list report it."_L1,
      .required = kReq}};

constexpr std::array kBreakArmedFields{
    F{.name = "index"_L1,
      .type = "integer"_L1,
      .summary = "The breakpoint's index."_L1,
      .required = kReq},
    F{.name = "armed"_L1,
      .type = "boolean"_L1,
      .summary = "Whether it may stop the run. This is the only breakpoint edit a live run "
                 "accepts."_L1,
      .required = kReq}};

constexpr std::array kDebugWaitFields{
    F{.name = "timeout_ms"_L1,
      .type = "integer"_L1,
      .summary = "How long to wait for the next stop before answering that none came."_L1}};

constexpr std::array kDebugResumeFields{
    F{.name = "command"_L1,
      .type = "string"_L1,
      .summary = "How to leave the stop. 'stop' tears the run down."_L1,
      .required = kReq,
      .choices = "continue,step_in,step_over,step_out,stop"_L1}};

constexpr std::array kDebugRunToFields{
    F{.name = "chunk"_L1,
      .type = "string"_L1,
      .summary = "The script, matched by suffix."_L1,
      .required = kReq},
    F{.name = "line"_L1, .type = "integer"_L1, .summary = "1-based line."_L1, .required = kReq}};

constexpr std::array kDebugFrameFields{
    F{.name = "frame"_L1,
      .type = "integer"_L1,
      .summary = "Which frame of the current stop; 0 is the innermost."_L1}};

constexpr std::array kDebugEvaluateFields{
    F{.name = "frame"_L1,
      .type = "integer"_L1,
      .summary = "Which frame to evaluate in; 0 is the innermost."_L1},
    F{.name = "expression"_L1,
      .type = "string"_L1,
      .summary = "Lua expression. Locals and upvalues are snapshot into its environment, so "
                 "a write does not travel back. This taints the run."_L1,
      .required = kReq}};

constexpr std::array kDebugExpandFields{
    F{.name = "ref"_L1,
      .type = "integer"_L1,
      .summary = "A table handle from a variable's 'ref'. Valid only until the run resumes."_L1,
      .required = kReq}};

constexpr std::array<Field, 0> kNoFields{};

// --- the catalog -------------------------------------------------------------

constexpr std::array kCatalog{
    ToolSpec{.name = "editor_status"_L1,
             .summary = "What the editor is holding: version, open addon, unsaved changes, "
                        "the run's state and where it is stopped."_L1,
             .fields = kNoFields},
    ToolSpec{.name = "open_addon"_L1,
             .summary = "Open an addon in the editor, as File > Open does."_L1,
             .fields = kOpenAddonFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "widget_tree"_L1,
             .summary = "The open addon's widget tree: name, class, children, and whether "
                        "each widget is shown."_L1,
             .fields = kWidgetTreeFields},
    ToolSpec{.name = "widget_properties"_L1,
             .summary = "One widget's properties, as the inspector lists them."_L1,
             .fields = kWidgetFields},
    ToolSpec{.name = "validate_addon"_L1,
             .summary = "Run the validator over the open addon and return its findings."_L1,
             .fields = kValidateFields},
    ToolSpec{.name = "search_text"_L1,
             .summary = "Search the addon's files, as Ctrl+Shift+F does. Scripts are read in "
                        "their own encoding, so Cyrillic in a cp1251 file is found."_L1,
             .fields = kSearchFields},

    ToolSpec{.name = "widget_add"_L1,
             .summary = "Add a widget under another one. Goes on the same undo stack as the "
                        "editor's own edits."_L1,
             .fields = kWidgetAddFields,
             .effect = ToolEffect::Document},
    ToolSpec{.name = "widget_delete"_L1,
             .summary = "Delete a widget and everything under it."_L1,
             .fields = kWidgetFields,
             .effect = ToolEffect::Document,
             .destructive = Destructive::Yes},
    ToolSpec{.name = "widget_rename"_L1,
             .summary = "Rename a widget, and with it the string references to that name in "
                        "the addon's scripts -- a rename that left GetChildChecked(\"OldName\") "
                        "behind is a rename that broke the addon. Saves the tree."_L1,
             .fields = kWidgetRenameFields,
             .effect = ToolEffect::Document,
             .destructive = Destructive::Yes},
    ToolSpec{.name = "property_set"_L1,
             .summary = "Set one property of one widget."_L1,
             .fields = kPropertySetFields,
             .effect = ToolEffect::Document},
    ToolSpec{.name = "document_save"_L1,
             .summary = "Write the open addon back to disk."_L1,
             .fields = kNoFields,
             .effect = ToolEffect::Document,
             .destructive = Destructive::Yes},

    ToolSpec{.name = "run_start"_L1,
             .summary = "Start the emulator on the open addon."_L1,
             .fields = kRunStartFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "run_stop"_L1,
             .summary = "Tear the run down."_L1,
             .fields = kNoFields,
             .effect = ToolEffect::Session,
             .destructive = Destructive::Yes},
    ToolSpec{.name = "run_status"_L1,
             .summary = "The run's state, its virtual clock, whether anything touched it "
                        "(touchedTheRun), and the last stop if it is sitting in one."_L1,
             .fields = kNoFields},
    ToolSpec{.name = "run_step"_L1,
             .summary = "Advance the run by hand."_L1,
             .fields = kRunStepFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "run_exercise"_L1,
             .summary = "Send every reaction the running graph declares, one frame apart -- "
                        "the only way an addon's whole reaction surface gets touched."_L1,
             .fields = kNoFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "run_eval"_L1,
             .summary = "Run one line of Lua inside the live addon and return what it "
                        "evaluated to."_L1,
             .fields = kRunEvalFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "run_chat"_L1,
             .summary = "Send a line from the client's chat box, as the player would, and "
                        "return what the run said in answer."_L1,
             .fields = kRunChatFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "run_resize"_L1,
             .summary = "Resize the game window, as the player would: the virtual screen "
                        "follows the client's rule and the addon hears "
                        "EVENT_POS_CONVERTER_CHANGED."_L1,
             .fields = kRunResizeFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "run_report"_L1,
             .summary = "The run report: script counts, load errors, handler errors -- the "
                        "same object --emulate --json prints."_L1,
             .fields = kNoFields},
    ToolSpec{.name = "run_profile"_L1,
             .summary = "The last profile, if the run was measured."_L1,
             .fields = kNoFields},
    ToolSpec{
        .name = "run_log"_L1,
        .summary = "Lines the run has written; under a debugger also \"debugger\", what the "
                   "logpoints wrote."_L1,
        .fields = kRunLogFields},

    ToolSpec{.name = "break_add"_L1,
             .summary = "Arm a breakpoint. Returns its index. Whether it can ever fire is "
                        "known once a run has loaded its chunk: break_list says so then."_L1,
             .fields = kBreakAddFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "break_list"_L1,
             .summary = "The armed breakpoints, with hit counts and refusals."_L1,
             .fields = kNoFields},
    ToolSpec{.name = "break_remove"_L1,
             .summary = "Remove a breakpoint. Refused while a run is under way: a stop names "
                        "its breakpoint by index."_L1,
             .fields = kBreakIndexFields,
             .effect = ToolEffect::Session,
             .destructive = Destructive::Yes},
    ToolSpec{.name = "break_set_armed"_L1,
             .summary = "Switch one breakpoint on or off, in a running debugger too."_L1,
             .fields = kBreakArmedFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "debug_wait"_L1,
             .summary = "Wait for the run's next stop and describe it. Answers immediately "
                        "when the run is already stopped."_L1,
             .fields = kDebugWaitFields},
    ToolSpec{.name = "debug_resume"_L1,
             .summary = "Leave the current stop."_L1,
             .fields = kDebugResumeFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "debug_run_to"_L1,
             .summary = "Resume, and stop once at this line. A breakpoint hit on the way "
                        "cancels it."_L1,
             .fields = kDebugRunToFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "debug_stack"_L1,
             .summary = "The stopped call stack: frames innermost first, with locals and "
                        "upvalues."_L1,
             .fields = kDebugFrameFields},
    ToolSpec{.name = "debug_evaluate"_L1,
             .summary = "Evaluate a Lua expression in a stopped frame. This taints the run."_L1,
             .fields = kDebugEvaluateFields,
             .effect = ToolEffect::Session},
    ToolSpec{.name = "debug_expand"_L1,
             .summary = "Open a table a variable pointed at."_L1,
             .fields = kDebugExpandFields,
             .effect = ToolEffect::Session},
};

} // namespace

std::span<const ToolSpec> toolCatalog() {
    return kCatalog;
}

const ToolSpec* findTool(QStringView name) {
    const auto at =
        std::ranges::find_if(kCatalog, [name](const ToolSpec& spec) { return name == spec.name; });
    return at == kCatalog.end() ? nullptr : &*at;
}

QJsonObject inputSchema(const ToolSpec& spec) {
    QJsonObject properties;
    QJsonArray required;
    for (const Field& field : spec.fields) {
        QJsonObject property{{"type"_L1, QString(field.type)},
                             {"description"_L1, QString(field.summary)}};
        if (!field.choices.isEmpty()) {
            QJsonArray choices;
            for (const QString& choice : QString(field.choices).split(QLatin1Char(',')))
                choices.append(choice);
            property.insert("enum"_L1, choices);
        }
        properties.insert(QString(field.name), property);
        if (field.required == Required::Yes)
            required.append(QString(field.name));
    }
    QJsonObject schema{{"type"_L1, "object"_L1},
                       {"properties"_L1, properties},
                       {"additionalProperties"_L1, false}};
    if (!required.isEmpty())
        schema.insert("required"_L1, required);
    return schema;
}

QJsonObject toolDescription(const ToolSpec& spec) {
    // MCP's annotations are hints, not enforcement -- the gates that actually
    // hold are in McpServer (what is registered) and McpService (what the
    // settings allow). These tell an agent what to expect before it calls.
    const QJsonObject annotations{{"readOnlyHint"_L1, spec.effect == ToolEffect::Read},
                                  {"destructiveHint"_L1, spec.destructive == Destructive::Yes},
                                  {"idempotentHint"_L1, spec.effect == ToolEffect::Read}};
    return QJsonObject{{"name"_L1, QString(spec.name)},
                       {"description"_L1, QString(spec.summary)},
                       {"inputSchema"_L1, inputSchema(spec)},
                       {"annotations"_L1, annotations}};
}

} // namespace aoui::mcp
