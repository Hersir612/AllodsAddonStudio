# Allods Addon Studio — User Guide

*Language: [Русский](USER_GUIDE.md) · **English***

Allods Addon Studio is a desktop editor and live previewer for **Allods Online** user-interface
addons. An addon's UI is a tree of *widgets* stored in XDB files (`AddonDesc.(UIAddon).xdb`,
`*.(WidgetForm).xdb`, layers, textures, …); the program opens that tree, shows it three ways
at once — as an object tree, a property sheet and a rendered canvas — and lets you edit it.

It is a native rewrite of the original C#/WinForms/MonoGame editor
[AOUIEditor](https://github.com/Ootsutsuki22/AOUIEditor) onto the Qt 6 / C++26 stack. Where it
differs, it is generally a *superset*: undo/redo, Save-As, on-canvas editing (with snapping
and multi-select), widget copy/paste, a validator, texture/sound import & export, full text
and fonts, and so on.

Menu names below are given for the English UI; the language switches under
**View ▸ Language** (System / English / Русский).

---

## 1. Getting started

The [releases page](https://github.com/Hersir612/AllodsAddonStudio/releases)
offers an installer and a portable ZIP for Windows and a tar.gz archive for Linux.
Run `aas.exe` on Windows or `./aas` on Linux. The previous command `aouieditor` still works.
The first launch imports your old profile and keeps any values already set in the new one.

On Windows, choose **Help ▸ Check for updates…**. If the primary server is unavailable,
the editor checks GitHub Releases. It verifies the Ed25519 signature and version of the
`.aouiupd` package before installation. If either check fails, installation stops.
To verify the signature manually, use your existing installation to run
`aas.exe --verify-update AllodsAddonStudio-0.51.0-windows-x64.aouiupd`.
Use `aouieditor.exe` in version 0.48.0. This signature covers only the update package.
The release notes list SHA-256 checksums for all five files.

To build from source, install the dependencies listed in the [Developer Guide](DEVELOPER_GUIDE.en.md)
and run the following commands.

```sh
git clone --recursive https://github.com/Hersir612/AllodsAddonStudio.git
cd AllodsAddonStudio
CXX=g++ cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/aas
```

Until an addon is open the Editor tab shows a **start page**: "Open Addon…", "New Addon…",
the recent addons and five lines on what is where:

![The start page: no addon open yet](images/start-page.png)

With an addon open the window is three columns, two toolbars on top and a menu bar:

![The editor with a real addon loaded (UniverseMeter)](images/editor-overview.png)

The screenshot shows the **UniverseMeter** addon loaded: the **tree** with its filter field in
a column of its own on the left, the **canvas** in the middle, the **inspector** on the right,
the Output / Problems / Emulator / Sounds tabs under the canvas, the main and placement
toolbars on top, and the version in the status bar. The dock layout and window geometry
**persist across sessions**.

**What to click, in short.** A click on a widget in the tree or on the canvas selects it
everywhere at once; a **right click** in either place opens a menu of everything that can be
done with it (add, rename, copy, delete, order, sound). The selected widget's fields are in
Properties on the right; double-click a value to change it. When an action does nothing, the
reason flashes over the window and stays in the status bar ("select a widget first") instead
of only scrolling past in Output. `Ctrl+K` finds any widget, file or command by name.

---

## 2. The UI at a glance

There are 21 built-in panels. The main panels open at startup. The remaining panels
are closed and come forward by themselves with the action that fills them (a comparison, a
search, F1…), or through **View ▸ Panels**, which lists them all.

| Where | Dock | At start | Purpose |
|-------|------|----------|---------|
| **left** | *Tree* (Alt+1) | open, **cannot be closed** | Widget hierarchy of the open addon + a filter field (Ctrl+F). Alone in its column. |
| **centre** | *Editor* (Alt+2) | open | The canvas: a live GPU preview of the layout; the start page with no addon. |
| | *Texture* | tab | The selected object's decoded texture; "Open…" any descriptor from disk + "Save as PNG…". |
| | *Scripts* (Alt+4) | tab | The addon's Lua files: highlighting, API completion, widget-name checking. |
| **right** | *Properties* (Alt+3) | open | Every field of the selected object, editable. |
| | *Prototypes* | tab | The palette of ready-made widget templates. |
| | *Reference* | closed | A second addon to look at and copy widgets from. |
| | *Game Paks* (Alt+9) | closed | The client's own resources: the game's `.pak` archives. |
| **bottom** | *Output* (Alt+7) | open | Load/save results and errors: timestamps, errors red, warnings orange. |
| | *Problems* (Alt+6) | tab | The validator's findings: filters, double-click navigation, F6/Shift+F6. |
| | *Emulator* (Alt+5) | tab | Running the addon's scripts, the debugger, the profile, the console. |
| | *Sounds* | tab | The addon's sounds: the list, "Add Sounds…", listen, assign to the selected widget. |
| | *Text* | closed | Localized strings and format files of the selection. |
| | *Diff* | closed | Differences against another addon. |
| | *Locales* | closed | The matrix of translations per locale. |
| | *History* | closed | The undo stack: a click goes back to any step. |
| | *Usages* | closed | Where the selected object's name occurs. |
| | *Search* (Alt+8) | closed | Any text across every file of the addon (Ctrl+Shift+F) + replace over the checked lines. |
| | *Corpus* | closed | A run of a whole set of addons at once. |
| | *Dependencies* | closed | Create and validate Forge manifests and manage addon dependencies. |
| | *API Help* | closed | The official Allods docs for the selected field/function (F1). |
| **top** | main toolbar | | New/Open/Save, Undo/Redo, Add Widget, resolution, X-Ray, Isolate. |
| | placement toolbar | | Quick Align / Sizing / Pos / Size / High for the selected widget. |

**The Tree is always on screen.** Everything else is read against it -- what is selected, what
the inspector shows, what the canvas outlines -- so its tab has no ×, `Alt+1` only ever
brings it forward (the same key hides the other panels), and neither a stored layout nor a
change of perspective leaves it closed. It can still be moved: drag its title wherever suits.

Docks use the Advanced Docking System: drag a dock's title to move it, float it or re-tab it;
close with the **×**. **Every** tab carries one (the Tree excepted), not just the active tab,
and the × in an area's corner closes the **current** tab rather than the whole area. On Linux
a floated panel gets a title bar the editor draws itself rather than one asked of the window
manager -- several window managers drew such a window with no title bar at all, leaving
nothing to close it with. Re-show/hide any dock via **View ▸ Panels**.

**Coming from a version before 0.33?** Your stored layout stays yours: the editor opens it as
it was and asks once whether to apply the new standard one ("Apply the new layout" / "Keep
mine"). **View ▸ Reset window layout** does the same later. Whichever you answer, the Tree
stops being closable.

### Options (Ctrl+,)

**Tools ▸ Options…** — a searchable settings dialog (the left field filters pages by title
and keywords): **General** (language, theme, auto-reload — silent when nothing is unsaved —
whether Output pops up on an error, reset warnings, the `lua-language-server` path, inlay
hints, graphics backend), **Keyboard**
(rebind any menu action, conflicts turn red), **Editor** (what the script view shows:
current-line highlight, changed-line bars, visible whitespace, camel-case navigation, the
right margin, font size, the TODO scanner's words), **External Tools** (your own commands with
`%{addonDir}`, `%{addonDesc}`, `%{selectedFile}` variables — they appear under
**Tools ▸ External Tools** and pipe their output into the log).

**Themes** (View ▸ Theme) are data files: built-in System/Dark/Nord plus your own `*.ini`
in `<config>/themes/` (a `[Palette]` section of QPalette roles). Applied live; the script
editor's syntax theme follows automatically. **System** hands the look back to the platform
entirely, so a light/dark switch made in the system is picked up while the editor runs; a
palette theme tells the platform whether it is dark or light (by its window colour), and the
title bar and native dialogs match it wherever the platform can do that. With "reduce
motion" on in the system, the canvas's pop-up captions (the zoom, "style pasted") disappear
without fading.

**Long paths on Windows.** The editor declares itself aware of paths longer than 260
characters; for that to take effect Windows 10/11 itself has to have long paths enabled (the
"Enable Win32 long paths" policy, or `LongPathsEnabled=1` in the registry).

### The locator (Ctrl+K)

Jump to anything: **Ctrl+K** opens a search line centered over the window. With no prefix
it searches the open addon's **widgets** (Enter selects in the tree) and **files**; the
`f ` prefix scopes to files, `> ` turns the locator into a **command palette** over every
menu item and the settings pages (recently used ones float first), `? ` searches the
**Allods API reference**, `l 42` jumps to a line of the current script, `@ ` lists the
**current script's symbols** (the language server's outline), and `s ` finds **function
definitions across every addon script** (an own scan — works serverless too), and `p ` finds
**files in the game paks** (365 000 entries: the search runs inside the index rather than
through the generic matcher, and a hit in the file name ranks above one in a folder; Enter
reveals the entry in the Game Paks dock). With no index built yet, `p` offers to open that
dock — it will not read 711 archives on a keystroke. An empty query lists the available
prefixes. Matching is fuzzy: `gac` finds
`GetActionController` and `get_action_controller`; the matched letters are highlighted.
Tab completes the query with the selected row, Esc returns focus to where it was.

### Menu reference

| Menu | Item | Shortcut | Action |
|------|------|----------|--------|
| **File** | New Addon… | Ctrl+N | Create a new addon (dialog). |
| | Generate AddonDesc… | | Rebuild `AddonDesc.(UIAddon).xdb` from the folder contents. |
| | Open Addon… | Ctrl+O | An `AddonDesc.(UIAddon).xdb` **or an addon archive** (`.zip`/`.rar`/`.7z`/`.pak`): the archive extracts into a temp folder **named after the archive** (an archive that wraps the addon's own folder keeps that folder's name) -- the folder's name is the addon's system name `"UserAddon/<folder>"` (see "The addon's system name" in §10); keep edits with Save As. `.pak` is the game's own format for a packed addon; a client resource pak is not unpacked by this command but sent to the Game Paks dock instead. |
| | Open Recent ▸ … | | The last 10 opened addons. |
| | Save | Ctrl+S | Save the form and the open script. A star in the window title indicates unsaved changes. Choose a permanent folder when saving an addon from an archive. |
| | Save As… | Ctrl+Shift+S | Write a self-contained copy into a new folder. |
| | Exit | Ctrl+Q | Quit. |
| **Edit** | Undo / Redo | Ctrl+Z / Ctrl+Y (Linux: Ctrl+Shift+Z) | Undo/redo any edit — including adding, pasting, duplicating and **deleting** widgets. |
| | Add Widget… | Ctrl+Enter | Quick-add a child widget (full type catalog); files are written on Ctrl+S. |
| | Create Widget File… | Ctrl+Shift+N | Create a real widget `.xdb` (dialog with the template catalog). |
| | Import Texture from Image… | | JPEG/PNG/PSD → the full chain: `.bin` + `(UITexture)` + `(UISingleTexture)` + a Simple/Tiled layer. |
| | Add Sounds to the Addon… | | WAV/MP3/OGG/FLAC → into the addon's sound bank and into AddonDesc in one step (the same as "Add Sounds…" on the Sounds panel). |
| | Delete Widget | Del | Remove the selected widget from its parent. |
| | Copy Widget | Ctrl+C | Copy the selected widget (with its subtree). |
| | Paste Widget | Ctrl+V | Paste the copy into the selected widget. |
| | Duplicate Widget | Ctrl+D | A copy next to the original (same parent). |
| | Find | Ctrl+F | The script editor's find bar when the focus is there; the tree filter otherwise. |
| | Find Usages | Ctrl+Shift+U | Every mention of the selected object's name → the Usages dock. |
| | Find in Files… | Ctrl+Shift+F | Search any text across the addon's files → the Search dock. |
| | Locator… | Ctrl+K | Fuzzy search: widgets, files, `>` commands, `?` API. |
| **View** | Panels ▸ … | | Show/hide any dock. |
| | Fit All / Fit Selection | Ctrl+Alt+0 / Ctrl+Alt+I | Camera: fit the content or the selected widgets. |
| | Zoom In / Out / Actual Size | Ctrl++ / Ctrl+− / Ctrl+0 | Zoom by a step and back to 100 %; the percentage flashes over the canvas. |
| | Navigator | Ctrl+Alt+N | A floating map of the form with the viewport rectangle and a zoom slider. |
| | Selection Sync ▸ … | | Both ways / tree follows the canvas / canvas follows the tree. |
| | Checkerboard Background | | A two-tone backdrop instead of the blue — checks translucent textures. |
| | Widget Outlines | | A thin rectangle round every widget while editing, so an empty panel or a text with nothing in it can still be seen. The game draws none, so a run and `--screenshot` never show them. |
| | Theme ▸ … | | System / Dark / Nord + user `*.ini` files. |
| | Hide Empty Properties | | Hide unset/default fields in the inspector. |
| | X-Ray | | Make all layers translucent. |
| | Isolate Selection | | Draw only the selected widget's subtree. |
| | Resolution ▸ … | | Pin the virtual canvas size (or *Auto*). |
| | Button State ▸ … | | Preview buttons as Normal/Highlighted/Pushed/… |
| | Language ▸ … | | System / English / Русский (restart required). |
| | Graphics backend ▸ … | | Auto / OpenGL / Direct3D 11 / Direct3D 12 / Vulkan (restart required). After an abnormal exit the editor switches itself to OpenGL. |
| | Reset window layout | | Return docks and toolbars to the default arrangement. |
| **Tools** | Validate Addon | Ctrl+Shift+V | Offline addon validation (see §9). |
| | Next / Previous Problem | F6 / Shift+F6 | Cycle the validator's findings. |
| | Document Statistics… | | What the form is made of: classes, depth, duplicate names (see §9). |
| | External Tools ▸ … | | Your commands from Options (variables like `%{addonDir}`). |
| | Options… | Ctrl+, | The searchable settings dialog. |
| **Emulator** | Run Addon | F5 | Run the addon's scripts inside the editor (see §10). |
| | Stop | Shift+F5 | End the run; the canvas returns to the document. |
| | Pause | Ctrl+F6 | The virtual clock stops. |
| | Step Frame / Step Second | F10 / Shift+F10 | Step virtual time by hand. |
| | Game Window ▸ … | | The size of the game window a run starts in: Auto, presets, Other…. |
| | Toggle Breakpoint | F9 | A breakpoint on the cursor's line in the script editor (see §10, the debugger). |
| | Continue | F8 | Let a stopped run go on to the next breakpoint. |
| | Step Into / Step Over / Step Out | F11 / Ctrl+F10 / Shift+F11 | The debugger's steps at a stop. |
| | Run to Cursor Line | Ctrl+Shift+F8 | A one-off stop on the cursor's line. |
| | Step Out of Selected Frame | Ctrl+Shift+F11 | Run until the frame selected in the stack returns. |
| | Common Scripts Folder… | | Emulator settings (client common scripts, world fixture). |
| **Help** | About Allods Addon Studio… | | Version and credits. |
| | Check for updates… | | Manual release check (Windows builds also auto-update). |

---

### Background operations and cancellation

When you open an addon, prepare client resources for F5, search, validate, save,
import or export, a card appears in the lower right corner. Short tasks may finish
before the card appears. The card shows the count and percentage when the total
is known. An animated bar indicates work in progress while the editor counts files.

You can browse the object tree and properties, pan and zoom the canvas. The editor
restricts edits while writing or switching projects. Press **×** to cancel the task
shown on the card. The current file may take a moment to finish. Canceling an open
request leaves the previous project available.

Allow extra disk space for temporary files. The editor stages a batch near the
destination and retains the originals until all replacements succeed. Cancellation
or failure during replacement restores the originals and removes new files. If
permissions or file locks prevent recovery, the card lists the backup directories.
Once the batch has committed, cancellation is no longer available.

## 3. Opening, creating and saving addons

### Open

**File ▸ Open Addon…** and pick the addon's `AddonDesc.(UIAddon).xdb` (or use
**File ▸ Open Recent**). The editor follows every `href` and loads the whole graph of widgets,
layers, textures, text and scripts. The result is printed to the Output log, and the window
title takes the addon's name.

> **"Value not understood".** When a field in a file carries text that is not a value of
> that field (`<Priority>high</Priority>`, a misspelt enum name, `1` or `yes` where
> `true`/`false` is expected, an integer the field cannot hold), the field takes its default
> (an empty element such as `<AutoStart />` reads as `false`, as it always did)
> and a warning naming the file, the field and the text goes to the log and to the Issues
> panel. It is said because the save that rewrites this file (the first one after any edit
> of its object) would write the default over what the file had. An
> XML parse error now names the line and the column: `file:line:column: reason`.

> Real addons are authored on Windows, and hrefs often differ from the on-disk file in
> **case** (`warrior.(UITexture).xdb` vs `Warrior.(UITexture).xdb`) — in any path component —
> or use **backslashes** (`textures\Box.xdb`). The editor resolves both automatically, so an
> addon loads on Linux exactly the way the game would load it. A genuinely missing reference
> is still reported (see [Diagnostics](#8-diagnostics-and-the-output-log)).

### Game resources ("/Mods/…")

An addon's widgets often reference files belonging to **the game itself**, and those
references start with a slash:
`/Mods/SampleCommon/Elements/Corks/EmptyScalingLayer.(WidgetLayerSimpleTexture).xdb`. The
client resolves them against its own data folder; the editor has none, so the folder is a
setting: **Tools ▸ Options ▸ Game data**.

Either layout works -- an installed game's data folder (the one holding `Mods/`), or the
official sample package, which IS the content of that `Mods` folder. Left empty, the editor
looks for one itself, walking up from the addon to a folder named `Mods` or to one holding a
`SampleCommon`. The emulator takes the client's shared scripts from the same root, so there is
one place to configure rather than two that can disagree.

What it buys: a widget built on a stock prototype or layer finally **draws** -- ModernUI's
minimap zoom buttons stop being empty outlines. Game resources are read-only: the tree greys
them, the inspector does not edit them, structural commands (delete, rename, duplicate) refuse
them, and an addon's export never packs them. Saving writes the reference back under the name
the game knows it by.

Without a root nothing breaks: the reference stays unresolved and the Output log says so once
per reference -- which it never used to.

### Create

**File ▸ New Addon…** opens a dialog with the addon name, the parent folder (on Windows the
game's `data\Mods\Addons` is prefilled from the registry) and an *add an empty form* option.
It writes `AddonDesc.(UIAddon).xdb`, optionally `MainForm.(WidgetForm).xdb`, and a starter
`Scripts/ScriptMain.lua`. It refuses to overwrite an existing non-empty addon folder.

### Save / Save As

- **Save** writes back to their places the objects that changed since they were loaded (or
  last saved); a failed write is logged as an error. The log says how many files were written
  and how many were left as they are — which is what your version control will show.
  - **An untouched file stays byte for byte its author's**: its indentation, its comments and
    the tags the editor has no field for. An edit you took back is not a change. Every save
    used to rewrite every file of the addon.
  - **In a changed file only what you changed is changed.** The editor takes the text of the
    file as its author wrote it and makes the changes in it: a value is replaced where it
    stands, a new field goes next to its neighbours in the file's own indentation and line
    breaks, a cleared field leaves with its line. Comments (commented-out fields included),
    tags the editor has no field for, the order of the fields, blank lines and the spelling
    of untouched values stay. Editing one property is one line in your version control. The
    save log says in how many of the written files the changes were made in the author's
    text.
  - **What cannot be kept.** A comment inside a removed list item goes with the item. A file
    the editor cannot make the changes in for certain is written whole in the editor's
    spelling, as before, and the log names each such file and the reason in a "Written
    whole…" warning: a file that is not UTF-8, a file with a `<!DOCTYPE>` declaration, a file
    whose markup had to be repaired to be read, and a file that would not read back as the
    object in the editor after the change (the editor reads the result back and compares
    before it writes). A list whose file holds empty `<Item>`s, and a list of more than a
    thousand items changed at both ends at once, is rewritten whole as a list — the rest of
    the file stays its author's, and the log names the file in a warning of its own. Of
    several identical items of a list, the last one is taken for the removed one.
  - **A copy of a widget is a copy of its file.** Duplicate and a paste from the clipboard
    make the new file from the text of the original, comments included; a paste takes the
    text the file had when it was copied. **Generate AddonDesc** changes the descriptor that
    is there instead of building it anew: the script list, the resource groups and the
    dialog's fields change, everything else in the file stays.
  - **A file is written whole or not at all.** The new content goes to a temporary file next
    to it and is renamed over the old one, so a write that could not finish (no space left,
    the editor killed) leaves the file that was there. The price of the rename: a hard link
    to the old file is cut, and the new file belongs to whoever saved it.
  - **A file that would have to be written differently from what the editor holds is not
    written at all.** XML has no spelling for control characters (other than tab and line
    breaks); a string carrying one — pasted, or handed in by a plugin — used to be saved
    shortened and read back as a different document. Now the file on disk stays as it was,
    the log names the reason, and the rest of the addon is saved. Remove the character and
    save again.
  - **After a failed save the editor does not re-read the addon from disk.** Importing from
    the reference, renaming a widget, creating a widget file and extracting a prototype all
    save the addon and reload it at once; if the save did not go through, the operation stops
    and the edit stays in the editor — fix what the log names and save. An export is cancelled
    as well: it would pack a stale disk state.
  - **A widget file that could not be written leaves no template behind.** Creating a widget
    file from a template first copies the template's files into the addon and then writes the
    widget itself; if that second write fails, the editor removes what it copied for it (and
    the text format file, if it made one) — but only the files that were not there before: a
    template already in the addon for another widget stays where it is.
- **Save As…** writes a *self-contained copy* to a chosen folder: the whole addon tree is
  copied, then the XDBs of the changed objects are written over the copy. Untouched files
  arrive in the copy as they were; widgets made in the editor and not yet saved are written
  into the copy, not into the source addon. If some files could not be written into the copy,
  the editor stays on the source addon with your changes, and the log names the files the
  copy lacks and the reason.

### What is not saved: the draft, the session and the closing question

**Ctrl+S** saves edits to the form and the current script together. **Save** in the Scripts
panel writes only the current script. The title still shows a star if the form has unsaved
changes. The emulator reads scripts from disk, so starting a run or replaying a journal
prompts you to save an edited Lua script first.

**Opening an archive.** The title identifies the temporary copy. On the first save, choose
a permanent folder for the entire project. The editor switches to that copy and leaves the
archive intact. Canceling the folder selection keeps the temporary copy and your edits open.

**Autosave** (a box and an interval on **Tools ▸ Options ▸ General**, on by default, every 5
minutes) writes a draft of the unsaved work **outside the addon** -- into its own data
folder, where neither the export nor the file watch can see it. The next time the addon is
opened, if the editor went away with something unsaved, a strip at the top offers it back.

There are two kinds of draft, and they come back differently:

- the **script draft** is text, and text is handed back *through the editor's buffer*: no
  file is touched, the document is marked modified, and the decision (save or discard) stays
  where it was when the editor died;
- the **graph draft** is a tree of XDB files, and there is no buffer to put it in: the editor
  edits objects, and objects are their files. Restoring it therefore **writes**; the current
  state goes into a backup first, and the strip immediately offers **Undo the restore**.
  A draft is what a save would have left: the changed files in it carry their author's text
  with the changes made in it, the untouched ones are there as they are on disk. So a
  restore writes only the files you were editing; the rest are not touched at all.

A draft goes away on a save and on a deliberate close: it exists for the save that never
happened. A draft older than the addon's own files (so the addon has been saved since) is
dropped silently rather than offered. A draft that could not be written whole (no room
left, the data folder out of reach) is not offered either: a warning in the log says so, and
the draft before it has been taken apart by then.

**A refused script write loses nothing.** A script can fail to write: a character with no
Windows-1251 byte (an arrow, an emoji) was typed into a cp1251 file, or the disk would not take
the file. The window then does not close, the switch to another script does not happen, the
buffer keeps its edit, and the line above the editor says why (for a character: switch the
encoding to UTF-8 or remove it). Such an edit is let go only on purpose -- by answering
"Discard".

**The addon's session.** What comes back with an addon is no longer just the guides, the tree
flags, the breakpoints and the watches, but also which script you were on and the line the
caret stood at. **Reopen the last addon on start** (same page) opens the newest recent entry
that is still there. Dead entries in **File ▸ Open Recent** are greyed, with a **Remove
Missing** beside them.

**When closing or switching addons**, the editor lists all unsaved changes.
For a regular folder, **Save Checked** writes the selected items. Unchecked changes are
discarded when the switch succeeds. **Cancel** keeps the document open. In a temporary
copy **Save As…** writes the entire project. **Diff** compares the script buffer to the
file on disk. The form row shows the number of undo steps to the saved state if it is
still in the history.

### Forge dependencies

Open an addon and select **View → Dependencies**. For a project without
`forge.json`, choose **Create forge.json**, then **Preview** and **Apply**.
Select **Add**, enter `Alfa-ao/DnDManager` and tag `v1.5.0`, then preview again.
Save your edits and stop the emulator before applying.

**Check** compares local files, Lua order in AddonDesc and the revisions in
`Packages/packages.json`. Double-click a library to open the repository.
Leave the project field blank for **Update** to check all direct dependencies.
Preview the proposed changes to compare revisions. Check, opening a project
and F5 work without downloading libraries.

```sh
aas --deps init MyAddon
aas --deps add MyAddon Alfa-ao/DnDManager --tag v1.5.0 --dry-run
aas --deps add MyAddon Alfa-ao/DnDManager --tag v1.5.0
aas --deps check MyAddon --json
aas --deps install MyAddon
aas --deps update MyAddon --dry-run
aas --deps remove MyAddon Alfa-ao/DnDManager
aas --deps rollback MyAddon
aas --deps restore MyAddon --offline
```

A short project name selects public GitHub. For GitLab use a project URL such as
`https://gitlab.timurlyashev.su/ltr/oUF-Allods` with `--tag v1.1.1`.
The selected revision must include a `Library` forge.json.
Manual installation remains available. Avoid loading duplicate copies of Ace or oUF.

Commit both JSON files and AddonDesc. Install uses pinned commits. Offline restore
requires the local archive cache, configurable via `AAS_DEPS_CACHE`. A dry run may
populate this cache without writing to the addon. If a tag moves, compare SHAs
before repeating the command with `--accept-retag`. Move locally edited files
aside before replacing them. For legacy locks, install the original revision
first to verify file contents. Keep the last-operation backup
`.aas/forge-undo.json` out of version control.

The CLI also accepts `--source gitlab.timurlyashev.su` with a short project
name. To install oUF `v1.1.1` and its dependency LibAce `v2.2.3`,
run the following command and repeat without `--dry-run` after reviewing the plan.

```sh
aas --deps add MyAddon ltr/oUF-Allods --source gitlab.timurlyashev.su --tag v1.1.1 --dry-run
```

`--check-release` checks the dependencies declared by an addon. Add new local
scripts to `forge.json` before installing packages. A larger numeric priority
loads first. Scripts with equal priority keep their declaration order within
each package. The editor preserves the spelling of unchanged parts of UTF-8
descriptors when it can verify the result. Changes to a UTF-16 or Windows-1251
descriptor convert the file to UTF-8.

### Generate AddonDesc

**File ▸ Generate AddonDesc…** rebuilds the descriptor from reality: it finds the form, every
`.lua` (keeping a hand-tuned load order or re-sorting), the resource groups
(texts/textures/widgets/sounds) and the `userAddonInfo` block (author/version/apiVersion).
Resource files themselves are never rewritten — only the AddonDesc.

### File encodings (preserved from the original)

| File | Encoding |
|------|----------|
| `.xdb` | UTF-8, no BOM |
| `.txt` | UTF-16 LE (BOM; BE files are written back as BE) |
| `.lua` | ANSI / Windows-1251 |

---

## 4. The object tree

The tree is the addon's widget hierarchy. Selecting a node selects the object everywhere: its
fields appear in the inspector, its bounds highlight on the canvas, the placement toolbar
fills in, the Texture and Text docks show its resources, and the Sounds panel says which
sounds it plays. The tree has the left column to itself.

**A right click on a row** opens the widget's menu -- the same actions as the Edit menu, with
the same keys: *Add Widget…*, *Rename…*, *Delete*, *Copy / Paste / Duplicate*, *Copy / Paste
Properties*, *Order ▸*, *Enter Widget*, *Find Usages* and *Sound ▸* (assign a sound on press,
on hover, on show or on hide). A right click on a widget **on the canvas** opens the same
menu; over empty space "Add Widget…" and "Paste" remain. There is no menu during a run -- a
run's graph is read-only.

**Filter (Ctrl+F).** The field above the tree filters nodes by name and type: non-matches are
hidden, ancestors of matches stay visible and expand. The filter survives addon reloads.
While it hides anything, a strip under the field says how many rows are hidden, and its *show
all* link clears both filters. A widget picked by a click on the canvas is shown in the tree
even if a filter was hiding it.

**Class filter.** The **Classes** button beside the search field opens a menu of every class
present in *this* document; unchecking one drops that class's rows. On a form that is
three-quarters layers, masks and textures, this is the only way to see the widget skeleton at
all. The button says when the filter is on ("Classes (3 off)", in bold) — a filter you cannot
see is easily mistaken for a broken tree. The hidden set is remembered **per addon** and
survives a reload; *Show all classes* clears it.

Both filters work together: a row stays when it or any descendant matches — a tree that
dropped the parents would drop the matches with them.

**Sync with the canvas.** By default the tree and the canvas follow each other: selecting in
the tree selects on the canvas, clicking on the canvas selects in the tree. **View ▸ Selection
Sync** makes it one-way instead: *tree follows the canvas* (a canvas click selects in the
tree, but walking the tree leaves the canvas where it is) or *canvas follows the tree*. It is
for walking one of the two without dragging the other along — reading down a long tree while
the canvas stays on the widget being worked on. The choice is remembered between runs.

When something outside the editor changes the open addon's files (a texture tool, git), a
**non-modal strip** appears on top — Reload / Not now / Don't show again — so an external
edit never blocks your work with a dialog.

Items are styled by role (as in the original):

| Cue | Meaning |
|-----|---------|
| **Colored letter icon** | The object type's category (form, panel, button, text, layer, texture, scrollbar, CSS, …). |
| **Bold** | The widget *is* a prototype or *inherits from* one. |
| **Green text** | The widget is inherited from a prototype's children. |
| *Italic + [brackets]* | An *indirect* child — a widget reachable through a property (a scrollbar's button, a container's border, a layer reference) rather than the `Children` list. |
| Plain, no brackets | A direct child (a `Children` entry). |

Layers, masks and other non-widget references are listed too (as bracketed leaves) — click
them to inspect.

**Eye and padlock.** Every direct widget row carries two icon columns: the **eye** hides
the widget's subtree on the canvas (editor-only — the addon itself is untouched), the
**padlock** keeps it visible but impenetrable to the canvas: clicks, the marquee and drags
pass through it to whatever lies beneath. The padlock also blocks resize handles and
arrow-key movement on the canvas. Both flags cascade to descendants, persist per
addon and toggle back with another click.

---

## 5. The property inspector

The inspector lists every field of the selected object. A header row names the object (e.g.
*UniverseMeter — UIAddon*). Double-click a value to edit. The editor adapts to the field:

| Field type | Editor |
|------------|--------|
| Text / number | A line edit. |
| Enum / bool | A dropdown of the valid values. |
| Reference (`Ref<T>`) | A dropdown of compatible objects already in the addon + a **…** browse button to pick and load a new `.xdb`. |
| File href (script/text/texture) | A line edit with a **…** *Browse* button; the choice is stored relative to the object. |
| Color (`0xaarrggbb`) | A swatch preview + hex field + a **…** button opening the system color picker (with alpha); the **Color A / R / G / B** bytes are also editable individually, kept in sync. |
| List (vector) | See below. |

**Editing lists.** Right-click a list property (or one of its elements) for a context menu:
*Add Item*, *Add from File…* (for reference/script lists), *Remove Item*, *Move Up*,
*Move Down*. All list operations are **undoable**, same as ordinary edits.

**Prototype inheritance.** On a prototype-based widget, fields not set locally show the value
the prototype chain resolves to — greyed italic, with an "Inherited from the prototype"
tooltip. A locally-set field can be returned to the prototype via right-click —
*Reset (inherit from prototype / default)*.

**Hide Empty Properties** (View menu) collapses the inspector to only the fields that are
actually set — handy on large objects; rows showing inherited values stay visible.

**Built-in API help.** The official Allods documentation (ModdingDocuments) ships inside
the editor: hovering an inspector row shows the field's doc — type, meaning, default value,
allowed constants (in Russian, as the official docs are). **F1** (or right-click ▸
*Documentation*) opens the type's full page in the **API Help** dock, scrolled to the
field; links inside a page are clickable and lead to function/type cards.

![The API Help dock with the GetChildChecked card](images/api-help.png)

**Several widgets at once.** When the canvas has more than one widget selected (Ctrl+click or
a marquee), the inspector edits them together:

- the header stops naming one widget and says "N widgets selected";
- only the properties **all** of them have are listed (a button has `Variants` and a panel
  does not, so over both that row is absent);
- a row they disagree about shows **⟨differs⟩** and hands the editor an empty field: opening
  it does not propose the first widget's value as everybody's;
- one edit lands on all of them and is undone by **one** Ctrl+Z, giving each widget its own
  former value back.

Only **plain values** are edited this way. Refs (`Ref<T>`) and lists are shown but not
editable over a multi-selection: a ref's href resolves against one object's directory, and a
list edit is undone by restoring one object's vector — neither has a meaning that survives
being applied to five widgets.

Every edit is **undoable** (Ctrl+Z / Ctrl+Y, Ctrl+Shift+Z on Linux) and repaints the canvas instantly.

---

## 6. The editor canvas

The canvas is a live GPU preview of the layout. Untextured layers draw as solid rectangles of
the layer's color (exactly like the game when a texture is absent); textured layers decode
and draw the real DXT textures, including nine-slice tiling and animation frames; text
widgets rasterize with the real game fonts.

**`<rs class="…">` spans are each drawn in their own style.** A format file that colours
pieces of its text differently (ModernUI's `TargetInfoLine.txt` colours three numbers; Healer
and ShipControlZ carry several spans each) used to be drawn whole in the first span's style.
Now each span's characters take the font, size, colour, bold and italic of their own class, a
nested span starts from the style around it, and text outside any span keeps the root's style.
What belongs to the block — alignment, wrapping, outline and shadow — is one for the whole
text and still comes from the first classed span. One span wrapping the whole text (the
common case) is simply the widget's style and draws exactly as before. In a run
`SetClassVal` restyles one span, and the canvas redraws that span.

![ModernUI loaded — the player unit frame layout](images/editor-modernui.png)

### Camera

| Action | Effect |
|--------|--------|
| Mouse wheel | Zoom towards the cursor. |
| Right/middle drag | Pan. |
| Double-click | Fit the content to the viewport. |
| Ctrl **+** / Ctrl **−** | Zoom in / out by a step (the viewport centre stays put). |
| Ctrl **0** | Actual size (100 %). |
| Ctrl+Alt **0** / Ctrl+Alt **I** | Fit all / fit the selection. |

Any zoom change flashes the current percentage over the canvas — the wheel, the navigator's
slider and the menu items alike. A flash replaces the previous one instead of stacking.

### The navigator (View ▸ Navigator, Ctrl+Alt+N)

A floating panel over the canvas: the whole form, the widget boxes, the selection filled in,
and an **orange viewport rectangle** — the part of the form you are looking at. It earns its
place when the canvas is zoomed in and "where am I on the form" stops being obvious.

- **Click and drag inside the map** centres the camera on that point of the form.
- The **slider** under the map sets the zoom (logarithmic: half the travel below 100 %, half
  above), and the percentage is in the panel's header.
- The **header** drags the panel, the **grip** at its bottom-right resizes it, **×** hides it.
  It takes no room from the docks and remembers where it was put; untouched, it follows the
  canvas's bottom-right corner however the canvas is resized.

![The navigator over the canvas: the whole form and the viewport frame](images/canvas-navigator.png)

The navigator draws exactly what the canvas draws: widgets hidden by the tree's eye do not
appear in it, Isolate narrows it too, and during a run it shows what the addon has built.

### Selection and on-canvas editing

- **Left-click** selects the widget under the cursor (and in the tree). The selection shows a
  **green** outline with eight **resize handles**; its parent shows an **orange** outline.
- **Ctrl+click** toggles widgets in and out of the **multi-selection** (cyan outlines);
  dragging on empty space draws a **marquee** — everything it touches gets selected.
- **Dragging** the body moves the widget (or the whole multi-selection); dragging a handle
  resizes. A group move undoes as a single Ctrl+Z.
- **Inline text editing**: double-click a WidgetTextView to get an input box right over the
  widget — it edits the widget's **own** text (TextValues). Enter (or clicking away) saves the
  `.txt` in its original encoding, Esc cancels, Shift+Enter inserts a newline; with several
  tags a picker menu appears. If the widget has no own texts, the Text dock opens instead
  (shared localized strings and the format file are edited there — they affect other widgets
  and locales).
- **Drag reparenting**: hold **Shift** when releasing a drag — the receiving widget under the
  cursor highlights with an orange outline and the widget moves into it, keeping its on-screen
  position (the placement is rebased into the new parent's coordinates). You cannot drop into
  the widget's own descendant or into a locked widget; release Shift before the button for a
  plain move. The whole operation is one Ctrl+Z step.
- While dragging, edges and centres **snap** to neighbours' and the parent's edges/centres —
  a match is highlighted with a magenta guide line across the canvas. Hold **Alt** to disable
  snapping temporarily.
- **Arrow keys** nudge the selection by 1 virtual pixel, **Shift+arrows** by 10 (click the
  canvas first so it has keyboard focus).

### Copying widgets

**Edit ▸ Copy / Paste / Duplicate Widget** (Ctrl+C / Ctrl+V / Ctrl+D) deep-copy a subtree:
every widget of the copy gets its own file with a `_copy` suffix (layers and textures stay
shared references — in the Allods format every widget lives in its own file). *Paste* puts
the copy inside the current selection, *Duplicate* — next to the original. The copy is
written to disk immediately and the addon reloads.

### Canvas aids

| Aid | Effect |
|-----|--------|
| **X-Ray** | Halves every layer's alpha — overlapping widgets shine through. |
| **Isolate Selection** | Draws only the selected widget and its descendants. |
| **Grid** | A translucent grid over the canvas in virtual coordinates (View ▸ Show Grid; pitch under View ▸ Grid Step: 5–50 px, every fifth line stronger). Zooming out thins the grid to the majors instead of washing the canvas. |
| **Rulers** | Coordinate strips above and left of the canvas (View ▸ Rulers): ticks in virtual pixels, a red marker follows the cursor. |
| **Guides** | Pull a line out of a ruler onto the canvas (the top strip makes horizontal guides, the left one vertical): dragged widgets **snap** to guides just like to their neighbours' edges. Drag a guide to move it; drag it back onto the ruler to delete it. The set is remembered per addon; View ▸ Guides hides them, View ▸ Clear Guides wipes them. |
| **Measurements (Alt)** | Hold **Alt** and hover another widget — the editor shows the distances in virtual pixels between the selected widget and the hovered one: the gap between separated widgets, or all four edge insets for nested ones. |
| **Resolution** | Pins the virtual canvas to a preset (1280×1024 … 3840×2160) or *Auto* (fit content). |
| **Button State** | Previews buttons as Normal / Highlighted / Pushed / Pushed+Highlighted / Disabled. Hovering a button shows *Highlighted*; holding the mouse on it shows *Pushed*. |
| **Selection pill** | A floating card at the selection's top edge: name and type plus ↑/↓ buttons that move it among its siblings (draw order; undoable). |
| **Anchor ties** | Amber lines from the selection's anchored edges to the parent edges its per-axis Align hangs from (LOW/HIGH/CENTER/BOTH). |
| **Equal-spacing snap** | While dragging, widgets snap not only to edges/centers but to **matching gaps** — a row of buttons gets consistent gutters right in the drag. Alt disables all snapping. |
| **States filmstrip** | Selecting a button reveals a strip of live thumbnails of all its states under the canvas; clicking a card switches the preview (synced with View ▸ Button State). |
| **Checkerboard** | View ▸ Checkerboard Background — a two-tone backdrop instead of the blue: the honest check for translucent art. |
| **Enter Widget** | Edit ▸ Enter Widget (Ctrl+E) makes the selection the canvas root; the breadcrumb above the canvas climbs back out. |

All of this is also on the main toolbar (the resolution combo + the X-Ray / Isolate buttons).

Guides pulled out of the rulers over a loaded addon:

![Guides on the canvas](images/canvas-guides.png)

Alt measurements on the demo scene — the selected widget's edge distances to the hovered one:

![Alt distance measurements](images/canvas-measure.png)

X-Ray on the built-in demo scene (three overlapping panels and an additive "glow"):

![X-Ray makes overlapping layers translucent](images/canvas-xray.png)

Layers whose blend effect is **ADD** or **HIGHLIGHT** draw additively (brightening what is
underneath), as in the game. **MULTIPLY** multiplies what is underneath by the layer's colour
(white changes nothing, black darkens to black), and **REPLACE** writes the layer as it is,
transparency included, over whatever was there. A layer's **Grayed** flag desaturates it. The
client's documentation gives these no formulas -- only names ("blending method",
"desaturation") -- so the meaning is taken from the names.

### Drag from the palette

A stock prototype from the Prototypes dock can be **dragged straight onto the canvas** (in
addition to the double-click insert): the widget under the drop point becomes the parent and
the prototype instance appears at the drop position (its size still inherits from the
prototype). Dropping on empty space lands it on the form.

---

## 7. Tool docks

### Texture

Select a texture (or a widget/layer referencing one) — the dock shows the decoded image on a
checkerboard (the alpha channel is visible) with its dimensions and compression type. The
**"Open…"** button previews any descriptor from disk (`.(UITexture)` / `.(UISingleTexture)` /
a layer) — including a texture no widget references yet; after "Import Texture from Image"
the result opens in the dock automatically. The **"Save as PNG…"** button exports it to a
plain PNG — the inverse of the import: pull a stock texture out, edit it in an image editor,
and import it back.

### Game Paks

The client keeps its interface in `.pak` archives — 711 of them in `data/Packs`, with
365 thousand entries between them. The **Game Paks** dock opens them as one tree: a path
in it reads exactly like an in-game href, and the right-hand column says which pak the
entry came from. The search box scans every entry at once; the box beside it narrows the
search to textures, scripts, sounds or video.

![The Game Paks dock: one search across every client archive, with a stock texture previewed](images/game-paks.png)

The packs folder comes from **Settings ▸ Game data**; by default it is `Packs/` inside
the game resources folder. The first visit reads every pak's directory (about half a
second) and remembers the result between runs; **Reload** throws it away.

**Textures in paks have no descriptors.** The resource compiler strips the `.xdb` that
held the width, height and format, so the editor recovers them from the pixels
themselves: the payload size leaves a handful of possible shapes, and a wrong width
tears the picture at every DXT block boundary — which is what gets measured. Over a
ground-truth corpus of 765 stock textures the top guess is right 87 % of the time, and
the right answer is among the top three 98 % of the time. That is why three candidate
thumbnails sit under the preview: if the first one looks shredded, pick a neighbour.
**Custom…** lets you type the width, height and format by hand. The choice is remembered
and applies everywhere, the canvas included.

Resources come out from here too (right-click):

- **Extract into the addon…** — writes the `.bin` verbatim and generates the
  `.(UITexture).xdb` and `.(UISingleTexture).xdb` beside it: a ready-to-use asset;
- **dragging an entry onto the canvas** — the same extraction with no dialog at all: the files
  land in the addon's `Textures/` (the name grows a number if one is taken), a
  `.(WidgetLayerSimpleTexture).xdb` is written beside them, and a panel the size of the texture
  appears at the drop point wearing it. Ctrl+Z removes the widget; **the extracted files stay**,
  as after any import — the log says so. Only an entry whose geometry you have already
  confirmed in the preview can be dragged;
- **Save as PNG…** — the decoded picture;
- **Save the raw file…** — the entry's bytes, for any type;
- **Copy the in-game href** — the path with a leading `/`, ready to paste into a property.

Two limits are worth keeping in mind. `realWidth`/`realHeight` — the crop back from
power-of-two padding — cannot be recovered, because a pak does not record it, so an
extracted picture keeps its transparent margins. And stock `.luac` files are the
client's own engine scripts: the emulator reads the bytecode format, but they call
native client APIs it does not model, so you can export and read them, not run them.

### Sounds

The Sounds panel (bottom) is everything about the addon's sounds in one place: which ones
there are, how to add more, how to hear one and how to make a widget play it.

![The Sounds panel: a button selected, its press sound in the line above the list](images/sounds.png)

**Adding a sound to an addon**

1. On the Sounds panel press **Add Sounds…** and pick `.wav/.mp3/.ogg/.flac` (one or several;
   the files can also be dropped onto the panel). Nothing has to be selected in the tree.
2. Save (`Ctrl+S`).

The sound is in the addon: the file went into the sound bank (`Sounds/<addon>.bsb` +
`.bev`), the group is listed in `AddonDesc`. Nothing is named by hand and nothing is done in
another menu.

Then, who plays it:

- **a script** (how most addons do it): select the sound in the list and press **Copy Lua
  Call** -- three ready lines with `common.GetAddonRelatedSoundGroup` are in the clipboard,
  paste them into the code;
- **a widget**: select it in the tree or on the canvas and press **Assign to Widget ▸ on
  press** (or *on hover / show / hide*). The `UIWidgetSound` wrapper the widget points at is
  created for you.

**A bank the editor did not build.** The editor can only add to a bank it built itself (one
event per sample, the event named after the sample). A bank from FMOD Designer -- with
categories in the event paths (`mbm/countdown/1`) -- is left untouched: the new sounds go
into a bank of their own beside it (`Sounds/<addon>.bsb`) and into **the same group**, so
Lua gets old and new ones the same way. A line in Output says so.

**What is on the panel**

- **The line at the top** says what the widget *selected in the tree* plays:
  "DemoButton — WidgetButton: on press — **click** · on hover — (none) · on show — (none) ·
  on hide — (none)". A button has four moments, any other widget two -- show and hide.
- **The list** is every sound of the addon by group; it does not depend on the selection.
  Columns: the name Lua asks for, the event (`project/event`) and how many assignments **on
  widgets** use it ("—" for none; calls from scripts are not counted here). The selected
  widget's sounds are in bold.
- **Copy Lua Call** -- the three lines a script plays the selected sound with.
- **Double-click** (or Enter) plays a sound; ▶ / ■ and the slider are those of any player.
- **Assign to Widget ▸** -- *on press*, *on hover*, *on show*, *on hide*; **Remove the sound**
  is there too. A button's sound goes into **all of its variants** as one undo step; a
  button with no variants gets one (a press sound lives in a variant). The **Sound ▸**
  submenu of a right click on a widget does the same.
- **A right click on a sound**: *Play*, *Assign to the Selected Widget ▸*, *Copy the Lua
  Call* (three ready lines around `common.GetAddonRelatedSoundGroup`), *Show Where It Is
  Used* (selects the widget, lists the rest in Output), *Remove from the Group* (the entry
  leaves the group and comes back with `Ctrl+Z`; the sample stays in the bank).
- **Play a File…** plays an external file without adding it to the addon.

Sound names come from the file names; Cyrillic is **transliterated** ("Взрыв" → `Vzryv`),
because the game only loads resources with ASCII names -- the rename is written to Output.
Adding to an addon that already has sounds **appends** to its bank: the samples already
there are not re-encoded, and a file whose name is taken replaces that sample. The bank
itself is written to disk at once and is not undone; the entries in `AddonDesc` and in the
group are an ordinary edit -- undoable, and written on save.

In the inspector the `soundShow` and `soundHide` fields, and `soundPress` / `soundOver` of a
button's variants, offer every sound of the addon in their drop-down.

Selecting the `FMODProject` itself or a `UIRelatedSounds` group in the tree puts a list of
every sample of that bank beside the player -- including ones no group names. The game's own
banks cannot be played: they live in the client's paks.

### Text

Shows the selection's text files: every entry of a `UIRelatedTexts` table, a text widget's
format file (`FormatFileRef`), or the addon's localized name/description. Pick a file in the
list, edit right in the dock and press "Save" — the source encoding (UTF-16 LE/BE or UTF-8)
is preserved.

### History

The undo stack as a list: every step (a move, a property edit, a paste-properties, a tree
reparent…) is one row. Clicking a row rolls the document back or forward to exactly that
point — faster than hammering Ctrl+Z.

### Scripts

A full Lua editor inside the program (a tab next to the canvas): every `.lua` of the addon
in a list, line numbers, syntax highlighting (the KSyntaxHighlighting engine; the color
theme follows the window's light/dark theme); known Allods API functions get their own
color. Typing three or more characters offers **completion** — from the API
(`GetChildChecked`, `common.RegisterEventHandler`, `EVENT_AVATAR_EXPERIENCE_CHANGED`, …)
and from the open addon's widget names. **F1** on an identifier opens its card in the
API Help dock.

Daily-use editor niceties:

- **code folding** — `function`/`if`/`do` blocks get a gutter triangle; a click
  collapses/expands the region;
- **auto-paired brackets and quotes** — `(`, `[`, `{`, `"`, `'` insert as pairs (never
  inside strings or comments), typing a closing char steps over an existing one,
  Backspace inside an empty pair removes both halves, and typing an opener over a
  selection wraps it;
- **occurrences** — select a word and every match gets a soft wash plus marks on the
  scrollbar;
- **scrollbar marks** — red ticks show the lines with unknown widget names, even when
  they are off-screen; the same diagnostics also print as grey italic notes after the
  line's text;
- the **bracket pair** at the cursor lights up (string/comment-aware);
- **bookmarks** — Ctrl+M drops a gutter dot, F4 / Shift+F4 cycle through them; every file
  has its own (by path), and within a session they come back with the addon;
- **snippets** — Tab on `func`, `if`, `fori`, `forp` (and on your own keywords from
  **Options ▸ Snippets**) expands a template; Tab/Shift+Tab walk the `$1…$9` stops,
  equal numbers type together (multi-cursor mirrors), `${1:text}` pre-fills selected,
  `$0` is the exit, Esc ends the session;
- **multi-cursor** — Alt+click toggles extra points, **Ctrl+D** selects the word under the
  cursor and then adds its next occurrence (and the next, wrapping at the end of the file),
  **Alt+Shift+I** puts a point at the end of every line of the selection. Each point carries
  its own selection: typing replaces the text at all of them, Backspace/Delete/arrows/Home/End
  (with Shift too) walk them all as one undo step, Ctrl+C takes the selections top to bottom
  joined by `\n`, and Ctrl+V hands the clipboard's lines out one per point when the counts
  match. Points that meet are merged; Esc collapses;
- **line operations** — on the lines you are standing on, however many points are there:
  Ctrl+Shift+↑/↓ move them, Ctrl+Alt+↑/↓ copy up/down, Ctrl+Alt+D duplicates the selection
  (the line when there is none), Ctrl+J pulls the next line up, Ctrl+Shift+K deletes,
  Alt+Shift+S sorts the selected ones, Alt+Shift+U / Alt+U change case;
- **toggle comment Ctrl+/** — `--` goes in at the shallowest indent of the group (blank
  lines are left alone); when every non-empty line already carries one, they come off;
- **camel case** — Ctrl+←/→ (with Shift, and Ctrl+Backspace/Delete) stop INSIDE a name:
  `GetChildChecked` is three words, `snake_case_x` is three, `v2Name` is two. Switched off
  under **Options ▸ Editor**;
- saving strips **trailing whitespace** only from the lines edited this session — the
  byte-preserving saves stay diff-clean;
- **auto-indent**: Enter continues the line's indent, and after `function`/`then`/`do`
  goes one level deeper and appends the `end` itself when the block isn't closed below;
- a **clipboard ring**: Ctrl+Alt+V pastes from the copy history, repeated presses cycle it;
- **navigation history** — Alt+← / Alt+→ return to the spots you jumped away from
  (across files too); **Ctrl+Tab** switches scripts in most-recently-used order
  (quick repeated presses walk deeper into the list);
- **Split** — a button above the editor opens a second side-by-side view of the same
  file. Scrolling and cursors are independent. Edits, undo and saving are shared.
  F9 and Find use the cursor and selection in the active view.
- the validator's findings for the open script show as colored gutter bars;
- **changed-line bars** on the inner edge of the breakpoint strip: amber while the change
  is unsaved, green once it is written out. Undoing back to the loaded text clears them;
- **current-line highlight**, **visible whitespace** and a **right margin** — all under
  **Options ▸ Editor**; **zoom** is Ctrl+wheel and Ctrl+= / Ctrl+- / Ctrl+0 (both halves of
  a split change together, and the zoom survives a restart);
- **last edit** — Ctrl+Shift+Backspace returns to where you last changed something, however
  many files you have read since;
- **notes in the code** — `TODO`, `FIXME`, `HACK`, `XXX`, `NOTE` inside the comments of
  every `.lua` of the addon land in the **Problems** dock under their own “TODO” category
  (double-click jumps to the line). A `"TODO: ..."` string the addon shows a player is not a
  note, and notes never move the warning count. The word list lives under
  **Options ▸ Editor**; an empty list switches the scan off.

Every text action is collected under **Edit ▸ Script** — that is where you see what exists,
and **Options ▸ Keyboard** rebinds any of them. They only fire while the keyboard is in the
editor: on the canvas Ctrl+D still duplicates a widget.

**Language server (LSP).** With `lua-language-server` installed (the path is configurable
under **Options ▸ General**) the editor attaches it to the addon folder — and this is the
first-class way to work on scripts:

- **the whole Allods API is known to the server**: the editor unpacks its embedded
  LuaCATS stub library (1,567 library functions, 240 methods, enum constants,
  `mainForm` and the types) — completion, hover and type checking know the game's
  signatures end to end; the event name in `RegisterEventHandler`, `EnablePersonalEvent`
  and their kin is typed as the list of events the cards document (plus the Esc protocol),
  so a typo in it shows up as a type error (the library is built by `--api-stubs`, see
  "Generators from the API cards" in §10);
- **addon-wide diagnostics**: every `.lua` of the addon is open on the server; each
  file's findings land in the **Problems** dock (category "Scripts (LSP)") with filters
  and F6 cycling, while the active file shows red/amber waves, grey EOL notes and
  scrollbar ticks;
- **navigation**: F12 or Ctrl+click jumps to the definition (across files too),
  Shift+F12 puts the semantic **references** into the Usages dock, `@ ` in the locator
  is the file's outline;
- **symbol rename** — Ctrl+Shift+R (or the context menu): the server plans the edits
  across every file; the buffer changes as one undo step, other files on disk
  (non-UTF-8 files are skipped rather than corrupted);
- **parameter hints** — a floating card above the call after `(` and `,`
  (Ctrl+Shift+Space to ask manually), the active parameter highlighted;
- **quick fixes** — Ctrl+. opens the server's suggestions for the diagnostic under the
  cursor; when the server has something to offer on the caret's line, a **bulb** lights up
  in the gutter and clicking it opens the same menu. Any edit puts it out — the answer was
  about the text as it was;
- **formatting** — the Format button or Ctrl+Alt+F (a selection formats its lines only);
- **completion**: `.` and `:` open the member list immediately; icons show each item's
  kind, highlighting an item fetches its documentation, snippet items expand with
  placeholders;
- **semantic highlighting**: parameters italic, global variables and properties in
  accent colors; selecting a word highlights the occurrences of **that symbol**
  (same-named locals from other scopes drop out);
- **inlay hints** — parameter names and inferred types in grey at line ends (Options ▸
  General turns them off);
- a **status-bar indicator**: `LSP ✓/…/✗` with a "restart the language server" menu; a
  crashed server relaunches itself (up to three attempts) and reopens its documents.

The server is told the scripts are Lua 5.1. Without the server everything else keeps
working as before.

![The script editor with highlighting and name checking](images/script-editor.png)

The editor continuously **cross-checks the string names** in `GetChildChecked` /
`GetChildUnchecked` / `GetChildByName` against the actual widget tree: a name found
neither in the XDB nor among script-assigned `SetName(...)` names gets a red wave
underline, with a counter in the status line. The same check covers `W("Root")` and
`Child(parent, "Slot" .. i)`, including module-qualified calls. It resolves literal
concatenations and simple numeric loops such as `for i = 1, 8 do` up to 256 names.
Unresolved expressions are skipped.

The editor and validator recognize two engine names. A scrollable container
with a resolved `scrollBar` reference supplies the `__ScrollBar` alias.
For `MainScreenControl3D` the checker recognizes a direct lookup on
`common.GetAddonMainForm("Main")` or a nearby local referring to that form.
It still warns on other forms, reassigned locals and misspellings of either name.

**Rule E.1** forbids global `pcall` and `xpcall` in game scripts, including aliases and
literal lookups through `_G`. They hide widget errors and cannot catch full API errors.
Ctrl+Shift+V lists mandatory errors in Problems. Double-click to jump to the line.
`--validate` exits 1 even without `--strict`. The emulator logs actual calls once per
site and includes them in JSON `policyErrors`, preserving the Lua results.

The editor looks up `.allods-lint` from the script folder up to the repository root.
The `tests`, `probe` and `exclude` prefixes are exempt. E.1 still applies to `luals-skip`.
Use a same-line directive such as
`-- luacheck: read globals pcall (docs/lua-exceptions.md#1)` with an active E.1 entry in
`docs/lua-exceptions.md`. Reviewed AceEvent and AceSerializer copies in LibAce-Allods
f662221 and ModernActionBars cc0effe are recognized by content hash. Open the source
tree to apply project rules if the archive lacks the registry and lint file.

**Tools ▸ Generate styled component…** inserts a confirmation dialog, settings row or
search panel under the selected parent. Supply a base name, then add captions and Lua
handlers in your project. **Texture groups and icons…** lets you select or create a group
and add, replace or remove local `UISingleTexture`, `UITextureItem` or `UITextureElement`
references. Graph changes support undo and take effect on disk when saved.

UTF-8 files save as UTF-8; anything else (ANSI scripts of older addons) is edited in a
byte-preserving mode — non-ASCII characters display garbled, but saving does not damage
the file.

### Find in files

**Edit ▸ Find in Files…** (Ctrl+Shift+F) searches **any text** across every `.lua`, `.xdb`
and `.txt` of the open addon — unlike Find Usages, which needs a selected object and looks
for its name. A selection in the script editor seeds the query.

Three switches: **case**, **whole words** (`Btn` will not find `MyBtn`) and **regular
expression** (Perl-style, matched **within one line** — a pattern with `\n` finds nothing).
The **mask** field narrows the file set: `*.lua`, `Scripts/*`, several separated by `;`.
The scope is the whole addon or only the open script. A pattern that cannot be read says so
instead of showing an empty list: "nothing found" and "bad pattern" are different answers.

![The Search dock: one hit per line, results grouped by file](images/global-search.png)

Results are grouped by file (the header carries the count); double-clicking opens them —
an `.xdb` selects its object in the tree, a `.lua` opens in the script editor at that line.
A file with unsaved edits in the editor is searched **through its buffer**, not the disk, so
what is listed is what is on screen.

**Replace.** Every row starts checked; a whole file can be unchecked at once. "Replace
checked" rewrites the files **on disk**, each in its own encoding (a cp1251 script stays
cp1251, a `.txt` stays UTF-16), keeping its line endings and BOM. In regex mode `\1`…`\9`
expand the capture groups.

Three things to know before pressing it:

- **there is no undo** — these edits go around the editor's undo stack, which is why the
  replace confirms with counts;
- if any checked match is in an **`.xdb`**, the addon has to be saved first (otherwise the
  graph in memory would disagree with the disk), and the editor **reloads the addon**
  afterwards;
- an unsaved script buffer is offered for saving first — otherwise the editor's next save
  would write over what was just replaced.

Matches that are no longer where they were found (the file changed in between) are not
applied; they are counted separately and reported in the log.

### Find in the current script

**Ctrl+F** in the script editor opens a find bar under the text (in the object tree the same
Ctrl+F still goes to the filter field — whatever has the focus wins). **Ctrl+H** opens it
with the replacement row. Every hit is highlighted in the text and on the scrollbar, the
counter reads "3 of 17", **F3 / Shift+F3** walk the hits with wraparound and **Esc** closes
the bar. The switches are the dock's — and so is the replacement now: in regex mode `\1`…`\9`
expand the capture groups **exactly as the Find in Files dock does** (the bar used to insert
the replacement verbatim, so one query meant two different things in two places). "Replace
all" is **one undo step**: Ctrl+Z brings the whole sweep back.

### Usages

Results of **Edit ▸ Find Usages** (Ctrl+Shift+U): every mention of the selected object's
name across the addon's `.lua` / `.xdb` / `.txt`, as a file / line / context table
(word-boundary matching: searching `Btn` never surfaces `MyBtn`). Double-clicking an `.xdb`
row selects its object in the tree; scripts and texts open in the system editor. Widgets are
searched by `Name`, resources by their base file name.

`.lua` rows carry **checkboxes**: the "Replace checked with…" bar rewrites the name inside
Lua string literals **on the checked lines only** — a partial, interactive rename that
**preserves case** (`BTN`→`KNOPKA`, `btn`→`knopka`); the table then re-searches and shows
what's left. F6/Shift+F6 cycle the rows while the Usages tab is in front. **Shift+F12**
in the script editor drops the language server's semantic references (scope-aware, not
textual) here too.

### Reference

A second addon opened **read-only** beside the one being edited: **Open Reference…** loads
its tree, and **Copy to Addon** brings the selected widget over **with every dependency** —
child and layer descriptors, texture `.bin`s, format `.txt` files and scripts — into your
addon's `Imported/<reference name>/` folder (the relative layout is mirrored, so internal
references keep resolving) and attaches the copy under the current selection. Copying the
same widget again refreshes the files.

---

## 8. Diagnostics and the Output log

> If the app does crash (Windows): a report is written to
> `%LOCALAPPDATA%\AllodsAddonStudio\crash-<pid>.txt` (exception code + a per-module stack) —
> attach it to a bug report.

When an addon opens, the log prints what loaded and any problems — every line timestamped,
errors in **red**, warnings in **orange**, each tagged with the file that referenced it:

```
[14:03:11] [ ERROR ] missing file: .../ScrollButtonHighlight.(WidgetLayerTiledTexture).xdb (referenced by ButtonUp.(WidgetButton).xdb)
[14:03:11] Loaded .../AddonDesc.(UIAddon).xdb — tree top-level: 1, inspector rows: 14 (1 error(s))
[14:03:11] [ WARNING ] References to the failed files above will be dropped when you Save. Fix the files and reopen.
```

Error categories:

| Category | Meaning |
|----------|---------|
| `missing file` | A referenced `.xdb` was not found on disk. |
| `parse error` | The file is not valid XML. |
| `unknown type` | The file's root tag is a type the editor doesn't know. |
| `type mismatch` | A reference points at a file of the wrong type. |
| `write failed` | A file could not be written during Save. |

The **post-warning** matters: if a reference failed to load, saving will *drop* it, so fix
the source files and reopen before saving.

### The Output dock: links, filter, categories

The log is more than text:

- **Links.** Every `path:line` in a log line is underlined and clickable: absolute paths
  (as the loader and Lua tracebacks print them) and paths relative to the addon folder
  (`Scripts/Init.lua:19`, `Textures/a.(UITexture).xdb:3`). A click opens a `.lua` at that
  line in the script editor and selects the widget of an `.xdb` in the tree — the same
  route a double-click in Problems takes. A candidate becomes a link only when the file
  exists; a time such as `[12:30:05]` or a resolution such as `1280x1024` never does.
- **Filter.** The field above the log takes a substring or a regular expression — the
  Options button offers regex, case sensitivity, "show non-matching lines" and the number
  of context lines before and after each match (`grep -B/-A`). An invalid expression turns
  the field red and filters nothing. The field remembers what you typed before.
- **Categories.** The Categories button switches whole voices off: the editor (loading,
  saving, imports, the validator), the emulator (stand-ins, gaps, the client's own
  interface, and its own remarks about what the addon did), the addon's own messages
  (`common.LogInfo` and kin) and external tools. A hidden category does not show even as
  context.
- **Hygiene.** When a run starts, everything before it is dimmed: the new lines read as
  current, the old ones stay legible as history. The log keeps the last 10,000 lines
  (`output/maxLines` in the settings file) and says how many it dropped. The context menu
  clears, wraps lines, saves to a file and zooms (`Ctrl+wheel`, `Ctrl+±`, `Ctrl+0`).
- **Errors you did not see.** While the Output dock is hidden or behind another tab, the
  count of new errors accumulates in its title — "Output (3)" — and clears as soon as the
  dock is shown. Whether the dock also comes forward on its own is **General ▸ Open the
  Output panel on an error**: never (the default), always, on the first error of a run.

### Panels from the keyboard

**View ▸ Go to Panel** — `Alt+1`…`Alt+9`: tree, canvas, properties, scripts, emulator,
problems, output, search, paks. A hidden panel is shown and focused; a panel behind
another tab is raised and focused; a focused panel is hidden — one key both ways. The
**tree** is the exception: `Alt+1` only brings it forward, it cannot be hidden. Like any
menu item, the keys can be rebound under **Options ▸ Keyboard**.

### Perspectives: a layout per job

Editing an addon, watching it run, standing at a breakpoint and reading a profile are four
different jobs, and each wants a different half of the panels. **View ▸ Perspective** keeps
four layouts:

| Perspective | What it opens on |
| --- | --- |
| **Editing** | the factory layout (tree on the left, properties on the right), canvas forward |
| **Running** | Output under the canvas, Emulator one tab away |
| **At a Breakpoint** | Scripts, the emulator dock's Debugger tab, Problems within reach |
| **Profile** | the emulator dock's Profile tab and the Scripts its rows open |

The layouts are yours, not ours: **leaving a perspective photographs it first**. Drag a
splitter, open one more panel, close one you never use — next time that job comes round it
opens exactly like that. The four starting layouts are built the first time a new version
runs and live in the settings file from then on.

The **At a Breakpoint** perspective brings a Debugger toolbar with it — continue, step
into/over/out, run to a line, step out of the selected frame — and a label saying where the
run is standing. The other jobs do not show it: six buttons that cannot be pressed are six
buttons in the way.

**View ▸ Perspective ▸ Follow the run** (on by default) switches jobs by itself: a run
starting → Running, a stop → At a Breakpoint, a run finishing → Profile when it was
measured and Editing when it was not. Turn it off if you would rather keep one layout for
everything; switching by hand from the menu still works.

**View ▸ Reset window layout** resets the perspectives too — all four are rebuilt from the
factory layout.

### Files on disk

While the editor window is not in focus, changes to the addon's files are held and arrive
as one question when you come back, not one per file. **General ▸ Reload without asking
when there are no unsaved edits** reopens a clean addon silently, with a line in the log.
When a file of the addon vanishes from disk the question is different: reload without it,
or **Save** to write it back from the graph. **Reset all warnings** on the same page brings
back every notification that was dismissed with "Don't show again".

The script editor's context menu offers **Copy Path**, **Copy Path and Line** (for a
teammate: `…/Scripts/Init.lua:42`) and **Show in File Manager**. **Help ▸ About** carries
the system information — version, Qt, OS, graphics device, language server, game root, the
open addon, the settings file — and a **Copy details** button for a bug report.

---

## 9. The validator

**Tools ▸ Validate Addon** (Ctrl+Shift+V) is an offline pre-flight before the slow in-game
reload. It finds:

- everything from the loader diagnostics (missing/broken/wrong-type files);
- textures with no `.bin` or a missing `.bin`;
- buttons without `Variants` and edit widgets missing the required cursor/selection layers
  (prototype inheritance is taken into account);
- duplicate names among one widget's children;
- **non-ASCII resource names** (the client may fail to load such a file or crash) — with a
  suggested ASCII rename;
- **scripts**: `ScriptFileRefs` entries missing on disk; duplicated entries; `.lua` files in
  the addon folder that are *not listed* in the AddonDesc (the game will not load them); and,
  when `luac` is on PATH, a syntax check. The validator uses the edited buffer for a
  listed script. Problems shows language server diagnostics separately.
- **dead resources**: `.xdb`/`.bin` files no widget references and no script mentions;
- **off-screen** shows one warning per subtree outside the 1920×1536 virtual canvas
  of a 1280×1024 window at the standard interface scale. XDB visibility applies.
- **overlapping buttons**: button pairs whose clickable zones cover each other by more than
  half — the one behind may become unclickable;
- **locale gaps**: locales (`textsGroups`) missing keys other locales define — those players
  see an empty string.
- **script widget names**: string literals in `GetChildChecked` / `GetChildUnchecked` /
  `GetChildByName` that match no widget in the addon (`SetName`-assigned names count as
  valid).

Results go to the Output log (errors red, warnings orange), a summary dialog and the
**Problems** dock: findings there filter by severity, category and text, a double-click
jumps to the culprit (the widget gets selected in the tree, a `.lua` opens on the exact
line), **F6 / Shift+F6** cycle through the findings, and the context menu can copy them or
hide whole categories. The tab title shows the count.

**Suppressions.** A finding you have looked at and consider fine here can be put away for
good: context menu ▸ **Suppress this finding**. The identity of a finding is its category,
its target and its message together, so the same check about **another** widget stays. They
are kept per addon (not in a file inside it: a suppression is a judgement about a finding,
not part of the addon, and a dotfile in the folder would follow it into the exported zip).
The same menu has **Show suppressed** (they come back greyed, without ceasing to be
suppressed) and **Clear all suppressions**.

The same checks run headlessly — for an addon repository's CI:

```sh
aas --validate <AddonDesc.(UIAddon).xdb | addon folder> [--strict]
```

Exit code 0 = clean, 1 = errors found (`--strict`: warnings fail too), 2 = failed to load.

### Document statistics

**Tools ▸ Document Statistics** answers "what is this made of":

| Row | What it counts |
|-----|----------------|
| **Widgets on the form** | The layout tree — what the canvas draws, prototype children included. |
| **Objects in the document** | Everything the object tree reaches: widgets, layers, masks, textures, sounds. |
| **Deepest nesting** | The depth of the deepest widget; a lone form is 1. |
| **Widgets without a name** | The game addresses widgets by name — a script cannot find a nameless one. |
| **Widgets from a prototype** | How many are built on one. |
| **Objects by class** | A histogram, commonest class first. |
| **Names used more than once** | In red — see below. |

The first two rows count **different things** and may therefore disagree: a widget that
exists in the document but hangs off nothing on the form is in the second and not the first.
That disagreement is worth seeing, so the numbers are not forced to match.

**Duplicate names** are the one row here that reports a defect rather than a size: the game
finds a widget by name, and two widgets sharing one is how an addon starts moving the wrong
widget. The validator catches such pairs only among the children of one parent; here the
names are compared across the whole tree.

![ModernUI's statistics: 230 widgets, 19 classes, 8 duplicated names](images/doc-stats.png)

The window is non-modal, so you can walk the tree without closing it.

---

## 10. The addon emulator

### Lua encoding and spell input

Choose **Lua encoding** in the **Emulator** dock before starting a run.
The editor remembers the selection for each addon. The adjacent label shows
the active encoding. A change takes effect on the next run.

* **Automatic** checks the addon's own sources. If any file contains invalid
  UTF-8, the emulator selects CP1251. ASCII or bytecode alone defaults to UTF-8.
  Shared scripts and the test file do not participate. If sources appear to
  mix encodings, the report lists the files involved.
* **UTF-8** or **CP1251** sets one encoding for all plain strings in that VM.
  Use an explicit selection for bytecode or ambiguous short strings. For
  example, the bytes `D0 B8` mean “Рё” in CP1251 and “и” in UTF-8.

The emulator applies this encoding to `GetString()`, `userMods.FromWString()`,
the console and the debugger. WString remains wide text. Scripts and tests
keep their original bytes. Save a literal in the intended encoding or use
`string.char` to specify bytes. Ordinary text uses `?` for characters outside
CP1251. Console code and debugger expressions report an error for those
characters. The behaviour of `GetString()` still needs measuring in client 18.0.

```sh
aas --emulate MyAddon --lua-encoding cp1251 --ticks 60 --json
aas --emulate MyAddon --lua-encoding utf8 --ticks 60 --json
```

The CLI accepts `--lua-encoding auto|utf8|cp1251` with `--test`, `--corpus`
and `--together`. Each addon chooses independently in `auto`. An explicit
CLI selection applies to every addon in the run. Check `luaEncoding.requested`,
`luaEncoding.effective` and, when present, `luaEncoding.mixedSources` in JSON.

Spell input defaults to `--spell-input-policy compatible`. The experimental
`strict` mode allows `avatar.PrepareSpell`, `avatar.RunSpell` and
`avatar.RunAESpell` only from a mouse click outside a PvP activity.
A `pushingBindSections` bind invokes the button reaction and retains its
keyboard origin. Target, cost and cooldown checks still apply separately.
JSON reports include `spellInputPolicy`. See the [BindCastProbe instructions](../examples/BindCastProbe.md)
for comparing the three input paths in the emulator and the game.

### Live tree

After F5, open **Emulator → Live tree**. Search by name, ID, path or DnD.
Select a row to highlight its bounds on the canvas. JSON exports include the
owner, XDB source, bounds where available, drag registrations and a `truncated`
flag. In a shared session the console filters by addon and the crossings table
shows the latest payload. Variable expansion detects cycles and limits depth.

Explicit `/Mods/SampleCommon/…` entries run in ScriptFileRefs order even with
`useCommonScripts=false`. Pass `--common` with the SampleCommon directory on
the CLI. Automatic bootstrap skips redundant references to scripts it loaded.

A middle-click triggers `reactionWheelClick` on a button variant. Use
`ui.middleClick(widget)` in a frame test. Record and replay preserve the
button. The editor keeps the `mergePolicy` field on resource groups when saving.
The emulator does not apply merge rules.

The **Emulator** dock and menu run an addon's Lua scripts inside the editor, against a copy
of its own widget graph, with no game client involved. The edit → save → "Reload" in the
client → look at it loop collapses into F5.

![The Emulator dock during a ModernUI run](images/emulator.png)

### Running an addon

**Emulator ▸ Run Addon** (F5). The canvas switches to the *sandbox* -- a private copy of the
graph -- and from then on the mouse belongs to the addon: clicks, double clicks, hovering and
the wheel go to its reactions, while the canvas's own tools (selection, dragging, marquee,
guides, prototype drops) stand down for the duration. The keyboard on the canvas belongs to
the run too (see "The keyboard: edit fields, Enter, Esc and Tab"). Zooming stays on
**Ctrl+wheel**. **Stop** (Shift+F5) hands the canvas back to the document.

Editing the document during a run changes nothing: the run works on a copy and drops it on
stop, and the addon can neither dirty the document nor write anything to disk.

| Action | Key | What it does |
|--------|-----|--------------|
| Run Addon | F5 | Loads the scripts and gives the canvas to the run. |
| Stop | Shift+F5 | Ends the run; the canvas returns to the document. |
| Pause | Ctrl+F6 | The clock stops; manual stepping still works. |
| Step Frame | F10 | One nominal frame (33 ms of virtual time). |
| Step Second | Shift+F10 | A virtual second, frame by frame. |

**The clock is virtual.** Time only moves when the emulator steps it, which makes a run
reproducible, and the **Speed** control changes *what a frame is worth* (2x = clean 66 ms
frames) rather than how often the timer fires.

**For the length of a run the canvas is the player's screen.** The grid, the guides, X-Ray,
the green selection outline with its eight handles, the magenta snap lines and the pill
naming a widget are the EDITOR's furniture; the game has none of it, so a run draws none of
it. The flags themselves are untouched -- Stop brings back exactly what was on. And the one
thing nobody drew before is drawn now: **the tooltip the addon asked the client for**
(`common.CallTooltip`). The run always knew its text and its rectangle; there was no one to
show it.

**The run's graph cannot be edited, and the editor now says so.** The tree stays clickable
(the eye and the padlock are useful mid-run), but what it shows is the RUN's graph, and that
dies at Stop: a command recorded against it snapshots a Children list the scripts are still
changing, and undoing it later would restore a pre-run list over whatever they made since.
So reordering, deleting, the style brush and inserting a widget refuse while a run is on, and
Undo/Redo are switched off for the duration.

### What the dock offers

- **The reaction list** -- everything the graph declares: a button's click and right click,
  hovering, the wheel, keyboard binds. It is populated before a run too (from the document),
  which answers "does this addon react to anything, and to what". Double-clicking a row
  **sends** that reaction, which is the only way to reach a key bind -- it has no cursor
  position at all. Rows nothing is subscribed to are shown disabled.
- **Send an event by name** -- `EVENT_AVATAR_CREATED` or any other. The field completes as
  you type over every documented event (some 800 of them), matching **any part** of a name
  rather than its start, since they all begin the same way ("zone" reaches
  `EVENT_AVATAR_CLIENT_ZONE_CHANGED`), and showing what the highlighted one is about. A name
  outside the list is still sent -- an addon's own `SCRIPT_*` event is in no documentation --
  but the log now says so: a typo used to be indistinguishable from an event the addon
  simply ignores. An event sent from here is recorded in the input journal (the `event`
  verb): it used to bypass the record, so a replay of a run it was sent in never sent it.
- **The "Chat:" line** under the event row is the client's chat box: a line goes out as the
  player would send it (Enter or the Send button). A slash command the client does not know
  reaches **every** addon as `EVENT_UNKNOWN_SLASH_COMMAND` with a `text` field -- the line
  exactly as typed, slash included (the card: sent "when a slash command cannot be
  recognised"). That is the only way a player hands an addon a
  command of its own (ModernUI's `/mui`, AceConsole commands), and a run never used to send
  it. Commands the client knows itself (the fixture's `slashCommands` list, matched by alias
  with case ignored) and plain text reach no addon: in the client they go to a chat channel,
  a run has no channels, and it says so once. The line is recorded in the input journal (the
  `chat` verb).
- **World knobs** -- move to another zone, target somebody, enter combat. Each one changes the
  fixture **and sends the event the client sends**: an addon reacts to the event, not to the
  change.
- **"Window:"** in the zone's row is the game window a run starts in: "Auto (W×H)" -- the
  monitor's, 1920×1080, 2560×1440, 3840×2160, 2560×1080, 1600×900, 1366×768, 1280×1024 and
  "Other…" (a size of your own). The choice is remembered between editor sessions; the same
  menu is Emulator ▸ Game Window. Choosing one mid-run is also the player resizing the
  window; the addon hears `EVENT_POS_CONVERTER_CHANGED`. The details are under "A window of
  another size" below.
- **Pool sliders** -- the avatar's health, mana and rage as a percentage of the maxima the
  fixture gives them, plus a PvP tick. This is how bars and thresholds get tested: an addon
  that reddens a frame at twenty percent reddens it here, and at which percent is visible.
- **"Exercise All"** fires every reaction the graph declares, one after another -- the same as
  `--exercise` on the command line. It is a way to reach, in one click, handlers that take a
  while to reach by hand; the one thing to remember is that the pass also knocks on windows
  the player never opened, so an error from a closed window is counted separately ("N of them
  on widgets that were not on screen").
- **The “Console” tab** is Lua **inside the run**, exactly like the client's console: the
  line at the bottom runs as an expression first, then as a statement. Use it to look at
  state (`avatar.GetHealth()`), call one of the addon's own functions, or test a guess
  without editing a script. Tables print expanded three levels deep (through `inspect.lua`,
  keys sorted). Two panes: on the left, **what you said** -- console lines and debugger
  commands, wherever they were given; on the right, **the run's whole traffic**, the same
  lines the Output dock shows, with `file:line` links, the filter and the categories (the
  console keeps a filter of its own). An unfinished construct (an open `if`, an unclosed
  string) is not an error: the prompt turns into “…”, the next line joins the chunk, and
  **Esc** drops it. **↑/↓** walk the history; **Ctrl+R** and the “Repeat” button run the
  last chunk again. The chunk is recorded in the input journal, so `--replay` runs it too.
  A console line still pokes the run, debugger or no debugger: after it the run is flagged
  `touchedTheRun`, and a replay of the journal comes out flagged the same.

The fixture also describes **buffs** on the avatar and its target (`object.GetBuffs` and its
family answer from it), and colours a script sets through `SetBackgroundColor` show on the
canvas: a run draws what the scripts decided, not only what the XDB says.

**A container behaves as a list.** A scrollable container in the XDB is an empty frame; the
rows go in from script, and until this milestone a run did not show them at all. It is now
modelled in full: `PushBack` / `PushFront` / `Insert` put a widget in as an **element** (and
reparent it into the container, which is why a row is built on some other parent first),
`At(i)` counts **from zero**, `GetElementCount` / `IsContain` ask, and `Remove` / `RemoveAt` /
`PopBack` / `PopFront` / `RemoveItems` take out -- **without destroying**: the element goes
back to its owner, whoever created it. That is what row pools in real addons are built on: the
list is rebuilt without rebuilding the widgets.

The canvas arranges the elements itself, from the container's `widgetsArrangement`
(top-to-bottom, left-to-right, bottom-to-top, right-to-left) and `elementsInterval`: **the
container owns an element's position**, and only its size comes from the element. The window is
the `border` when there is one, the container itself otherwise. Scrolling is
`SetContainerOffset` / `GetContainerOffset` / `GetMaxContainerOffset` and `EnsureVisible`,
which moves the list just far enough to show an element in full and does nothing when it
already is. A container with nothing to scroll reports `IsSliderMin` and `IsSliderMax` at the
same time, as the client does.

None of this switches on outside a run: a container in the document has no elements, and the
editor lays its children out exactly as it always has.

Script and handler errors land in the **Problems** dock with jump-to-line, and
`common.LogInfo`/`LogWarning`/`LogError` go to **Output**.

### The profile: what the addon costs

The client gives an addon no profiler, so "why does my frame stutter" is usually answered by
guesswork. The emulator can answer it outright: it owns **every** entry into the addon's Lua
-- loading a script, an event, a reaction, a `DelayedCall`, the frame handler -- so it can
count how much work goes into each of them.

![The Profile tab after a ModernUI run](images/emulator-profile.png)

The **Profile** tab of the emulator dock. The **Profile the run** box arms the measurement; it
is read when a run **starts** (F5), because the counters are armed together with the sandbox
and cannot be switched on mid-run. Then **Refresh**, and a table of three groups:

- **By handler** -- where the work went: `script <path>` (loading a script, usually the
  dearest single thing a real addon does), `event <NAME>`, `reaction <name>`,
  `frame frame handler`, `delayed DelayedCall`, with how many times each was entered.
- **By function** -- the addon's dearest functions, each named by the file and line it was
  **defined** on (a closure has no other name). Double-click opens that place in the script
  editor.
- **Most-called API** -- an exact count, not a sample: "this handler calls `unit.GetHealth`
  eight hundred times a frame" is a finding, and a rounded number would not be one.

Columns: **Calls**, **Cost** (the function's own ticks, with a bar behind the number
proportional to its share), **Inclusive** (its own ticks plus everything it called; a
recursion is charged once, to the outermost instance). **More statistics** opens three more --
the **median**, **max** and **min** cost of one call: a function that is usually cheap and
does something dear once a second shows up exactly here. **Absolute / Of the run / Of the
group** switches how the Cost column reads: ticks, a share of the whole run, or a share of its
own group (handlers, functions, API calls).

**Who calls whom.** Selecting a function fills two tables under the profile: **Called by** --
where it was called from and how often, **Calls** -- whom it calls itself, with the inclusive
cost of each edge (an API call carries none: LuaJIT sends no return hook for a C function,
only the call). Double-click opens the editor. The same edges sit in the profile's JSON as an
`edges` array -- only between the functions and API names the cap kept; functions there gained
`ticksInclusive`, `median`, `max` and `min`, and every old key stayed as it was.

**Cost in the text.** Once a profile has been taken, the script editor writes each function's
share and call count in grey at the end of its defining line (`12.3% (45 calls)`); the profile
outlives Stop until the next run starts, and the notes go with it -- and while the buffer is
being edited (the lines have moved).

**Notes on the profile's rows.** A measurement dies with its run; what you worked out from it
does not. Right-click a row: **Add Note…** (double-clicking the **Note** column does the same),
and a line of your own text stays beside that function -- "the hot loop, cache the roster",
"called every frame for no reason". A note is keyed by **what the row IS** -- this function of
this script, this API member, this handler -- and never by where it sat: the next run reorders
the rows and the notes stay on theirs. They are kept per addon, beside the breakpoints and the
watches, and come back the next time the addon is opened; an emptied note is a removed one
(**Clear Note** in the same menu).

**The unit is work, not milliseconds: one "tick" = 200 VM instructions.** Deliberately so.
Ticks are a function of the inputs -- two runs of one addon produce the same profile -- so a
profile can be diffed before and after a change and kept in the addon's repository.
Milliseconds cannot carry that; they have a mode of their own on the command line (below).

**Save…** writes the profile as JSON -- the same document the CLI prints.

**Measuring does not change a run -- except for what already depended on addresses.** Over the
earlier 32-addon corpus the run report is byte-identical whether or not it was measured, with one
exception: ModernUI's drag-and-drop registration count reads 38 unprofiled, 34 under
`--profile count`, 36 with `--profile-functions` and 38 again under `--profile time` (measured
on a deterministic build under `setarch -R`). It is the same known drift, within 34..38, that
the replay section below describes: the addon walks its tables with `pairs`, the order of
userdata keys follows their addresses, and the profiler's own allocations move those
addresses. Everything else --
widgets, errors, what ended up on screen -- stays put.

### The debugger: stopping the addon and seeing what it holds

A run answers "does this addon work" and a profile answers "what does it cost". Neither
answers "why did it do that", and the live client has no debugger and cannot have one. The
emulator is the only place one can exist: it owns every entry into the addon's Lua, and it
has the VM's line hook.

![A run stopped at a breakpoint: the stack, the variables, the armed list](images/emulator-debug.png)

The **Debugger** tab in the emulator dock. The **Debug the run** tick arms it; like the
profile's tick it is read when a run **starts** -- a breakpoint in a script's top-level code
has to be armed before that script executes. The tick **follows the session**, not the other
way round: debugging switched on by the saved setting or by an agent over MCP
(`run_start {debugging:true}`) shows in it exactly as a tick put there by hand does.

**Setting a breakpoint:** click the **left strip of the script editor's gutter** (where the
red dots are drawn), or press **F9** on the line. Right-clicking the same dot offers **edit**,
**disable/enable** and **remove** -- and on a bare line, arming one with a condition straight
away.

**The armed list is the bottom table of the tab, and it is where they are edited:**

- the **On** box silences a breakpoint without losing it (its condition and logpoint stay);
  it is the **only** edit that reaches a run already in progress;
- the **Condition** and **Skip** columns are edited in place (a double-click on them opens the
  cell, not the dialog); Skip takes a number and nothing else;
- **Add…** opens the breakpoint editor, where all four kinds are armed -- on a line, on a
  **seam of the run**, on a **call to an API function** (completing over the documented names)
  and on **any error**;
- double-clicking the other columns opens the same editor for that breakpoint;
- the editor is also where a **condition** (`count > 3` -- stops only while true), a
  **logpoint** (`count={count}` -- writes one line into the log and never stops) and
  **skip the first N hits** are set;
- the table's context menu: **Edit / Disable / Remove** for a row, **Remove Breakpoints of …**
  for every line breakpoint of that script, and **Enable All / Disable All / Remove All**;
- a row's **tooltip lays requested beside obtained**: kind, place, condition, skip -- and what
  the run made of them: how often it hit, which file the suffix bound to (the Note column shows
  that too), or why it was refused.

**A condition is asked of all four kinds, and of each where there is something to read.** A
line breakpoint's is asked in the stopped frame. One on an API call or on an error is asked in
the **first Lua frame** -- the one that made the call, the one the error arose in -- not in
the C function, which holds no variable the author wrote. One on a seam is asked in **the
globals alone**: the handler has no frame yet, so there are no locals to read. The same goes
for a logpoint's braces.

**A logpoint is read in the run's log.** A logpoint's line, and the complaint that a condition
did not answer, are written to Output and to the dock console's traffic with the prefix
**"debugger: …"** -- in the window, not only in the command line's report.

In the editor's gutter a breakpoint is drawn by its state: a **filled dot** is armed, a dot
with a **hollow centre** carries a condition or a logpoint, a **grey ring** is switched off, a
**red ring with a bar** was refused by the run.

Everything except the On box takes effect **on the next run**: the debugger goes up with the
run it belongs to, and its list is a copy taken at the start. The log says so at the time.

**Breakpoints outlive the session.** They are remembered per addon and come back the next time
it is opened, and they **ride the text** through edits: insert ten lines above one and both the
dot and the row move down ten lines; delete its line and the breakpoint is retired, which the
log names.

**A dot can be dragged.** A breakpoint put one line off moves with the mouse along the gutter's
strip: press on the dot, drag to the line you meant, let go. The whole breakpoint travels --
condition, logpoint and skip count -- and the table and the settings file follow by themselves.
While the button is down the dot is drawn on the line it is going to. It cannot be dropped on a
line that already carries one: that would have to decide whose condition survives, and nobody
asked for that. A press that never travelled is still the click that takes a breakpoint away.

| Key | What it does |
|---|---|
| **F9** | arm/disarm a breakpoint on the caret's line |
| **F8** | continue |
| **F11** | step into |
| **Ctrl+F10** | step over |
| **Shift+F11** | step out |
| **Ctrl+Shift+F8** | run to the caret's line (a one-shot target; the text's context menu offers "Run to Line N") |
| **Ctrl+Shift+F11** | step out of the frame selected in the stack (not only the innermost) |
| **Ctrl+R** | in the emulator console -- run the last chunk again; **Esc** drops an unfinished chunk, **↑/↓** walk the history |

The keys deliberately avoid F5 and F10: those already run the addon and step a frame, and two
actions on one sequence are ambiguous -- Qt then fires neither. Ctrl+F10 for "step over"
reads as the debugger's pair to F10's "step frame".

**Run to line** arms a one-shot target: the run stops there once and forgets it -- and if
another breakpoint or a step fires on the way, the target is cancelled (the person is looking
at something else now). A target in stripped bytecode is refused out loud, as a line
breakpoint is.

**What a stop shows.** On the left, the **call stack**, innermost first, as **level /
function / file / line**; consecutive frames of the emulator's own C functions fold into one
row, "<N frames of the emulator>", so the addon's code is not lost among them. Clicking a
frame shows its **locals** and its **captured** values (upvalues) on the right. Double-clicking
a frame opens it in the script editor, and the line the run is stopped on is washed yellow.
Right-click on the stack: **Copy Stack**, and **Save Stack as Problems** -- one finding per
frame in the Problems dock, to walk with F6. Below, a **Watch** field: any Lua expression,
evaluated in the stopped frame and refreshed at every stop. Watches are asked again when
**another frame of the stack is selected** too -- they answer for the frame you are looking
at.

**A stop opens the line the author wrote.** A stop on an API call, or on an error raised by a
C function, stands inside that C function, but the editor opens the line of the **first Lua
frame** behind it -- which is the line the breakpoint was set for. A stop on a seam happens
before the handler has a frame, so it opens no file; that the run is stopped is said by the
toolbar: **"stopped: <name>"**.

**The console at a stop answers from the frame.** A line typed into the Console tab while the
run is stopped is evaluated in the **selected stack frame** -- the way a watch is -- and the
answer goes to the log. An assignment to a local does not travel back into the frame (see the
limits below), and the line itself is touching the run: the session is flagged
`touchedTheRun`.

**Values in the text.** At a stop the script editor writes the selected frame's locals in grey
at the ends of lines -- each on the line that declared it (`local`, a parameter, a loop
variable); a local the text never declares lands on the stop line. Clicking another frame in
the stack rewrites the notes for it; they go when the run continues. **Hovering** a name shows
its value and type -- from the frame's snapshot, running no code; a dotted path (`self.count`)
is evaluated in the frame and, like a watch, counts as touching the run. The debugger's answer
outranks the language server's hover and a diagnostic on the line: while the run is stopped,
it is the one that speaks.

**Pinned values.** A hover answers "what is this now"; while stepping, the question is usually
the other one -- "what is this becoming". Right-click a name in the text → **Pin Value of X**:
a small box stays beside that line and is re-read at **every** stop, so you can step and watch
the value change. When the run moves on the box neither vanishes nor empties -- it **dims**:
that is what the value was at the last stop, and the grey says it is no longer live. Pinned
values ride their line as the text scrolls and hide while another script is open; **×** takes
one away and **Unpin All Values** in the same menu takes them all. The item appears only while
the run is stopped and can answer for that name.

**The variables menu** (right-click on the variables or the watches): **Copy Value**, **Copy
Name and Value**, **Copy All**, **Open All in a Window** (a modeless text view, for a bug
report) and the **display formats**: numbers decimal or hexadecimal (`0xff`; fractions stay as
they are), strings as text, with escapes (`"a\nb"`) or as hexadecimal bytes (`61 0a 62` -- the
only way to read a cp1251 literal). A watch's row has **Remove This Watch** in the same menu
-- that one goes, the rest stay.

**Tables open on the arrow**, one level at a time, and so does a watch that answered with one.
Opening a table is a **raw walk** (no metamethods), so unlike a watch expression it does not
count as poking the run: `touchedTheRun` in the report stays false. A large table shows its
first 200 entries and says so in a trailing row, and an arrow opened after the run moved on
answers "the run has moved on" -- a table handle lives exactly until the next resume.

**The canvas is blank in the frame above, and that is not a flaw in the picture.** While the
run is stopped inside Lua the canvas lets go of its graph: a stop nearly always lands in the
middle of building that very graph, and drawing something half-built is a crash rather than a
picture.

**While the run is stopped, Run, Step Frame and the canvas mouse are locked out.** Not
a matter of taste: the addon's frames are on the editor's own stack, and any of those would
run a handler inside a handler. **Stop does work at a stop**, though not the way it works on
a moving run: dropping the sandbox at once would free the graph those frames are standing
on, so it tears the run down through Lua's own unwinding and only then drops the sandbox. At a seam and at an error that also means **the next handler does not start at
all**: short handlers used to get through before the stop reached them.

**A standing run takes no input either.** Clicks and keys on the canvas, and the dock's
buttons -- a reaction, an event, "hit / heal / buff", zone, target, combat and raid, the
scripted fight -- do nothing while the run is stopped: each of them sends the addon an event,
and that event's handler would run on top of the stopped frames.

#### The limit to know first: bytecode

**Line breakpoints only work for addons that ship sources.** Published addons ship
**stripped** bytecode: the `.luac` dump carries `BCDUMP_F_STRIP` (Universe's and
UniverseMeter's flags byte is `0x0a`), and a stripped prototype has no line table at all, so
the line number of every instruction is zero. Such a breakpoint is **refused out loud** -- the
reason appears in the Note column -- rather than armed and silently never firing.

The way around it: copy the addon and lay `Scripts/!sources/*.lua` over `Scripts/`. The
resolver prefers the source, and both line numbers and breakpoints appear.

The other three kinds need no line information and work on bytecode: stopping **on an error**,
**on a seam** (there are six: a script load, an event, a reaction, a `DelayedCall`, the frame
handler, a console line) and **on an API call**. They are armed from the breakpoint editor
(**Add…** in the tab) or from the command line -- in the same words either way.

#### What the debugger does not do

- **An error the addon caught itself does not wake the error breakpoint.** What the addon
  wrapped in its own `pcall`/`xpcall` never reaches the debugger: only an error that got as
  far as the seam stops the run.
- **An expression works on a snapshot of the frame.** A condition, a watch and a console line
  at a stop read the selected frame's locals, but an assignment to a local does not travel
  back into the frame: `count = 0` in the console will not fix the run.
- **A tail call erases the caller's frame.** After `return f()` the stack no longer holds the
  function that wrote it -- that is Lua itself, and the debugger shows the stack as it is.
- **Coroutines, by half.** A breakpoint in a coroutine's body stops, and the frame shows its
  locals. A watch or a console line asked at such a stop is evaluated on Lua's main thread,
  though, and does not see them (it answers `nil`), and stepping across a `resume`/`yield`
  boundary is unverified. The game client itself hands addons no `coroutine` library -- a
  run has one.
- Breakpoints added or changed during a run take effect from the next one -- said above, at
  the armed list.

#### The debugger from the command line

```sh
aas --emulate <addon> --debug \
    --break Scripts/Main.lua:42 \
    --break-error \
    --break-seam event:EVENT_SECOND_TIMER \
    --break-api avatar.GetId \
    --debug-out session.json
```

- `--break <file:line>` -- repeatable; the file is matched by **suffix**, so you can write it
  the way the editor shows it.
- `--break-error` -- stops where the error was raised, with the stack and the locals still
  standing, rather than a line after the fact.
- `--break-seam <kind[:subject]>` -- kind is one of `script`, `event`, `reaction`, `delayed`,
  `frame`, `console`; with no subject, any seam of that kind.
- `--break-api <library.Member>` -- stops on a call into the API. A name the emulator
  installed nothing under is refused out loud: "no API function is installed under that
  name".
- `--break-if <expr>` and `--log-point <text>` attach to the **preceding** `--break*`. A
  logpoint never stops: it writes a line, substituting `{expr}` from the stopped frame. A
  flag's value is not read as a flag: `--log-point "--break-error"` is a logpoint's text, not
  a second breakpoint.
- Any `--break*` (and `--debug-out`, and `--debug-stops`) without `--debug` is a command-line
  error, not a flag ignored in silence.
- `--debug-interactive` -- a REPL at each stop (`c`, `s`, `n`, `f`, `bt`, `p <expr>`, `q`;
  five of them have long names -- `continue`, `step`, `next`, `finish`, `quit`). It turns
  `--debug` on by itself.
  **Without it, stops are recorded and the run carries on** -- deliberately: a gate runs with
  nothing attached to stdin, and a front that waited there would hang for ever.
- `--debug-stops N` -- how many stops before the run is torn down (default 20): a breakpoint
  in a frame handler fires sixty times a second.
- `--debug-out <file.json>` -- the session as a document of its own.

**The debug session is a separate document, like the profile**, and for the same reason: the
run report must be a function of its inputs, and where a person chose to stop is a function of
the person. So `--debug` with `--json` needs `--debug-out`, and `--debug` with
`--profile time` is refused: a stop is a human pause, and a wall-clock profile would charge it
to a handler.

**An armed breakpoint that never fires does not change the run by a byte** -- asserted by the
`cli_emulate_debug` gate. A condition, a watch and a logpoint, on the other hand, **run Lua**
and therefore touch the run; such a session is flagged `touchedTheRun`, and the expression
itself -- a condition, a watch, a logpoint's braces, a console line at a stop -- goes into the
journal (`--record`) as a `probe` verb. `--replay` does **not** run it: the expression read
the locals of a stopped frame, and a replay has no such frame; a replay under the same
breakpoints asks them again by itself. The `eval` verb is left to a console line in a run that
is going -- a replay runs that one, as before.

### The client's common scripts, and the world fixture

The common scripts (`CoreScripts/`, `Scripts/` -- the TWidget layer, the class system, the
reaction dispatch) belong to the game, so the editor cannot ship them: their location is a
setting under **Tools ▸ Options ▸ Emulator** (or **Emulator ▸ Common Scripts Folder…**). Left
empty, a run looks for a `SampleCommon` folder next to the addon.

**They are not loaded for everyone, though.** The client gives its CoreScripts only to an
addon that asked for them -- `useCommonScripts` in the descriptor, which
`common.GetAddonInfo` reports back -- and a run does the same. Most published addons do not
declare it, and that is the ordinary case: such an addon sees the native layer only, and its
`mainForm` is a raw widget rather than a TWidget. The official samples set
`useCommonScripts=true` explicitly and get the whole layer. A run says in its first line which
environment this addon got.

`common.GetAddonInfo` also hands over the fields its card lists "for user addons only", from
the addon's descriptor: `name`, `description`, `license`, `sourceUrl`, `supportUrl` (the
texts of the files the descriptor references), `author`, `version`, `apiVersion`,
`buildTime`. An empty field is an empty string or zero, not `nil`. `autoStart` stays `false`
whatever the descriptor's AutoStart flag says: the card says it is "always false for user
addons".

**The addon's system name is `"UserAddon/"` plus its folder's name.** The card for
`common.GetAddonSysName`: "for user addons it is computed as "UserAddon/" + FOLDER_NAME" --
and that is what a run answers; a graph built in memory with no folder takes the descriptor's
name. The same name is carried by `ADDON_NAME` ("the addon's system name"),
`widget:GetAddonName()`, the "(Addon_name)" of `widget:GetDebugInfo()`, the `addonName` field
of `SCRIPT_ESCSEQUENCE_CLOSE` and a peer's `GetAddonMainForm` in a set of addons.
`common.GetAddonInfo` is asked by it too: its `addonName` and `sysName` are the system name,
`rawSysName` is the descriptor's name, and asking by the descriptor's name answers `false`.
Only `common.GetAddonName()` keeps the descriptor's name. `ADDON_NAME` and a widget's
`GetAddonName` follow it for a reason, not by guess: the client's common scripts
(`AddonBase.lua` in SampleCommon) declare `ADDON_NAME` from `common.GetAddonSysName()`, and
WidgetCore refuses to wrap a widget whose `GetAddonName` differs from `ADDON_NAME` ("Foreign
widget ... wrapping is prohibited") -- so in the client they are one name. In practice:
ModernUI, ModernBossMod, ModernScrollingBattleText and ModernDamageMeter recognise their own
Esc `CLOSE` by comparing `addonName` with `GetAddonSysName()`, and in a run that works exactly
as in the game. The folder may be named in Russian: each of these doors hands out the same
string in the addon's encoding (cp1251 for cp1251 scripts), so the comparisons hold. The
folder's name is the folder's own, not how the command line spelled it: `--emulate .` from
inside the addon gives `"UserAddon/<folder>"`. For the same reason an addon opened from an
archive (`.zip`, `.pak`) is unpacked into a folder named after the archive: otherwise its
system name would be the name of a random temp folder.

That matters when reading the log: `widgetcore::…` warnings and asserts come from the DEBUG
half of those shared scripts, so an addon that never asked for them will not see them in the
game at all.

A **world fixture** is a JSON file describing the situation: the avatar, its target, the
group, the zone. Point the same options page at your own; the built-in one
(`resources/emu/world_default.json` in the sources) is the template:

```json
{
    "zone": { "name": "Novograd", "subZone": "Market square" },
    "avatar": { "name": "Tester", "level": 60, "className": "warrior",
                "health": 8500, "maxHealth": 10000,
                "buffs": [ { "sysName": "FoodWellFed", "name": "Well Fed",
                             "imageRef": "/Interface/Icons/Misc/Food/BoarChop.(UITexture).xdb",
                             "durationMs": 1800000, "remainingMs": 940000 } ] },
    "target": { "name": "Dummy", "player": false, "health": 12000, "maxHealth": 40000,
                "buffs": [ { "sysName": "TrainingWeakness", "name": "Weakness",
                             "positive": false, "stackCount": 3, "durationMs": 20000 } ] },
    "group": [ { "name": "Healer", "level": 60 } ]
}
```

**A fixture holds more than a party.** `raid` is a list of GROUPS, each a list of players (the
avatar is always in the first and is never listed); `mobs` is everyone else standing nearby --
a boss, its adds, a dummy; `followers` on any creature are its pets, mercenaries or turrets.
A zone carries its SYSTEM names as well as its readable ones (`sysName`, `mapSysName`): an
addon that arms in one dungeon and stays quiet in another gates on those, and without them it
will not recognise where it is. A ready-made raid of 25 ships as
`resources/emu/world_raid.json`.

**Experience** comes from an `experience` object at the fixture's root: besides `currentExp`,
`currentLevelExp`, `nextLevelExp` and `extraExp` it may hold `extraExpCap`, `bonus` (the
experience multiplier, 1.0 by default) and `pvpExp`, and `avatar.GetExperience` answers all
of them. `unit.GetClass` answers `greatName` and `raceClassName` only if the fixture gives the
creature `greatClassLabel` / `raceClassLabel`: these are the client's localized strings, and
the shipped world does not invent them.

**Icons are paths into the client's resources.** A spell, ability, context action, buff and
item each take an optional `imageRef`: the path of the client's picture, such as
`/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb`. With a game root and a packs
folder set in the settings, `spellLib.GetIcon`, an ability's and a buff's `texture`, a context
action's `image` and an item's `icon` hand over a `TextureId` with the **real picture** out of
the paks, and `SetBackgroundTexture` puts it on the canvas. The path has to be written by hand:
the client keeps the spell-to-icon link in a binary database nobody has decoded, and icon file
names follow the artist, not the spell. The built-in worlds come with their paths filled in
and checked against the client's paks. Without the game's resources nothing changes: the id is
there, there is no picture behind it, and the run says so once.

**The world is chosen in the dock.** The **World** row offers the built-in ones (ordinary and
raid) and "From a file..."; the choice applies to the NEXT run -- a run already under way
keeps the world it was born in. The Options field stays the default, and the choice is
remembered per addon.

**Save World...** writes what you turned the knobs to back into the file. It EDITS the
document rather than serialising the fixture: the zone and sub-zone, health, mana, rage, the
PvP flag and whether the avatar is in combat are written into the keys the parser reads them
from, and everything else in the file -- including the `_comment` keys that make the shipped
world readable -- comes out exactly as it went in. What the edit cannot carry it says out
loud: a raid assembled with the Raid box is not written back (it invents groups and people no
document named), and a line in the log says so.

**A journal carries its own setup -- and a replay stands in it.** "Journal: Save..." used to
save a record without the world, so a replay ran against whatever file happened to be
configured at playback time. The world's bytes now live inside the journal -- as `--fixture`
has always done on the command line -- and the journal's header (the world, the starting
window, the CoreScripts folder, the fight) is not merely kept but **applied**: by the Journal
row's **Replay...** button just as by `--replay`. The world is the journal's, not the one
chosen in the World row: a journal recorded without a fixture replays in the built-in world
whatever is configured now, and **Save World...** after a replay edits the journal's world.
The window is the journal's starting window; resizes travel in it as entries, as before. The
CoreScripts folder is the one the journal recorded, if it exists on this machine; otherwise
the configured one, with a warning line in the log. Saving after replay ("Journal:
Save...") preserves the entries and upgrades older headers to version 4.

**The world ticks.** Everything the fixture gives a deadline to runs down with the run's
virtual clock: buff rings reach zero and the buff comes off with a real
`EVENT_OBJECT_BUFF_REMOVED` (a permanent aura with `durationMs: 0` never ticks), spell
cooldowns, the global one, context actions and psionic contacts quietly stop at zero -- and
`CanRunAvatar` flips -- an expired letter leaves the box with
`EVENT_MAILBOX_CHANGED_ON_SERVER`, an SOS call and a track finish with their own events,
and an unanswered loot choice counts as a pass when the timer expires. All of it follows the same frame delta the journal
records, so a replay walks the same rings to the same zeros.

### Several addons in one world

Addons talk to each other: ModernUI's gear-score library answers questions asked by an
entirely different addon; a boss mod and a damage meter watch the same fight. A run holding
exactly one addon cannot exercise any of that -- there is nobody to answer.

The **Together** row and its **Addons...** button pick a folder of addons and tick the ones to
run beside the open one. Then the ordinary **Run**: one world, one clock, one fight and one
audience for `common.SendUserModsEvent`. The **Crossings** tab shows which event reached which
addon from which, and how often -- something a single run cannot have at all. The fight
belongs to the set, so the **Fight** row's **Play** button plays it against the shared world;
it used to ask the member on show, which has no fight of its own, and silently played
nothing.

In a shared run, `common.GetAddonInfo("UserAddon/Folder")` reports a loaded peer.
Earlier members receive `EVENT_ADDON_LOAD_STATE_CHANGED` as each new member loads.
An event can carry a widget such as an AOPanel icon. Its recipient can use
`IsValid`, `GetName`, `GetAddonName` and `GetWidgetDesc`. Calling
`mainForm:CreateChildByDesc(p.param.icon:GetWidgetDesc())` creates a local copy
from the original XDB. Destroying the original invalidates the handle and leaves the
local copy intact. The canvas shows one member at a time. Windows in different addons
cannot block each other. Use `common.GetAddonMainForm("UserAddon/AOPanel")` to
access a loaded peer's real form. Look up children, compare `GetInstanceId()`,
check `IsVisible()` or `IsVisibleEx()` and balance `SetOnShowNotification(true)`
with a matching unsubscribe. Compare numeric `GetId()` values within the same
addon. Each observer has its own numbering. Visibility notifications arrive on
a shared step. Reacquire destroyed controls. An addon may update a peer icon via
`SetBackgroundTexture`. Hiding and destroying the peer's controls remain restricted.

The profile, the debugger and the journal answer for ONE run, so a set does not use them: the
journal is empty for a set, and the run says a line about the other two. The debugger does
not watch a set at all, and the armed list does not promise what will not happen: during such
a run the Note column of each breakpoint reads **"a set of addons is not debugged"**.

### A fight, written down

A run without a fight proves an addon LOADS. For a damage meter, a boss mod or a floating
combat text that is not enough: they exist for what happens next. A scenario is a JSON
timeline of what happens:

```json
{
    "name": "Dummy",
    "steps": [
        { "atMs": 0, "do": "target", "target": "Training dummy" },
        { "atMs": 100, "do": "combat", "state": true },
        { "atMs": 500, "do": "damage", "source": "avatar", "target": "Training dummy",
          "amount": [742, 1180, 2310], "ability": "Cleave",
          "repeat": { "everyMs": 900, "times": 40 } },
        { "atMs": 2000, "do": "heal", "source": "Healer", "target": "avatar", "amount": 900 },
        { "atMs": 3000, "do": "buff-add", "target": "avatar", "sysName": "WarriorFury",
          "buffName": "Battle fury", "durationMs": 12000 }
    ]
}
```

The world may set `localization` to `rus` or `eng`. Older fixtures default to `ru`.
Set `farFromParty: true` on a group or raid member to model partial information.
A buff can include `description` for tooltip queries. On `buff-add` the optional
`source` selects the caster. Updating uses the system name and caster together.
On `buff-remove` a source selects that caster's instance. Omitting it
removes the first matching instance. A cast with `emitStart: false` still advances
and finishes. For incoming chat use a roster name or alias as the source,
a numeric or symbolic channel and an optional echo flag, for example
`{"atMs":100,"do":"chat-message","source":"Alice","text":"MBM 2","chatType":7,"isEcho":false}`.

Channel names such as `CHAT_TYPE_PARTY`, `CHAT_TYPE_RAID` and `CHAT_TYPE_GUILD`
use emulator values. An outgoing `CHAT_TYPE_WHISPER` echo requires `recipient`.

**Simulating server responses.** All delays use virtual milliseconds.

- Set `"raidTiming":{"applyDelayMs":120,"notifyDelayMs":350}` in the fixture to
  move the member after 120 ms and notify listeners another 350 ms later.
  Both delays default to zero. Set
  `dropNotification` to true to suppress the change event. A scenario step
  `{"atMs":100,"do":"raid-leader","target":"avatar"}` grants leadership.
- Use `{"atMs":10,"do":"lfg-vote","source":"Alice","durationMs":5000}` to start
  a vote. Optional `roles` and `sysName` specify open roles and destination.
  `lfg-terminate` cancels it. Only the first valid answer counts.
- Set `roles` on a `queues.events` entry or use `queue-role` with its `sysName`
  and a list of `ENUM_LFGRole_*` names. Use `matchmaking` with boolean `state`
  for availability and `queue-visits` with `sysName` and `weeklyVisits` for visits.
  Zero means no visits, null means the server supplied no count.
  In this model `matchMaking.GetMembersRoles(id)` returns the avatar’s roles in the selected queue.
- An item's `useDelayMs` keeps it busy until the transaction completes.
  Use `item-enabled` with a unique item `sysName` and boolean `state` to
  model a lock. Opening a chest consumes the item. The emulator does not
  credit currency rewards. A player's `ratings` can include
  `{"ENUM_RatingArenaType_3x3_Shuffle":{"currentSeason":{"score":1200,"games":8,"wins":5}}}`.

The verbs: `damage`, `heal`, `buff-add`, `buff-remove`, `cast`, `death`, `resurrect`,
`resurrect-offer`, `spark-cost`, `points-announce`, `chat-message`,
`combat`, `target`, `unit-target`, `spawn`, `despawn`. Participants are named, plus two names every fixture
answers for -- `avatar` and `target` -- and a name is resolved when the step RUNS, so a
scenario can hit somebody it spawned itself. `repeat` repeats a step (`everyMs` x `times`) and
a list in `amount` cycles across the repeats, which is how spread is expressed without
breaking reproducibility. **A file with a verb the emulator does not know is refused whole**:
half a fight under the right name is the worst possible answer.

`combat` puts the avatar and the training targets into the fight (and takes them out). An
opponent the fixture holds as a mob -- a raid boss, say -- is named by `target`:
`{ "do": "combat", "state": true, "target": "Бартош" }`. Without it the boss never enters the
fight, and an addon that arms on the boss's `EVENT_OBJECT_COMBAT_STATUS_CHANGED` (a boss mod)
never notices one. And pull once the run's first second is well past: in the emulator, addons
built on AceAddon are enabled on the first `EVENT_SECOND_TIMER`, and a pull before that is a fight
nobody listened to (the shipped raid boss enters the fight at 2200 ms).

Set `"primaryTarget": "Tank"` in a unit's fixture entry to give that unit an initial
target. The step `{ "do": "unit-target", "source": "Boss", "target": "Tank" }`
retargets the boss. An empty `target` clears the target. Use `avatar` to target the
player character. The emulator skips unknown or ambiguous names.

Data rather than Lua, and for that same reason: the same file over the same fixture is the
same fight every time, it can live next to the addon in its repository, and it can be diffed.
The clock is virtual, so a fight advances with the run and never runs ahead of it.

The dock has a **Fight** row: the two shipped scenarios (a training dummy and a raid boss) or
a file of your own, **Play**, and a position showing which step it is on. Beside it, manual
**Hit**, **Heal**, **Buff** and **Stack** on the selected creature, and a **Raid** checkbox
(`raid.Create` / `raid.Disband`). Hit and Heal take off and give back a tenth of the maximum
health, Buff hangs a minute-long test effect on and takes it off again on a second press, and
Stack puts that effect on again with one stack more. All four are recorded in the input
journal (the `poke` verb, together with the name of the blow or the effect): they used to hit
the world past the record, so a run somebody poked replayed as a run nobody had.
The shipped raid fight expects `world_raid.json`: a step
naming somebody who is not there is skipped, so a fight over the wrong world looks like
nothing happening.

**A buff put on again is `EVENT_OBJECT_BUFF_CHANGED`.** The card: "if the parameters of an
existing one are updated, EVENT_OBJECT_BUFF_CHANGED arrives". The same `sysName` from the same
source on the same bearer is the buff already there, with new numbers and the same id, not a
second instance beside it (a stacking debuff used to draw as N copies). The event comes only
when the stack count, the full duration or the remaining duration changed; the countdown
ticking down ("the natural passage of time") sends nothing, and neither do the same numbers
again. The shipped raid fight goes through this too: at 20 seconds the `SparkMelt` debuff goes
on the tank again with 5 stacks. CHANGED is a personal event like the other buff events: with no
claim on the bearer it does not arrive (see "Personal events" below).

Every buff event carries `interfacePriority` (`ENUM_UIBuffPriority`). It comes from an
`interfacePriority` field on a buff in the fixture or on a scenario's `buff-add` step -- the
constant's suffix (`Low`, `Normal`, `Medium`, `High`, `Absolute`); without one it is
`Normal`, which the card calls the default. The `object.GetBuffInfo` card answers the same
constant as `priority`.

### Dragging a window

Addons do not move their own windows unasked: the engine notices that a registered widget is
being dragged and **asks permission**. The script answers `DNDConfirmPickAttempt()` to
`EVENT_DND_PICK_ATTEMPT` and `DNDConfirmDropAttempt()` to `EVENT_DND_DROP_ATTEMPT`; in
between come `EVENT_DND_DRAG_TO` (the cursor moved) and `EVENT_DND_DRAG_OVER` (the widget
under the cursor changed — leaving first, then entering). The **addon** moves the window,
normally `LibDnD` through `SetPlacementPlain`.

In a run this works with the mouse on the canvas: press on the addon's window, drag,
release. The run tells a press from a release (`press` and `release` in the journal), so the
whole gesture is recorded and replays as itself.

A forgotten confirmation is the ordinary mistake here, and in the game it looks like "the
window just does not move", with nothing said anywhere. The dock's **Drag** row reports how
many widgets the addon registered (zero for an addon that vendors `LibDnD` means it never
reached `DnD.Init`) and whether anything is being dragged; **Cancel Drag** breaks off a
gesture a handler left hanging, as the client does when the interface switches modes. The
same number is in the `--json` report as `dndRegistrations`.

If the addon asked for a cursor (`common.SetCursor` -- usually a drag library's call), the
row names its alias: "· cursor “…”" -- and in a run the canvas **wears** that cursor. With a
game root set in the settings (`resources/gameRoot`) it is the client's own cursor file
`Interface/System/Cursors/<Alias>.cur` out of `Interface.Mini.pak`, with its hotspot. There
are 22 of them: `Attack`, `Cast`, `Default`, `Drag`, `Inspect`, `Loot`, `Repair`, `Talk`,
`Trade`, `Train`, `Use` and a `…Disabled` twin of each. The alias is taken as the file name,
case-insensitively -- an inference, not a map: nothing in the client maps alias to file.
Without a game root it is a similar system pointer: `drag` is a closed hand; `use`, `talk`,
`trade`, `train` and `repair` a pointing hand; `cast` and `attack` a cross; `inspect`
what's-this; `loot` an open hand; `…Disabled` forbidden; anything else the arrow. Editing
mode and a stopped run show the editor's normal pointer. A name the client has no cursor for
the run mentions once. The `--json` report has a `cursor` field -- present only when the
addon left a cursor other than `"default"` (a drag abandoned half-way, say).

A drag ends by itself when its source widget stops being visible — including because an
ancestor was hidden.

### Purgatory

Select **Installed client** as the stock UI source, choose **Purgatory** under
**World**, start the run and press **Play**. The dock pairs the fight with the
world. The opening hits show [damage, healing and a points announcement](images/stock-combat-text.png).
After three seconds the avatar takes a [lethal hit](images/stock-death.png).

* To revive on the spot, wait one more second and [accept the healer's offer](images/stock-resurrection.png).
  The offer expires after ten seconds.
* To visit Purgatory, decline the offer or let it expire and press **OK** in the
  death window. Press **Z** to [talk to the Servant of Light](images/stock-purgatory.png).
  You have 100 myrrh. Calling the spark costs 120 until the fight reaches 18 seconds,
  then costs 50. An unsuccessful attempt leaves the balance intact.
* Alternatively, wait 30 seconds from arrival. Once the spark returns, press
  [Resurrect](images/stock-ready.png) to return to the myrrh vendor in Novograd at full health.

For a headless run use `--fixture purgatory --scenario purgatory --ticks 600`.
Replay a recorded journal to reproduce the choices made in the dock.

### Class panels

Choose a class in the world selector and run with **Installed client**. Click the
first three action slots or press **1**, **2** and **3**. Each successful cast changes
a resource. The links show the starting panels and a timed proc for each class.
Use the class identifier in the last column after `class:` in the CLI.

```sh
aas --emulate ./MyAddon --game-root "$GAME_ROOT" --stock-ui client --fixture class:BARD --ticks 60
```

| Screenshot | What to look for | Class ID |
|---|---|---|
| [Warrior](images/stock-class-warrior.png) | Combat advantage and deferred damage | `WARRIOR` |
| [Paladin](images/stock-class-paladin.png) | Light and Purity canons, four barriers | `PALADIN` |
| [Mage](images/stock-class-mage.png) | Fire, ice and lightning | `MAGE` |
| [Bard](images/stock-class-bard.png) | Tempo notes | `BARD` |
| [Druid](images/stock-class-druid.png) | Pet and command points | `DRUID` |
| [Priest](images/stock-class-priest.png) | Fanaticism and a partially filled segment | `PRIEST` |
| [Necromancer](images/stock-class-necromancer.png) | Pet and blood pool | `NECROMANCER` |
| [Engineer](images/stock-class-engineer.png) | Temperature and three mechanism commands | `ENGINEER` |
| [Scout](images/stock-class-stalker.png) | Equipment and combat wounds | `STALKER` |
| [Psionicist](images/stock-class-psionic.png) | Stress, contact, channel and two orders | `PSIONIC` |
| [Demonologist](images/stock-class-warlock.png) | Obsession and four forms | `WARLOCK` |

Use **Shift+1** through **Shift+8** for class commands. You can reassign these
keys in the client hotkey settings. Only commands available to the class have
buttons. For a pet, the first two commands are attack and follow. Enable
`option_swow_detailed_pet_commands` to also see stay, passive, defensive and
aggressive. Click the portrait to select the pet. The demonologist's keys 1–4
with Shift select `Incubus`, `TankDemon`, `AstralHound` and `HumanForm`, in that order.

The `procs_visualization_show` option controls the central effects and action hints.
In a Bard scenario, try the following steps to fill the notes, highlight Solo
and remove the proc before its timer runs out.

```json
{"steps":[
  {"atMs":100, "do":"variable", "sysName":"Drive", "amount":7},
  {"atMs":200, "do":"buff-add", "target":"avatar", "sysName":"Encore",
   "groups":["Proc_Panel03_NoStack"], "gainSpells":["Demo_BardSolo"], "durationMs":2400},
  {"atMs":1800, "do":"buff-remove", "target":"avatar", "sysName":"Encore"}
]}
```

The resource changes are emulator examples. See the [fixture rules](DEVELOPER_GUIDE.en.md#class-mechanics-in-build-630) to customize them.

### Stock windows with an installed client

Set the path to the installed Allods client and choose **Installed client** in the
emulator dock's **Stock UI** row. Start the run and focus the canvas.

The emulator detects the layout when it opens the client. After an update, start a
new run. You can leave the cache in place. In `client` mode, a missing required form
stops startup and the log identifies the problem. In `auto`, the built-in map replaces
each incompatible form, or the whole interface if the database cannot be read.
Choose `map` for a run without importing any stock client resources. Replaying a
client-backed journal requires matching resources.

- **B** opens the bag, **M** the zone map, and **L** the quest log. The minimap
  also has a button to open the map.
- **QuestTracker** below the minimap starts with quests in your zone. The filter cycles through
  zone, world, and current quest. Use the arrow beside a quest to expand its objectives and counters.
  Right-click a title to make the quest current, open its journal entry, or show it on the map.
  [Tracker below the minimap](images/stock-quest-tracker.png)
- Choose a zone from the list at the top of the map. Click a marker to select its objective in the
  list on the right. The current quest shows a search area for outdoor locations with a radius of
  five units or more. A quest ready to turn in shows its return location when one is available.
  In the default world, “Волки Просеки” has two locations in Новоград and a third in Светлолесье.
  [Quest locations on the map](images/stock-quest-map.png)
- **I** opens the character sheet with current equipment and stats. **K** opens
  the Valuables tab. You can choose a title from the avatar's list for the current run.
- Drag an item from the bag to its equipment slot. If it replaces a worn item,
  the old item takes the bag slot freed by the new one. To unequip an item, drag it
  from the character sheet to an empty bag slot.
- **P** opens the spellbook. Use the bookmarks to change sections and the arrows
  to turn pages. Hover over a spell or equipped item for details. In a custom
  fixture, a `spells` entry can set `spellbookPage` to `normal`, `halo`,
  `family`, or `other`. When omitted, entries with `family` go in the family
  section and the rest go in the active spell section.
- Drag a spell from the spellbook or a usable item, weapon, or piece of equipment
  from the bag to an action bar slot. The icon follows the pointer. Drag between
  slots to move or swap actions. Locking the bar or entering combat prevents
  changes to its assignments. A regular click activates the action on release.
  Moving back onto the canvas with the button held resumes the drag.
  Press **Esc** or release outside the canvas to cancel the drag.
  Losing mouse capture also cancels it.
- The hotkey settings accept two combinations per action slot across all 48 slots.
  Defaults come from the installed client's resources. Slots 1–12 use **1** through
  **0**, **−**, and **=**. Slots 13–24 add **Alt**, and slots 25–36 add **Ctrl**.
  Fixture bindings take precedence. Each slot shows its first combination. A number
  on a spell icon shows the seconds until it can be used again. The action bar and Lua
  casts share the cooldowns on the run's virtual clock.
- Activate a spell with a cast time from the action bar. The stock **Castbar** shows
  its name and remaining time. To set the cast time in a custom fixture, use
  `prepareDurationMs` on the spell. In the **Raid boss** scenario, target Бартош.
  His target frame shows «Призрачный взрыв» from 10 to 14 seconds. Switching away
  and back shows how far the cast has progressed.
  [Player cast bar](images/stock-castbar-player.png) · [Target cast bar](images/stock-castbar-target.png)
- In **Raid boss**, **BossPlate** appears when Бартош enters combat at 2.2 seconds.
  Click his health bar to target him. Switching targets leaves the bar visible.
  Drag the three dots above it to move the panel. In custom fixtures, set
  `"bossPlate": true` on entries in `mobs`. Each living boss in combat gets a row.
  The row disappears when the boss dies, despawns or leaves combat.
  [Boss health bar](images/stock-boss-plate.png)
- Right-click your portrait and select **Проверка готовности** (Ready check).
  Party leaders, raid leaders and raid assistants can start a check. Respond in
  the countdown dialog. **Esc** declines. Each question mark on a member frame
  changes to a check mark or a cross. After one second of virtual time, all other
  participants still in the party or raid answer yes. Advance the clock if the run
  is paused. Chat lists anyone who declined or did not respond.
  [Ready check dialog and raid frames](images/stock-ready-check.png)
- **Enter** opens the chat input and sends a line. **/** starts a slash command.
  Up and Down recall earlier lines, and **Esc** closes the input. Plain lines appear
  in local chat. Addons receive their slash commands.
- **Esc** closes the last opened window or opens the game menu. Use its settings
  window to change window and action bar shortcuts. **Apply** and **OK** commit changes
  for the current run.
- In the **Raid boss** scenario, the raid frames show each group's members and
  their health. Click a member's frame to target them.
- Right-click a party or raid member’s frame to open their menu without changing targets.
  You can whisper to the player, inspect them, add them as a friend or ignore them.
  Leaders can **transfer leadership**. Raid leaders can also appoint or remove assistants
  and a loot master. Several players can assist at once. Appointing a new loot master
  removes the right from the previous one.
  [Raid member menu](images/stock-raid-menu.png)
- Drag one raid member onto a member of another group to swap their positions.
  Drop on the **+** at the end of a row to move the player without a swap.
  During a drag, the sign appears in other groups with fewer than six members.
  Press **Esc** to cancel. These controls are available to the leader of a manually
  formed raid. Your own frame stays first in the first group.
  [Moving a member between groups](images/stock-raid-drag.png)
- A party shows up to five member frames. The interface settings can hide them
  or switch the party to raid frames. If the selected unit has a target of its
  own, that target gets a frame too. Click it to select that unit.
- By default, **O** opens **Friends and ignore list**. On either tab, click Add, type a name
  and press **Enter**. To remove someone, select the row and click Remove. **Esc** cancels
  the dialog. If an addon removes the selected player first, the confirmation dialog
  closes automatically. Member menus, `social.GetFriendList()` and `social.GetIgnoreList()`
  reflect the changes.
  [Adding a friend](images/stock-social.png)
- Each page holds 15 entries. Click the name or comment heading to sort, then click again
  to reverse the order. The friends tab also supports sorting by status, level and location.
  You can hide offline friends and click the speech bubble to start a whisper. The class
  column uses players present in the test world. A star marks a best friend. Select an online
  best friend and click Teleport to change the Return button and the results of
  `social.CanTeleport()` and `social.CanReturn()`. The emulator keeps your coordinates unchanged.
- Select **Workshop** and run your addon with the installed client interface.
  Press **B** and right-click the hammer or mortar in your bag. You can also use
  **Shift+K** or **Shift+H**. Both shortcuts can be reassigned.
- In the [crafting book](images/stock-craft.png), choose Целебный отвар. Click **Auto fill**
  or click individual material slots to fill or clear them. Press **Start**.
  In the [dice game](images/stock-dice.png), click up to two dice to lock them and
  reroll the rest. Three sixes produce Чудесный отвар. Click **Take result**.
- Restart Workshop for [alchemy](images/stock-alchemy.png) if you used both herbs.
  Select Лечебное зелье and click **Start**, then **React**. Turn the second drum
  down once. Click the starred result in the [middle row](images/stock-reaction.png)
  and press **Collect**. The potion stack grows from four to ten.
- **Esc** hides the window and preserves your game. Finish or cancel a game with
  materials in its slots before switching professions. Collection consumes the
  ingredients. If your bag is full, clear space and collect again.
- Press **Ctrl+M** for the [group finder](images/stock-lfg.png). On **PvE**, select
  Подземелье Тэпа, choose one or more roles and click **Join**. Closing the window
  keeps the search running. Click **Leave** to cancel it. You can search for
  Астральный сектор, but departure requires a group. **Depart** records the
  destination in the emulator. Moving the character and granting rewards require
  a game server.
- On the [PvP tab](images/stock-pvp.png), select Яр and click **Leave**.
  The default world starts with the avatar in this queue. Leaving it keeps a
  PvE search running. Select Арена 3х3 to see why it is unavailable. The emulator
  lets you browse battles and leave queues set up in the world. Joining a new
  PvP queue and matching opponents are unavailable.
- Select **Yar** as the world before starting the run. This selects **Yar battle**
  as the scenario. Run the addon with the client UI and click **Play**.
  Drag the [checkpoint panel](images/stock-battlegrounds.png) by its clock.
  Hover over a point for attacker and defender counts. The Mill tooltip also
  shows the linked Tower. From the fifth to the ninth second, capture of the
  Bridge freezes with six seconds left.
- Click a team score or press **Shift+B** to open the [scoreboard](images/stock-scoreboard.png).
  The emulator adds this shortcut. Rebind it under `Interface.ToggleScoreBoard`.
  Click a column heading to change the sort order and use the mouse wheel to scroll.
  **Step away** hides the checkpoint panel while the battle continues.
  Click **Return to battle** on the scoreboard to see the points again.
  After 60 seconds the [results](images/stock-results.png) open once.
  Close with the cross or **Esc**, then press **Shift+B** to reopen.
  Start a fresh run to play another battle.
- Press **H** for the [day schedule](images/stock-calendar.png). Times follow
  the world clock in UTC. In [month view](images/stock-month.png), click a date
  above the timeline or use the small calendar on the right. The arrows move
  by day or month. The middle button returns to today. Type «урожая» to filter
  by name. Click the zone field to cycle through locations. Use the controls on
  the right to filter by active status and event type. Click a heading to sort
  by level, name or location. **Reset filters** also clears the search field.
- Click Праздник урожая to see its [description, schedule, counter and rewards](images/stock-event.png).
  When a row says “hourly view”, a mark means that at least one interval falls
  in that hour. Open the event for exact times. Scroll long lists with the wheel.
  **Esc** releases the search field, closes the details or closes the calendar.
  To change the shortcuts, rebind `Interface.ToggleLFG` and `Interface.ToggleCalendar`.
- Press **N** for [talents](images/stock-talents.png). Change the shortcut for
  `ToggleTalents` in the interface settings. The numbered tabs preview specializations.
  Activate an unlocked specialization to edit it. Select a base talent, switch to any
  of the three ruby grids and select a ruby. Hover to check the rank and requirements.
  **Reset** clears your pending choices. **Apply** learns them. In the default world
  the first talent and ruby leave 11 talent points and three rubies.
- Click the [emote or mood button](images/stock-emotions.png) beside chat. Click an icon
  or type `/wave`, `/привет` or `/sit`. Outside combat you can drag an icon onto an unlocked
  action bar and use the slot or its key. Clear the active mood from the mood panel.
- Right-click Лекарь’s party frame and choose **Trade with player**. For an
  [incoming invitation](images/stock-invite.png), select Лекарь in the dock and click
  **Trade invite**. Accept or decline the invitation.
- The [trade window](images/stock-trade.png) shows your five slots on the left and
  the other player's offer on the right. The default world starts with two potion stacks
  on your side. Click a stack to withdraw it or drag a bag item onto a free slot.
  Enter gold, silver and copper, agree to the offer, wait for the other player and
  confirm again. When paused, advance one frame after each action. Changing the offer
  resets both players' approvals. **Esc** cancels the trade.
- To [split a stack](images/stock-split.png), open the bag (**B**) and drag the 12 potions
  to a free slot. Hold **Alt** as you release the mouse. Set the quantity and press
  **Enter** to accept or **Esc** to cancel. **Shift** moves one item and **Ctrl** moves
  half, rounded down. These gestures also work within the deposit box. Moving between
  the bag and the deposit box transfers the whole stack.
- At Торговец Ждан, **Shift**-right-click the rope to [choose a quantity](images/stock-buy.png)
  and see the total price. For example, 21 ropes cost 3,150 copper and fill two empty
  slots. The purchase requires enough money and space for the entire order.
- The [context bar](images/stock-context.png) shows up to eight actions in priority
  order. Click an icon or use **Z**, **X**, **C**, **V** and the same keys with **Ctrl**.
  You can rebind them in the shortcut settings. Hover for details. A countdown shows
  when an action can be used again.
- In the default world, click the amount or an item in the [loot bag](images/stock-loot.png)
  to collect it. The arrows switch between pages of four slots. The ring is on page two.
  **Esc** or the cross closes the bag without taking anything. A full inventory or an
  ownership limit leaves the item in place. Collecting the last entry closes the bag.
- In a [group roll](images/stock-roll.png), choose **Need**, **Greed** or **Pass**.
  Only players who chose Need roll if anyone chose it. Otherwise those who chose Greed
  roll. In **Raid boss**, keep Бартош selected until the killing blow at 63 seconds.
  The other players have passed on the two idols. Pass too, or wait 30 seconds, then
  press **Z** to open the bag. Click the stack to collect both idols. You can close
  the bag and return to the corpse for anything left inside.
- In [master loot](images/stock-master.png), select a recipient and click **Award**,
  or choose **Roll** to let the group decide with the remaining time. If the timer
  expires first, nobody gets the item. If you win with a full bag, free a slot and
  advance virtual time to receive the original stack. Each type shows three offers
  at once. Queued offers share the same running clock.
- Press **Z** or right-click an available NPC’s portrait and choose **Talk**.
  In the [conversation](images/stock-npc.png), click an answer or go back to the opening
  line. Торговец Ждан offers trade, bank access, mail and the Новоград auction house.
  **Esc** returns from a service to the conversation. Press it again to leave.
- In [Trade](images/stock-vendor.png), switch between stock, buyback and second-hand
  items. Click a product to buy it. Right-click a bag slot or drop its contents onto the
  vendor to sell the entire stack. Selling the 12 healing potions in the default bag
  earns 1,800 copper. Buy them back on the second tab to restore the stack.
- In the [inbox](images/stock-mail.png), open a message to read it. Click its money
  or an attachment to collect it separately, or take everything. Use the checkboxes
  to collect or delete several messages. Confirm a return or deletion below the list.
  **Esc** cancels the confirmation. The first reward brings your balance to 1,379,250
  copper if you started in the default world and made no other transactions.
- In the [auction house](images/stock-auction.png), enter a name or set filters and
  press **Enter** or **Search**. Click a heading to sort, then click again to reverse.
  Scroll to see the last two of ten results and use the page arrows for the next ten.
  Select a lot to bid or buy it out. Drag a bag item onto the item slot or right-click
  it in your bag, set the prices and duration, then create the auction. Review bids
  and cancel your own listings on their tabs. Advance virtual time to receive replies.
  Auction settlement, item transfer and delivery by mail are outside this simulation.
- Press **J** to open the [stable](images/stock-stable.png) with the installed client UI.
  Rebind `ToggleStable` in the interface settings. Press **Esc** or click the cross to close.
  The two sets of arrows page through 14 mounts and nine skins at a time. Selecting a mount
  changes the preview. A star marks the active mount. Clicking an available skin for that
  mount applies it immediately.
- Use the portion arrows and click **Feed**. The default warhorse needs one portion to reach
  full satiation, leaving 11 of the original 12. The [mount frame](images/stock-mount-plate.png)
  shows current and maximum health. A hungry mount displays a warning if it can be fed.
- Outside combat, unlock the action bar and drag a mount, a skin, the metamorph or the
  [exoskeleton](images/stock-exoskeleton.png) icon onto a slot. The mount follows its current
  skin. A skin slot remembers that particular look. Press **Esc** to cancel a drag.
  Click the slot or use its key to [summon](images/stock-mount-cast.png). The current mount
  stays active until the cast ends. The horse takes three seconds of virtual time and the
  exoskeleton takes 1.5 seconds. Activate the same slot again to dismount.
- **G** opens and closes the guild window. You can rebind it in the interface settings.
  The [overview](images/stock-guild.png) shows the guild leader, membership and online
  counts, guild and season progress, and your rank, loyalty, authority and fame. Click
  the edit button beside the description or news heading. **Enter** adds a line.
  Use the save button to apply changes or **Esc** to discard them. If the world omits
  `guild`, the window shows that your character has no guild.
- In [Members](images/stock-guild-members.png), scroll with the wheel and click a heading
  to sort. Click again to reverse the order. Clear **Show offline** to hide offline players.
  Select a row to read the note below the list. Right-click to whisper, edit the note,
  or promote or demote the member one rank. Your rights determine the available actions.
  In the default world, right-click Тихомир and choose **Promote** to make him a veteran.
  Run `guild.GetRank(guild.GetMember(userMods.ToWString("Тихомир")))` in the console.
  The first return value is now `2`. Replaying the journal repeats the promotion.
- The stock **Buffs** form shows effects on the player, target, target’s target and party.
  The bottom number on an icon is its stack count. The top number is the remaining time
  in seconds. Hover for the effect name. Right-click a removable positive effect on your
  character and confirm to remove it. The **Show party buffs** option controls party effects.
- Right-click the handle to the left of the player’s, target’s or target’s target’s effects.
  Use the menu to separate or combine positive and negative effects, or reset the panel.
  Choose **Unlock** and drag the handle with the left mouse button to move the panel.
  The small button above the handle expands or collapses the list. Each panel keeps its
  position when `Buffs` reloads during a run. Replaying a journal reproduces the layout.
  A new run starts with the client’s default positions.

[Combined effects panel](images/stock-buffs-combined.png) · [Separate panels after moving debuffs](images/stock-buffs-split.png)

The journal records the key combination and typed text in a `keystroke` entry so
replay reproduces both shortcuts and typing.

### The keyboard: edit fields, Enter, Esc and Tab

In a run **the canvas is the player's keyboard**. Printable characters, Backspace, Delete,
the left and right arrows, Home and End go to the field that holds the focus; **Enter, Esc,
Tab and Shift+Tab** go to whatever answers them in the client. The editor window's shortcuts
do not take these keys away from the canvas, and Tab does not move Qt's focus off it. All of
it is recorded in the input journal and replays.

- **Focus.** A click on an edit field gives it the keyboard; a click elsewhere does not take
  it away -- nothing documents such behaviour. Every focus change -- by a click, by Tab, or by
  a script's `SetFocus` -- arrives as a `reactionFocusChanged` pair: `active = false` to the
  one that lost it, `true` to the one that got it. A focus change made from inside a handler
  of those reactions sends no pair of its own. A widget destroyed with `DestroyWidget` loses
  the focus, and `SetFocus(false)` on a widget without the focus no longer takes it from
  whoever had it.
- **ReactionChanged** arrives on the player's edits (typing, Backspace, Delete) --
  not on a script's `SetText` and not on the caret moving.
- **Enter.** In a single-line field (`EditLine`) it is that field's `ReactionEnter`; in a
  multi-line one it is a line break -- the card: "the Enter key moves input to a new line".
  Enter opens stock chat when no field holds the keyboard. In Widget map mode it
  focuses the dock's "Chat:" line.
- **Esc.** A field that declared `ReactionEsc` takes the key. Otherwise Esc goes to the Esc
  manager: it closes the highest of the locks the addon holds, sending
  `SCRIPT_ESCSEQUENCE_CLOSE {addonName, rank}`, where `addonName` is the system name
  `"UserAddon/<folder>"`, the one `common.GetAddonSysName()` answers (that comparison is how an
  addon recognises its own lock; see "The addon's system name"). The addon must answer
  `userMods.NotifyEscSequence(false, rank)`; one that does not is banned from the manager
  until the game restarts, and the run does the same: one remark in the log, and from then on
  the manager sends that addon nothing.
- **Tab / Shift+Tab** go round the ring of shown, enabled widgets whose `TabOrder` is above
  zero (the card: "0 by default (takes no part in the traversal)"): lowest first, ties in
  tree order. From "nobody has the focus", Tab lands on the first and Shift+Tab on the last.

The four new field reactions -- Enter, Esc, "text changed" and "focus changed" -- are in the
dock's reaction list and in the `--exercise` pass, where a focus change is sent as a pair, the
way a hover is.

### A window of another size

A run is born **one to one** at the 1920×1080 reference (the reference, real and virtual
sizes equal), and the window then becomes the chosen one -- the same step `--screen WxH` takes
on the command line. The choice is the dock's "Window:" or Emulator ▸ Game Window; the default
is **Auto**: the window of the monitor the editor is on (in physical pixels -- at 150% scaling
a 2560×1440 monitor stays 2560×1440), on each axis no larger than 1920×1080 and no smaller than
1366×768, the game's smallest window. A 4K monitor gives 1920×1080, a 1600×900 one 1600×900, a
1280×1024 one 1366×1024. The run log's "game window W×H" line says which window it came to. A
journal replay does not read the choice: it starts in the window its header records and
replays the recorded `resize`. A headless `--emulate` knows no monitor and starts at 1920×1080
(or at `--screen`).

The canvas of a run fits **the whole game screen**, not the addon's widgets: you see where on
the screen its windows stand. The fit follows the canvas being resized (a dock opening, the
window maximised) until the camera is panned or zoomed by hand (in a run that is Ctrl+wheel:
the plain wheel and a double click belong to the addon). To fit again, **View ▸ Fit All**
(Ctrl+Alt+0).

The window can be changed mid-run from the dock's "Window:" combo, the Emulator ▸ Game Window
menu, with `--screen WxH` on the command line and with the MCP tool `run_resize`. That is the player resizing the window: a new
real size in pixels → the virtual screen by the rule of the `common.GetPosConverterParams`
card → a re-layout → `EVENT_POS_CONVERTER_CHANGED`. The event arrives **after** the re-layout,
so a handler reads the new numbers already.

The card's rule: "if the window is wider than 16:9, the virtual height equals the reference
one and the width is computed from the height … and the other way round … The virtual screen
size can never be smaller than the reference". A 1280×1024 window over a 1920×1080 reference
is a 1920×1536 virtual screen, one pixel being two thirds of a virtual unit; a 2560×1080 window
is a 2560×1080 virtual screen. `GetPosConverterParams` hands over all three sizes, and
`GetRealRect` and the cursor coordinates in reactions and drag-and-drop events are real
pixels. 29 of the original 32 addons refer to this, and an addon's layout at somebody else's
resolution or aspect ratio could not be seen at all before.

While a run is on the canvas, the canvas lays its graph out in the run's virtual screen rather
than at the toolbar's resolution: otherwise a window anchored to the right or bottom edge
would be drawn somewhere other than where its clicks land. Stop gives the canvas back the
editor's resolution. A set of addons has one window: a resize reaches every member. A size no
window can have (zero, infinite, beyond 16384) is refused before it reaches the journal; an
accepted one is recorded with the `resize` verb.

**A widget placed with `WIDGET_ALIGN_LOW_ABS` stands where the client would put it.** Such a
widget's `Pos` and `Size` are both real pixels. The `GetPosConverterParams` card: both
coordinate systems "are used to give the positions and sizes of widgets", and real units
"only for those widgets placed by WIDGET_ALIGN_LOW_ABS". A run and the canvas lay such a
widget out as pixel / (real pixels per virtual unit), so after the "Window:" combo,
`--screen` or `run_resize` it stays where the client would put it, and `GetRealRect` and
`GetSmartPlacementPlain` read back the pixels it was placed in. One divergence is written
down: the LibDnD ModernUI vendors reads such a widget's `sizeX` as virtual units -- a run
follows the card, not the addon.

### Personal events: why a bar may never update

Ten events are not broadcast. Damage, healing, the four buff events, health and two manas are
produced only for objects somebody has claimed -- `common.EnablePersonalEvent( event, id )`,
or automatically when `common.RegisterEventHandler` is given a filter naming an object. A
forgotten claim is the ordinary reason for "the bar does not update in the game and there is
no error anywhere".

The run does the same, and SAYS so: `EVENT_... for <name> was not delivered: no personal event
claimed for it`. Once per pair -- the lead the game never gives you. It is the emulator's
remark, not the addon's words: in Output it goes to the emulator's category (see "The
emulator's remarks" below).

So that a run is not stricter than the game, the emulator plays the rest of the interface: the
stock frames hold claims on the avatar and its target, so an addon subscribed to damage with
no filter at all still sees the avatar's fights, here as in the game. Everything else has to
be asked for. Claiming an event outside the closed set of ten raises, as the engine does.

### Effects: sequences, algorithms, rotation and text scale

**All five kinds of effect show on the canvas.** Opacity, movement and resizing always did: a
bar an addon fills with `PlayResizeEffect` fills here too. Now the other two draw as well.

- **Rotation** (`Rotate`, `PlayRotationEffect` and its sequence). As the card puts it: "the
  BackLayer and FrontLayer textures turn about the widget's centre, counter-clockwise" --
  counter-clockwise as seen on screen, about the widget's centre even when the texture does
  not fill the widget. Only a `WidgetLayerSimpleTexture` layer turns ("rotation is only
  possible for layers with WidgetLayerSimpleTexture"), but on every layer of the widget
  ("turns the textures on all layers", the `Rotate` card): a button's face in its current
  state too, when it is a simple texture. Nine-slice layers, animated layers and text stay
  upright, and `Rotate` leaves the children alone altogether. The turned texture is cut to the widget's own box unless the widget declares
  `clipContent=false` -- the card: "to keep the textures from being cut off, the widget must
  have the clipContent = false flag". That holds whatever the "Clip like the game" checkbox
  says: it is the widget's own texture being cut, not the children that checkbox is about.
  `GetRotation` answers with the widget's own angle and no longer says a stand-in line.
- **Rotating a subtree** (`RotateWithChildren`, `PlayRotationWithChildrenEffect` and its
  sequence). `RotateWithChildren(self, angle)` is now there: its card's heading is misspelled
  "RotateWithChildrenChildren", which is why it used to be missing. It and the effect turn the
  widget's **whole subtree** -- the effect applies, by its card, "not only to the target
  widget but recursively to its children": the BackLayer and FrontLayer simple textures of
  the widget and of every descendant turn counter-clockwise about the root widget's centre.
  `RotateWithChildren` remembers that centre AT THE CALL -- the card: they "rotate about a
  'remembered' point on the screen... after a move this function has to be called again" --
  while the effect turns about the widget's current centre. The point is remembered **on the
  screen**, in real pixels, so resizing the game window mid-run does not shift the point the
  subtree turns about; calling it again (as the card says to after a move) remembers the point
  anew. As the cards say, only the
  layers' geometry turns -- of simple textures, a button's face included (the card: "tried
  only on panel and button"), so a button in a turned panel does not come apart into a turned
  back and an upright face. Text stays upright, a nine-slice does not turn (it has no one quad
  to turn), and a click or a hover hits the original rectangles ("hit tests of the cursor use
  the original rect"). A turned layer is cut to its
  own widget's box unless that widget declares `clipContent = false`, and the card says to
  drop `clipContent` on the base widget "(and on the children too)": a child carried out of
  its own box disappears otherwise. The last call decides: `Rotate` or `PlayRotationEffect`
  after a subtree turn turns the widget's own textures only again.
- **Text scale** (`SetTextScale`, `PlayTextScaleEffect`). A `TextView`'s text is stretched
  about the widget's centre: the card supports "only strictly centred text (alignx=center,
  aligny=middle)", and for such text that is exactly where the glyphs are. Text aligned
  otherwise is scaled the same way by a run, although the card promises it nothing. One
  raster is stretched whole, so enlarged text is blurred -- the very blurring the card warns
  about. The text of buttons and edit fields is not scaled; a scale of 0 draws no text at all.

`Rotate` and `SetTextScale` refuse `NaN` and infinities -- the previous value stays, and the
addon never reads back a number the canvas could not draw.

**Sequences** (`Play…EffectSequence`) read their table the way the `PlayEffectSequence`
template describes it. Besides `showOnStart` and `hideOnFinish`, which were read before, that
is `cycled`, `sendStepEvent`, `sendFinishEvent`, `eventLabel` and `startOffsetMs` -- in their
place a run used to read a `needEvent` field that does not exist.

- `sendStepEvent` -- `EVENT_EFFECT_SEQUENCE_STEP {wtOwner, effectType, step, label}` after
  every step "but not the last"; `step` is the finished step's number, from one.
- `sendFinishEvent` -- `EVENT_EFFECT_SEQUENCE_FINISHED {wtOwner, effectType, label}` at the
  end. A numeric label arrives as a string: it is "converted to a string".
- `cycled` -- the sequence goes round until it is interrupted; it has no last step, so the
  step event comes on every lap (two laps inside one long frame are two events). A sequence
  of zero-length steps does not go round -- the frame would spin forever.
- `startOffsetMs` -- start part-way in: the offset is taken modulo the sequence's full length,
  and the steps it skipped are not announced -- they were jumped over, not played.
- `needEvent` in a sequence table is not a field: the client does not read it there, a run
  does not honour it either and says so once, naming the real field -- `sendFinishEvent`. On
  a single effect `needEvent` is the sixth argument and still orders `EVENT_EFFECT_FINISHED`.

UniverseMeter's whole timer rests on a cycled fade sequence with step events: the meter used
to load cleanly and never update once; now its timer ticks.

**`EA_*` algorithms** -- `algoDesc` as a number or as a table with a `type` field, on a single
effect and on every step of a sequence. `EA_MONOTONOUS_INCREASE` (and no `algoDesc`) is even;
`EA_SYMMETRIC_FLASH` goes to the finish value by half time and back, so the step ends where it
began and the next step carries on from there; `EA_ACCELERATED` starts from rest, with the
square of the time. The other fields of an `algoDesc` table (`from`/`to` for acceleration, say)
a run does not read.

**Taking effects off.** `FinishAllEffects` ends all five kinds -- rotation and text scale used
to survive it. `DestroyWidget` takes the effects off the whole destroyed subtree: an effect on
a destroyed widget used to go on writing into it and announce it at the end.

### Checking a Lua API call

The release includes the client 18.0 API registry and Lua checks. You can run
a check from the extracted archive without installing the game client.
On Linux, run

```sh
./aas --api-conformance --card group.IsLeader
```

On Windows, open PowerShell in the editor directory and run

```powershell
.\aas.exe --api-conformance --card group.IsLeader | Out-Host
```

In version 0.44.0 this selects `functions/GroupIsLeader.md` and runs two checks.
To check two libraries together, replace `--card group.IsLeader` with
`--subsystem group --subsystem raid`. Add `--json` to see the scenarios,
results and reference revision.

| Status | Meaning |
|---|---|
| `passed` | The listed scenarios passed. Other inputs may produce different results. |
| `native-required` | A QtTest case from a developer build is also required. For example, `containerLib.MoveItem` tests a transfer into a nearly full stack. |
| `needs-client-probe` | A comparison with the game is needed. One example is `itemLib.GetCategorySysName`. |
| `no-producer-found`, `delivery-only` | Delivery of a test payload and generation of an event by a world action are checked separately. Neither status confirms that the emulator generates the event. |

See the [status guide and instructions for client checks](API_COVERAGE.en.md)
for details. If Output shows `not implemented by the emulator: <name>`,
check the client 18.0 card. Older addons may call a removed API.

In release 0.44.0 the built-in checks report `native-required` for 287 cards.
To include QtTest results, follow the [developer guide](DEVELOPER_GUIDE.en.md#91-lua-api-coverage-and-how-to-check-it-again)
and run the full suite from source. External CoreScripts checks also use
SampleCommon.

### What the emulator does not do

**Every enum constant the cards list is declared** -- mixed-case ones included. The name list
behind that answer only took names in CAPITALS, so 216 constants such as
`ENUM_InterfaceToggle_Target_All`, `AFCT_And` and the whole of `ENUM_UIBuffPriority` were
declared by nobody: an addon read `nil` where the card promises a number. Each one is now a
global, the values within one enum are distinct, and `ENUM_UIBuffPriority`'s run in the card's
order, because the card "guarantees a strict order (they can be compared as numbers)". The
list itself is regenerated with `--api-names` (see "Generators from the API cards" below).

**The client's stock interface is modelled from the client's own map.** An addon reaching for
someone else's window through `common.GetAddonMainForm("Plates")` gets a form holding the
children the client's form holds: `Plates` has `Avatar`, `Party`, `Pet`, `Target`,
`TargetsTarget` and `Mount`, and `Party` has five member plates `Member01..05`. The map comes
from two client sources: the registry of stock addons with their z-order priorities, read out
of the prelude `AddonBase.lua`, and the widget tree, read out of a walk of the live client
(139 forms, 7097 names).

What that changes:

- `GetAddonMainForm` answers **by its card** rather than always with a form: `nil` when no
  addon of that name exists (a typo no longer produces a working window), `false` when the
  addon is **unloaded**;
- `GetChildUnchecked` and `GetNamedChildren` finally agree with `GetChildChecked`: the first
  two used to miss children that really exist, so an addon feature-detecting a stock widget
  believed it was running in a client without one;
- `common.StateLoadManagedAddon` / `StateUnloadManagedAddon` / `StateReloadManagedAddon` and
  `GetStateManagedAddons` work over that registry -- the mechanism addons like ModernUI use to
  replace the stock interface. `Castbar` and `Buffs` can be unloaded; `Player` and `Group`
  cannot, because they are not managed addons, exactly as in the game.

In **Widget map** mode the forms are invisible stand-ins. With the installed client,
stock windows follow the world state. For example, `ContextPlayerTrade` shows
`ParentForm` while a trade is active.

**The map can carry classes.** A `stock_forms.txt` row has an optional second column -- the
widget's class as `apitype()` spells it. A mapped node stops being a guessing panel and
becomes a real widget of its class: a stock container answers a real
`GetElementCount`/`At` instead of the stub wall. Classes come from a NEW walk of the live
client: `scripts/walker-addon/` holds a ready walker addon with instructions (README.md) --
it writes `AOUIWALK<TAB>path<TAB>class` lines into the client's log, and
`scripts/build-stock-interface.py` takes that dump as its fourth argument. Until such a walk
happens, the classless map behaves exactly as before.

How strictly is chosen with `--stock off|lenient|strict` (`lenient` by default). The dump is
incomplete -- seven forms in it have no children recorded and 44 registry names were never
walked -- so by default a name the map does not know is still minted and reported, and the two
sentences differ on purpose: "no map of this form was captured" is our gap, "the client's own
interface has no such child" is a finding. `--stock strict` refuses on the second.

Not modelled: networking and saving settings to disk (they live in the run's memory). Texture
rotation and text scaling are now DRAWN -- all five kinds of effect show on the canvas, with
the caveats of the "Effects" section above (only the geometry of simple textures turns -- a
widget's and a subtree's alike -- and text stays upright; only a `TextView`'s text scales).

Calls whose effect lies outside the run are accepted, and the run **says once what it did not
do**: `common.QuitGame` (the run goes on), `MakeUserScreenshot` (there is no game window to
photograph), `PlayMusic` (there is no music bus) and `HitFrameHandler` -- frame handlers run
once a step on the virtual clock, and an extra frame at a script's request would make a replay
disagree with its recording. `common.SetCursor` is now worn by the canvas in a run -- as the
client's cursor out of its paks or a similar system pointer (see "Dragging a window").

**Sound is modelled -- but there is no sound.** An addon gets its own group of sound resources
(`common.GetAddonRelatedSoundGroup`), takes a `Sound2DId` out of it and makes a `Sound2DLua`
whose nine methods all work: is it playing, is it paused, is it muted, how loud. All of that
is the client-side bookkeeping the addon actually observes; a run has no audio device and will
not get one. `common.IsSoundEnabled` answers from the fixture (`soundEnabled`, `true` by
default), so the other documented branch is reachable too -- the "no sound mode" in which
`CreateSound` returns `nil`. **3D widgets**: `Control3DSafe` accepts and remembers what is
attached to it (`AddWidget3D` / `IsAddedAsWidget3D` / `RemoveWidget3D`) but projects nothing --
a run has no camera.

**Ready checks in Lua.** The `group` and `raid` libraries share one poll.
Use `StartReadyCheck()` to begin and `ReportReadyCheck(true)` or `ReportReadyCheck(false)`
to answer for your character. `EVENT_READY_CHECK_STARTED` carries `initiatorId`.
Each answer change, including an automatic reply, triggers `EVENT_READY_CHECK_INFO_CHANGED`.
The last answer or the `readyCheckWindowMs` timeout (default 30,000 ms) triggers
`EVENT_READY_CHECK_ENDED`. Results stay available through `GetReadyCheckInfo()` until the
next poll. Starting another check during a poll and answering after it ends have no effect.

Inspection: `StartInspect` takes only a player and only the **current target**, as
in the client, losing the target ends it with `EVENT_INSPECT_FINISHED`, and the gear rating and
soul level are fixture numbers (`gearScore`, `soulLevel`). Portrait slots
(`SetPortraitBackgroundTexture` / `FreePortrait`) and character scenes (`SetCharacterScene` and
kin) keep their books: the 0..3 and 0..15 ranges are checked, and taking an occupied slot
evicts its owner with `EVENT_MISSION_FREE_PORTRAIT_SLOT`. There is no picture behind any of
it, and the run says so once.

**An addon's own textures are real now.** `common.GetAddonRelatedTextureGroup` hands over a
resource group from the descriptor, its `GetTexture` hands over a `TextureId`, and
`SetBackgroundTexture` given one of those puts **that very picture** on the widget: it is in
the graph the run copied, so the canvas draws it. So are **the game's own icons** -- spells,
buffs, items: their pictures come out of the client's paks by the fixture's `imageRef` (see
"Icons are paths into the client's resources"). A texture the emulator cannot resolve (an id
with no picture: no game resources set, or no path in the fixture) is still not quietly
replaced by the old one -- the widget is drawn without it and the log says so once. A buff's
card (`object.GetBuffInfo`) hands `texture` over as a `TextureId` rather than a string, and for
an instance also `id` and `ownerId`, as the documentation promises: addons tell by `id` whether
it is the same buff or another one.

The card can also be asked about a buff **resource** (`BuffId`) -- it "may take either a buff
instance id or a resource (BuffId)", and a resource used to get `nil`. The answer is then the
shared part only (`buffId`, `name`, `sysName`, `texture`, `isStackable`, `stackLimit`,
`isPositive`, `isGradual`, `canDetach`, `isNeedVisualizeDuration`, `priority`, `groups`,
`isNeedVisualize`), with none of the instance's fields (`id`, `ownerId`, `stackCount`,
`durationMs`, `remainingMs`). The visibility flag goes by the card's name, `isNeedVisualize`,
and comes from the buff's `needVisualize` field in the fixture (it used to arrive as
`needVisualize` and always true); `isNeedVisualizeDuration` is true when the buff has a
duration, `priority` is the `ENUM_UIBuffPriority_*` constant (`Normal` when the fixture says
nothing). `object.GetBuffsInfo` answers with the same cards, `id` and `ownerId` included, and
honours its third argument `ignoreInvisibleBuffs`: with `true`, buffs whose `isNeedVisualize`
is false are left out -- which is how the card's own example lists the "visible buffs".

Collections a fixture is empty of -- quests, map markers, players calling for help, a
family -- answer as the empty collection rather than as a stub, so an addon walks its
"nothing here" branch instead of a "the emulator is missing something" detour. Map geodata
(`cartographer.GetMapGeodata`) is built around where the fixture put the avatar: not the
game's map, but the docs' own projection lands a pin exactly where the creature stands.

**The bag, the gear and the talents are real.** The fixture says what the character carries
and what it has learned, and addons read it the way they read it in the game.

*Containers.* `containerLib.GetSize` answers with the container's declared size, `GetItems`
with a slot-number-to-item table, `GetItem(kind, slot)` with one item. That table **has holes
in it**, and they are not a sloppy fixture but the client's answer: the docs forbid both
walking it with `ipairs` and taking the table's size for the container's. The default bag is
30 slots with seven items in it and gaps on purpose -- an addon that walks a bag the wrong way
has to break here exactly as it would break in the game. Containers the fixture never
described (the bank, the wardrobe, the bestiary) answer with size 0 and nothing in them: that
is what the client answers for a container the player has not walked up to, not a gap.

*Items.* `itemLib.*` answers in full: name, description (a `ValuedText`, not a `WString`),
level with its `forceShowLevel` flag, quality (a number equal to the declared `ITEM_QUALITY_*`
constant), stack, binding, cursed, tradable, a temporary item's timer, the item's class and
its `ItemId` resource. **Two stacks of one thing are two objects and one resource**:
`itemLib.GetResourceId` answers with the same `ItemId` for both, which is how an addon tells
"the same item" from "the same object".

*Equipment.* `unit.GetEquipmentItemId` and `GetEquipmentItemIds` answer for the avatar (in the
client also for a player being inspected, and a run inspects nobody), and
`avatar.EquipItemByIdToSlot` **actually swaps**: the item leaves the bag for the slot, what
was worn goes back to its place, and `EVENT_UNIT_EQUIPMENT_CHANGED` arrives. An item that does
not go there is refused with `EVENT_EQUIP_FAILED` and the client's own
`ENUM_DressResult_...` code -- silence is the one answer that would hang the addon waiting for
either event. **A full bag is honoured:** `avatar.UnequipItem` without a slot and
`enchant.EnchantExtract` are refused when the bag has no free slot, and the item stays where
it was. Before, it was taken off or extracted and then lost -- neither worn nor in the bag.

*Talents.* The base table (`GetBaseTalentTableSize` -> `layersCount`/`linesCount`) and the
talent fields (`GetFieldTalentTableSize` -> `fieldsCount`/`rowsCount`/`columnsCount`) are
**tables, not two returned values** -- that is how the client answers, and the published build
manager is written against it. A cell inside the declared range **always** exists: a hole in
the middle of a documented range is not something the client has, and those cells are read
with no checks at all. The write is two-step as in the game:
`StoreBaseTalent`/`StoreFieldTalent` mark, `ApplyStoredTalents` commits and sends
`EVENT_TALENTS_CHANGED`, `ClearStoredTalents` discards the marks. Until the commit nothing has
changed, and `GetSpentTalentPoints` says so.

The **Bag** row in the dock shows what the run handed over: how many items in a bag of how
many slots, how many worn, how big the talent tables are and how many points are spent. An
addon reading an empty bag draws an empty window -- and an empty window looks exactly like a
broken addon, so the run says it out loud.

**An event an addon sends itself arrives on the next frame.** `common.SendEvent` and
`common.SendUserModsEvent` queue it, as the client
does, rather than calling the handler from inside the send. This is not a detail: a library
that fills a queue and pings itself to start draining it drains the queue before it is filled
if delivery is synchronous.

**Combat in client 18.0.** Damage and healing report `sourceId`, `targetId`, names and pet
owners. To repair a device, target `device:Name` in a `heal` step, using the name of a device
on the fixture's active ship. Normally the source is known immediately. To test delayed
attribution, add e.g. `"revealSourceAfterMs": 500` to a `damage` or `heal` step with a source.
The initial event omits `sourceId`; its `_UPDATE` reports the same `sequenceId` and the source,
without changing health again. `EVENT_DAMAGE_RECEIVED_SIMPLE` totals damage per target at
most once per 100 ms.
A `heal` step can set `healthLevel`. The default is `0`; the client's formula is unknown.
If an addon removes a device inside a hit handler, the emulator finishes delivering that hit
to the remaining subscribers with the same valid `targetId`, then removes the device.
Its replacement gets a new ID.

**Loading-screen goals.** Entries in the fixture's `allodsGoals` list can specify `title`,
`description`, and `shortDescription`. By default the fixture shows unfinished goals;
set `showOnLoadingScreen` to override eligibility. If none qualify,
`common.GetAllodsGoalsOnLoadingScreen()` returns `nil`.

**What a fight deliberately leaves out.** The combat log as text (`chat.*`) -- the numbers
travel as events; the spell book (an ability's name in an event comes from the scenario, with
no spell object behind it); movement -- creatures stand where the fixture put them and
distances follow; threat and aggro; and randomness -- spread
is a list of numbers, or two runs of one file would stop being one fight.

**What a run does to widgets.** Opacity (`SetFade` and the fade effects) shows on the canvas;
`SetBackgroundTexture(nil)` drops an icon, and a texture the emulator cannot resolve is not
quietly replaced by the old one -- the widget is drawn without it and the log says so once. An
edit box shows the text a script wrote into it (`SetText`), a slider remembers
`SetPos`/`SetStepsCount`, and a TextView can be both read back (`GetWString` hands over the
finished line, not one substitution out of it) and rewritten outright (`SetFormat` replaces
the format file with markup, and the canvas draws that). Drag-and-drop is modelled whole --
see the Drag-and-drop row in the dock.

**A run does not draw hidden windows -- the game does not either.** An addon usually builds
everything it owns up front and shows a window when it is needed: of ModernUI's 4196 widgets
**112** are on screen at any moment, and 65 of ModernDamageMeter's 117. The canvas used to draw
all of them, which made the interface unreadable. Inside a run the client's rule now holds:
`Visible=false` -- and everything under such a widget -- is neither drawn nor answers the
cursor. The dock and `--json` report how many widgets are actually visible.

The **"Show hidden"** checkbox beside "Clip like the game" brings the old view back. It exists
for exactly one question -- where did that window go -- and the editor is unchanged either way:
there, hidden widgets stay visible and editable, or half the corpus could not be edited at all.
If an addon's main form itself starts hidden, the run says so in its first line, because an
empty canvas otherwise reads as a broken emulator.

**Content clipping (`clipContent`) is on only inside a run.** The editor's own canvas still
shows everything, including what the game would hide: that is where you edit, not where you
watch the result. Inside a run, widgets that declare `clipContent=true` clip; the dock's "Clip
like the game" checkbox turns on the engine's documented behaviour in full (the docs say
clipping is ON BY DEFAULT, which is exactly why 61 widgets in the corpus set it to false). A
click on the clipped-away part does not land -- what you cannot see, you cannot press.

**Scrolling lists (`WidgetScrollableContainer`).** The engine's internal `__Border` and
`__Content` widgets are not synthesized; elements become direct children of the container. The
scrollbar does answer to its engine name `__ScrollBar`, as in the client, and the wheel over a
list scrolls it even with no reaction declared -- but the scrollbar itself does not move and
cannot be dragged. The `elementsLimit` field sets the capacity. For missing or nonpositive
limits, `GetElementLimit()` returns zero. The `elementFixedSize` field fixes the
extent along the growth axis, excluding spacing. A hidden element **keeps its place** in the flow --
the editor does not hide invisible widgets at all, or half the addons would look empty. A
reposition is always immediate, so `ForceReposition` changes nothing.

**Text containers (`WidgetTextContainer`).** Use `PushBackText`, `PushFrontText`
and `InsertText` to add rows. Each `WString` uses its own copy of the container
template from `formatFileRef`, with the string substituted into `defaultTag`.
Each `ValuedText` keeps its own markup, nested values, colours and font sizes
at insertion time. Editing the original object later leaves the row unchanged.
The deprecated `PushBackValuedText` and `PushFrontValuedText` methods also work.

Use `RemoveAt`, `PopFront`, `PopBack` or `RemoveItems` to remove rows.
`GetElementCount` counts elements, including those spanning several lines.
With `rotateOnLimit=true` a push
over capacity evicts the opposite line and `InsertText` is disabled. Overflow
without rotation raises an error. Fixed text spacing applies vertically.

At runtime, `__Border` and its child `__Content` are accessible. For example,
read the full height of a vertical text container's contents even when the
viewport has a height limit.

```lua
local content = lines:GetChildChecked("__Border"):GetChildChecked("__Content")
lines:ForceReposition()
local height = content:GetPlacementPlain().sizeY
```

The height updates when rows are added or removed. It includes the intervals
between rows and uses either the fixed row height or text measured at the
available width using each element's fonts. The `elementsInterval` gap applies
only between elements. Metrics depend on the fonts installed on the computer.

**Two warnings are about the addon, not about the emulator.** The emulator runs the DEBUG half
of the client's shared scripts (the sample distribution ships `---BEGIN_DEBUG---` blocks
active) while the live client strips it, so it is stricter. `widgetcore::GetChildChecked Error:
Recursive search is no longer supported` means the addon passes a deprecated third argument.
The 18.0 client still supports recursive search. The warning `CreateChildByDesc Warning: Already contain widget with same name,
link will be lost` means two children under one parent share a name and the first link is
gone. Both are worth fixing in the addon.

**Two findings the game never shows at all.** A handler on an `EVENT_*` name no documentation
knows is named once per name ("a handler on an event no documentation names"): a misspelt
event is registered, nobody ever sends it, and in the game it is just as silent. Names with
another prefix (`SCRIPT_*`, `LIBGS_*`) are addons' own events and are not findings. The second
is **pictureless textures**: a `TextureId` with nothing behind it draws as an empty square. Both
show on the dock's **Report** tab ("Handlers on events no documentation names" and "Texture
ids with no picture behind them"), in the CLI's human-readable summary, and in `--json` as
`undocumentedEvents` (minus the names the run's own scripts sent) and
`texturesWithoutPicture` (the number of distinct names). Neither is an error, and neither
touches the exit code. On the corpus this turned up, for instance, `EVENT_U_SW_HUB_SET` in
seven addons and the deprecated `EVENT_AVATAR_BUFF_*` in ArtefactSets.

**The emulator's remarks are not the addon's words.** Lines in which the emulator points at
something the addon did that the game would punish or quietly ignore -- a personal event
nobody claimed, a call a frame handler may not make, claims over the limit, `needEvent` in an
effect sequence table, an unanswered `SCRIPT_ESCSEQUENCE_CLOSE` -- are a kind of their own: in
Output they go to the emulator's category, and the report does not count them as findings --
they are leads for the reader. The first three used to go out as the same kind as
`common.LogInfo` and read as if the addon itself had said them.

**A script error comes with its call stack.** "Assertion failed" raised inside the client's
shared scripts says nothing on its own; underneath it Output (and the CLI) now prints the path
down to your own function. The Problems entry points at the addon's file; when the error was
raised inside someone else's chunk no line is invented -- the stack says where it happened.

### Running from the command line

For an addon's CI there is a headless mode, next to `--validate`:

```sh
aas --emulate <AddonDesc.(UIAddon).xdb | addon folder> \
    [--ticks N] [--common <SampleCommon dir>] [--fixture <world.json|class:CLASS|purgatory>] \
    [--scenario <fight.json|purgatory>] [--exercise] [--json] \
    [--game-root <game folder>] [--screen WxH] \
    [--lua-encoding auto|utf8|cp1251] [--spell-input-policy compatible|strict] \
    [--stock off|lenient|strict] \
    [--record <journal>] [--replay <journal>] \
    [--profile [count|time]] [--profile-out <file.json>] \
    [--profile-top N] [--profile-ticks N] [--profile-functions]
aas --emulate --corpus <dir of addon folders> [same options]
    [--baseline <file.json>] [--write-baseline <file.json>] [--together]
aas --emulate --together --addon <a> --addon <b> ...   # one world for all
aas --emulate <addon folder> --test <file.lua> [--ticks N] [--json]
```

The debugger's options (`--debug`, `--break…`) are described above, under "The debugger from
the command line". `aas --emulate` with no addon prints its usage, and that usage names
**every** option: the build itself checks that no accepted option has dropped out of it
(`--game-root`, `--baseline` and `--write-baseline` were accepted for several releases while
the usage never mentioned them).

**Testing at virtual frames.** Run this example from the editor repository root.

```sh
build/aas --emulate tests/frame/filters/addon --fixture tests/frame/filters/world.json \
    --test tests/frame/filters/test.lua --ticks 1 --json
```

The test runs after addon initialization in the same sandboxed Lua state. Return a nonempty
table mapping nonnegative integer frames to functions. Frame 0 precedes the first step.
Frame N runs after N steps of 33 ms each, including events and delayed calls for that step.
The default is 60 steps. Use `--ticks 0` for frame 0 alone.

```lua
local ready = false
return {
    [0] = function() common.DelayedCall(60, function() ready = true end) end,
    [1] = function() assert(not ready) end,
    [2] = function() assert(ready, "callback did not run") end
}
```

Later stages still run after a failed `assert`. JSON includes `test.file`, `test.passed` and
`test.stages` in frame order. Each stage has a `frame` and a `status` of `passed`, `failed`
or `unreached`. Stage `error` and `test.loadError` include `chunk`, `line` (0 if unknown),
`message` and `traceback`. Lua errors, malformed schedules, unreached stages and addon errors
exit 1. Invalid arguments or an unreadable file exit 2. Success exits 0.

Use one addon and one test per run. Only `--fixture`, `--scenario`, `--ticks`, `--common`,
`--game-root`, `--screen`, `--check-layout`, `--check-frames`, `--modal`, `--relogin`,
`--snapshot`, `--failure-screenshot`, the settings migration options and `--json` can accompany `--test`.
See [running a suite in CI](../examples/frame-tests/README.md).

**Layout after Lua.** During a run, Validate Addon adds current-frame warnings to
Problems. For CI, use `aas --emulate MyAddon --screen 1280x1024 --ticks 60 --check-layout --json`.
Add `--test open.lua` to open the desired window. Repeat with other screen sizes.
The final frame check examines shown addon buttons that accept input, accounting for
hidden parents and scrolling. It flags buttons with no area inside the window and tests
the centre of the visible area for obstruction without sending clicks. JSON includes
the screen and virtual dimensions, button count and `issues` under `layout`.
Any finding exits 1 when `--check-layout` is requested.

**Frame checks and relogin.** For a single addon, use `--check-frames` in place of
`--check-layout` to check every frame starting at zero after any scheduled test stage.
`--modal Confirm` enables frame checks and requires Confirm to appear. While visible,
only buttons in its subtree are checked. Inspect `layout.frames` for button counts,
modal visibility and Esc lock counts. Each layout issue identifies its frame.
A missing modal or a layout issue gives exit code 1.

```sh
aas --emulate MyAddon --relogin 60 --test open.lua --modal Confirm --ticks 90 --json
aas --emulate MyAddon --ticks 120 --snapshot run.json
aas --emulate MyAddon --replay run.json
python3 tools/aopanel_matrix.py build/aas MyAddon --common SampleCommon
```

`--relogin 60` runs the addon for 60 ticks, then starts a fresh VM with the global and
avatar settings kept in memory. The test runs on the second login. Snapshots contain
arguments, journal, report, logs and any test source in Base64. When running with
settings or a relogin, the snapshot also contains the global settings and the active
character's settings at the start of the recorded session. Review them before sharing.
Replay restores that state directly, without running the earlier addon again.
Replay uses the same addon files and repeats journal inputs. Use the original command
to repeat test stages and `--exercise`. The matrix tests three panel names with four
startup conditions (absent, early START, already loaded, late START) and checks
registration after restart.

**Input and budgets.** A scheduled test function receives a test-only argument.
Use a unique widget name or a slash-separated path. Pointer actions check the
centre of the visible, clipped area and use the runtime's journalled input.
A hidden, ambiguous or obstructed target fails the stage.

**Resource errors.** The GUI and CLI check the background when Lua calls
`SetBackgroundColor`. A widget may omit `BackLayer` until that call. A transparent
or inherited layer works. A button's `LayerMain` belongs to its state and cannot
supply the background. For optional icons, check the key first. A missing key
raises an error before Lua can evaluate an `or` fallback.

```lua
local key = icons:HasTexture(requested) and requested or "UnknownIcon"
if icons:HasTexture(key) then
    widget:SetBackgroundTexture(icons:GetTexture(key))
end
```

For separate left-button phases use `ui.press(widget)` and `ui.release(widget)`.
A button with `ReactionOnUp` fires on release over the same button. In either
mode a single left click delivers one reaction with `active=true` and `count=0`.
A drag, `ui.cancel()` or a replacement under the cursor cancels a pending click.
Use [ReactionProbe](../examples/ReactionProbe.md) to compare with the client.

Pass a live widget or its unique path to `ui.click`, `ui.rightClick`, `ui.middleClick`, `ui.wheel`,
`ui.drag`, `ui.beginDrag` and `ui.position`. A handle distinguishes repeated tabs.
Gestures still check the visible centre and coverage counts each instance.
`ui.chat("/mbm")` enters a chat line, including journal recording and replay.
Clicking a discrete slider track selects the nearest step along its movement
axis. A change fires `reactionChanged`. Repeating the click or calling `SetPos`
does not fire it.

```lua
return {
    [1] = function(ui)
        ui.mark()
        ui.click("Main/Search")
        ui.type("hello")
        ui.rightClick("Options", 1)
    end,
    [3] = function(ui)
        ui.escape()
        ui.limit("avatar.GetId", 20)
        ui.limit("created", 2)
        ui.limit("destroyed", 0)
        ui.limit("writes", 1)
    end
}
```

`ui.limit` checks the profiler's call delta since `ui.mark()`. Use an exact API
name or the totals for widget creation, destruction and configuration setters.
Names are case-sensitive. An unknown counter or a limit other than a nonnegative
integer fails the stage, even when the expected call count is zero.
`ui.wheel(name, -1)` scrolls down, `1` up. Use `ui.drag(name, dx, dy, flags)` or
`ui.beginDrag(name, dx, dy)` followed by `ui.cancel()`. Clicks and drags accept
optional KBF flags. `ui.position(name)` returns virtual x and y. See `test.coverage`
for reachable paths and those still untested. Add `--failure-screenshot failed.png`
to capture the first failed stage. Without OpenGL the PNG shows geometry and labels.
On Linux these CLI runs default to Qt's offscreen platform. To capture with OpenGL
on a working X11 display, set `QT_QPA_PLATFORM=xcb`.
`GetTextRect()` reports the preceding frame's visible text in screen pixels.
After changing a label, wait a frame. Validation checks text width and height.

**Settings migration.** For example, run
`--emulate New --previous-addon Old --relogin 60 --previous-character Alice --character Bob --config-in seed.json --config-out result.json --json`.
The JSON shape is `{"global":{"section":{"x":12}},"avatars":{"Alice":{},"Bob":{}}}`.
Only global sections are shared. `configDiff` lists changed paths from the second
login. A test can assert that unknown fields and LibDnD positions survived.
JSON arrays use Lua indices starting at one. Sparse integer keys use `$int:42`.
The reserved wrappers `$wstring`, `$bytes` (Base64) and `$id` preserve special values.
Double a leading `$` in string keys, for example `$$int:42`. Use a signed 32-bit
decimal index without leading zeroes for numeric keys. Each section must be a JSON
object or array. Duplicate keys and integers Lua cannot represent exactly are rejected.
Settings are committed only after a successful run. A failed migration leaves an
existing output file intact, even when it is also the input file.

**Publication.** Open **File → Prepare Allods Open Addons release** for catalog
details, JSON editing and image previews. Use the repository root for relative
paths. Keep a byte-identical copy of `addon-manifest.json` beside the descriptor.
The archive keeps converted FMOD `.bev` and `.bsb` files, including mixed-case
extensions. Keep source audio and intermediate `.fev` and `.fsb` files outside it.
To check a build, run
`aas --check-release out/Example --source . --tag v1.2.3 --package Example.pak --test smoke.lua --json`.
Omit `--package` to build a temporary archive, or `--source` when the addon
directory is the repository. CI parses each packaged XDB and checks the XDB version,
one literal Lua assignment to `VERSION` (local, global or `Addon.VERSION`),
changelog heading (default `CHANGELOG.md`), schema, resources and release file
contents, then loads and runs the unpacked archive. The default is 60 ticks.
Use `--common`, `--game-root` and `--ticks` as needed. Put `--@debug-module` on
the first line of a debug-only Lua module. Release builds remove its file and
ScriptFileRefs entry and reject remaining literal dependencies.

**Repeated components.** Tools → Generate styled component creates a table,
reusable scrolling rows, dropdown, tab strip or slot grid. Choose dimensions
and copy the generated Lua into your script. One Undo detaches the entire group.
The editor reuses identical style files and stops on a conflicting file, preserving
your edits. It removes newly installed style files if installation fails.

**An unknown option is refused, not ignored.** `--tikcs 500` used to run the default sixty
frames and print a truthful report of the wrong run; it now exits 2 with "unknown option".

`--game-root <game folder>` is where the game's own pictures come from (the icons of spells,
buffs and items; see "Icons are paths into the client's resources"). Without it the root is
looked for beside the addon, when the addon sits inside a client.

`--screen WxH` is the game window in real pixels: the run starts at 1920×1080 and resizes the
window to this at second zero (see "A window of another size"). The resize is recorded in the
journal, and a journal carries every resize, so `--screen` together with `--replay` is refused
with exit code 2 (it used to be skipped in silence). A size no window can have (`0x5`) is
refused with exit code 2 as well.

`--exercise` sends every reaction the XDB declares, once. Without it a run only proves the
addon loads and its timers tick -- its handlers, which are most of an addon, go untouched, and
the "not implemented" list comes out lower than the truth. The report also names the reactions
nobody subscribed to.

`--json` prints the report as data instead of a log and `--corpus` runs every addon in one
pass: together they let two runs (before and after a change, say) be compared by something
other than eye. The report also carries `undocumentedEvents` and `texturesWithoutPicture` --
see "Two findings the game never shows at all" -- and `cursor` when the addon left a cursor
other than `"default"` (see "Dragging a window").

**`--write-baseline` / `--baseline` hold a corpus to its own last answer.** The first records
a file of every addon's report (machine paths hidden as `<corpus>`, so it reads on another
machine too); the second compares a run against it and prints what moved:
`changed: ModernUI widgetsShown: 112 -> 117`. Under `--baseline` the exit code answers a
different question -- not "did anything raise" (published addons do, and a corpus run exits 1
in the ordinary way) but "did anything CHANGE". Fields known to wander are named in the file
itself, with the REASON; today there is one, ModernUI's `dndRegistrations`. A re-record keeps
that list: it takes it from the file being overwritten, or, when recording to a fresh path,
from the file `--baseline` names, and prints what it carried as `unstable carried: ...`.

**`--together` puts several addons in one world**, the way a player has several installed.
Shared: the world (what one does to it, the others see), the clock, the fight, and the
**audience for events** -- `common.SendUserModsEvent` finally has somebody to reach. That
opens a class of behaviour nothing else could run: addons talking to each other. ModernUI and
InspectEquipRating3 exchange the LibGS handshake, and the report grows a section saying what
crossed between them -- the event, the sender, the listener and how many times.

The payload is **copied** between states, because a table belongs to the state that made it.
The limits on that copy are the client's own, listed on the card for `common.SendEvent`: keys
only int32 or non-empty strings up to 512, no metatables, no cycles, nesting at most 8, at
most 1024 keys in all. An addon that exceeds one is refused here exactly where the game would
refuse it, and told which limit it was.

`--together` exits 1 if any member has a script or handler error, a missing script
or a failed layout check. Bad input or setup errors give exit 2. JSON includes
`exitCode` and `errors` alongside `addons` and `crossings`. Recording, replay,
profiling and debugging only support single runs.

`--scenario` plays a fight (see "A fight, written down") over the fixture, which is how a run
proves an addon did its job rather than merely started. With `--json` the report says which
fight ran and how many of its steps got to happen (a run cut short by `--ticks` never saw the
end of its own fight), and how many widgets the addon wrote text into -- zero after a fight is
an addon that watched it in silence.

`--record` writes down what was done to the run (steps, clicks, the wheel, reactions, world
knobs, the start of a fight, an event sent from the dock, chat lines, the Hit / Heal / Buff /
Stack buttons, Enter / Esc / Tab and resizing the window -- the `event`, `chat`, `poke`, `key`
and `resize` verbs) and `--replay` does it again in a fresh one. The clock is
virtual, so time is out of the picture: the same inputs give the same steps. The journal embeds the fixture and the original JSON of
each scenario, so later edits to the files leave the replay unchanged. The first scenario
goes in the header. Each `scenario` entry starts that script. Starting a different script
in the same run writes a `scenario-inline` entry with its own JSON. Replaying that entry
leaves the header intact.

New version 4 journals record the requested and effective Lua encoding and
the spell input policy. Replay restores those choices even if source files
change. A conflicting explicit CLI override returns exit code 2. The editor
still reads versions 1–3, which default to automatic encoding and compatible
spell input.

A manual combat change records `combat`. During a scenario, the script itself drives
combat changes. Pressing a bind in the dock records one `bind` entry. Sending a reaction
directly records a separate `reaction` entry.

**A replay stands in the recorded run's setup.** The journal's header -- the world, the
starting window, the CoreScripts folder, the fight -- is applied under `--replay` (just as by
the dock's **Replay...** button, see "A journal carries its own setup"): the world is the
journal's (a journal without a fixture goes to the built-in world, whatever is configured),
the window is the journal's starting window, and the CoreScripts folder is the recorded one if
it exists on this machine, otherwise the configured one, with a warning line. An explicit
`--common` always wins: it is THIS machine's path. Three combinations are refused with exit
code 2: a `--fixture` that differs from the journal's world (a replay in a different world is
not a replay; the message says "different world"), `--scenario` together with `--replay`
(the journal carries its fight, which used to play twice) and `--screen` together with
`--replay` (the journal carries every resize). Combining `--record` and `--replay` writes
the same input events in the current journal format.

**How much "the same" depends on the addon, and it is worth knowing before you keep a replay
in an addon repository as a regression.** Within a single process a replay is always exact.
Across processes everything that follows from the inputs matches exactly: the addon's log,
the widgets it created, the errors, what ended up on screen. But an addon that walks its own
tables with `pairs` can take a slightly different path: iteration order in Lua depends on
how strings and addresses happened to fall, and that is chosen afresh on every launch. The
corpus has such a case -- ModernUI's drag-and-drop registration count wanders between 34 and
38. If you need a byte-identical report between launches, build the editor with
`-DAOUI_DETERMINISTIC_LUA=ON` and run it under `setarch -R` (Linux): separately these two
measures do not help, together they give the same run.

`--profile` measures the run (the same thing the dock's box does) and prints a table after the
report. **Two modes, because there are two honest answers:**

- `--profile count` (the default) -- work in ticks, calls, heap bytes. **A function of the
  inputs:** two runs of one addon produce a byte-identical profile, so it can be diffed
  between versions and kept in CI. A tick is 200 instructions by default (`--profile-ticks`).
- `--profile time` -- real milliseconds, plus a frame's phases ("the addon against the host").
  In this mode the emulator **removes the debug hook**, or LuaJIT would never leave its
  interpreter and the time would not be the time anybody asked about. The numbers move from
  run to run; they are never gated and never enter the run report.

`--profile-functions` adds the by-function breakdown and the API call counter (a hook per call
and per return; measured on the corpus as being inside the noise of the run itself).
`--profile-out <file>` writes the profile to its own JSON -- **required with `--json`**: the
run report on stdout has to stay exactly what it is. With `--corpus` it also prints a
leaderboard of which addon of the set is the dear one.

Profiles are only comparable between **identically built** binaries: an incremental tree and a
clean build of the same code give different numbers (see `docs/conventions.md`).

It prints the addon's log, the load and handler errors, and a summary. Exit code 0 = the addon
loaded and nothing raised, 1 = something raised, 2 = the input could not be read. The
"not implemented" notices never affect the exit code: they are a property of the emulator,
not of the addon.

**Generators from the API cards.** Three headless commands write what the addons' Lua lint
gate and the editor itself use. With no path the result goes to stdout; with one, the file is
replaced whole or not touched at all -- a run that fails halfway cannot leave half a list.

```sh
aas --lint-std  [<out.lua>]             # a luacheck std: the client's global surface
aas --api-stubs [<out.lua>] [--report]  # LuaCATS API stubs for lua-language-server
aas --api-names [<out.txt>]             # the emulator's API name list
```

- `--lint-std` reads globals from the **emulator's working environment**, including
  `AddonBase`, `table.nkeys`, `table.isempty`, `math.clamp`, `mainForm` and `ADDON_NAME`.
  The function `table.isempty(t)` checks for the absence of all keys, including string keys,
  even with automatic common scripts disabled. Libraries include their fields, so a typo in an API
  function's name is caught by the gate rather than in the game. `coroutine` stays out of the
  std: the client's Lua runtime documentation (`LuaApiRuntime`) lists it among what the
  client removes, although the emulator's LuaJIT opens it.
- `--api-stubs` builds the embedded stub library (`resources/apidocs/allods_api.lua`) the
  editor hands to the language server. `--report` prints to stderr how many parameters were
  left untyped and which type spellings in the cards could not be read.
- `--api-names` rebuilds `resources/emu/api_names.txt`, the name list the emulator stands on;
  it is needed after the client's documentation is updated (a test holds the embedded list to
  the cards byte for byte and names this command when they differ). Mixed-case constants sit
  in the list's tail, card by card, in the order of the card's lines rather than
  alphabetically: the emulator numbers a constant by its place in the list, and the order of
  `ENUM_UIBuffPriority` is information.

### The Corpus dock: the whole set at once

![The Corpus dock after running three addons](images/corpus.png)

The **Corpus** dock runs not one addon but a **folder of them** -- the set of published
addons the project's own gate stands on. Until now only the command line
(`--emulate --corpus`) and ctest could do that.

The folder and the run length live in **Tools ▸ Options ▸ Emulator** ("Corpus folder" and
"Corpus run length (ticks)", 120 by default -- the same as the gate). With no folder set the
dock is empty and does nothing.

A combo on the dock's bar picks the **world of a pass** -- exactly the two the corpus gates
stand on. **Ordinary world** is the built-in fixture and the length from the options. **Raid +
boss fight** is the built-in `world_raid.json` and `scenario_raidboss.json` over 2400 ticks,
as the raid gate runs them: a raid pass cut to the ordinary 120 ticks would see the first
minute of the fight and be compared against all of it. The raid gate could not be reproduced
from the window at all before. Hold a raid pass to the raid baseline
(`tests/emu_corpus_baseline_raid.json`). The game root from **Options ▸ Game data** goes to
every run as `--game-root`: a pass takes the game's icons from where the window takes them,
rather than looking beside the corpus folder.

One row per addon: the name, the outcome (`passed` green, `raised` red, `did not run`
amber), `load errors / handler errors` and the time. At the bottom, "N passed, N raised".

- **Run All** / **Run Checked** / **Run Failed**. The last one is the one that gets pressed:
  after a change the question is usually not "does the corpus still pass" but "did the ones
  that were failing stop".
- **Stop** ends the pass; the addon in flight is marked as not run.
- A double-click runs one addon.
- The filter (`All / Passed / Raised / Not run`) hides rows without forgetting them: the
  summary still counts everything.
- **Compare to baseline…** holds the collected reports to a recorded baseline file and prints
  which field of which addon moved. Only the addons **run in this pass** are compared: a
  baseline of thirty-two against a pass of three would report the other twenty-nine as
  missing, which is not what moved.
- **Debug this one** on a failing row opens the addon, enables debugging and arms a
  breakpoint on errors. Press F5 to run it again.

**Each addon runs in its own process** -- the editor's own binary, with the same flags the
gate uses. The emulator runs in the GUI thread, so thirty-two in-process runs would freeze
the window for minutes; a process per addon also means one crashing addon does not take the
editor with it, and that the panel measures exactly what ctest measures, down to the binary.
A run that has not answered in two minutes is killed and marked as not run.

---
## 11. Creating and deleting widgets

- **Edit ▸ Add Widget…** adds a quick in-memory child to the selected widget (default
  placement and a grey placeholder layer so it is visible) — for sketching.
- **Edit ▸ Create Widget File…** opens a dialog with a type tree (13 widget types + resource
  types: texts/textures/sounds/widgets/FMODProject/CSS), a **catalog of ready-made templates**
  (buttons, checkboxes, scrollbars, windows — with icon and description; the template's files
  are copied into the addon's `Widgets/`, the new widget references them as its prototype),
  a name and a target folder (remembered for the session), and a *make-prototype* option.
  It writes a real `<name>.(<Type>).xdb` with sensible presets, links it under the selection
  and reloads.
- **Edit ▸ Delete Widget** removes the selected widget from its parent's `Children`.
- **Edit ▸ Rename Widget…** (F2) changes the `Name` **together with the string references in
  the Lua scripts**: before applying it previews how many references in how many files will
  be updated. Only word-boundary matches **inside string literals** are replaced (`"Btn"`,
  `'Panel.Btn.Icon'`) — identifiers, substrings of longer names and comments never change.
  File names stay (other `.xdb`s point at them).

---

## 12. Importing assets

Two **Edit** menu items turn ordinary media files into ready Allods addon assets — natively,
with no external tools (no FMOD Designer, no AOSoundConverter):

- **Import Texture from Image…** — pick a `.png/.jpg/.psd`, choose the target
  `(UITexture).xdb` and **what to generate**: a *simple layer*, a *tiled (nine-slice) layer*
  or *texture only*; optionally mipmaps. The full descriptor chain a widget consumes is
  written: the DXT `.bin` + `<name>.(UITexture).xdb` + `<name>.(UISingleTexture).xdb` +
  `<name>.(WidgetLayerSimpleTexture|WidgetLayerTiledTexture).xdb` — the layer is immediately
  usable as a `BackLayer`/`FrontLayer`. The result opens in the Texture dock right away.
- **Add Sounds to the Addon…** — the same as the **Add Sounds…** button on the Sounds panel
  (section 7, "Sounds"): pick one or more `.wav/.mp3/.ogg/.flac`, and nothing else is asked.
  Into the addon's `Sounds/` go `<project>.bsb` (the FMOD wave bank, Vorbis -- the codec the
  game's own banks use), `<project>.bev` (the event project) and
  `<project>.(FMODProject).xdb`; `<project>` is the addon's name in ASCII. If the bank is
  already there the sounds are **appended** to it, in its own codec, and the samples it held
  are left alone. Each source file becomes an event named after it; Cyrillic names are
  **transliterated** ("Взрыв" → `Vzryv`) — Allods only loads ASCII resource names. The group
  (`Sounds`, file `Sounds/Sounds.(UIRelatedSounds).xdb`) is entered into `AddonDesc` at once
  -- as one undoable edit that `Ctrl+S` writes; **Generate AddonDesc** need not be run for
  it. Lua reaches a sound by the group's name and the sound's -- a right click on the sound
  copies the call ready to paste:

  ```lua
  local group = common.GetAddonRelatedSoundGroup("Sounds")
  local sound = common.CreateSound(group:GetSound("click"))
  sound:Play()
  ```

  **A group is named after its file**, not its folder:
  `Sounds/MBMSounds.(UIRelatedSounds).xdb` is the group `MBMSounds`. Generate AddonDesc
  follows the same rule and does not rename a group `AddonDesc` already lists (before 0.33
  it named a group after its folder, so every group kept in `Sounds/` came out as `Sounds`).

Every texture import also writes a hidden link file `.<name>.aouisrc` next to the
descriptor — the source image path plus the conversion options. It powers
**Tools ▸ Reimport Changed Textures**: one menu item re-converts every texture whose source
is newer than its descriptor and reloads the canvas — the artist iterates on the PNG/PSD
without repeating the import dialog. The links never ship (Export Addon skips them) and the
dead-resource check ignores them.

### Exporting

The default `--profile release` removes lines ending with a `--@debug` comment and
blocks between standalone `--@debug` and `--@end` markers, keeping line numbers.
Unpaired markers and E.1 errors in the remaining code block both ZIP and PAK export
and preserve any existing archive. `--profile debug` ships the original scripts.
Both profiles leave source files untouched. `--validate` also covers debug code.

- **File ▸ Export Addon…** packs the addon into a ZIP or PAK holding only the live
  files — everything the `.xdb`/`.bin` graph reaches, whatever scripts mention by name, the
  scripts and texts themselves. Source images, core dumps, backups, nested archives, VCS
  folders and unused descriptors **stay out** (every skip is logged). Extract a ZIP directly into
  `Addons/`. PAK entries live under `Mods/Addons/<addon folder>/`. The editor checks
  the PAK manifest and file CRCs before replacing the output.
- **File ▸ Export Canvas as PNG…** renders the form offscreen 1:1 with the current virtual
  canvas — textures, nine-slice, blends and text included — e.g. for the addon's README
  screenshot.

All of it is also available headlessly from the command line:

```sh
aas --export-addon MyAddon MyAddon.pak  # or MyAddon.zip
aas --convert-texture <img.png|jpg|psd> <out.(UITexture).xdb> [DXT1|DXT5] [--mips]
aas --export-texture  <in.(UITexture).xdb> <out.png>
aas --convert-sounds  <outDir> <project> <group> [--vorbis|--mp3|--pcm] [--quality N] [--mono] [--bitrate N] <audio…>
aas --deps        check <addon folder> [--json]        # offline Forge check
aas --validate    <AddonDesc.xdb|folder> [--strict]     # CI validator (exit 0/1/2)
aas --screenshot  <AddonDesc.xdb|folder> <out.png> [WxH]  # offscreen form render
```

> `--screenshot` needs a graphics context: on a displayless host run it under `xvfb-run`.
> Without a display it says exactly that -- "no display to render on", exit code 1.

> The sound bank is produced by our own FMOD FEV/FSB5 generator, reverse-engineered from real
> game data. By default sounds are encoded as **Vorbis** — the same codec and quality
> (45/100) as the real game banks: our encoder's setup-header CRCs match the ones stored in
> a real bank byte-for-byte, so the game's FMOD runtime resolves them from its table.
> `--quality` adjusts the Vorbis quality (1–100); `--bitrate` applies to MP3 only. Still,
> load the built bank in the client before publishing; `--pcm` remains a diagnostic fallback.

---

## 13. MCP server: an agent behind the same window

The editor already has a headless path: `--emulate --json`, `--corpus`, `--debug` with
breakpoints, `--profile`. What it does not give you is a **live session** — connecting to the
editor that is already open, reading the widget tree of the current document, arming a
breakpoint, starting a run and taking the stop apart while a person watches the same screen.
That is what the MCP server is for: the editor answers the
[Model Context Protocol](https://modelcontextprotocol.io), and an agent (Claude Code, say)
works with it as a set of tools.

### Turning it on

**Options ▸ MCP server**:

| What | Why |
|---|---|
| **Let an agent drive this editor** | The main switch. OFF by default. |
| **Port** | 8765 by default. Fixed rather than handed out by the OS: the address goes into the agent's configuration once, and a port that moved every launch would make that file wrong every launch. |
| **Token** | Minted the first time the server is switched on. "Copy" and "New token" beside it. |
| **Let it change the addon** | A second switch, separate from the first. OFF by default. |
| **Tools offered** | One checkbox per tool. |

The connection line on the page is ready to paste — the button beside it copies it:

```sh
claude mcp add --transport http aoui http://127.0.0.1:8765/mcp \
    --header "Authorization: Bearer <token from the page>"
```

The same thing as a `.mcp.json` at the root of the addon's repository:

```json
{
  "mcpServers": {
    "aoui": {
      "type": "http",
      "url": "http://127.0.0.1:8765/mcp",
      "headers": { "Authorization": "Bearer <token from the page>" }
    }
  }
}
```

For one launch, leaving the setting alone: `aas --mcp-serve` (or `--mcp-serve 9000`).

### What the server will not do

- **It answers 127.0.0.1 and nothing else**, and that is not a setting: an editor for game
  addons has no business on the network.
- **Without an `Authorization: Bearer` header it answers 401.** With no token, every local
  process of yours could steer the open editor — an addon's build script, somebody else's tool.
- **It is off until a person turns it on.** An editor that anything running as you may drive
  is a decision, not a default.
- **With the edit switch off, the tools that change the addon are not offered at all** —
  not "offered and refused". An agent never sees a door it may not open.
- Of the protocol it implements `initialize`, `ping`, `tools/list` and `tools/call`. There are
  no resources, prompts, SSE or server notifications: support for them on the client's side is
  not documented, and a capability advertised but untested is a promise nobody checked.

### The tools

**The editor and its document (read).** `editor_status` — what is open, the run's state,
whether it is sitting in a stop (at a stop it carries a `stop` field, the same object
`debug_wait` hands back). `open_addon` — open an addon (a path to
`AddonDesc.(UIAddon).xdb`, to a folder, or to an archive). `widget_tree` — the current
document's tree (`root`, `depth`; a depth that ran out marks the node `truncated` rather than
pretending it is a leaf). `widget_properties` — a widget's properties as the inspector lists
them. `validate_addon` — run the validator. `search_text` — search the addon's files; scripts
are read in their own encoding, so Cyrillic in a cp1251 file is found.

**Editing the document** (only with the edit switch on). `widget_add`, `widget_delete`,
`widget_rename`, `property_set`, `document_save`. Every edit goes on the **same undo stack**
as your own and refuses where you are refused: during a run the graph belongs to the run, a
client resource is read-only, the root has no parent. `widget_delete` drops the reference but
**leaves the files** — undo puts the widget back. `widget_rename` carries the string
references in the scripts with it and saves the tree: a rename that left
`GetChildChecked("OldName")` behind is a rename that broke the addon. A non-ASCII name is
refused with a ready replacement — `GetChild` in the game matches BYTES, and a cp1251 name
from Lua never equals its UTF-8 spelling in the XDB.

**The emulator.** `run_start` (`fixture`, `profiling`, `debugging`), `run_stop`, `run_status`
(at a stop it carries the same `stop` field),
`run_step` (a frame or a virtual second), `run_exercise` (send every declared reaction),
`run_eval` (one line of Lua inside the live addon — it hands back what the line printed, and
`touchedTheRun`),
`run_chat` (`line` — a line from the chat box on the player's behalf, like the dock's "Chat:"
line; it answers with what the run said back), `run_resize` (`width`, `height` — the game
window in real pixels; it answers with what the addon now reads from `GetPosConverterParams`,
and refuses a size no window can have), `run_report` (the same object `--emulate --json`
prints), `run_profile`, `run_log` (with `since`/`limit`; it answers `next` for the following
batch, and under a debugger also `debugger` -- the logpoints' lines and the conditions'
complaints, which are not in the addon's own transcript).

**The debugger.** `break_add` — all four kinds of breakpoint (`line`, `seam`, `api`, `error`),
with a condition, a logpoint and a hit skip; it answers with the index. Whether the breakpoint
can ever fire is known only once a run has loaded its chunk: a refusal (stripped bytecode, no
such API function) shows in `break_list` from then on. `break_list`, `break_remove` (refused
while any run is under way, not only at a stop: removing one would move the indices a stop
names its breakpoint by), `break_set_armed`. `debug_wait` —
wait for the next stop (it answers at once when the run is already stopped; when the run has
ended it also answers at once -- `{stopped:false, state:"stopped"}` -- without waiting out
the timeout). `debug_resume`
(`continue` / `step_in` / `step_over` / `step_out` / `stop`), `debug_run_to`, `debug_stack`,
`debug_evaluate`, `debug_expand` (open a table by the `ref` a variable carried).

Breakpoints an agent arms are breakpoints like the ones set by hand: they are drawn in the
editor's gutter, listed in the dock's armed list and stored with the addon.

### Three things worth knowing in advance

1. **A breakpoint added during a run does not reach it.** The live debugger holds the set
   taken when the run started, and a stop names its breakpoint by index. `break_add` answers
   `live: false` and says it armed the breakpoint for the NEXT run; `break_set_armed` is the
   other way round — the one edit a live run accepts.
2. **`run_eval`, `debug_evaluate`, conditions and logpoints touch the run.** After them it is
   no longer a function of its inputs, and it says `touchedTheRun` -- in the answers of
   `run_eval` and `debug_evaluate`, in `run_status` and in the debug report: a run that was
   poked must not pass for a clean one. The flag is the run's, not the debugger's: `run_eval`
   raises it where nobody is debugging, too. `debug_expand` does **not** touch it: the table is
   read by a raw walk, with no metamethods, and the flag stays as it was.
3. **A table's `ref` lives only until the run resumes.** Open it while the run is standing still.

### Published addons and line breakpoints

Published addons ship stripped bytecode: it carries no line table, and a breakpoint **on a
line** in such a script can never fire. It does not stay quiet about that — `break_list`
shows its `refusal` with the reason as soon as a run has loaded that script. Breakpoints on a seam, on an API call and on an
error work on bytecode too.

---

## 14. Keyboard shortcuts

| Shortcut | Action |
|----------|--------|
| Ctrl+N / Ctrl+O / Ctrl+S | New / Open / Save addon |
| Ctrl+Shift+S | Save As |
| Ctrl+Z / Ctrl+Y (Linux: Ctrl+Shift+Z) | Undo / Redo |
| Ctrl+Enter | Add Widget |
| Ctrl+Shift+N | Create Widget File |
| Del | Delete Widget |
| Ctrl+C / Ctrl+V / Ctrl+D | Copy / Paste / Duplicate Widget |
| F2 | Rename Widget (with script refactoring) |
| Ctrl+F | Find: the script editor's find bar, else the tree filter |
| Ctrl+H | Find and replace in the current script |
| F3 / Shift+F3 | Next / previous match in the script |
| Ctrl+Shift+F | Find in files (the Search dock) |
| Ctrl+K | Locator (widgets, files, `>` commands, `?` API) |
| Ctrl+Shift+U | Find Usages |
| Ctrl+Shift+V | Validate Addon |
| F5 / Shift+F5 | Start / stop the emulator |
| Ctrl+F6 | Pause the emulator |
| F10 / Shift+F10 | Step a frame / a second |
| F9 | Arm / disarm a breakpoint on the caret's line |
| F8 | Debugger: continue |
| F11 / Shift+F11 | Debugger: step into / step out |
| Ctrl+F10 | Debugger: step over |
| Ctrl+Shift+F8 | Debugger: run to the caret's line |
| Ctrl+Shift+F11 | Debugger: step out of the frame selected in the stack |
| Enter / Esc / Tab / Shift+Tab (canvas during a run) | The run's keys: edit-field reactions, the Esc manager, the `TabOrder` ring; Enter with no field focused goes to the "Chat:" line |
| F6 / Shift+F6 | Next / previous problem |
| F1 (inspector) | Documentation for the selected field |
| Arrows / Shift+arrows (canvas) | Nudge the selection by 1 / 10 px |
| Alt while dragging | Disable snapping |
| Alt while hovering (canvas) | Show distances to the hovered widget |
| Double-click (canvas) | Fit view |
| Ctrl+Alt+0 / Ctrl+Alt+I | Fit all / fit selection |
| Ctrl++ / Ctrl+− / Ctrl+0 | Zoom in / out / actual size |
| Ctrl+Alt+N | Navigator (a map of the form over the canvas) |
| Ctrl+M | Bookmark in the script editor |
| F4 / Shift+F4 | Next / previous bookmark |
| Ctrl+, | Options |
| Ctrl+E | Enter widget (the breadcrumb climbs back) |
| Ctrl+Alt+V | Clipboard-ring paste (in scripts) |
| Ctrl+Shift+B | Style brush (paints the next selection) |
| Ctrl+] / Ctrl+[ (+Shift) | Order: raise / lower / to front / to back |
| F12 / Ctrl+click (scripts) | Go to the symbol's definition |
| Shift+F12 (scripts) | Symbol references → the Usages dock |
| Ctrl+Shift+R (scripts) | Rename symbol (LSP) |
| Ctrl+. (scripts) | Quick fixes |
| Ctrl+Alt+F (scripts) | Format the script/selection |
| Ctrl+Shift+Space (scripts) | Parameter hints |
| Alt+click (scripts) | Extra multi-cursor point |
| Ctrl+D (scripts) | Select the word / add its next occurrence |
| Alt+Shift+I (scripts) | Cursors at the ends of the selected lines |
| Ctrl+Shift+↑ / ↓ (scripts) | Move lines up / down |
| Ctrl+Alt+↑ / ↓ (scripts) | Copy lines up / down |
| Ctrl+Alt+D (scripts) | Duplicate the selection (or the line) |
| Ctrl+J / Ctrl+Shift+K (scripts) | Join lines / delete lines |
| Alt+Shift+S (scripts) | Sort the selected lines |
| Ctrl+/ (scripts) | Toggle comment |
| Alt+Shift+U / Alt+U (scripts) | UPPER / lower case |
| Ctrl+← / Ctrl+→ (scripts) | Step by humps inside a name (camel case) |
| Ctrl+wheel / Ctrl+± / Ctrl+0 (scripts) | Text zoom |
| Ctrl+Shift+Backspace (scripts) | Go to the last edit |
| Alt+← / Alt+→ (scripts) | Back / forward through the jump history |
| Ctrl+Tab (scripts) | Recent scripts (repeat to go deeper) |
| Alt+1 … Alt+9 | Go to panel: tree, canvas, properties, scripts, emulator, problems, output, search, paks |
| Ctrl+wheel / Ctrl+± / Ctrl+0 (output) | Zoom the log |

---

## 15. Lua extensions

The editor has a Lua machine (the addon emulator runs on it), a debugger, a profiler, a
validator and an MCP server -- but all of it is built in. Extensions turn that set of
built-in features into a platform: you write a folder with a `name.lua` in it, and it adds
items to the menus, rows to Problems, a panel of its own to the window, listens to what a
run does, and edits the addon through the same undo commands your own hand uses.

Plugins are written in the same Lua addons are. There is no second language to learn.

![A plugin with a panel of its own and the two grant questions](images/plugins.png)

### What a plugin is

A plugin is a **folder** whose spec file is named after it: `hello/hello.lua`. That file
must do nothing but return a table:

```lua
return {
    Id = "hello",                 -- lowercase, digits, "_" and "-"; EQUAL to the folder name
    Version = "1.0.0",
    Name = "Says hello",          -- optional; defaults to Id
    Description = "An example.",
    -- Connected BEFORE setup, so the very first event is not missed.
    hooks = {
        editor = { addonOpened = function(path) aoui.log("opened " .. path) end },
    },
    setup = function()
        aoui.action.create("hello", {
            title = "Say hello",
            onTrigger = function() aoui.log("hello") end,
        })
    end,
}
```

`Id` must equal the folder name: then two folders cannot claim one id, and the folder an
error message names is the folder on disk. An unknown spec field is named rather than
silently ignored -- the first thing an author gets wrong is the case of a field name.

**A spec file must not do anything.** It is read in a Lua state with no editor function in
it at all, so a spec that tries to work reaches for `aoui`, finds `nil`, and fails as a load
error naming its own line. All the work belongs in `setup`.

Split a plugin across files with the ordinary `require`: it searches **only inside the
plugin's folder**, and `require "ui.rows"` reads `<folder>/ui/rows.lua`.

### Where they live and how they are switched on

**Settings ▸ Plugins**:

| What | Why |
|---|---|
| **Load plugins** | The main switch, on by default -- the folder is empty until you put something in it. |
| **Plugins folder** | `<app data>/plugins` by default, with Browse… and Open folder. |
| **The table of what was found** | One row per plugin: name, version, an On box and the two grants. A plugin that failed to load has a row too -- a red one, with the reason. |

The folder is re-read on OK or Apply. **Tools ▸ Plugins** carries the items the plugins
themselves added, and under them **New Plugin…** (writes the folder, a spec file that
already does something, and a `.luarc.json` pointing the language server at the API stubs,
so a freshly made plugin is type-complete at once), **Open the Plugins Folder** and
**Reload Plugins**.

`aas --no-plugins` starts without any of them -- the way back into an editor a plugin
has broken. `aas --plugins-check [folder]` checks a folder headlessly: the file
parses, the spec has what a spec needs, the id matches the folder, the dependencies resolve.
It does NOT call `setup`: setup exists to add menus and panels, and running it without a
window would need a second, stubbed copy of the editor's API.

### What a plugin cannot do

This is the one section worth reading even if you never write one: it is about what somebody
else's plugin can do.

- **It gets exactly five Lua libraries** -- the same an addon gets: `base`, `table`,
  `string`, `math`, `bit`. There is no `io`, no `os`, no `package`, no `debug`; they are not
  opened at all. (Qt Creator's Lua plugins get all four, and its own source carries two
  TODOs about it.)
- **Files only through `aoui.fs`**, which is shut inside the plugin's own folder, its data
  folder and the open addon. Paths are canonicalized, so a symlink pointing out does not
  help. Reaching further needs the **May reach other files** grant.
- **Changing the addon is a second grant** (**May change the addon**). Both are asked in the
  strip at the top of the window, and **the attempt that asked is refused either way**:
  waiting for an answer would stop the editor on a plugin's schedule. The answer decides the
  next attempt.
- **There is no network and no way to start a process.** For the second there are External
  Tools, where the command line is one you wrote and can see.
- **A plugin that runs away is cut off**: every call has an instruction budget and a
  wall-clock deadline. Three aborted calls in a row switch the plugin off, and it says so in
  the Output dock.
- **Edits go through the same doors your hand uses**: the same undo commands, the same
  refusals. A plugin cannot do what a person cannot -- editing the graph during a run, for
  instance.

### What a plugin can do

`aoui.log(text [, "warning"|"error"])` -- a line in the Output dock, under the Plugins
category. `print` is the same thing (a plugin has no terminal).

`aoui.action.create(id, {title, shortcut, checkable, onTrigger})` -- an item in
Tools ▸ Plugins. It is a real menu action, so it turns up in Ctrl+K and takes a rebindable
shortcut in Settings ▸ Shortcuts **for free**.

`aoui.problems.set(rows)` / `aoui.problems.clear()` -- findings of its own in the Problems
dock, beside the validator's and the language server's. A row is `{severity, category,
message, target, line}`; `target` is an absolute file path (a double click opens it at
`line`) or a bare widget name (reveals it in the tree).

**Commands**: `aoui.document.*` (`info`, `tree`, `properties`, and with the grant
`addWidget`, `deleteWidget`, `renameWidget`, `setProperty`, `save`), `aoui.canvas.*`
(`select`, `selectNone`, `selection`), `aoui.run.*` (`start`, `stop`, `stepFrame`, `status`,
`eval`, `log`). Each takes one table of named arguments and answers a value, or
`nil, "why"` -- the Lua convention: a refusal is an answer, not a mistake.

`aoui.ui.dock(id, {title, layout})` -- a panel of its own. The layout is a table: the first
array entry is the widget name, the rest of the array are its children, the named keys are
its properties. The widgets are `Column`, `Row`, `Label`, `Button`, `CheckBox`, `LineEdit`,
`ComboBox`, `Table`, `Stretch`. An unknown name is refused with the path to it, and nothing
is built.

```lua
aoui.ui.dock("stats", {
  title = "Widget counts",
  layout = { "Column",
    { "Label", id = "total", text = "…" },
    { "Row", { "Button", text = "Refresh", onClick = recount }, { "Stretch" } },
    { "Table", id = "rows", headers = { "Class", "Count" } },
  },
})
aoui.ui.set("stats", "total", { text = "widgets: 42" })
```

`aoui.fs.read/write/list/exists`, `aoui.settings.get/set` (its own key; nobody else's is
visible), `aoui.plugin` (`id`, `name`, `version`, `dir`, `dataDir`), `aoui.macro.*` and
`aoui.async` (coroutine `wait`/`sync`/`wrap`).

### Hooks

Hooks are declared as a **table**, not by a call inside `setup`, and they are connected
before it: a plugin cannot sleep through the very first event. An unknown name is refused on
the spot, naming the path you typed, instead of a callback that silently never fires.

| Hook | When | What it gets |
|---|---|---|
| `editor.addonOpened` | an addon was opened | the descriptor's path |
| `editor.addonSaved` | an addon was saved | the addon's folder |
| `canvas.selectionChanged` | the selection changed | the names, primary first |
| `emulator.stateChanged` | a run started or stopped | `"stopped"`, `"running"`, `"paused"`, `"broken"` |
| `emulator.logged` | the addon said something | `{level, subject, text}` |
| `emulator.eventFired` | the run delivered an event | the event's name |
| `debugger.breakpointHit` | a stop | the reason, file, line and frames |
| `debugger.resumed` | the run was let go | -- |

`emulator.eventFired` arrives after the run's frame has finished. `emulator.logged` receives
a copy of the message through the Qt event queue, so the plugin can request a stop from
this handler.
Starting a new run discards log messages still queued from the previous run.

### Macros

**Tools ▸ Macros** records what plugins and the agent do, and the click that changes the
selection: start recording, stop, play, save to a file, open, **export as a plugin**. That
last one is a printer rather than a translator: a command's id IS its Lua path
(`document.addWidget` is called as `aoui.document.addWidget`), so what was recorded is
expressible as a plugin one for one.

Replay goes the ordinary way, so every step lands on the same undo stack and is refused in
the same places: a macro cannot do what the hand that recorded it could not. A command's own
side effects are not separate steps -- adding a widget selects it, and a recording of three
operations would otherwise come out five steps long.

**Menu gestures are not recorded in this version** -- neither the Add Widget dialog nor an
edit in the inspector. What is recorded is what passes through the command layer.

## 16. Notes and limitations

- **Textures** render only when a layer's `.bin` sits next to its `UITexture` descriptor;
  otherwise the layer falls back to its solid color.
- **In-game references** (hrefs starting with `/`, pointing at the game's resources outside
  the addon) and prototypes taken from the game's resources load only when a game root is set
  (see "Game resources ("/Mods/…")" in §3); without one the reference stays unresolved and the
  log says so once. Loaded game resources are read-only.
- The canvas needs a working GPU/graphics context. On a headless machine run the program
  under a virtual display (e.g. `xvfb-run`) for previews; loading, editing and saving do not
  need one.
- **The emulator** is not the game: what it models and what it does not is listed in §10
  "What the emulator does not do" and in the "Effects" section. Of the limits that are easy to
  miss: a rotation (a subtree's too) turns only the geometry of simple textures -- text stays
  upright, a nine-slice does not turn, and a click hits the original rectangle; without a game root the cursor `common.SetCursor` asked for is a similar system
  pointer, not the client's cursor.
