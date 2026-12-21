---@meta
-- Type stubs for the Allods Addon Studio plugin API, for lua-language-server.
--
-- Hand-written, and kept honest by a test: `plugins` checks that every command
-- in the catalog (src/plugin/command_registry.cpp) is named here, so a command
-- added without its stub fails the build's own gate rather than quietly going
-- undocumented.

---@class AouiPluginSpec
---@field Id string folder name, lowercase [a-z0-9_-]
---@field Version string "1.0.0"; component-wise ordering
---@field Name string? human-readable; defaults to Id
---@field Vendor string?
---@field Category string?
---@field Description string?
---@field DisabledByDefault boolean? off until switched on
---@field Dependencies AouiDependency[]?
---@field hooks table? nested table of hook name -> function
---@field setup fun() called once, after the hooks are connected

---@class AouiDependency
---@field Id string
---@field Version string? minimum
---@field Required boolean? default true

---@class aoui
---@field version string the editor's version
---@field plugin AouiPluginInfo
---@field action AouiAction
---@field problems AouiProblems
---@field document AouiDocument
---@field canvas AouiCanvas
---@field run AouiRun
---@field fs AouiFs
---@field settings AouiSettings
---@field ui AouiUi
---@field macro AouiMacro
---@field async AouiAsync
aoui = {}

---Writes a line into the Output dock, under the Plugins category.
---@param text string
---@param level string? "info" (default), "warning" or "error"
function aoui.log(text, level) end

---@class AouiPluginInfo
---@field id string
---@field name string
---@field version string
---@field dir string the plugin's own folder
---@field dataDir string a folder of its own to write into

---@class AouiAction
local AouiAction = {}

---Adds an item to Tools ▸ Plugins. It is a real menu action, so it also turns
---up in Ctrl+K and can be given a shortcut in Settings ▸ Shortcuts.
---@param id string unique within this plugin
---@param options { title: string, shortcut: string?, checkable: boolean?, checked: boolean?, onTrigger: fun() }
---@return boolean? ok, string? why
function AouiAction.create(id, options) end

---@class AouiProblems
local AouiProblems = {}

---Replaces this plugin's rows in the Problems dock.
---@param rows { severity: string?, category: string?, message: string, target: string?, line: integer? }[]
---@return boolean? ok, string? why
function AouiProblems.set(rows) end

---Drops this plugin's rows.
function AouiProblems.clear() end

-- Commands. Every one of them takes a single table of named arguments and
-- answers `value` or `nil, why` -- a refusal is an answer, not an error.

---@class AouiDocument
local AouiDocument = {}

---What is open: `open`, `form`, `location`.
---@return table? info, string? why
function AouiDocument.info() end

---The widget tree, as the object tree shows it.
---@param args { root: string?, depth: integer? }?
---@return table? tree, string? why
function AouiDocument.tree(args) end

---One widget's properties, as the inspector shows them.
---@param args { widget: string }
---@return table? properties, string? why
function AouiDocument.properties(args) end

---Adds a widget under another one. Needs the "may change the addon" grant.
---@param args { parent: string, tag: string, name: string? }
---@return string? name, string? why
function AouiDocument.addWidget(args) end

---Deletes a widget and its children. Needs the grant.
---@param args { widget: string }
---@return boolean? ok, string? why
function AouiDocument.deleteWidget(args) end

---Renames a widget, its references in scripts included. Needs the grant.
---@param args { widget: string, name: string }
---@return table? outcome, string? why
function AouiDocument.renameWidget(args) end

---Sets one property of one widget. Needs the grant.
---@param args { widget: string, property: string, value: string|number|boolean }
---@return boolean? ok, string? why
function AouiDocument.setProperty(args) end

---Saves the open addon. Needs the grant.
---@return integer? writeErrors, string? why
function AouiDocument.save() end

---@class AouiCanvas
local AouiCanvas = {}

---Selects a widget in the tree and on the canvas.
---@param args { widget: string }
---@return boolean? ok, string? why
function AouiCanvas.select(args) end

