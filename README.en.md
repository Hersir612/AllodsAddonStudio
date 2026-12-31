# Allods Addon Studio

*Read in other languages: [Русский](README.md) · **English***

A **Qt6 / C++26** rewrite of [AOUIEditor](https://github.com/Ootsutsuki22/AOUIEditor) — a visual
editor for *Allods Online* user addons (XDB widget trees).

The original is C# / WinForms / MonoGame. This port targets a portable native stack and uses
**C++26 static reflection (P2996 + P3394 annotations)** to drive both XDB (de)serialization and the
property inspector from a single set of annotated aggregate structs — replacing C# runtime
reflection and the `TypeDescriptor` / `PropertyGrid` machinery.

**[Download v0.51.0](https://github.com/Hersir612/AllodsAddonStudio/releases/v0.51.0)** ·
Windows x64 (installer, portable ZIP, signed automatic updates) ·
Linux x64 (tar.gz, glibc 2.44 or later).

**v0.51.0** adds [UTF-8 and CP1251 selection](docs/USER_GUIDE.en.md#lua-encoding-and-spell-input)
to the emulator and CLI. The console, debugger and `GetString()` use the addon's encoding.
Use [BindCastProbe](examples/BindCastProbe.md) to compare key binds and clicks.
This release also improves saving, draft recovery and widget name checks.

**v0.50.2** catches two Lua errors in the emulator. Calling `SetBackgroundColor`
requires a background layer. Check `HasTexture` before requesting an optional
icon with `GetTexture`.

**v0.50.1** fixes button clicks in the emulator. With `ReactionOnUp`, releasing
the left mouse button over the same control sends one click with `active=true`
and `count=0`. Use [ReactionProbe](examples/ReactionProbe.md) to compare with the game.

**v0.50.0** — [Forge dependencies](docs/USER_GUIDE.en.md#forge-dependencies)
for GitHub and GitLab, the [live widget tree](docs/USER_GUIDE.en.md#live-tree)
and [seven Alfa-ao compatibility cases](tests/alfa_ao/README.md).

**v0.49.0** introduces Allods Addon Studio. Run `aas.exe` on Windows or `./aas` on Linux. The old command still works. On first launch the editor imports settings, themes, plugins, macros and recovery files. If the primary update service is unavailable, the editor checks [GitHub Releases](https://github.com/Hersir612/AllodsAddonStudio/releases). Both channels carry the same signed update.

In **v0.48.0** shared runs expose the live forms of other addons. Test the return of
a standalone button when AOPanel hides its slot, delayed raid moves, LFG votes and
item transactions. Registry ZIP and PAK packages now retain `.bev` and `.bsb` audio.
[Run the seven-addon compatibility suite](tests/sbulatnikov/README.md).

In **v0.47.1** the manifest editor and `--check-release` accept `GPL-2.0-or-later`
and `GPL-3.0-or-later` from the Allods Open Addons schema.

Since **v0.47.0** the editor loads client resources for F5, opens and saves addons,
searches, validates, imports and exports in the background. You can browse the
tree, inspect properties, pan and zoom while the editor works. Use the progress
card to cancel an operation. Cancelling a batch write rolls back the entire batch.
[How progress and cancellation work](docs/USER_GUIDE.en.md#background-operations-and-cancellation)

To check a Lua call from the command line, try
`aas --api-conformance --card group.IsLeader`.
The [report on 2,910 client 18.0 API cards](docs/API_COVERAGE.en.md) lists
the scenarios covered and the questions that still need a live client.

## What it does

- **Opens an addon** from its `AddonDesc.(UIAddon).xdb`, following the whole `href` graph, and
  shows it as an object tree, a property sheet and a live canvas at once. Recently opened addons
  live under **File ▸ Open Recent**.
- **Edits** every field reflectively (text / enum / reference / color / list editors), with
  **undo/redo for every edit including lists**; values **inherited from the prototype** are shown
  greyed-italic, with a right-click reset back to the prototype.
- **Edits on the canvas**: mouse move/resize with **snapping** to neighbours' edges/centres,
  **multi-select** (Ctrl+click and marquee), arrow-key nudging, **copy/paste/duplicate** of
  widget subtrees (Ctrl+C/V/D), a **grid and rulers** with a cursor marker, and prototypes
  dragged from the palette straight onto the canvas.
- **Renders** the layout on the GPU: DXT textures, nine-slice and animated layers, additive
  blending, and **text with the real game fonts** (the original draws no text at all) --
  styled per `<rs class>` span rather than by the first span over the whole widget.
- **Resolves prototypes** (inherited fields/children), **Priority** ordering and **WidgetSizing**,
  so the preview matches the game for prototype-based addons.
- **Validates the addon offline** (Tools ▸ Validate Addon): loader diagnostics, missing texture
  `.bin`s, unset required layers/variants, duplicate names, non-ASCII resource names, scripts —
  missing, duplicated, or present on disk but absent from `ScriptFileRefs` — plus dead
  resources, off-screen widgets, overlapping buttons and locale gaps. A finding you have
  looked at can be **suppressed** per addon; the **Corpus** dock runs the whole set of
  published addons from the window, each in its own process, and walks from a failing row
  into the debugger.
- **Does not lose unsaved work**: a **draft** of the unsaved graph and script buffer is
  written on a timer outside the addon and offered back on the next open; the addon's
  **session** (which script, which line) comes back with it; and the closing question lists
  every unsaved thing as its own row, with a **Diff** of what would be lost.
- **Understands the Lua wiring**: **Find Usages** (Ctrl+Shift+U) scans `.lua`/`.xdb`/`.txt`
  for a widget's/resource's name, and **Rename Widget** (F2) refactors the scripts' string
  references too — inside string literals only, on word boundaries.
- **Searches and replaces across the addon**: **Find in Files** (Ctrl+Shift+F) takes any text
  over every `.lua`/`.xdb`/`.txt` — whole words or a regular expression, with a file mask and
  results grouped by file; replacing the checked lines writes each file back **in its own
  encoding** (a cp1251 script stays cp1251, a `.txt` stays UTF-16). Inside the script editor a
  **Ctrl+F / Ctrl+H** find bar highlights every hit, F3/Shift+F3 walk them, and "replace all"
  is one undo step.
- **Edits scripts** in a built-in Lua editor: highlighting, folding, bookmarks, snippets, auto
  indent and a **language server** (lua-language-server with generated stubs for the whole Allods
  API) — go to definition, references, rename, completion, formatting, quick fixes and diagnostics
  in the Problems dock.
- **Runs an addon without launching the game** (Emulator, F5): the addon's real scripts execute on
  LuaJIT with a virtual clock, events, reactions, a world fixture and a live canvas, and the
  client's common scripts are loaded for the addon that asks for them (`useCommonScripts`), as
  the game does. Bars fill, panels travel and icons spin: fade, move, resize, rotation and
  text-scale effects run on the virtual clock and are drawn on the canvas, and effect
  sequences send their step and finish events (UniverseMeter's timer hangs off them);
  content is clipped by `clipContent`; list containers are modelled in full, with the
  wheel scrolling them. **What is on screen is what the game would show**: a window the addon
  has not opened is not drawn (112 of ModernUI's 4196 widgets are visible), and what sits under
  the cursor is re-picked every frame, so a tooltip goes away when the mouse does. The world is driven by sliders in the dock (health, mana, rage, PvP,
  zone, target, combat), and "Exercise All" pokes every reaction the XDB declares. **A fight is
  a file**: a JSON timeline (damage, healing, buffs, casts, deaths, spawns) over a fixture that
  can hold a raid, mobs and pets -- which is how a damage meter counts, a boss mod arms its
  module and a floating combat text prints, without setting foot in a dungeon. **Windows move
  with the mouse**: drag and drop with both of its confirmation forks, so a forgotten
  `DNDConfirmPickAttempt` shows up in a run instead of in the game. **The player talks to
  the addon**: the dock's chat line carries a slash command to the addon (ModernUI's
  `/mui lock`), Enter, Esc and Tab reach input fields, the Esc manager and the `TabOrder`
  ring, and the game window is resized mid-run -- with `EVENT_POS_CONVERTER_CHANGED`, as in
  the client. Anything the emulator cannot do yet says so out loud -- including names that are in neither the docs nor
  the client API -- instead of answering a silent `nil`. Headless too: `--emulate`,
  `--exercise`, `--json`, `--corpus`, `--screen`, plus `--record` / `--replay` to write a
  run down and do it again exactly.
- **Draws the game's own resources**: `/` references to stock widgets and layers resolve from the
  client folder (read-only — one addon is still the thing being edited).
- **Tool docks**: texture preview with **PNG export**, a sound player (play/pause/seek), a
  **text editor** — localized strings and format files are edited in place, preserving their
  encoding (UTF-16) — an **undo history**, a **usages** dock, and a read-only **reference
  addon** with widget copying **that carries the dependencies along**.
- **Exports**: the **addon as a player-ready zip** (live files only — no source images, no
  litter, no unused descriptors) and the **canvas as a PNG** (offscreen render with textures
  and text). Imported textures remember their source — **Reimport Changed Textures** rebuilds
  the stale ones with one menu item.
- **Creates / saves** addons and widget files (including the ready-made prototype catalog);
  **Save As** writes a self-contained copy; the **AddonDesc generator** rebuilds the descriptor
  from the folder contents.
- **Imports textures** (JPEG/PNG/PSD → DXT `.bin` + `(UITexture).xdb`) and **sound banks**
  (WAV/MP3/OGG/FLAC → FMOD `.bsb`/`.bev` + `(FMODProject)`/`(UIRelatedSounds)` XDBs) natively —
  no FMOD Designer, no AOSoundConverter. The default codec is **Vorbis, the codec real game
  banks use** (setup-header CRCs match a real game bank byte-for-byte); MP3 and PCM16 remain
  options. The FMOD FEV/FSB5 writer was reverse-engineered
  (see [docs/allods_fev_generation.en.md](docs/allods_fev_generation.en.md) and
  [docs/allods_sound_format.en.md](docs/allods_sound_format.en.md)).
- **Headless CLI**: `--convert-texture`, `--export-texture` (the reverse converter: texture → PNG),
  `--convert-sounds`, `--validate` (exit-coded validator — for CI),
  `--screenshot` (offscreen form render to PNG), generators from the embedded API cards —
  `--lint-std` (a luacheck std for the addons' lint gate), `--api-stubs` (LuaCATS stubs) and
  `--api-names` (the emulator wall's name list), plus the update-package signing commands.
- **Extends in Lua**: a folder with a `name.lua` adds items to the menus (and with them a
  place in Ctrl+K and a rebindable shortcut), rows to Problems, a panel of its own built from
  a declarative table; it listens to what a run does and edits the addon through the same undo
  commands your hand uses. A plugin gets the same five Lua libraries an addon does -- no `io`,
  no `os`, no `package`, no `debug`; files only through `aoui.fs`, inside its own folder and
  the open addon; no network and no way to start a process; and a plugin that runs away is cut
  off by a watchdog and switched off. **Tools ▸ Macros** records work through that same command
  layer and **prints a recording as a ready-made plugin**.
- **Russian and English UI** (View ▸ Language) and **auto-update** of Windows builds with
  Ed25519 signature verification.

## Documentation

- **User Guide** — [English](docs/USER_GUIDE.en.md) · [Русский](docs/USER_GUIDE.md) — the UI,
  opening/editing addons, the canvas and its aids, diagnostics.
- **Developer Guide** — [English](docs/DEVELOPER_GUIDE.en.md) · [Русский](docs/DEVELOPER_GUIDE.md) —
  architecture, the reflection backbone, module map, building, testing, extending the model.

| Editor overview (UniverseMeter) | Player frame (ModernUI) |
|---|---|
| [![overview](docs/images/editor-overview.png)](docs/images/editor-overview.png) | [![modernui](docs/images/editor-modernui.png)](docs/images/editor-modernui.png) |

## Stack

| Concern            | Original (C#)           | This port (C++)                          |
|--------------------|-------------------------|------------------------------------------|
| UI                 | WinForms                | Qt 6 Widgets                             |
| Docking            | DockPanelSuite          | Qt Advanced Docking System (submodule)   |
| Graphics editor    | MonoGame                | QRhi (`QRhiWidget`), shaders via `qsb`   |
| Images / DXT       | ImageSharp + DxtDecoder | QImage + own DXT codec (decode & encode) |
| Sound              | FMOD Designer (external)| own FEV/FSB5 writer + vendored codecs    |
| Serialization      | reflection + attributes | `std::meta` + `[[=annotations]]`         |

## Requirements

- **GCC ≥ 16** — static reflection needs `-freflection` and the `<meta>` header. Clang (≤ 22)
  does not accept `-freflection` yet. (clangd IDE diagnostics on this tree are false positives;
  the GCC build is the source of truth.)
- **Qt ≥ 6.12** (the build asks for it and runs in Qt strict mode), including Qt Shader Tools (`qsb`), GuiPrivate (QRhi),
  **Qt Concurrent** (background tasks) and **Qt Multimedia** (the sound player), plus **Qt Linguist Tools** (`lupdate`/`lrelease` -- the
  Russian UI is built along with the binary).
- **zlib** (Allods `.bin` textures are raw deflate), **OpenSSL** (Ed25519 signing of update
  packages) and **libarchive** (an addon opened from a `.zip`/`.rar`/`.7z`).
- CMake ≥ 3.25, Ninja.

## Building

```sh
git clone --recursive https://github.com/Hersir612/AllodsAddonStudio.git   # ADS is a submodule
cd AllodsAddonStudio
CXX=g++ cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j14   # not a bare -j: one translation unit takes up to ~3 GB of memory

./build/aas
# headless smoke test (clean exit + reflection self-test on stderr):
QT_QPA_PLATFORM=offscreen AOUI_SELFTEST=1 ./build/aas
```

Tab and panel icons require Qt SVG matching the Qt version in the bundle.
On Arch Linux, install `qt6-svg` for Linux and `mingw-w64-qt6-svg` for the Windows cross-build.
The deployment scripts bundle the Qt SVG library and the `qsvgicon` and `qsvg` plugins.
Before signing, `scripts/package-studio.sh` extracts both archives and checks the icons
in light and dark themes. The Windows check requires `unzip`, `x86_64-w64-mingw32-pkg-config` and Wine.

Checking and previewing WebP images requires the `qwebp` plugin from Qt Image Formats.
Both `scripts/deploy-*.sh` scripts look in the target Qt installation's `imageformats`
directory. For a separate build, set `AOUI_QWEBP` to the path to `libqwebp.so` or `qwebp.dll`.

### Windows (cross-compiled via mingw-w64)

The whole stack cross-compiles to a native Windows binary with **mingw-w64 GCC 16** (accepts
`-freflection`) and **mingw-w64 Qt 6** — including the QRhi renderer, which runs on Direct3D 11
there. You need `mingw-w64-qt6-base`, `mingw-w64-qt6-shadertools`, `mingw-w64-qt6-multimedia`,
`mingw-w64-zlib`, `mingw-w64-openssl`, `mingw-w64-libarchive` and a host Qt 6 (for the host moc / rcc / qsb tools),
pointed at via `QT_HOST_PATH`:

```sh
QT_HOST_PATH=/usr x86_64-w64-mingw32-cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j12
# build-win/aas.exe is a GUI-subsystem PE; ship it with the Qt + mingw runtime
# DLLs and the platforms/qwindows.dll platform plugin
# (scripts/deploy-windows.sh assembles such a bundle automatically).
```

Prebuilt packages (Windows installer/zip, Linux tar.gz) are attached to every
[release](https://github.com/Hersir612/AllodsAddonStudio/releases) —
[latest is **v0.51.0**](https://github.com/Hersir612/AllodsAddonStudio/releases/v0.51.0).

## Layout

```
src/
  main.cpp              entry point
  cli/                  headless modes: --emulate, --validate, --screenshot, converters, API generators
  app/                  Qt UI
    MainWindow.*          coordinator: ADS dock host, menus/toolbars, wires the components
    AddonDocument.*       owns the addon graph + widget clipboard (load/save/clone, no UI)
    ObjectTreePanel.*     filterable object tree + item↔object maps (objectSelected signal)
    PlacementToolbar.*    placement bar (Align/Sizing/Pos/Size/High, placementCommitted signal)
    TreeIcons.*           drawn per-type tree icons
    RenderView.*          QRhi canvas (pan/zoom, picking, drag/resize, snapping, multi-select, MSAA)
    PropertyModel.*       reflective inspector model (edits / undo / arrays / inheritance)
    PropertyDelegate.*    combo / reference / color / file-browser editors
    Dialogs.*             New Addon / Create Widget File / Generate AddonDesc dialogs
    TexturePreview.*      texture preview dock + PNG export
    SoundPlayer.*         sound player dock (QAudioSink)
    TextFileEditor.*      localized-strings / format-file editor dock
    ScriptEditor.*        Lua editor dock (tabs, bookmarks, snippets, symbol search)
    CodeEdit.*            the code widget itself: gutter, folding, scrollbar marks, brace pairs
    LspClient.*           lua-language-server client (diagnostics, navigation, completion)
    IssuesPanel.*         Problems dock: validator and language-server findings, per-addon suppressions
    CorpusPanel.*         Corpus dock: the set of published addons, each in its own process
    autosave.*            the draft of unsaved work: a graph snapshot + the script buffer, offered back
    OutputPane.*          Output dock (and the emulator console's right pane): file:line links, filter with context, categories
    cost_delegate.*       cost bars in the profile (absolute / of the run / of the group)
    value_format.h        the debugger's value formats: hex numbers, escaped/hex string bytes
    debug_annotations.h   a frame's values at the ends of the lines that declared its locals
    hover_arbiter.h       whose hover answer shows: debugger > diagnostic > language server
    UsagesView.*          usages dock + partial replace inside string literals
    EmulatorPanel.*       emulator dock: transport, clock, reactions, world knobs
    EmulatorSession.*     the run's timer and the bridge between runtime and docks
    locator.h             Ctrl+K locator engine (widget / file / command / API scopes)
    validator.h           offline addon validation (Tools ▸ Validate Addon)
    addondesc_generator.h AddonDesc generator from folder contents
  emu/                  the addon emulator: LuaJIT sandbox, widget binding, the API stub wall,
                        event and reaction buses, world fixture, drag and drop, sandbox layout
  reflect/              the C++26 reflection backbone
    fixed_string.h        structural compile-time string (annotation payloads)
    annotations.h         SkipProperty / DisplayName / FileRef / XmlAttr / ColorRGBA / ...
    meta.h                std::meta idiom wrappers (GCC 16, P2996)
  model/                the ported data model structs (all of ResourceSystem)
    xml.h                 generic XDB (de)serializer + path rebasing + AOUI_XDB
    inspect.h             property tree + child-reference enumeration for the UI
  io/                   project.h (href graph: load / save / Save-As / snapshotTree + diagnostics),
                        texture converters (texture_import, psd) and sound converters
                        (audio_decode / mp3_encode / vorbis_encode / fsb5 / fev / sound_import),
                        prototype catalog (prototypes.h), player backend (audio_player),
                        text_diff.h (the line diff behind "what exactly would I lose")
  render/               layout, prototype inheritance, DXT codecs, text, fonts, offscreen,
                        container_arrange.h (a container's element flow: direction, interval,
                        scrolling)
  update/               auto-update: release polling + Ed25519 package signing
  updater/              standalone update apply-helper (Windows)
tests/                  QTest suites (143 suites: serialization / sound / text / inspector /
                        validator / prototypes / offscreen / lsp / locator / pak /
                        texture_probe / emu_container / emu_world_items / emu_combat / ...)
third_party/
  Qt-Advanced-Docking-System/   submodule
  luajit/                       LuaJIT 2.1 (MIT) — the addon emulator's engine
  qtcreator/                    borrowed Qt Creator pieces (GPL-3.0 WITH the Qt exception)
  syntax-highlighting/          KSyntaxHighlighting 6 (MIT) — Lua highlighting
  audio/                        vendored decoders (dr_wav/dr_flac/minimp3/stb_vorbis), the shine MP3
                                encoder, pinned libogg 1.3.6 + libvorbis 1.3.7 (FSB5 Vorbis encoder)
```

## File encodings (preserved from the original)

- `.xdb` → UTF-8, no BOM
- `.txt` → UTF-16 LE (BOM; files with a BE BOM are written back as BE)
- `.lua` → ANSI / Windows-1251 (Russian client)

## License

The project's own code is MIT — see [LICENSE](LICENSE). This project is a port of
[AOUIEditor](https://github.com/Ootsutsuki22/AOUIEditor) (MIT, © Ootsutsuki22), whose copyright
notice is retained.

The project vendors portions of [Qt Creator](https://github.com/qt-creator/qt-creator)
(GPL-3.0-only WITH Qt-GPL-exception-1.0, under `third_party/qtcreator/`), therefore
**binary distributions as a combined work are distributed under the terms of
GPL-3.0-only WITH Qt-GPL-exception-1.0**. The full third-party component registry lives in
[docs/THIRD_PARTY.md](docs/THIRD_PARTY.md).

## Status

A working editor. The entire C# `ResourceSystem` model is ported, one reflective engine drives
serialization, the inspector, the object tree and Save-As; feature-wise the port is a superset of
the original (the parity audit is closed).

**Model & IO**
- Generic reflective XDB reader/writer (one `for_each_member` engine, no per-type code) with
  byte-level fidelity to the game format (tab indentation, ` />`, UTF-8 no BOM).
- Href object graph: load / save / **Save As** (copies the tree to a new root and rebases every
  path + relative href), plus a reflection-built `tag → factory` registry for polymorphic root
  dispatch.
- Categorized load diagnostics with the referring file; loads real Windows-authored addons
  (case-insensitive per-component path resolution + backslash hrefs).

**Renderer (QRhi)**
- Widget layout (`CalculatePosition`), colored-quad fallback, DXT1/3/5 textures from Allods
  `.bin`, the layer triad (Simple / Tiled nine-slice / Animated) and — beyond the original — text
  with localized strings, stylesheets (an `<rs>` class per span), outline/shadow and the real
  game fonts.
- **Prototype inheritance** (with cycle guards), Priority ordering and WidgetSizing (an `Item.cs`
  port); 4× MSAA; a window-independent **offscreen renderer**.
- Canvas aids: pan/zoom, content fit or fixed-resolution presets, click picking, move/resize with
  snapping and guides, marquee multi-select, X-Ray, selection isolation, additive (ADD/HIGHLIGHT)
  blending and button-state preview (with live hover/pushed).

**Editor**
- ADS docks with layout persistence across sessions; a reflective inspector with undoable scalar,
  reference and list edits, prototype-inherited value display and reset-to-prototype; an object
  tree with a filter (Ctrl+F) and prototype styling; main and placement toolbars; widget
  copy/duplicate; the validator; texture and sound import/export; Russian/English UI; auto-update.
- A script editor with a **language server**: diagnostics, navigation, references, rename,
  completion, snippets, formatting; the Ctrl+K locator; a Problems dock fed by both the validator
  and the server; a global navigation history.

**Addon emulator**
- An addon's scripts run on vendored LuaJIT on top of the **client's real common scripts**
  (`SampleCommon`) — TWidget, `Class()`, advEvent/advReaction are not reimplemented in C++, they
  work as they do in the game. Only the native layer is emulated.
- A virtual clock and event bus, reactions (click / pointing / bind / wheel), fade effects, addon
  texts, a world fixture with knobs in the dock, and a wall of self-declaring stubs: what the
  emulator cannot do names itself once instead of answering `nil`.
- **A fight as data**: a scenario timeline with repeats and lists of amounts (spread without a
  random number generator), a raid of groups, mobs and pets in the fixture, `raid.*` and
  `group.*` in full. Every change moves the world FIRST and sends the client's event after --
  with the fields the documentation names.
- **Ready check, inspection, portraits**: the whole group-or-raid poll (start, answer, time
  left, three events, an end on the virtual clock); inspecting another player's gear -- only a
  player, and only the current target, as in the client; portrait slots and character scenes
  with their ranges checked and an occupied slot evicting its owner.
- **The bag, the gear and the talents**: containers with real holes in them (the docs forbid
  both `ipairs` and taking the table's size for the container's), `itemLib.*` in full, two
  stacks of one thing sharing one `ItemId` resource, a swap through `EquipItemByIdToSlot` that
  sends the client's event or refuses out loud with `EVENT_EQUIP_FAILED`, and the two-step
  talent write (mark, then apply) as the game has it. The [**43-addon** corpus](tests/oldodin/README.md) runs both with
  and without a raid encounter; its baselines record older addons' calls to removed APIs.
- **Client 18.0 Lua API coverage.** `python3 scripts/run-api-conformance.py --json` reports checks and open
  questions for each reference card. One check distinguishes implementations from stubs.
  Two others inspect the results: they compare returned fields with the documentation and
  identify functions that give the same answer for every sampled object. For current
  counts and commands to reproduce them, see [`docs/API_COVERAGE.en.md`](docs/API_COVERAGE.en.md).
- **The client’s stock interface.** Select the installed client as the Stock UI source
  in the emulator dock. The emulator reads the forms and textures from `data/Packs`
  and draws them beside the addon's widgets. It detects the layout from the resources,
  including those of builds 630, 633, 635 and CTS 44. Open the
  bag with `B` or the Bag button. The Deposit button starts an interaction with a
  banker (`isDepositeBoxAccessor` in the fixture). Both windows use the fixture’s
  items. To move items into the deposit box, give `ITEM_CONT_DEPOSITE` a nonzero
  `size` in your fixture’s `containers` list. The action bar, minimap, player frame
  and target frame use the same world.
  In **Raid boss**, click Бартош’s health bar to target him. Party leaders, raid leaders
  and raid assistants can right-click their portrait to start a ready check. Other members
  respond after one second of virtual time.
  Right-click a member’s frame to open their menu without changing targets. Raid leaders
  can appoint assistants and a loot master, and drag members between groups.
  Press `O` for the friends and ignore lists. The window, member menus and Lua's
  `social.*` functions share the same entries.
  In the Workshop world, press **Shift+K** for [crafting](docs/images/stock-craft.png)
  or **Shift+H** for [alchemy](docs/images/stock-alchemy.png). Collecting the result
  consumes the ingredients and adds the finished items to your bag.
  Press `Ctrl+M` to choose a PvE destination and roles in the [group finder](docs/images/stock-lfg.png).
  On the [PvP tab](docs/images/stock-pvp.png), you can leave the queue for Яр.
  In the Yar world, play **Yar battle** to watch the [checkpoints](docs/images/stock-battlegrounds.png).
  Press **Shift+B** for the [scoreboard](docs/images/stock-scoreboard.png).
  The [results](docs/images/stock-results.png) appear after one minute.
  Press `H` for the [day](docs/images/stock-calendar.png) or [month](docs/images/stock-month.png)
  schedule. Click an event for its [details and rewards](docs/images/stock-event.png).
  Press `N` for [talents](docs/images/stock-talents.png). Use the two buttons beside chat
  for [emotes and moods](docs/images/stock-emotions.png). Press `Z` to
  [talk to a nearby NPC](docs/images/stock-npc.png). In the default world, Торговец Ждан
  offers [trade](docs/images/stock-vendor.png), banking, [mail](docs/images/stock-mail.png)
  and the [auction house](docs/images/stock-auction.png).
  Right-click Лекарь’s party frame to [trade](docs/images/stock-trade.png).
  To receive an invitation, select Лекарь in the dock and click **Trade invite**.
  **Alt**-drag a stack to an empty slot to [split it](docs/images/stock-split.png).
  **Shift**-right-click a vendor item to [choose a quantity](docs/images/stock-buy.png).
  The default world opens the [loot bag](docs/images/stock-loot.png),
  [Need/Greed roll](docs/images/stock-roll.png) and [master loot](docs/images/stock-master.png).
  In the raid, pass on the idols after Бартош dies. Target the boss and press `Z` to
  [open the loot bag](docs/images/stock-context.png), then click the stack to collect it.
  Press `J` to open the [stable](docs/images/stock-stable.png). Choose a skin, feed a mount
  or drag its icon to the action bar. Press the same slot again after the
  [summon](docs/images/stock-mount-cast.png) finishes to dismount.
  Press `G` for the [guild overview](docs/images/stock-guild.png) to edit the description
  and news. Right-click a player in the [roster](docs/images/stock-guild-members.png)
  to whisper, edit a note or change their rank. Lua addons see the changes through `guild.*`.
  Press Esc for the client menu and right-click a portrait for its context menu. Pick a class in
  the world selector to try its action bar. Custom fixtures can set `"classActionPreset": true`
  to fill the first three slots that are free using `avatar.className`.
  Try `--fixture class:BARD` for tempo notes or see [all 11 class panels](docs/USER_GUIDE.en.md#class-panels).
  Choose the Purgatory world and play the fight to see [combat text](docs/images/stock-combat-text.png)
  and try [both resurrection paths](docs/USER_GUIDE.en.md#purgatory).
  Use `--game-root <client> --stock-ui client` to require all gameplay forms.
  In `auto`, the emulator warns and substitutes the built-in map for each incompatible
  form. If the databases disagree or their layout is ambiguous, it uses the map for
  the entire interface. `--stock-ui map` works without a client installation.
  `--stock off|lenient|strict` controls map lookups.
- **Several addons in one world** (`--together` on the command line, the **Together** row and
  its **Addons...** button in the dock): shared world, clock, fight and audience, so
  `common.SendUserModsEvent` finally has somebody to reach. ModernUI's LibGS handshake reaches
  the addon beside it; payloads are copied between Lua states under the limits the card for
  `common.SendEvent` lists. A **Crossings** tab shows what reached whom, and how often. The
  screen stays one graph per addon -- the canvas shows one member at a time, and that is
  written down in the code as undone rather than forgotten.
- **Running it by hand**: the world is chosen in the dock (and **Save World...** writes what
  the knobs were turned to back into the file, touching nothing else in it), a journal carries
  its own setup -- the world, the starting window, the CoreScripts folder, the fight -- and a
  replay (the dock's button or `--replay`) stands in it, the dock's settings survive a
  restart, and for the length of a run the canvas becomes the player's screen -- the editor's
  furniture (grid, guides, X-Ray, selection outline) is not drawn, the addon's tooltip and the
  cursor it asked for (`common.SetCursor`) are, and editing the run's graph is refused rather
  than recorded as an undo command against an arena that dies at Stop.
- **The corpus as a gate**: `--write-baseline` records what all 43 addons answer, and
  `--baseline` compares a run against it and names the field that moved. Under that flag the
  exit code answers "did anything change", not "did anything raise".
- **Profiling a run**: the client gives an addon no profiler, and the emulator owns every entry
  into its Lua -- so it knows what loading each script cost, what every event, reaction,
  `DelayedCall` and frame handler cost, which of the addon's functions are dearest (named by the
  file and line they were defined on) and which API calls it makes by the thousand. A "Profile"
  tab in the dock and `--profile` on the command line. **Two modes, because there are two honest
  answers:** work in VM ticks -- a function of the inputs, so it can be diffed between versions
  and kept in CI -- and real milliseconds, for which the debug hook is removed entirely (or
  LuaJIT would never leave its interpreter). The run report does not move: over the earlier
  32-addon corpus it is byte-identical whether or not the run was measured, with one measured
  exception written down in the guide (ModernUI's DnD registration count follows addresses,
  and a profiler moves them).
- **An addon debugger**: stopping the run where it is -- breakpoints on a **line** (click the
  editor's gutter, or F9), on an **error**, on a **seam of the run** and on an **API call**;
  stepping in, over and out; the call stack with the frame's locals and captured values; watch
  expressions, conditions and logpoints. A "Debugger" tab in the dock and the `--break*` family
  on the command line. **A measured limit, said out loud:** published addons ship stripped
  bytecode, which carries no line table at all, so a line breakpoint there is **refused with a
  reason** rather than armed and silently dead (the other three kinds work on bytecode too). An
  armed breakpoint that never fires does not change the run by a byte -- that is a gate.
- **Personal events** as the client has them: ten events are delivered only for objects somebody
  claimed (`EnablePersonalEvent`, or a filter at registration), the stock interface holds the
  claims on the avatar and its target, and a suppressed delivery is named in the log -- which is
  the reason behind "the bar does not update in the game and there is no error anywhere".
- **Drag and drop in full**: eight widget methods, seven states, the five `EVENT_DND_*` events.
  The engine moves nothing -- it asks permission twice, to start and to finish, and the addon
  moves the window itself. Fail to confirm and the window stays put with nothing said anywhere;
  that is exactly how it looks in the game, and now it is visible in a run. The gesture on the
  canvas -- press, drag, release -- is journalled and replays as itself.
- **List containers**: `PushBack` / `PushFront` / `Insert` / `At` / `Remove` / `RemoveItems` and
  scrolling (`SetContainerOffset` / `EnsureVisible` / `IsSliderMin|Max`); a removed element goes
  back to its owner rather than being destroyed. The canvas arranges elements by
  `widgetsArrangement` and `elementsInterval` — fields the original never read at all.
- **The player talks to the addon.** The dock's **Chat** line (and Enter on the canvas when
  no field holds the keyboard) is the client's chat line: a command the client knows stays
  the client's, and one it does not goes to the addon as `EVENT_UNKNOWN_SLASH_COMMAND` --
  which is how `/mui` and AceConsole commands finally reach an addon. Enter, Esc and Tab
  reach input fields (`ReactionEnter`, `ReactionEsc`, focus changes as a
  `reactionFocusChanged` pair); an Esc no field takes closes the addon's top lock through the
  Esc manager (no answer means a ban until restart, as in the client; the `addonName` of
  `SCRIPT_ESCSEQUENCE_CLOSE` is the system name `"UserAddon/<folder>"`, the same as
  `GetAddonSysName`), and Tab walks the widgets by `TabOrder`. The game window is resized
  mid-run (the **Window** box, `--screen WxH`): the virtual screen follows the rule on the
  `GetPosConverterParams` card, the graph is laid out again (`WIDGET_ALIGN_LOW_ABS` widgets in
  real pixels, as in the client), and only then does `EVENT_POS_CONVERTER_CHANGED` arrive. All
  of it is journalled and replays.
- **Effects in full.** Effect sequences read their real fields (`cycled`, `sendStepEvent`,
  `sendFinishEvent`, `eventLabel`, `startOffsetMs`, the `EA_*` algorithms) and send
  `EVENT_EFFECT_SEQUENCE_STEP` / `_FINISHED` -- UniverseMeter's timer hangs off them, and the
  meter used to load clean and never refresh once. Rotation (`Rotate`, `PlayRotationEffect`)
  and text scale (`SetTextScale`, `PlayTextScaleEffect`) are drawn on the canvas: the back
  and front layer textures turn about the widget's centre and are cut to its box unless it
  says `clipContent=false`, `RotateWithChildren` and `PlayRotationWithChildrenEffect` turn the
  whole subtree about the root's centre, and a TextView's text grows about its centre. A buff put on again
  is `EVENT_OBJECT_BUFF_CHANGED` and one instance, not a second copy beside the first.
- The acceptance corpus: the official samples plus four real addons (ModernUI, ModernBossMod,
  ModernScrollingBattleText, ModernDamageMeter). Defects it found were fixed in the addons.

Verified by **147 CTest suites**, headless render screenshots and loading **real addons**
(ModernUI, UniverseMeter, Universe, official samples).

### Headless hooks (testing / screenshots)

`AOUI_SELFTEST` (clean-exit smoke), `AOUI_OPEN=<file>`, `AOUI_DEMO` / `AOUI_TEXDEMO` /
`AOUI_AIDDEMO` (built-in scenes), `AOUI_SHOT=<png>` (window grab), `AOUI_OFFSCREEN_SHOT=<png>`
(offscreen render) and the aid toggles `AOUI_XRAY` / `AOUI_BUTTONSTATE=<state>` / `AOUI_RES=<WxH>`
/ `AOUI_RHI=<backend>`. Loading needs no GPU; **rendering does**: run render screenshots under
Xvfb with software GL (`QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1`). The `offscreen`/`minimal`
QPA platforms provide no GL/Vulkan context, so truly headless rendering needs a host whose QPA
supports it.