---Clears the selection.
---@return boolean? ok, string? why
function AouiCanvas.selectNone() end

---The selected widgets, primary first.
---@return string[]? names, string? why
function AouiCanvas.selection() end

---@class AouiRun
local AouiRun = {}

---Starts the emulator on the open addon. Answers at once: how it went arrives
---through the `emulator.stateChanged` hook.
---@param args { fixture: string? }?
---@return boolean? ok, string? why
function AouiRun.start(args) end

---Stops the run.
---@return boolean? ok, string? why
function AouiRun.stop() end

---Advances the run by one frame.
---@return boolean? ok, string? why
function AouiRun.stepFrame() end

---Whether a run is going, and where its clock is.
---@return table? status, string? why
function AouiRun.status() end

---Evaluates one line inside the running addon.
---@param args { lua: string }
---@return boolean? ok, string? why
function AouiRun.eval(args) end

---The last lines the run wrote.
---@param args { limit: integer? }?
---@return string[]? lines, string? why
function AouiRun.log(args) end

---@class AouiFs
local AouiFs = {}

---Reads a text file, in whatever encoding it is (cp1251 scripts included).
---Confined to the plugin's own folder, its data folder and the open addon;
---anything else needs the "may reach other files" grant.
---@param path string absolute, or relative to the plugin's folder
---@return string? text, string? why
function AouiFs.read(path) end

---@param path string
---@param text string
---@return boolean? ok, string? why
function AouiFs.write(path, text) end

---@param dir string
---@return string[]? entries, string? why
function AouiFs.list(dir) end

---@param path string
---@return boolean exists
function AouiFs.exists(path) end

---@class AouiSettings
local AouiSettings = {}

---This plugin's own settings, kept under its own key.
---@param key string one name, without "/"
---@param fallback any?
---@return any value
function AouiSettings.get(key, fallback) end

---@param key string
---@param value any
---@return boolean? ok, string? why
function AouiSettings.set(key, value) end

---@class AouiUi
local AouiUi = {}

---Builds a panel of this plugin's own and docks it.
---
---A node is a table whose first array entry is the widget name, whose remaining
---array entries are its children, and whose named keys are its properties.
---The widgets are Column, Row, Label, Button, CheckBox, LineEdit, ComboBox,
---Table and Stretch -- an unknown one is refused with the path to it.
---@param id string unique within this plugin
---@param spec { title: string?, layout: table }
---@return boolean? ok, string? why
function AouiUi.dock(id, spec) end

---Changes one element's properties.
---@param dockId string
---@param elementId string
---@param props table
---@return boolean? ok, string? why
function AouiUi.set(dockId, elementId, props) end

---What an element currently holds.
---@param dockId string
---@param elementId string
---@return any value
function AouiUi.get(dockId, elementId) end

---@param dockId string
function AouiUi.show(dockId) end

---@param dockId string
function AouiUi.hide(dockId) end

---Says something in the info bar, without a question attached.
---@param text string
function AouiUi.tell(text) end

---@class AouiMacro
local AouiMacro = {}

---Starts recording the commands that change something.
---@param name string?
---@return boolean? ok, string? why
function AouiMacro.record(name) end

---Stops, and answers the macro that was recorded.
---@return table? macro, string? why
function AouiMacro.stop() end

---Replays a macro -- one that `stop` or `open` answered with.
---@param macro table
---@return boolean? ok, string? why
function AouiMacro.play(macro) end

---The macro files the editor keeps.
---@return string[]? names, string? why
function AouiMacro.list() end

---Reads one of them.
---@param name string a file name, without a path
---@return table? macro, string? why
function AouiMacro.open(name) end

---@class AouiAsync
---@field sync fun(f: fun()): fun() start a coroutine that may wait
---@field wait fun(thunk: fun(cb: fun())): any wait for a callback-shaped call
---@field wait_all fun(thunks: table): table wait for several
---@field wrap fun(f: fun()): fun() turn a callback-shaped call into a thunk factory
