# Allods Addon Studio — Developer Guide

*Language: [Русский](DEVELOPER_GUIDE.md) · **English***

This document describes the architecture, build, and internals of Allods Addon Studio for people
working on the code. For end-user instructions see the [User Guide](USER_GUIDE.en.md).

---

## 1. The central idea

The original C# editor used **runtime** reflection (`System.ComponentModel` /
`TypeDescriptor` / `PropertyGrid`) to drive both XDB (de)serialization and the property grid
from the same attributed classes. This port does the same with **compile-time** static
reflection (C++26, **P2996** + **P3394** annotations): a single set of annotated *aggregate
structs* drives

- XDB read/write,
- the property inspector,
- the object-tree child enumeration,
- Save-As path rebasing,

with **no per-type hand-written code**. Add a field to a model struct and it automatically
appears in the serializer, the inspector and the tree. One reflective engine walks any
struct's members (`for_each_member`) and dispatches on the member's type with `if constexpr`.

The only place static reflection isn't enough is *polymorphic construction from a root tag*
(`Type.GetType(tag) + Activator.CreateInstance` in C#). That is handled by a
reflection-built `tag → factory` registry rather than a hand-written switch.

---

## 2. Toolchain & build

| Tool | Version | Why |
|------|---------|-----|
| **GCC** | ≥ 16 | Static reflection: `-freflection`, `<meta>`, the `^^` operator. Clang ≤ 22 does **not** accept `-freflection`. |
| **Qt** | ≥ 6.12 (enforced by CMake) | Widgets, Xml, **GuiPrivate** (QRhi), **ShaderTools** (`qsb`). |
| **zlib** | any | Allods `.bin` textures are raw-deflate. |
| **CMake** | ≥ 3.21 | Build. |
| **Qt Advanced Docking System** | submodule | Docking; vendored in `third_party/`. |

```sh
git clone --recursive https://github.com/Hersir612/AllodsAddonStudio.git     # ADS is a submodule
cd AllodsAddonStudio
CXX=g++ cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
QT_QPA_PLATFORM=offscreen ctest --test-dir build   # run the test suite
```

The `-std=gnu++26 -freflection` flags are scoped to the project's targets (not the vendored
ADS). **IDE clangd diagnostics on this tree are false positives** — clang doesn't understand
`-freflection`/`-mno-direct-extern-access`/`-Isrc`. The GCC build is the source of truth.

---

## 3. Repository layout

```
src/
  main.cpp              the entry and nothing else: the crash trap, cli::runHeadless, otherwise
                        QApplication (translation, theme), the window, app::runStartupHooks, exec
  cli/                  the binary's headless modes; sits ABOVE app, included by main.cpp only
    cli.h, dispatch.cpp   the mode table, --help / --version, the refusal of an unknown switch;
                          runHeadless answers with an exit code or "this launch is the editor's"
    modes.h               the modes' entry points
    common.{h,cpp}        the game's resources for a run (--game-root), the path argument
                          (descriptor / folder / archive), FlagSpec + refuseUnknownFlags,
                          writeGenerated
    update_cli.cpp        --gen-update-key / --make-update / --verify-update
    convert_cli.cpp       --convert-texture / --export-texture / --convert-sounds
    addon_cli.cpp         --screenshot / --validate / --plugins-check
    emulate_cli.cpp       --emulate: the flags, one addon, --corpus, --together, baselines
    emulate_run.{h,cpp}   the run itself: one addon or a set in one world, the terminal
                          debugger, the profile
    api_cli.cpp           --api-conformance / --api-coverage / --api-names / --lint-std / --api-stubs
  app/                  the Qt UI
    MainWindow.*          coordinator: hosts the docks, builds the menus and toolbars, wires
                          the components with signals. One class, by file: MainWindow.cpp --
                          the constructor step by step, loading an addon phase by phase,
                          selection and keeping the views in step; _docks -- building and
                          wiring the docks; _layout -- the dock layout and perspectives;
                          _menus -- menus, toolbars, the locator; _files -- open / save /
                          export; _widgets -- editing widgets; _insert -- inserting them;
                          _search -- find and replace; _breakpoints, _run -- breakpoints and
                          the run on the canvas; _addon_state -- what QSettings remembers of
                          an addon; _drafts -- autosave; _tools -- the Tools submenus;
                          _validate, _compare -- the checks (the comparison walks the model by
                          reflection, which makes it the one part of the window the tidy gate
                          cannot see); _sounds, _agent; _stress -- the self-test scenarios
    RecentFiles.*         Open Recent: the list in QSettings and its menu
    OutputLog.*           what reaches the Output dock: the unread-error count on its tab and
                          the request to come forward (output/popup)
    InlineTextOverlay.*   the text editor over a canvas widget (Enter / Esc / focus)
    AddonFileWatch.*      the watch over the open addon's files: one question per burst of
                          changes, the editor's own writes not counted
    AddonDocument.*       owns the addon graph (io::Project/root/in-editor objects/archive
                          dir) + widget clipboard; pure model ops (load/saveTree/saveTreeAs/
                          cloneTree/clipboard), no UI
    ObjectTreePanel.*     object tree: QTreeWidget + filter + item↔object maps,
                          rebuild/select/filter/walk; objectSelected signal
    PlacementToolbar.*    placement bar (Align/Sizing/Pos/Size/HighPos per axis);
                          placementCommitted signal (undo/canvas live on the window)
    TreeIcons.*           drawn per-type tree icons (glyph + accent color)
    RenderView.*          the QRhiWidget canvas: pipelines, draw, camera, pick, drag/resize,
                          snapping, multi-select, aids
    EmulatorPanel*.cpp    the emulator dock, by file: EmulatorPanel.cpp -- the constructor row
                          by row and tab by tab, the transport, reactions, report, journal;
                          _world -- zone, target, pools, fixture, set, fight, DnD; _debugger,
                          _profile, _console -- the tabs of those names; the item-data roles
                          they share are in emulator_panel_detail.h
    PropertyModel.*       QAbstractItemModel over the reflective PropertyNode tree
                          (edit/undo incl. list snapshots, inheritance annotation,
                          multi-selection: common rows, "differs", one edit onto all
                          of them as one undo step)
    PropertyDelegate.*    value editors: enum/bool/ref combos, color, file browser
    Dialogs.*             New Addon / Create Widget File / Generate AddonDesc dialogs
    TexturePreview.*      texture preview dock + PNG export
    SoundPlayer.*         sound player dock (io/audio_player is the backend)
    TextFileEditor.*      localized-strings / format-file editor dock
    UsagesView.*          Find Usages results dock (file/line/context)
    SearchPanel.*         the Search dock: query, switches, mask, results grouped by
                          file with checkboxes; it does not search -- it asks the
                          window, which owns the addon root, the editor's unsaved
                          buffers and the progress card
    FindBar.*             find/replace inside the open script: every hit highlighted,
                          F3/Shift+F3, replace-all as a single undo step
    ReferencePanel.*      read-only reference addon (its own io::Project) + Copy to Addon
    PinnedValue.*         a pinned value: a debugger hover that stayed beside its
                          line; re-read at every stop, dimmed once the run moves on
                          (parented to the editor's viewport)
    profile_notes.h       notes on the profile's rows as text for QSettings; keyed by
                          what a row IS (function/API/seam), never by where it sat
    camel_case.h          hump navigation inside a name: pure nextHump/prevHump over
                          the text (Qt Creator's machine in index form) -- the rule
                          reads and tests without a cursor or a document
    todo_scan.h           TODO/FIXME/… in scripts, inside COMMENTS only (luaQuietMask
                          throws out code, luaContextAt tells a string from a
                          comment); the hits reach Problems as Info rows
    play_keys.h           which canvas keys mean something to a run: Enter, Esc, Tab,
                          Shift+Tab → ControlKey (Shift+Tab is BackTab whatever Qt
                          calls it). Apart from RenderView, which cannot be built into
                          a suite without QRhi, because there are decisions in here
    run_cursor.h          the run's cursor (common.SetCursor): RunCursors -- a cache by
                          stem; the client's file through GameResources::resolve on
                          clientCursorHref (loose files, then paks), else
                          fallbackShapeFor(alias); EmulatorSession owns it
    perspectives.*        four window layouts, one per job (Editing/Running/Stopped/
                          Profile) over ADS perspectives: seeding the missing ones,
                          photographing the outgoing one, "which job is this run state"
    RulerBar.*            canvas rulers (virtual coordinates, cursor marker)
    CanvasMinimap.*       the navigator: a map of the form + the viewport frame + a zoom
                          slider, floating OVER the canvas (a child of RenderView, like
                          the selection pill); it draws RenderView's picks(), not a
                          layout of its own
    minimap_map.h         the navigator's arithmetic with no widget in it: fitting the
                          sheet into the map, the click back to virtual units, the
                          viewport frame, the log-scaled slider
    doc_stats.h           document statistics: classes, depth, unnamed widgets,
                          duplicate names; TWO walks (objects via collectChildren, the
                          layout via effectiveChildren) that may deliberately disagree
    validator.h           offline addon validation (+ scripts, dead resources, layout,
                          locales); the --validate CLI engine
    references.h          find-usages (a thin wrapper over io/text_search: one hit per
                          LINE) + rename inside Lua string literals (the Rename
                          Widget engine)
    addon_export.h        the live-file plan + addon zip packing (File ▸ Export)
    addon_import.h        a widget's file closure for the reference-copy
    addon_context.h       contextFromAddon: CSS + strings + fonts for the renderers
    addondesc_generator.h AddonDesc generator from folder contents
    ascii_names.h, path_util.h   name transliteration; case-insensitive extensions
    demo_scenes.*         the scenes the editor builds for itself (AOUI_DEMO / AOUI_TEXDEMO /
                          AOUI_AIDDEMO)
    startup_hooks.*       runStartupHooks: the AOUI_* hooks after the window is shown (the gui_*
                          smoke suites, the documentation's frames); their order is part of
                          what they mean
    bundled_fonts.h       the bundled fonts, for the window and for --screenshot
  reflect/              the C++26 reflection spine: P2996 utilities that know nothing of the model
    fixed_string.h        structural compile-time string (annotation payloads)
    annotations.h         SkipProperty / Browsable / ReadOnly / DisplayName / FileRef / XmlAttr / ColorRGBA
    meta.h                std::meta idiom wrappers (for_each_member, has_annotation, type_is_a, …)
    traits.h, scalar_text.h, enum_names.h   helpers shared by the engines
  model/                ported data-model structs (the whole C# ResourceSystem) and the
                        engines that walk them by reflection (namespace aoui::reflect):
    xml.h                 the generic XDB (de)serializer + path rebasing + the AOUI_XDB macro
    inspect.h             property-tree + child-ref and TextRef enumeration for the UI
    diff.h, graph_diff.h  field-by-field comparison of objects and of graphs
    serialize_context.h   SaveCtx/LoadCtx callbacks threaded through (de)serialization
  io/project.h          href-graph load / save / Save-As + load diagnostics
                        + objectToXml/objectFromXml (in-memory cloning for copy/paste)
  io/game_resources.h   "/Mods/..." -> a file on THIS machine: two root layouts (the
                        game's data folder / the sample package), case-insensitive
                        resolve, ".." refused; auto-detects a root from an addon
  app/game_root.h       the policy on top of it: the resources/gameRoot setting,
                        else auto-detect. One answer for the canvas, the reference
                        panel and the emulator
  io/game_texture_source.h  the game's pictures for a run: an "/Interface/Icons/..."
                        href -> a loaded UITexture (through the same GameResources +
                        paks), cached; lives as long as the run -- TextureIds point in
  io/cur.h              an own decoder of Windows .cur (readCur → CurImage with its
                        hotspot, or a CurError) + the header-only kClientCursors/
                        clientCursorStem/clientCursorHref -- the emulator needs no
                        decoder (§6)
  io/archive_extract.h  unpacking an addon from an archive; addonExtractionDir --
                        `<temp>/<archive stem>/`, one definition for GUI and CLI
  io/lua_text.h         what a .lua file IS: UTF-8/cp1251 auto-detection, CRLF, BOM --
                        ONE copy of those rules, shared by the script editor and the
                        search's replace
  io/text_search.{h,cpp}  search and replace across an addon's files: three match kinds
                        (substring / whole words / regex), a file mask, line-oriented;
                        each file kind is read and written in its own encoding, and a
                        replace re-checks the hit in place (stale ones are counted)
  io/dxt.h, dxt_encode.h   DXT1/3/5 decode and encode
  io/texture_loader.*   the Allods .bin (zlib) loader -- a file format, hence not in render
  io/texture_probe.*    the geometry of a texture whose descriptor is gone, from its pixels
  io/texture_import.h   image (JPEG/PNG/PSD) -> DXT .bin + (UITexture).xdb
  io/texture_source.h   .aouisrc sidecars (an imported texture's source image) + the
                        staleness scan (Reimport Changed Textures)
  io/archive_write.h/.cpp  zip writer (libarchive) — the addon export
  io/psd.h              minimal PSD reader (8-bit RGB/RGBA, raw+RLE; bounds-checked)
  io/prototypes.h       widget template catalog (Prototypes.json, embedded resource)
  io/audio_player.*     player backend (QAudioSink)
  io/                   sound converter (audio -> Allods addon sound bank):
    audio_decode.{h,cpp}   wav/mp3/ogg/flac -> PCM16 (dr_wav/dr_flac/minimp3/stb_vorbis)
    mp3_encode.{h,cpp}     PCM -> MP3 frames (shine)
    vorbis_encode.{h,cpp}  PCM -> FSB5 Vorbis (pinned libvorbis; setup-header CRC,
                           seek table; CRC-scan decoder mirroring the FMOD runtime)
    fsb5.h                 FMOD FSB5 wave-bank writer/reader (Vorbis / MPEG / PCM16)
    fev.h + fev_templates.h  native FMOD FEV event-project generator (RE'd; see docs/allods_fev_generation.en.md)
    sound_container.h      zlib .bsb/.bev wrappers
    sound_import.h         orchestration + (FMODProject)/(UIRelatedSounds) XDBs
  mcp/                  the MCP endpoint, with not a line about this editor in it:
                        http_server.{h,cpp} -- a minimal HTTP/1.1 over QTcpServer
                        (QtHttpServer is in neither the host Qt nor the mingw cross-Qt),
                        takeRequest a pure function over a buffer, because a frame split
                        across packets is a question about bytes; jsonrpc.{h,cpp} -- the
                        2.0 envelope (batches refused out loud); tool_catalog.{h,cpp} --
                        the tools as DATA, one list for tools/list, the dispatcher, the
                        settings table and the guide; server.{h,cpp} --
                        initialize/ping/tools/*, ToolReply copyable for the deferred
                        answer (debug_wait)
  plugin/               the editor-extension runtime, with not a line about the
                        window in it: plugin_spec.{h,cpp} -- the spec table's shape
                        (Id equals the folder name, so two folders cannot claim one
                        id and the folder a message names is the one on disk);
                        plugin_scan.{h,cpp} -- the walk over `<root>/<name>/<name>.lua`
                        and the dependency order, with the metadata read in a
                        THROWAWAY state carrying no host at all, which is what makes
                        "a spec file only returns a table" a rule rather than a
                        request; plugin_host.{h,cpp} -- one state and one QObject
                        guard per plugin (those two objects ARE the unload), the one
                        door call() with its watchdog and strike count, and a
                        `require` confined to the plugin's folder;
                        hook_registry.{h,cpp} -- the walk over the declarative hooks
                        table, connected BEFORE setup; command_registry.{h,cpp} -- the
                        scriptable-command catalog as DATA, where **a command's id is
                        its Lua path**; command_api.{h,cpp} -- the binding GENERATED
                        from that catalog (a hand-written one would be a second copy
                        of the same names); macro.{h,cpp} -- record, replay, print as
                        a plugin; capability.h -- the two grants and their three states
  update/               auto-update: UpdateChecker (primary feed and GitHub fallback) +
                        UpdatePackage (.aouiupd: Ed25519-signed zlib blob)
  updater/              standalone Win32 update apply-helper (-municode, static)
  render/               pure rendering logic
    layout.h              CalculatePosition + fills/outlines/picks; move/resize math
    container_arrange.h   a container's element flow: direction and interval, content
                          length, scroll maximum, the smallest EnsureVisible move --
                          pure arithmetic with no rectangle in it
    inherit.h             prototype inheritance + Priority + Sizing resolution (port of Item.cs)
    button_state.h        the previewed-button-state enum (shared by layout + text)
    text.h, stylesheet.h, font_alias*.h   text resolution, CSS, fonts
    game_stylesheet.*     the game's own stylesheet (a resource) — under the addon's
    draw_pipes.h          the pipeline vocabulary, free of QRhi: quad kind x blend mode
                          (Over/Additive/Multiply/Replace) = DrawPipe, blendModeFor,
                          DrawPipelines -- the set each renderer owns
    draw_common.h         the vocabulary both renderers share: vertex packing, pipelines,
                          layer→texture resolution, texture decode, text rasterization
                          (with <rs> spans, through one QTextLayout); appendTurnedQuad
                          -- a turned layer as a fan of the same 9-float vertices, so it
                          merges into its pipeline's run like any other quad
    quad_geometry.h       a turned textured quad with no GPU in it: rotatedQuad
                          (counter-clockwise AS THE SCREEN SHOWS IT -- y grows down),
                          clippedPolygon (Sutherland–Hodgman against a window, uv
                          interpolated in the same proportion as the positions; up to
                          eight corners), boundsOf, carriedQuad (a quad carried by a
                          subtree turn)
    turn.h                a run's turn as a value: TurnReach {Widget, Subtree}, Pivot,
                          Turn {radians, reach, pivot}; Affine2 + turnAbout (the same
                          sign as rotatedQuad), compose, apply -- a subtree turn
                          travels down the layout as an affine map
    draw_runs.h           the ONE draw sequence of both renderers: vertex runs in tree
                          order (Layout::draws, the DrawList class — back layer, button state, TEXT,
                          front layer, children); adjacent quads of one pipeline merge
                          into one draw. They used to draw in passes per pipeline, and
                          every nine-slice landed over every icon and caption
    offscreen.h           window-independent offscreen QRhi renderer — TEXTURED
                          (textures/nine-slice/blends/text; Export Canvas + --screenshot)
    (everything only a RUN knows about its widgets reaches the layout as ONE value,
     render::RunHooks (LayoutOptions::run): which variant a button shows, what
     colour a script painted either layer and what texture it put on it (or took
     off), what a list container holds, how far a TextView's text is scaled and how
     a widget is turned -- its own textures only, or its whole subtree. The text
     written through SetVal and the markup handed to SetFormat are TextContext
     hooks; whether a widget clips its content and whether it is SHOWN at all are
     two policies. How many real pixels make a virtual unit is not a hook but a
     number, LayoutOptions::pixelScale: a property of the SCREEN, not something
     borrowed from the run. In the editor the hooks are empty, both policies are
     Ignore and a pixel is a unit, so the canvas draws exactly what it always did;
     in a run visibility is honoured and a hidden window is not drawn)
  emu/                  the addon emulator: real Lua scripts against a copy of the graph
    lua_vm.*              the LuaJIT state: the client's sandbox, the global guard, a
                          watchdog, Allods bytecode loading (version marker 0xa1)
    graph_snapshot.h      private copy of the addon's resources; instantiate() builds
                          the live form and CreateChildByDesc trees. Each inherited child
                          and internal widget has its own instance and sizing references.
    widget_binding.*      widgets as userdata with a metatable per class + WidgetDesc
    widget_registry.h     parents, OWNER, liveness, a button's active variant, container
                          ELEMENT LISTS and the requested scroll, the graph's revision
    sandbox_layout.h      the run's lazy layout: GetRealRect and input picking;
                          isShown — visibility TRANSITIVELY (a hidden widget still
                          HAS a rectangle: the editor lays hidden ones out on purpose).
                          pixelScale() -- real pixels per unit from ScreenGeometry,
                          which the run's layout measures LOW_ABS by. It lays out a
                          CLONE of the graph: rectOf(a document widget) is nullopt (§11)
    profiler.*            WHAT A RUN COSTS. Three lua_pcall sites in all of src/emu
                          (a chunk, an event/frame/DelayedCall handler, a reaction)
                          cover EVERY entry into the addon's Lua -- an RAII scope on
                          them is the whole measurement. Two modes: Count (count-hook
                          ticks, calls, heap delta -- a function of the inputs, so it
                          can be gated) and Time (steady_clock; the hook is REMOVED,
                          or LuaJIT never leaves its interpreter). CallDetail::
                          Functions adds a call/return hook: a Lua function's identity
                          is (chunk-name address, linedefined), a C function's is its
                          address -- NO wrappers, or the coverage counter, which tells
                          its three states apart by address, would read 100 %
    perf_report.h         the profile as data; a document SEPARATE from RunReport --
                          that one must stay a function of its inputs (two gates), and
                          a millisecond is a function of the machine
    api_index.*           "address of a C function -> documented name", built by a RAW
                          walk (lua_next/lua_rawget, never a metamethod: the read guards
                          live on __index, and an indexed read would report the
                          instrument's own walk). Shared by the profile and the debugger
                          -- a second walk is a second chance to differ. Built ONLY for
                          a run that asked for an instrument: walking allocates, and
                          allocation moves userdata addresses
    debugger.*            stopping a run: breakpoints on a line / a seam / an API call /
                          an error, stepping in-over-out, a snapshot of the frames with
                          their locals and upvalues, conditions, logpoints, watches.
                          Step depth comes from lua_getstack, NOT from a shadow stack:
                          that one has a measured asymmetry (a CALL hook for a C
                          function, no RET) and unwinds after error() with no RET hooks
                          at all -- being right is cheaper here than being quick,
                          because a step runs at human speed
    debug_report.h        the session as data; a SEPARATE document for the same reason:
                          where a person chose to stop is a function of the person
    seam.h                ONE scope per seam (profile + debugger). Six seams in the
                          whole tree (script, event, reaction, delayed, frame, console)
                          and both instruments want the same six; a second
                          marking of the same places is a second chance to drift
    report_labels.h       the seams' names for reports, one definition for both
    transforms.h          rotation and text scale: the state and the timing are the
                          run's, the pixels the canvas' (RunHooks::turn / textScale).
                          A render::Turn is kept per widget: setRotation changes the
                          angle and leaves the reach alone; setReach(widget,
                          TurnReach, optional<Point>) sets the reach and the point;
                          turn(widget) answers all of it. Rotate and
                          PlayRotationEffect turn the BackLayer/FrontLayer textures
                          about the widget's centre; RotateWithChildren
                          (wRotateWithChildren) pins the centre from layout().rectOf
                          AT THE CALL -- in REAL screen pixels (Turn::screenPivot,
                          the centre × pixelsPerUnit): the card speaks of "a point
                          on the screen", and resizing the window moves the virtual
                          layout, not that point; the layout divides back by its
                          own PixelScale. The WithChildren effect turns the subtree
                          about the live centre. The four PlayRotation* methods and
                          the ET_TEXTURE_ROTATION lane of PlayEffectSequencePack are
                          the same templates, wPlayRotation<TurnReach> /
                          wPlayRotationSequence<TurnReach>. A TextView's text scales
                          about the centre
    screen_geometry.h     the game window by the GetPosConverterParams card: the
                          reference, real and virtual sizes and the rule between them
                          ("the virtual size is never smaller than the reference").
                          A run starts one-to-one -- no default answer an addon reads
                          changed; resizeScreen lays the graph out again and ONLY THEN
                          sends EVENT_POS_CONVERTER_CHANGED (a handler reads the new
                          numbers); GetRealRect and the cursor are in real pixels
    addon_identity.h      userAddonSysName(addon) = "UserAddon/" + the descriptor's
                          folder (Name for a graph built in memory): the name the
                          client knows the addon by
    journal_setup.h       applyJournalHeader: a journal's header → the replay's
                          RunOptions (world, starting window, CoreScripts folder) --
                          one place for the CLI and the dock (§8)
    resource_ids.*        the WHOLE ResourceId family (ItemId/SpellId/FactionId/...) as
                          ONE userdata parameterised by kind: they share GetInfo/
                          GetPath/GetInstanceId/IsEqual and differ only in the type
                          name apitype() answers with. Interned per (kind, resource):
                          an addon keys tables by resource
    world_items.*         bags and wardrobe: ItemId, four enum families
                          (ITEM_CONT_/DRESS_SLOT_/ITEM_QUALITY_/ITEM_BINDING_), a
                          container is slot-to-item WITH HOLES, and its size is a
                          separate fact (the docs forbid deriving it from the table)
    host_items.*          itemLib.*, containerLib.*, equipment and EquipItemByIdToSlot;
                          it also DECLARES those four families -- whoever answers
                          with a value declares it
    world_progress.*      the talent grids: a cell inside a declared range ALWAYS
                          exists (a published build manager reads
                          GetFieldTalentInfo(field,4,3).ranks[1].name with no checks),
                          and marks are held as COORDINATES rather than pointers
    host_talents.*        the two sizes (as TABLES, not two returned values -- that is
                          how the client answers), the cells, StoreX/Apply/Clear,
                          SetViewedBuild
    lua_string.*          plain Lua string ↔ text in the ADDON's encoding: cp1251 when
                          any of its sources is not UTF-8 (bytecode does not vote),
                          UTF-8 otherwise; decided before the first chunk and kept in
                          the VM's registry. ToWString/FromWString, SetVal and every
                          push of text into Lua go through it — a cp1251 literal used
                          to come out as «◆?»
    dnd.*                 drag and drop: 8 widget methods, 7 states, the 5 EVENT_DND_*
                          events; the engine moves NOTHING — it asks permission
                          (the handler confirms the pick and the drop) and the addon
                          moves the widget itself through SetPlacementPlain
    event_bus.*           virtual clock, frame slot, DelayedCall, events. An addon's
                          own SendEvent (common.SendEvent / common.SendUserModsEvent)
                          is QUEUED for the next step, not
                          delivered inline — as in the client, and because
                          delivering inline re-enters the sender
    event_payload.*       an event's fields by the docs; ConstantRef is an enum
                          constant BY NAME (a buff's interfacePriority): the number is
                          read from the state the event is delivered to, because the
                          wall numbers the constants itself
    reaction_bus.*, reaction_map.h  reactions: resolved from the XDB + dispatch + tooltip;
                          the input-field triggers ReactionEnter / ReactionEsc /
                          ReactionChanged / reactionFocusChanged (a focus change as a
                          pair: false to the loser, true to the gainer). Keys are
                          AddonRuntime::pressControlKey: Enter, Esc (when no field
                          takes it, the Esc manager closes the addon's top lock,
                          EscSequenceHost::escape → SCRIPT_ESCSEQUENCE_CLOSE; no answer
                          means a ban until restart), Tab/Shift+Tab round the ring of
                          shown, enabled widgets whose TabOrder is above zero
    host_common.cpp       common.*/userMods.* + the prelude (math.wrap, GetAddonText, …);
                          its header holds the log line kinds (LogLine::Kind:
                          UndocumentedEvent -- a handler on an EVENT_* no doc knows,
                          once per name; Remark -- the emulator speaking, not the addon)
                          and UserAddonFacts -- GetAddonInfo's "user addons only" fields
                          from the descriptor (an empty one is an empty string or a
                          zero, never nil)
    host_chat.*           the client's chat line: classifyChatLine -- a command the
                          client knows (an alias from the fixture's slashCommands, case
                          aside), one it does not (it goes to the addon as
                          EVENT_UNKNOWN_SLASH_COMMAND with `text` as typed), or plain
                          text; rememberSentChatLine -- the parse and the history, as
                          SetChatInputData does for the stock chat
    host_world.*, world_fixture.*   the world from a JSON fixture (avatar/target/group/zone),
                          plus the whole ready check, inspection, portrait slots
                          and character scenes. A buff put on again (the same sysName
                          from the same producer, WorldRoster::sameBuff) is the held
                          instance, same id, new numbers; EVENT_OBJECT_BUFF_CHANGED
                          only when the stack, the full or the remaining duration
                          changed, never for the countdown's own ticking
    api_stubs.*           the stub wall from api_names.txt (`aas --api-names`)
    api_names_gen.*       api_names.txt itself, from the api.json cards: a port of the
                          former Python generator with the same rules (the file's body
                          matched byte for byte before anything in it moved); the
                          constants its ALL-CAPS patterns lost (216, like
                          ENUM_InterfaceToggle_Target_All) are APPENDED as a tail in
                          card-line order: the wall numbers a constant by its place in
                          the list, and sorting them in would renumber everything after
    lint_std.*            the running environment's _G as a luacheck std (`--lint-std`)
                          for the allods-lua-guidelines addon gate: libraries with their
                          fields, so a misspelt API function is a W143 at the gate
                          rather than a nil in the game; coroutine left out per the docs
    sandbox_surface.h     kBannedGlobals -- ONE list for the VM that closes those names
                          and for the test that the std never brings one back
    text_values.h, effects.*  SetVal values for the renderer; effects on the virtual
                          clock. EffectRunner::PlayOptions instead of positional flags:
                          a single effect or a sequence, show/hide, finish and step
                          events, cycled, a label, startOffsetMs; EA_* through
                          easedProgress. The runner says WHAT to announce
                          (Notice/Announcement) and the run turns it into
                          EVENT_EFFECT_FINISHED / _SEQUENCE_FINISHED / _SEQUENCE_STEP.
                          Every play carries a Sequence::serial: an ending collected in
                          a step's frame cannot kill the effect the step handler just
                          started on the same widget. kAllEffectKinds for
                          FinishAllEffects and DestroyWidget
    layer_colors.h        colours a run painted through SetBackgroundColor (to the
                          renderer through RunHooks::backgroundColor)
    text_formats.h        markup a run handed to a TextView with SetFormat, in place
                          of its format file (TextContext::runtimeFormat)
    texture_ids.*         TextureId as a value: an addon's texture group hands one
                          out and SetBackgroundTexture takes it -- and the picture
                          is REAL, it is in the graph the run copied. The game's icons
                          (spell, buff, item) are pushGameTextureId by the fixture's
                          imageRef through RunOptions::gameTexture; the id's name is
                          copied into the userdata itself (a temporary would dangle).
                          Ids with no picture are counted by TextureTally per distinct
                          name and told apart in == by name (nullptr == nullptr used to
                          make any two equal)
    input_journal.*       what was done to a run, one line per action plus a header
                          carrying the fixture AND THE FIGHT (version 2; version 1
                          reads); replay and "step back" come from it. The chat, poke
                          (the dock's Hit/Heal/Buff/Stack buttons), key (Enter/Esc/Tab/
                          Shift+Tab) and resize verbs were added WITHOUT a version bump:
                          a new verb is a kVerbNames row plus the write and parse
                          branches, and a static_assert on the last verb keeps the
                          table from falling behind the enum. A replay READS the
                          header (journal_setup.h), and AddonRuntime::replay copies
                          every entry it applies (and scenarioJson) into its own
                          journal -- a journal saved after a replay equals the one
                          replayed
    run_report.h          the run's outcome as data (scripts, errors, gaps, the reaction
                          walk, handlers on undocumented events minus those the run
                          sent itself, the count of pictureless textures, the cursor
                          only when it is not "default") -- what --json prints and
                          what milestones compare against
tests/                  147 CTest suites (serialization / sound / text / inspector /
                        texture_preview / layout_pick / codeedit / lsp / locator /
                        emu_panel / docks / measure / script_check / lua_vm / emu_addon /
                        graph_snapshot / emu_widget / emu_container / emu_effects /
                        emu_journal / emu_reaction / emu_world_wall / emu_world_roster /
                        emu_world_character / emu_world_quests / emu_world_items /
                        emu_world_social / emu_coverage / emu_items / emu_talents /
                        emu_combat / emu_dnd / emu_runtime / cp1251 / narrow_number /
                        form_fix / search / search_panel / find_bar /
                        audio_player / offscreen / cursor / prototypes / template_create /
                        addon_document / xml_patch / xml_patch_corpus / widget_ops / arrange / diff / pak /
                        texture_probe / pak_browser / pak_resources / addon_export /
                        addon_import / texture_source / references / game_resources /
                        validator / contract_fires / plugins / plugin_ui /
                        lint_std / apigen / gui_boot / gui_emulate / gui_mcp / gui_pins /
                        gui_run_cursor / cli_emulate / cli_emulate_json /
                        cli_emulate_scenario / cli_emulate_deterministic /
                        cli_emulate_replay / cli_emulate_replay_fixture /
                        cli_emulate_replay_foreign_fixture)
shaders/                GLSL 450 shaders, compiled to .qsb by qt6_add_shaders
resources/              bundled fonts + the widget template catalog + .qrc
translations/           aouieditor_ru.ts (lupdate/lrelease, embedded at /i18n)
scripts/                deploy-linux/windows, make-installer, make-update (release pipeline)
third_party/Qt-Advanced-Docking-System/   submodule
third_party/audio/      vendored dr_wav/dr_flac/minimp3/stb_vorbis, the shine MP3 encoder,
                        pinned libogg 1.3.6 + libvorbis 1.3.7 (-> aoui_audio; do NOT bump
                        libvorbis casually — setup-header CRCs must match the game's FMOD
                        table, guarded by the vorbisKnownSetupCrc test)
```

---

## 4. The reflection spine (`reflect/`)

The P2996 utilities live in `reflect/` and know nothing of the model. The engines that
need `Ref`, `TextRef` and `XdbObject` by name -- `xml.h`, `inspect.h`, `diff.h`,
`graph_diff.h`, `serialize_context.h` -- live in `model/`; their namespace is still
`aoui::reflect` (the directory is the layer, the namespace is the family; the layer table
is in `conventions.md`).

### 4.1 Annotations (P3394)

Annotations replace the C# `[Attribute]`s. They attach to a member with `[[=Ann{}]]` and are
queried at compile time. Defined in `annotations.h`:

| Annotation | Effect |
|------------|--------|
| `SkipProperty` | Excluded from **both** serialization and the inspector. |
| `Browsable{}` | Hidden from the inspector but **still serialized** (presence-only). |
| `ReadOnly` | Shown but not editable (presence-only too). |
| `DisplayName{"…"}` | Inspector label override. |
| `FileRef` | A string read/written as an `href` attribute (e.g. `UITexture.binaryFile`). |
| `XmlAttr` | Serialize the aggregate's members as XML attributes (e.g. `WidgetVector2 → <pos x=".." y=".."/>`). |
| `ColorRGBA` | A packed `0xaarrggbb` string the inspector unpacks into editable A/R/G/B bytes. |

> An annotation payload must be a **structural type**, so `std::string_view`/`std::string`
> can't be used — hence `fixed_string<N>` (a public `char[N]`).

### 4.2 `meta.h` — the idioms that actually compile on GCC 16

These wrappers encode hard-won P2996 rules:

- `data_members<T>()` → `nonstatic_data_members_of(^^T, access_context::current())` promoted
  into static storage with `std::define_static_array` (its `vector` storage can't live in a
  `constexpr` variable).
- `for_each_member(obj, f)` — the spine the serializer/inspector walk. It recurses
  `bases_of` **base-first** (so an `XdbObject`'s `Header` comes out first), then walks the
  type's own members, calling `f.template operator()<Mem>(obj.[:mem:])`. **A reflection can't
  cross a function-argument boundary as a constant**, so the member reflection rides as the
  NTTP `Mem` while its value rides as an ordinary reference.
- `has_annotation<A, Mem>()` — note an annotation's reflected type is **const-qualified**, so
  it does `remove_const(type_of(a)) == ^^A` (forgetting this silently breaks the filter).
- `type_is_a<T>(name)` — runtime "is T (or a base of T) named `name`?", walking `bases_of`.
  Used to filter `Ref<T>` candidates where `T` is type-erased.
- Type names use `display_string_of` (not `identifier_of`, which throws on templated types).

### 4.3 `model/xml.h` — the (de)serializer and the `AOUI_XDB` macro

`writeAggregate`/`readAggregate` are the generic XDB engine. One `for_each_member` walk with
`if constexpr` dispatch handles: scalars, `bool` (lower-case), `float` (locale-invariant via
`std::format`), enums (reflective name↔value via `enum_names`), `std::optional<T>`
(write iff `has_value`), `std::vector<T>` (`<Item>` children), `model::Ref<T>` (`href=`),
`model::TextRef`, `[[=FileRef]]` strings (`href=`), `[[=XmlAttr]]` aggregates (attributes,
two-pass), and nested aggregates (gated by `hasAnyValue`). It threads a nullable
`SaveCtx`/`LoadCtx` for the href graph (null ⇒ verbatim in-memory round-trip).

Each concrete `XdbObject` type wires the runtime vtable to the compile-time reflection of
*its own most-derived type* through the **`AOUI_XDB(Self)`** macro, which generates six
overrides: `xdbType`, `isA`, `writeBody`, `readBody`, `propertyNodes`, `collectChildren`,
`rebasePaths`.

> Why a macro and not CRTP? CRTP with inheritance would **slice** a derived type's fields
> (the base CRTP only sees the base). The most-derived type must hand its own reflection to
> the engine — exactly what `this->GetType()` did in C#. This is the one acknowledged
> exception to "avoid macros" (ES.30): there is no template formulation that doesn't slice.

`writeDocument` produces the exact game format: `<?xml version="1.0" encoding="utf-8"?>\n`,
**tab** indentation (`setAutoFormattingIndent(-1)`), empty elements with a space
(`<X .../>`), LF, UTF-8 **no BOM**. Round-tripping (write → read → write) is a byte-for-byte
fixpoint (tested).

The reflection-built **registry** (`model::registry()` / `createByTag`) is a `tag → factory`
map produced by a variadic fold over a type list, keyed by `type_identifier<T>()` — the
replacement for `Type.GetType + Activator.CreateInstance`.

### 4.4 `model/inspect.h` — the UI side

The same `for_each_member` walk builds a `PropertyNode` tree (`buildProperties<T>`) for the
inspector and enumerates child references (`collectChildRefs<T>`) for the object tree. A
`PropertyNode` carries label/value/type, editability, a reflective `setter`, ref/vector
mutators, the colour-component children, and emptiness for the *Hide Empty* filter
(`pruneEmpty`). `DisplayName`→label, `ReadOnly`→non-editable, `SkipProperty`/`Browsable`→
hidden.

---

## 5. The data model (`model/`)

- **`XdbObject`** — the polymorphic base of every XDB resource. Carries the `(Header)`
  sub-object, the (non-serialized) `file`/`directory`/`isIngame` location, `shouldSave()`,
  and the pure virtuals the `AOUI_XDB` macro implements.
- **`Ref<T>`** — a **non-owning**, href-serialized reference. `target` is type-erased to
  `XdbObject*` so a forward declaration of `T` suffices to declare a `Ref<T>` member (this
  breaks the include cycles in the widget headers). `T` is a phantom that documents the
  expected type; recover it with `dynamic_cast<T*>(ref.target)`. **The graph owns the
  objects (in `io::Project`), not the refs.**
- **`TextRef`** — a typeless href to a `.txt`/`.lua` file (the port of C# `TextObject`),
  written back only as its href.
- **`XdbHeader`** — `isPrototype` (optional bool, only persisted when true) + a `Prototype`
  ref.
- The widget hierarchy (`widget.h`, `widget_types.h`), value types (`value_types.h`), enums
  (`widget_enums.h`, `widget_align.h`), layers, textures, sounds, `UIRelated*`, `UIAddon`.

**Adding a model type or field — the workflow:**

1. Add the field to the struct (or a new struct using `AOUI_XDB(Self)` if it's a root type).
   Annotate as needed.
2. That's it for serialization, the inspector and the tree — they're reflective.
3. If it's a new **root** type, add it to the `makeRegistry<…>` list in `registry.h`.
4. If it needs special rendering, handle it in `render/layout.h` / `render/inherit.h`.

---

## 6. I/O (`io/project.h`)

`Project` is the href-graph layer (the port of the C# `Project` + `XdbObject.loadedObjects`).
At the app layer it is owned by `app/AddonDocument` (§8), which calls `load`/`saveTree`/
`saveTreeAs`/`objectToXml`/`objectFromXml`; `MainWindow` reaches the graph only through it.

- **`load(path)`** — reads a file and, transitively, everything it references. A cache keyed
  by the normalized path guarantees *one file ⇒ one object* (and resolves cycles by inserting
  the object before reading its body). Failures are recorded as categorized `Diagnostic`s
  (missing/parse/unknown-type/type-mismatch), deduplicated, tagged with the referrer file.
- **Windows-href resolution** — `resolveCaseInsensitive` matches an href whose path components
  differ only in ASCII case (resolved per component from the deepest existing ancestor); `clearHref` (in `model/serialize_context.h`) maps `\` → `/`. Real
  addons authored on Windows load on a case-sensitive filesystem the way the game loads them.
- **`saveTree(root, scope)`** — walks every reachable, `shouldSave()` object and writes it to
  its own file with game-ready relative hrefs; answers a `[[nodiscard]] io::SaveResult`
  (`io/save_result.h`: written / left alone / errors), and each failure is a `SaveError` in
  `diagnostics()` as well.
  - **What counts as changed.** A project made with `LoadedDocuments::Remember` (only
    `AddonDocument` makes one) remembers, once each object's body is read, the bytes it
    serializes to (`loadedAs_`, keyed like `loaded_`). Under `SaveScope::Changed` (the
    default) an object whose bytes equal the remembered ones, and whose file is there, is not
    written: the file on disk already is that object, in its author's spelling. A successful
    write remembers the new bytes. The undo commands know nothing of this — an edit taken
    back gives the object its old bytes by itself.
  - **The price** is one serialization per loaded file: on PetsSearch2 (797 files) the load
    goes 79 → 137 ms in Release. So the readers (validation, the emulator, a screenshot, the
    corpus) make the project with the default `Forget`: there is no memory, and a save of
    theirs writes everything, as it always did. `SaveScope::Everything` is the same on
    request (a new addon, a new widget file, the fixpoint tests).
  - **A changed file is patched, not rewritten** (`io/xml_patch.h`, `io/xml_cst.h`). The
    serializer writes a document from the model alone, and whatever the model has no field
    for -- comments, foreign tags, indentation, the order of the fields, the spelling of
    values -- is not in its output. So under `Remember` + `Changed` a file is made from three
    texts: the *base* (the file on disk at the moment of the write; `Project::spellingOf`),
    *reads-as* (what the serializer writes for the object the base reads into;
    `Project::reading`) and the *target* (what it writes for the object now). The two
    serializations differ exactly where the object changed, and each difference names a
    place in the base by the reader's own rules: a field is the first child of its name, a
    list is its `Item`s in order. `planPatch` gives the splices of the base, `keepSpelling`
    makes them.
    - `xml_cst.h` holds **positions, not text**: what is not touched comes back byte for
      byte by construction. The bytes are never decoded (all XML markup is ASCII).
    - Everything put in is a **raw piece of the target or of the base itself**, already
      escaped by whoever wrote it; the patcher has no escaping of its own.
    - A new field goes after the nearest preceding field (in the serializer's order) that
      the file has, else before the nearest following one, else last; the indentation and
      the line break are the neighbour's, and next to an element that shares its line the
      insertion is made on that line. A list is aligned by the raw bytes of its `Item`s
      (common head and tail + LCS): an `Item` that stays is not touched, one changed in
      place is patched recursively, one that moved moves as its own text. When the file
      has a different number of `Item`s than the reader saw (an empty `Item` reads into
      nothing), or the middle is too much for the LCS table (over a million cells), the list
      is written whole -- `PatchPlan::listsRespelled`, `WhyRespelled::ListOnly` in the save
      result.
    - **The safety net is reading back.** `keepSpelling` reads the result the way the
      loader would and requires it to serialize to the target (or to what the target
      itself reads as: a reference with no object keeps its `#xpointer` fragment until it
      is first read). Otherwise it refuses and the file is written whole, as before;
      `SaveResult::rewritten` and `respelled` name each such file with the reason, and the
      window prints them as warnings. The same for non-UTF-8, `<!DOCTYPE>`, repaired
      markup. `Project::reading` is a reading, not a load: a reference resolves only to an
      object the project already holds, nothing is read from disk and nothing joins the
      graph.
    - `SaveResult::patched` is how many of the written files kept their author's text. A
      file that already reads as the object (a project with no memory of it, a save with
      nothing to change) is not written at all.
    - **A copy borrows its text.** A clone (`AddonDocument::cloneTree`, a paste) has no
      file yet; `Project::lendSpelling` gives it the text of the original's file, and the
      first write patches that. The key is the object, not its path: a copy is renamed and
      moved before it is written. The clipboard remembers the text at the time of the copy
      (`m_clipAuthored`).
    - **The AddonDesc generator** reads the existing descriptor into a `UIAddon`, replaces
      its own fields and saves through a throwaway project with `Remember`: that one has
      no memory, and the file is judged by reading it.
    - **The oracle** is `xml_patch_corpus`: every `.xdb` of the corpus, objects changed in
      memory (a value, an `Item` removed, two swapped), zero lost comments and zero
      rewritten files; plus a mutation control of the safety net itself (a plan with one
      splice left out must be refused).
  - **The write is atomic**: `QSaveFile` with `setDirectWriteFallback(true)`; a `commit()`
    that fails is a `SaveError` in the file system's words and the old file stands. The
    memory of a file is erased before its write and restored only after success: on the
    in-place fallback a torn write does tear the file, and an edit taken back must not pass
    for "unchanged" then. Measured: 797 files 75 → 133 ms (an
    fsync per file), and an ordinary save writes a handful. The rename cuts hard links and
    changes the owner — the user guide says so. The failure gate is `addon_document::
    aSaveThatCannotFinishLeavesTheFileThatWasThere` (`RLIMIT_FSIZE`, Linux only).
- **`saveTreeAs(root, newRoot)`** — bulk-copies the tree, reflectively rebases every object's
  and `TextRef`'s directory (`rebasePaths` virtual) — the `unsaved` ones passed in, made in
  the editor and not yet written, included — moves the keys of both maps to the new paths
  (`moveGraph`) and writes the XDBs of the changed objects. Answers a
  `std::expected<SaveResult, SaveAsRefusal>`; a value is always `ok()`. On any refusal the
  project is where it was: when the copy was made and a changed file could not be written
  into it (`WriteFailed`), the graph is moved BACK and the memory of the source files
  restored.
- **`snapshotTree(root, mirrorRoot)`** — writes what `saveTree` *would* write, somewhere
  else, **without touching the graph**. Not Save As: that one is a move (it copies the tree,
  rebases the directories and leaves the project pointing at the new place), while a draft
  has to be written from under the user's feet and leave no trace in what they are editing.
  The mirror is always whole (`SaveScope::Everything`) and is written with a plain `QFile`
  whose `flush()` is checked: an fsync per file, on a timer, on the interface thread is not
  something a draft needs. Only the DESTINATION changes: each file lands at the same path relative to the mirror that
  it has relative to `location()`, and because the mirror keeps the relative structure, the
  relative hrefs written into it (still computed by `emitRef` from each object's own
  directory) stay correct inside it. An object outside `location()` is counted and skipped
  rather than written to a guessed place. Its only consumer is `app/autosave.h` (§8).
- The engine is decoupled from the filesystem via `SaveCtx`/`LoadCtx` callbacks
  (`emitRef`/`resolveRef`/`onTypeMismatch`). In-game (`/`-prefixed) hrefs resolve to null.
- **`io::GameResources`** resolves in-game hrefs (`/…`) against the game root. Below it sits
  **`ResourceFallback`**, the layer of last resort: the client keeps most of its interface
  inside `.pak` archives, so no loose file answers `/Interface/…`. The implementation
  (`io/pak_resources.h`) materialises a pak entry into a per-user cache file and, for a
  texture, **synthesises the descriptor the resource compiler stripped** around geometry
  recovered by `io::probeTextureGeometry`. `resolve()` deliberately keeps returning a
  path rather than bytes: everything below it — the loader, the renderer, the emulator's
  script reader, the export planner — opens an `fs::path`, and the graph itself is
  file-shaped (`XdbObject::directory` + `file`, hrefs via `fs::relative`). The layer is
  installed through `app::setIngameFallbackProvider` (`app/game_root.h`) rather than
  included, or a 45 MB pak index would link into every test that merely loads an addon.
- **`io::PakArchive` / `io::PakIndex`** (`io/pak.h`, `io/pak_index.h`) — its own zip reader
  rather than LibArchive: a pak is wanted with random access by name, while `extractArchive`
  reads the whole file into memory (the client's largest pak is 1.8 GB) and walks entries in
  order. The index keeps names in one blob and one case-insensitively sorted permutation,
  which serves both the lazy tree's folder slices and exact-path binary search.
- **`io/cur.h`** — the client's cursors. `readCur(std::span<const char>)` →
  `std::expected<CurImage{hotspotX, hotspotY, image}, CurError>`: an OWN decoder of Windows
  `.cur` (an ICONDIR of type 2; DIB at 1/4/8/24/32 bits with an AND mask -- a 32-bit one uses
  its own alpha unless that is all zero; a PNG inside goes through `QImage`). The custom decoder
  preserves the hotspot, which Qt's `.ico/.cur` reader drops. The input is
  untrusted (the game's paks): every length is checked against the bytes BEFORE it is read,
  and a refusal is a value (`Truncated` / `NotACursor` / `NoImage` / `UnsupportedImage`).
  `kClientCursors` (the 22 stems of `Interface/System/Cursors/*.cur` in `Interface.Mini.pak`),
  `clientCursorStem(alias)` (case-insensitive) and `clientCursorHref(stem)` are header-only,
  so the emulator -- which only has to know whether the client HAS a cursor by some name --
  needs no decoder. That a script's alias is the file's stem is an inference, not the docs'
  word, and is written down as one.


---

## 7. Rendering (`render/`)

`render/` is pure, header-only, and (mostly) Qt-widget-independent so it can be unit-tested.

- **`layout.h`** — the port of `MonoControl.CalculatePosition`: turns a widget subtree into
  virtual-space rectangles. Per axis, `Align` (LOW/HIGH/BOTH/CENTER/LOW_ABS) maps `Pos`/
  `Size`/`HighPos` to a position+size (negative-size flip). Produces a `Layout` of
  `fills` (coloured-or-textured layer quads, with blend mode), `outlines` (the editor
  wireframe — drawn only while editing and only with View ▸ Widget Outlines on,
  `render::Wireframe`; a run and `--screenshot` never draw it, but the rectangles stay in
  the layout because the fit camera is computed from them), `texts`, `picks` (hit-test bounds), and `selected`/`selectedParent`. Also the
  inverse `moveAxis`/`resizeLowEdge`/`resizeHighEdge` math for on-canvas editing.
  **`WIDGET_ALIGN_LOW_ABS` is measured in real pixels:** `render::PixelScale{pixelsPerUnit}`
  in `LayoutOptions::pixelScale` is how many real pixels make a virtual unit, and such an
  axis lays out its `Pos` AND its `Size` as pixel / ppu («местоположений и размеров» --
  `GetPosConverterParams`). `calcAxis(p, start, end, PixelScale = {})` (`AOUI_PRE(ppu > 0)`
  on the declaration), `containerViewport`, `elementExtent`, `elementRect`, `rebaseAxis`,
  `smartAxis` and `smartPlacement` take the scale. Dividing by 1 is exact, so the editor and
  a run at its starting window are byte-identical (offscreen screenshots match under `cmp`).
  A number, not a `RunHooks` entry: it is a property of the SCREEN, not something borrowed
  from the run, and it travels with the virtual size it belongs to
  (`RenderView::setRunScreen`, §8; `SandboxLayout::pixelScale()` from `ScreenGeometry`).
- **`inherit.h`** — the port of `Editor/Item.cs`: resolves **prototype inheritance** (a
  widget inherits any null field — `Placement` components, `BackLayer`, `FrontLayer`,
  `Priority`, button-state layers — up the `Header.Prototype` chain), **Priority** ordering
  (stable ascending), **WidgetSizing** (`INTERNAL` → 45×15; `CHILDREN` → from the
  `sizingWidget`s), and the **effective children** (own + sub-objects like a container's
  border / a scrollbar's buttons / a slider's button + inherited children). `layout.h`
  consumes these so the preview matches the game for prototype-based addons. Every resolver
  walks the chain through one cycle-guarded range, `prototypeChain(w)` (the `kMaxPrototypeDepth`
  guard lives in a single place).
- **`io/dxt.h` + `io/texture_loader.h`** (a file format, hence in `io/`) — DXT1/3/5 decode to `0xAARRGGBB` and the Allods `.bin`
  format (a 2-byte zlib header + **raw-deflate** of `[8-byte mip header + DXT blocks]`,
  inflated with `inflateInit2(-MAX_WBITS)`).
- **`text.h` / `stylesheet.h` / `font_alias*.h`** — resolve a text/button/container widget to
  a display string + style: read the UTF-16 format file, parse the XHTML, substitute
  `<r name>` placeholders from local `TextValues` or the addon's `textsGroups`, apply the CSS
  `class` then inline attributes, and map font names through the `WidgetFontAlias` table to
  the bundled TTFs. (Text rendering is **beyond** the original, which doesn't draw text.)
  **The game's stylesheet** (`game_stylesheet.h`, resource
  `resources/styles/Game.(WidgetCss).xdb` — the one the original editor ships in `Docs/`) lies
  UNDER the addon's: `contextFromAddon` builds `buildStyleSheet(css, gameStyleSheet())`. Format
  files name its classes as ELEMENTS: a root `<header>` / `<button>` / `<body>` is the widest
  class (under `class` and under the attributes), a nested `<tip_red>` / `<Neutral>` is a span
  in that class's style, an unknown name stays transparent. Every text starts from the
  `default` class. A bare `TextContext{}` knows no such sheet and draws as before — the suites
  stand on that.
  **Markup white space is HTML's:** a run of spaces, tabs and line ends in the format's own
  text is one space, and none at the start of a line; only `<br/>` breaks a line. What an
  `<r>` substitutes is data and is left alone. (UniverseMeter's row `<r name="Index"/>. ⏎⇥<r
  name="Name"/>` is "1. Name" on one line in the game.)
  **A nine-slice with no middle** (`Layout.MiddleX`/`MiddleY` = 0 with non-zero caps) is two
  caps cut from one picture: the game draws the caps and nothing between them
  (`nineSliceWindows`, `quad_geometry.h`). UniverseMeter's drop-down button (8 + 0 + 24 across
  90) otherwise paints the texture's seam over the label beneath it.
  **An unset caption** of a button/container (`TextContext::caption`): the tag itself while
  editing (a hint to the author), nothing in a run, as in the game.
  **`<rs class>` styles a span, not the whole widget:** `ResolvedText::spans`
  (`TextSpan{start, length, style}`) carries spans only when the styles along the text
  DIFFER. No span, a span with no class, or one style over the whole text is the widget's
  style with `spans` empty, and the text is drawn by the old `drawText`, not a pixel
  different; otherwise `rasterizeTextImage` builds one `QTextLayout` with a `FormatRange`
  per span. Characters take their own font, size, colour, weight and slant, text outside
  every span takes the root style, and what belongs to the block (alignment, wrapping,
  outline, shadow) comes from the first classed span. A nested `<rs>` starts from the
  style around it; `SetClassVal` restyles one span.
- **`RunHooks`** (`layout.h`) — everything a run answers the canvas, as ONE value:
  `buttonVariant`, `backgroundColor`/`foregroundColor`, `backgroundTexture`/
  `foregroundTexture`, `containerState`, `textScale`, `turn` (formerly `rotation`: now a
  `std::function<Turn(const Widget&)>` -- the angle, the reach and the point,
  `render/turn.h`). It lives in `LayoutOptions::run`, is assembled by
  `AddonRuntime::canvasHooks()`, installed through the one setter `RenderView::setRunHooks`
  and dropped with `{}`. Every hook borrows the run, so the set cannot be half-cleared —
  see §11. The pixel scale is not in the set (see `layout.h` above).
- **Rotation** (`Rotate` / `PlayRotationEffect`) — `ColoredRect::rotation`, radians
  counter-clockwise about the widget's centre (even when the texture does not fill it).
  Only a `WidgetLayerSimpleTexture` turns, but every layer of the widget does -- BackLayer,
  FrontLayer and a button's state face (`addButtonState` takes the same `LayerDraw`; the
  `Rotate` card: «поворот текстур на всех слоях»). Nine-slices, animated layers, text and
  children stay upright; only a subtree turn, below, carries children. A turned texture
  is cut to its own box under any policy that clips at all, unless the widget says
  `clipContent=false`; the ancestors' window applies as usual. The geometry is
  `quad_geometry.h` (checked by arithmetic, no GPU), the vertex fan `appendTurnedQuad`.
  `addLayerPtr` takes a `detail::LayerDraw` — named fields instead of seven positional
  ones (two floats and four optionals would transpose silently). An angle of 0 is the
  old geometry byte for byte. The own-turn path is untouched and pinned bit for bit:
  `test_layout_pick::anOwnTurnKeepsItsVertexFloats` holds the vertices as hex floats
  written by v0.30.0 (negative control: `rotatedQuad` rewritten in the affine form
  `c*x+s*y+t` fails it while 32 tolerance tests pass).
  **A subtree turn** (`RotateWithChildren` / `PlayRotationWithChildrenEffect`, «со всеми его
  дочерними виджетами») is `Turn::reach == TurnReach::Subtree`. `layoutNode`/`layoutInto`
  carry an ancestor's turn down like `clip` (`std::optional<Affine2> carried`); a subtree turn
  on the widget itself composes under it about its own point (the one `RotateWithChildren`
  remembered, or the live centre). `ColoredRect::carried` and `LayerDraw::carried` hold it;
  `turnedQuad(r, pivotBox, radians, carried, …)` (`render/quad_geometry.h`) applies the own
  turn first and then the carry (`carriedQuad`); `appendTurnedQuad` draws it in both
  renderers and `addLayerPtr` culls by its bounds -- one chain, so the cull cannot drop a quad
  that is on screen. Every `WidgetLayerSimpleTexture` of the widget turns and is carried --
  BackLayer, FrontLayer and the button's state face (`addButtonState` takes the same
  `LayerDraw`; the `Rotate` card: «на всех слоях», `RotateWithChildren`: «проверен лишь на
  panel и button»): nine-slices (no single quad) and text stay upright, and picks keep their
  original rectangles. A turned or carried layer is cut to its own (unturned) box when
  `clipContent ≠ false` and the policy is not `Ignore` (the card: «да и у дочерних») -- a
  child carried out of its box disappears. **Why affine:** two turns about different points
  compose to a turn about a third point or, when the angles cancel, to a pure shift; only
  an affine map closes under that.
- **Text scale** (`SetTextScale` / `PlayTextScaleEffect`) — `TextItem::scale`, 1.0 for
  everything but a TextView (the hook is never asked about a button or an edit box).
  `render::textQuad` scales the text's rectangle about the widget's centre: the card
  supports strictly centred text only, and for that text this is exactly where the glyphs
  go. One raster, stretched by the quad — the blur the card warns about. A scale of 0 (or
  below), NaN or infinity draws no quad.
- **`offscreen.h`** — `OffscreenRenderer` renders a `Layout`'s coloured-quad view to a
  `QImage` with a pure offscreen QRhi (`beginOffscreenFrame` + a texture render target +
  `readBackTexture`), no window/swapchain. Backend-agnostic; `valid()` is false when no QRhi
  backend/context is available (see [Testing](#9-testing--headless)).

---

## 8. The app layer (`app/`)

The app layer is split into components: `MainWindow` is the **coordinator** (hosts the docks,
builds the menus/toolbars, wires the components with signals), while state and cohesive pieces
live in dedicated classes that talk to the window through signals. That reduced the window to
orchestration rather than a 2000-line god object.

What becomes a class and what becomes a sibling file. A piece that lives on its own state and
talks to the window through a couple of signals (`RecentFiles`, `OutputLog`,
`InlineTextOverlay`, `AddonFileWatch`) is a class: it can be tested alone, and the window
loses fields. A piece that mostly calls the window itself -- drafts, search, breakpoints, what
is remembered of an addon, the layout -- stays methods of `MainWindow` in a `MainWindow_*.cpp`
of its own: a class with a "door" into the window would take the fields away and leave the
coupling where it was. A long construction (the constructor, the menus, the locator, loading an
addon) is a table of contents of named steps; the order of the steps is behaviour, and it is
cut verbatim (`conventions.md`, "Длина функции").

- **`AddonDocument`** (`QObject`) **owns the graph** of the open addon: the `io::Project`, its
  root, in-editor-created objects and the archive dir, plus the widget clipboard. It performs
  the pure model operations (`load` / `saveTree` / `saveTreeAs`, `cloneTree` deep-copy of a
  widget subtree, clipboard serialize/materialize, `own`) and holds **no UI**. `MainWindow`
  drives it and refreshes the views after each change through one `refreshViews()` (tree +
  inspector root) plus `resetCanvas()` only when a different addon is loaded — so an in-place
  edit no longer re-fits the canvas, and "forgot to refresh" has nowhere to hide.
- **`autosave.h` / `DraftStore`** — the draft of unsaved work. Stands on
  `Project::snapshotTree` (§6) and keeps it in its own data folder under a
  `sha256(location)` key -- the same per-addon convention as guides / treeFlags /
  breakpoints / watches / session, as a folder rather than a `QSettings` key. **Two kinds of
  draft come back differently, and the asymmetry is real:** a script's text is handed to the
  buffer (`ScriptEditor::restoreDraftText`) and touches no file, while the graph is a tree of
  files with no buffer to put it in, so restoring it WRITES -- after taking a backup, with
  the window offering the undo in the same breath. Measured: a snapshot of ModernUI (332
  files) takes 56 ms, exactly the cost of Ctrl+S.
- **`CorpusPanel`** (`QWidget`) — the corpus of addons, run in **subprocesses**: the editor's
  own binary with the same flags `cli_emulate_corpus` uses. Not for elegance: the emulator
  runs in the GUI thread and parks a stop in a nested `QEventLoop`, so running a set
  in-process would freeze the window and die with the first addon that crashes. The panel
  owns no document, so "Debug this one" leaves as a signal (`debugRequested`) for the window,
  which opens the addon and arms a breakpoint on the error. The baseline comparison is the
  same header-only `emu::compareToBaseline` the CLI uses. A pass's world
  (`CorpusPanel::World`) is exactly one of the two the corpus gates run: the plain one, or
  the raid with the boss fight over 2400 ticks (the embedded `world_raid` and
  `scenario_raidboss`, by their `:/emu/…` resource paths); `argumentsFor` is split out so
  the suite holds a raid pass to the same arguments as `cli_emulate_corpus_raid` (the raid
  gate could not be reproduced from the window at all before).
- **`io/text_diff.h`** — the line differ (Myers with a cap on the edit count). One for three
  questions: what would I lose by closing, what did the tool that rewrote my file change, and
  what is in the draft that is not in the file. **NB read a `.lua` for comparison only through
  `io::readLuaText`:** half the corpus writes its scripts in cp1251, and `fromUtf8` would
  declare every line with Cyrillic in it changed.
- **`graph_commands.h`** — structural undo: `AttachWidgetCommand` / `DetachWidgetCommand`
  (snapshot of the parent's whole `Children`, the `ReparentCommand` pattern). The model: **the
  in-memory graph is the truth, the disk is written on Ctrl+S**; quick-adds/clones get their
  file names at birth (the claimed-names registry `AddonDocument::fileTaken`/`claimFile` —
  bare `fs::exists` probes stop working once writes are deferred), and
  `PropertyModel::switchObject` moves the inspector without clearing the stack. The pointer-
  safety invariant: every `loadProject` clears the stack, so the operations that stay on
  save+reload (createWidgetFile, extract, rename, import-reference) automatically cut stale
  commands off. Stack cleanliness doubles as the unsaved-changes indicator (`[*]` in the
  title, a prompt on close).
- **`ObjectTreePanel`** (`QWidget`) — the object tree: a `QTreeWidget` + filter + item↔object
  maps; it builds the effective children (`render::effectiveChildren` for widgets, so inherited
  + sub-object children show with prototype styling) and turns a selection into an
  `objectSelected(XdbObject*)` signal that `MainWindow` fans out to the inspector/canvas/docks.
- **`PlacementToolbar`** (`QToolBar`) — Align/Sizing/Pos/Size/HighPos per axis for the selected
  widget; it only knows how to read a placement into its controls and turn it back, and on an
  edit emits `placementCommitted(w, before, after)` — the window makes that one undo step.
- **`perspectives.{h,cpp}`** — a window layout **per job** rather than one per session:
  `enum class Perspective {Editing, Running, Stopped, Profile}` over ADS perspectives
  (`CDockManager::addPerspective/openPerspective/save|loadPerspectives`). Three decisions the
  code does not show: **the names are Latin and never `tr()`d** (a layout saved under the
  Russian UI has to open under the English one — the same trap three docks fell into when
  their object name came from their translated title); **`switchPerspective` photographs the
  outgoing one first** (`addPerspective` means "save the current state under this name") —
  without that ADS faithfully restores what we seeded and drops everything the user did
  (there is a negative control for exactly this in `test_docks`); **seeding builds only the
  missing ones** and puts the screen back, because building a perspective means arranging the
  real window and photographing it, which is the only API ADS has. `openPerspective` is a
  `restoreState`, so a panel added after a stored layout was written comes back **belonging
  to no dock area** — which is why the window calls `rehomeUnassignedDocks()` after every
  switch (`dock_util.h` says what a homeless dock costs). Following the run
  (`ui/perspectiveFollow`) and the visibility of the `debuggerToolbar` live in `MainWindow`;
  the accepted simplification is toolbars-by-perspective with NO per-perspective
  `QMainWindow::saveState`.
- **`TreeIcons`** — drawn per-type tree icons (glyph + accent color, cached by type name).
- **`RenderView`** is a **`QRhiWidget`**. It overrides `initialize(cb)` (build pipelines/
  buffers, guarded by `if (m_rhi != rhi())`), `render(cb)` (build vertices every frame from
  the live `Layout`, draw), and **`releaseResources()`** (free every QRhi resource before the
  QRhi instance is swapped — which happens when an ADS dock is floated/re-docked between
  top-level windows). 4× MSAA is enabled (`setSampleCount(4)`); every pipeline takes its
  sample count from `renderTarget()->sampleCount()`. `render()` itself is the frame's table of
  contents: its phases (`beginFrame` → `layOutFrame` → `foldRepeatGhosts` → `settleCamera` →
  `appendContent` → the overlays → `appendLabels` → `submitFrame` → `finishFrame`) are private
  methods, and the frame rides between them in `FrameBuild`. `settleCamera` comes before
  anything that reads `m_zoom`. The geometry of the editor's overlays (checker, anchor ties,
  snap lines, marquee, grid, guides, the Alt measurement) is pure functions in
  `render/overlay_geometry.h` with a suite of its own, `overlay_geometry`; the canvas only
  decides when to draw them.
  - **GL-backend caveat:** the QRhi OpenGL backend does **not** deliver fragment-stage uniform
    buffers (binding ≥ 1). The nine-slice tiled shader therefore passes its parameters as
    **per-vertex attributes** (a wider 19-float vertex) with `flat` varyings, instead of a
    fragment UBO. A layer's `Grayed` flag travels the same way -- as the last float of EVERY
    vertex (the flat 9-float one and the tiled one), so a desaturated quad still merges into
    its neighbours' run. Blend modes (`BlendMode`, `makeBlend`) work on premultiplied colour:
    ALPHABLND is One/OneMinusSrcAlpha; ADD/HIGHLIGHT One/One; MULTIPLY DstColor/OneMinusSrcAlpha;
    REPLACE One/Zero. Every quad kind in every mode is its own pipeline (`DrawPipe`, 12 of
    them), and both renderers build them with the one `makeDrawPipelines`.
  - Mouse interaction works in **device pixels** (`× devicePixelRatioF()`): pick, drag-move,
    eight resize handles, and the live hover/pushed button preview. Hover tracks the cursor
    continuously (`setMouseTracking(true)`, the way the original redraws hover every frame).
  - **A run on the canvas.** `setRunHooks` is the one setter for everything a run answers
    the canvas (`render::RunHooks`, §7): `MainWindow::attachCanvasToRun` installs
    `run.canvasHooks()`, `resetCanvas` drops them with `{}`.
    `setRunScreen(std::optional<RunScreen>)` is the RUN's screen while it is on the canvas,
    as one value `RunScreen{virtualSize, scale}`: laying the graph out at the canvas' own
    resolution is wrong -- the run lays out and picks clicks in its own (1920×1080 by
    default), and a window anchored to the right or bottom edge was drawn somewhere other
    than where its click landed; and `scale` (`render::PixelScale`, §7) puts the canvas'
    LOW_ABS where the run has it. ONE `runScreenOf(const emu::AddonRuntime&)`
    (`app/mainwindow_detail.h`) builds the value for both call sites -- attaching to the run
    and `EmulatorSession::screenResized` after a resize. While a run's screen is set, "fit"
    takes the whole screen (`render::fitFrame(…, FitFrame::WholeScreen)`) rather than
    `contentBounds`, and `m_fitFollowsViewport` re-fits as the canvas is resized until the
    camera is moved by hand (Ctrl+wheel, pan, `setZoom`, `centerOn`, the scrollbars; the plain
    wheel in Play goes to the addon and leaves the camera alone).
    `setRunCursor(std::optional<QCursor>)`
    is the run's cursor, worn in Play only (`applyCursor` on a mode change); editing shows
    the editor's own pointer. The text raster cache key includes the `<rs>` spans (bounds, font, size, colour,
    weight, slant): a `SetClassVal` that recoloured one span would otherwise keep the old
    texture. In Play, Enter, Esc, Tab and Shift+Tab go to the run through the
    `playControlKey` signal (`app/play_keys.h`): `focusNextPrevChild` keeps Tab from Qt's
    focus chain, `ShortcutOverride` keeps Esc/Enter from the window's shortcuts, and Enter
    with no field holding the keyboard opens the dock's Chat line -- as Enter does in the
    client.
- **`PropertyModel`** is a `QAbstractItemModel` over the reflective `PropertyNode` tree.
  Edits go through each node's `setter`; a `QUndoStack` records `SetPropertyCommand` /
  `SetRefCommand`. Object pointers travel through `QVariant` via a registered metatype
  (`Q_DECLARE_OPAQUE_POINTER`/`METATYPE`), not `reinterpret_cast`.
  - **Multi-selection.** `setPeers(objects)` hands the model the objects selected on the
    canvas BESIDES the inspected one. The row tree is then pruned to the paths all of them
    have (`pruneToCommonRows`), disagreements are marked on the node's
    `differsAcrossSelection` field — once per rebuild, not per repaint — and an edit is
    recorded as `SetPropertyOnManyCommand`, which writes through `applyValuesOn`. Through
    that and NOT as a macro of N ordinary commands: those go through `applyValueAt`, which
    retargets the inspector at the object they name, so N in a row would leave it on the
    last peer. Refs and collections are deliberately not editable over a multi-selection
    (an href resolves against one object's directory, a vector undo is one object's
    snapshot).
- **`PropertyDelegate`** supplies the editors (enum/bool combo, ref combo + browse-load, file
  browser, colour components).
- **`Dialogs`** — `NewAddonDialog`, `NewWidgetDialog`, `UnsavedDialog`, `DiffTextDialog`,
  `DocumentStatsDialog`. **The header does not include `app/doc_stats.h`**: that drags in the
  full model headers, and moc'ing this file with them visible instantiates
  `QMetaTypeId<XdbObject*>` before `PropertyModel.h`'s `Q_DECLARE_METATYPE` (the trap
  `ObjectTreePanel.h` documents); the type is forward-declared instead.
- **`CanvasMinimap`** — the navigator. A child of `RenderView` rather than a sibling in the
  canvas host's grid: the selection pill already proves a plain QWidget composites over the
  QRhi surface from there. It draws the last frame's `RenderView::picks()` rather than a
  layout of its own — a second layout would disagree with the canvas about everything the
  canvas takes into account (the tree's eye/padlock, Isolate, the button state, a run's
  containers). It repaints off a signature (pick count + extents + camera), because the
  `contentPainted()` signal arrives on EVERY frame and a form with an animated layer never
  stops producing them. Geometry is stored only once somebody has chosen it: `hide()` in the
  constructor sends a `QHideEvent`, and an unguarded save wrote the panel's birth 0,0 BEFORE
  the settings were first read.
- **The player's input to a run** — always through `AddonRuntime`, and therefore always
  journalled. The dock's Chat line → `EmulatorSession::sendChatLine`, its Window box (Auto,
  `EmulatorSession::kWindowPresets`, "Other…") and the Emulator ▸ Game Window menu →
  `EmulatorSession::chooseStartWindow` (`setStartWindow` and, while a run is on,
  `resizeScreen`); both reach every member of a set (they share one
  window). The start window is a session setting (`emu/startWindow`, "WxH" or no key =
  Auto; written by `MainWindow::saveEmulatorState`): `launch()` without a journal and
  `startTogether()` call `applyStartWindow()` after loading -- a resize, as `--screen` does
  it, so it is journalled. Auto is `emu::ScreenGeometry::startWindowFor(monitor)`, the
  monitor coming from `MainWindow::monitorPixels()` (physical pixels) before every start;
  the Emulator ▸ Game Window menu is built on `aboutToShow` from the same session state. The Hit, Heal and Buff buttons and the new Stack call `AddonRuntime::poke`, the
  event button `AddonRuntime::fireEvent`: they used to strike past the journal, so a run
  somebody poked replayed as a run nobody had. On the command line `--screen WxH` is a
  resize at second zero, journalled (a replay needs no flag); the `--emulate` usage is a
  constant beside the flag table, and `static_assert(namesEveryFlag(…))` breaks the build
  when an accepted flag is not named in it (`--game-root`, `--baseline` and
  `--write-baseline` were accepted by releases while the help said nothing of them). Over
  MCP: `run_chat` (a line as the player, the run's answer out of the transcript) and
  `run_resize` (answers with what the addon now reads from `GetPosConverterParams`).
- **The addon's system name** — `emu/addon_identity.h`: `userAddonSysName(addon)` =
  `"UserAddon/"` + the descriptor's folder (a graph built in memory has none -- then `Name`),
  by the `GetAddonSysName` card («для пользовательских вычисляется как "UserAddon/" +
  FOLDER_NAME»). `GetAddonSysName`, `ADDON_NAME`, `widget:GetAddonName`, `GetDebugInfo`,
  `GetAddonInfo` (asked by the system name; `rawSysName` is the descriptor's name),
  `SCRIPT_ESCSEQUENCE_CLOSE {addonName}` and the peers in an `AddonSet` (`Member::sysName`,
  `GetAddonMainForm`) all speak it; only `common.GetAddonName` keeps the descriptor's name.
  Outward: `AddonRuntime::addonSysName()` and `AddonRuntime::heldEscLocks()`. **The
  milestone plan said the opposite** -- that `ADDON_NAME` and `widget:GetAddonName` stay
  bare; the live corpus disproved it (QuickTeleport, Analyzer and TargetMountHP crashed in
  WidgetCore), and the evidence is written down: SampleCommon `AddonBase.lua:144` is
  `Global("ADDON_NAME", common.GetAddonSysName())`, and `WidgetCoreUserMods.lua:112` is
  `assert(widget:GetAddonName() == ADDON_NAME)`. Since the name is the folder, an archive
  unpacks into `<temp>/<archive stem>/` (`io::addonExtractionDir`, one definition for GUI
  and CLI) rather than into a random temp folder.
- **A replay stands where the recorded run stood.** A journal's header used to be written
  and read by nobody: the CLI and the dock both replayed into whatever they were configured
  with, and a raid's journal replayed into the default world as a DIFFERENT run under the
  same name. `emu/journal_setup.h`: `applyJournalHeader(header, RunOptions&,
  ReplayGiven{fixture, common})` → `std::expected<std::vector<QString> /*remarks*/, QString
  /*refusal*/>`, with `Given {ByJournal, ByCaller}` saying who named it. The rules: the world
  comes from the header (empty -- the built-in one; unreadable -- refused; a world the caller
  named that is not the journal's -- refused as "different world": a replay in another world
  is no replay); the starting window (0×0 -- not recorded; a size no window can have --
  refused); the CoreScripts folder -- one the caller named wins (it is a path on THIS
  machine), else the header's if it exists here, else the configured one plus a remark; an
  empty header means none. The CLI reads `--replay` together with the flags; `--scenario`,
  `--screen` or a foreign `--fixture` with `--replay` exit 2. In the GUI
  `EmulatorSession::launch(addon, const emu::InputJournal*)` behind `start` and `startReplay`
  applies the header BEFORE the runtime exists, and a refusal reaches the window's log.
  `AddonRuntime::replay` copies every entry it applies (and `scenarioJson`) into its own
  journal -- a journal saved after a replay equals the one replayed (it used to be empty);
  `note()` is still off during a replay, so nothing doubles. A side defect: `startReplay`
  paused through `pause()`, which journals the cursor leaving the canvas -- it now stops the
  timer and sets Paused without that entry.
- **The run's cursor** (`common.SetCursor`). The emulator keeps the alias
  (`emu::cursorAlias`) and has no need of the picture: `hostSetCursor` gives a StandIn remark
  only for an alias the client has no cursor for (`clientCursorStem`, §6) -- once.
  `app/run_cursor.h`: `RunCursors` (a cache by stem; `GameResources::resolve(clientCursorHref)`
  -- loose files, then paks; no game or no file -- `fallbackShapeFor(alias)`), owned by
  `EmulatorSession` (`runCursor()`). `MainWindow::syncRunCursor()` runs after every frame
  and every input and touches the canvas only when the alias changed; `resetCanvas` drops
  the cursor. `RunReport::cursor` goes into the JSON only when it is not `"default"`:
  `compareToBaseline` counts a one-sided key as a change, and every existing baseline would
  have moved otherwise.

### 8.1 The script-editor / LSP stack

- **`ScriptEditor`** (the Scripts dock) — the coordinator: file list, encodings
  (byte-preserving saves), the widget-name cross-check, and all the LSP wiring into the
  UI. The constructor is named steps in the order it takes them (`buildToolbarAndViews`,
  `wire*`); the widgets, the buffer and the file list live in `ScriptEditor.cpp`, the wiring
  to lua-language-server (`wireLsp*`, `wireQuickFixBulb`) in `ScriptEditor_lsp.cpp` -- with
  three small pieces that stood among it in the constructor and keep their old order there:
  the Ctrl+Tab walk's commit timer, the main view's zoom memory and the last-edit position.
  The split is a second `CodeEdit` over the **same `QTextDocument`** (undo/save shared).
- **`CodeEdit`** — the editor proper: gutter (numbers/folding/bookmarks/validator bars/
  changed-line bars/the quick-fix bulb), auto-pairs, auto-indent, the multi-cursor (every
  point carries its own selection; block selection is still out), line operations, camel
  case, snippet sessions, scrollbar marks (the vendored Qt Creator controller).
  It knows nothing about LSP — it only emits context signals (`completionTriggered`,
  `definitionRequested`, …).
  Line operations work on LINE SPANS (`cursorLineSpans()`) rather than on cursors, and
  `moveLines` carries the NEIGHBOUR rather than the span: that leaves the moved text —
  and the marks riding it, breakpoints included — untouched. Ctrl+D is claimed in
  `event(ShortcutOverride)`: the window's "Duplicate Widget" carries the same keys, and
  Qt fires neither of two shortcuts that match at once.
- **`app/snippets.h`** — snippet definitions (built-ins + user ones in QSettings) and
  the **placeholder parser** (`$n`/`${n:default}`/`$0`, escapes) with stop grouping; the
  session engine lives in `CodeEdit::insertSnippet` (mirrors = multi-cursor). LSP
  completions with `insertTextFormat=Snippet` run through the same parser.
- **`app/LspClient`** — a minimal LSP client over stdio (Content-Length framing, 64 MB
  cap): **multi-document** (didOpen of every script in the background, an active pointer
  for positional requests, per-uri versions and shadow text), **incremental sync**
  (prefix/suffix diff, surrogate-safe — `LspClient::diffChange`, unit-tested),
  completion/hover/definition/references/documentSymbol/signatureHelp/rename/codeAction/
  executeCommand/formatting/semanticTokens/documentHighlight/inlayHint, server-initiated
  `workspace/applyEdit`, `$/progress`, and an `Off/Starting/Ready/Failed` lifecycle with
  automatic relaunch (backoff, 3 attempts; the `serverReady` handler reopens the
  documents). Everything the server sends is clamped at the trust boundary.
- **`io/lsp_stubs.h` + `aas --api-stubs`** — LuaCATS stubs of the whole
  Allods API: `io/lua_type` reads the cards' type spellings, `io/api_card` reads one
  card (owner, arity from the declaration or a title that names more of the documented
  parameters, parameters, returns and the fields of returned tables, the effect cards'
  template page), `io/luacats_stubs` renders `resources/apidocs/allods_api.lua`
  (`---@meta`; committed, deterministic) with an `EventName` alias the event
  parameters are typed by. The runtime unpacks it into app-data by content hash and
  lists it in `Lua.workspace.library`; the addons' lint gate (allods-lua-guidelines)
  vendors the same bytes. After re-running `build-api-db.py`:
  `aas --api-stubs resources/apidocs/allods_api.lua --report` — the report lists
  every parameter still untyped and the type spellings no rule reads (`test_apigen`
  holds the untyped count to a budget).
- **`app/completion_icons.h`** — the `CompletionItemKind` glyph icons for the popup.
- **WorkspaceEdit application** — `ScriptEditor::applyWorkspaceEdit`: edits last-first;
  the current buffer as one undo block, other files via `QSaveFile` (non-UTF-8 files
  skipped: the server never saw their bytes) with a server-copy re-sync.
- **Tests**: `tests/data/fake_lsp.py` is a deterministic fake server (every method
  above; a `+range` marker proves the incremental path; the crash-restart test uses
  `pkill`); `ctest lsp` drives the client against it with no real
  `lua-language-server` needed.

---

### Background tasks in the editor

Call `schedule(owner, Task{…})` on the GUI thread. The scheduler in `app/tasks.cpp`
uses Qt Concurrent with two thread pools for up to three concurrent reads and one
document operation. Reuse a `key` for repeated requests from the same owner to
cancel an earlier request. `ready` and `aborted` run on the GUI thread while the
owner is alive. CLI commands continue to call the I/O functions synchronously.

Pass values or an `io::ProjectSnapshot` to `work`. The copy preserves shared
references and cycles. Qt widgets, QRhi and the active Lua runtime stay on the GUI
thread. Check `job.canceled()` and update `job.report` inside long loops.
The progress card samples the latest value every 50 ms after a 200 ms delay.

For F5 a worker builds the addon graph and instantiates client windows in
`emu::PreparedSandbox`. The runtime takes ownership of the entire graph on
launch. Reloading a form creates a fresh instance. The `gui_async` test runs
a 16 ms timer on the GUI thread and logs the longest interval between ticks.

Stage related writes through `FileBatch` and call `commit()` once for the batch.
An error or cancellation before `Job::seal()` rolls back replacements in reverse
order. Publish changes to the open document in `ready`. Rollback requires a
running process and cannot protect against power loss. Tests `tasks`,
`addon_document` and `gui_async` cover cancellation, graph isolation and opening,
saving and running an addon.

### Dependencies and compatibility

The dock and `--deps` share a change plan. The parser reads `files` or
`ScriptFileRefs`, preserves equal-priority order and resolves the `require`
graph. Keys in `aas.sources` map project names to hosts. Installation opens the
ZIP for a commit, reads declared resources only and records file SHA-256 values
in `aasHashes`. The `execute.unpack` list names files. No install scripts run.
`FileBatch` checks original content and rolls back on failure. The
`cli_dependencies` test is offline. The last command requires GitHub access
and the client. It runs the original `TestTextContainer/test.lua` and executes
each of the 45 commented `var_dump/UnitTest.lua` examples in a fresh Lua VM.
The offline tests `emu_widget`, `emu_world_wall` and `emu_world_roster` also
cover text container height, `table.isempty` and the numeric title lookup. [Corpus details](../tests/alfa_ao/README.md).

For mixed rows, `emu_widget` passes Lua values through `TextContext::runtimeLines`
and checks pixel colours. The `text` test checks bounds and height after
wrapping and clipping.

```sh
ctest --test-dir build -R cli_dependencies --output-on-failure
ctest --test-dir build -R '^(text|emu_widget)$' --output-on-failure
python3 tests/check_dependencies.py build/aas ../LibAce-Allods ../oUF-Allods
tests/alfa_ao/run.sh build/aas "$GAME_ROOT/data/Mods/SampleCommon" "$GAME_ROOT"
```

## 9. Testing & headless

The QTest suites (`tests/`, run with `ctest`):

**Live addons come from CMake, not from memory.** Twenty-two acceptance cases in
`test_emu_addon` run PUBLISHED addons that are not in the repository, so each opens with
`qgetenv` + `QSKIP`. The build sets those variables from three paths:

```sh
cmake -S . -B build -DAOUI_EMU_CORPUS_DIR=/path/to/corpus \
      -DAOUI_EMU_COMMON_DIR=/path/SampleCommon -DAOUI_EMU_SAMPLES_DIR=/path/SampleAddons
```

On a machine with the usual checkout they are picked up automatically; the `Acceptance ladder:
…` line in the configure output says what was found. Without them the ladder skips -- but the
skip is now a decision rather than a silence: before this, nothing set any `AOUI_EMU_*` and
those cases NEVER ran. In the same way the `AOUI_PAK_DIR` cache variable (the client's
`data/Packs` folder) reaches `pak_resources`' "every icon the worlds name is in the client"
case -- it read the variable from the environment only, and so skipped always; `test_cursor`
reads all 22 of the client's cursors through the same variable. Two values
are lists of folders (`AOUI_EMU_ADDON`, `AOUI_EMU_UNIVERSE`), separated with `|` rather than
`;`: an escaped `\;` does not survive `ENV ${aoui_emu_env}` (unquoted, it is a list separator
again), and until v0.30.0 ctest received the first folder of each list only -- UniverseMeter,
ModernBossMod and ModernDamageMeter never ran in the gate. The suite splits on either
character, so a hand-set `;` list reads the same. The same
block enables TWO corpus gates: `cli_emulate_corpus`
(the plain run against `tests/emu_corpus_baseline.json`) and `cli_emulate_corpus_raid` (the
raid fixture plus the boss scenario, 2400 ticks, against
`tests/emu_corpus_baseline_raid.json`) -- the raid has an error surface of its own, and until
the second gate it was recorded nowhere. Both are re-recorded deliberately with
`--write-baseline`, in a commit that says what moved and why; the machine roots of the corpus
and of `--common` are masked to `<corpus>`/`<common>` before comparing.

The 2026-12-23 baselines cover 43 addons. The refresh adds 11 OLDodin addons
for client 18.0 to the 2026-11-22 snapshot and updates Universe, UniverseMeter
and StatManager. See the [OLDodin suite](../tests/oldodin/README.md) for pinned
assets, corpus preparation and the corresponding source runs. Both reports
matched on AAS 0.50.1 and 0.50.2 before the emulator fixes. The current
baselines require TargetHighlighter and EffectSwitchBG to complete both runs
without errors. A separate TargetShipInfo test checks ship health.
The baselines include known failures such as
AstralTargeter's missing SpellCondition.lua. The addon now sees the ship,
gets empty buff lists and updates 12 widgets instead of 9 in the default world.
Keep the original snapshot and use the baselines from tag v0.50.2 when
testing the older versions.

The raid fixture loads the settings from `world_default.json` with
`"options": { "useDefaultPages": true }`. An explicit `options.pages` list
takes precedence, even when empty. Enemy effect transparency starts at
100% in the fixture to test the switch to 30% and back.

The snapshot retains ModernUI `ce48cd8fc4ca`, ModernDamageMeter `207b742e7897`
(including its vendored DetailsFramework), ModernScrollingBattleText `1a5609e60c03`
and ModernBossMod `1770ab1d7d4f`.

The widget-instance fix also changes both reports. ArcHUD starts with 54 widgets either
way; after exercising its controls it now has 87 instead of 117. Its `GroupPanel` descriptor
creates four named widgets, rather than copying options inserted into a live panel. AucSwipe,
BagList, Mount, PostList and QuickTeleport now count writes to inherited children separately
for each instance. BagList has fewer off-screen reactions, and the exercise raises the
existing PetsSearch2 `items` error nine times rather than thirteen.

**The gate runs on a pinned corpus.** A fresh build tree takes `../emu-corpus-pinned`
(a configured one keeps the folder its cache names while that folder exists -- move it with
`-DAOUI_EMU_CORPUS_DIR=…`):
a plain folder where `tools/pin-corpus.sh <live corpus> <new folder>` copied every addon --
git-backed ones from their released branch (`main`, else `master`; what git ignores but the
addon's own build vendors is taken from the working tree, and only when the tree is at that
revision), the rest as they are -- and wrote where each came from into `REVISIONS.txt`. The live
symlink farm (`../emu-corpus`) stays the second guess and is what a run by hand is for
(`-DAOUI_EMU_CORPUS_DIR=…`): on it the gate went red whenever an addon's working tree moved to a
feature branch, the emulator unchanged (three suites stood red from 12.10 to 26.10 that way).
Re-pinning is a deliberate step: pin into a new folder, swap it into the fixed name (the old one
aside first: a tree whose cached folder disappears falls back to the live farm without a word),
re-record the baselines with `--write-baseline` in a commit that names the revisions, and prove
the move came from the addons: the same corpus run by the previous release's binary must give the
report the current build gives (`_unstable` fields aside). The script refuses to pin an addon
whose working tree is not at the released revision when the addon needs files its own build puts
in place and git ignores (a vendored library): skipping them quietly would pin the addon without
them.

**Somebody else's drift in a commit of its own.** A re-pin that moves a baseline is a commit of
its own naming the source of the move, not part of an emulator milestone: that is how the history
tells "the addon changed" from "the emulator changed". (Before the pinned corpus the same was done
in the middle of a milestone, recording its baselines on a temporary copy with the drifted addon
pinned before the drift: in v0.30.0 that is how
ModernScrollingBattleText's `scriptsRun` 45 → 46 and `personalClaims` 2 → 11 (raid: 2 → 7)
went in. `ModernUI.dndRegistrations` is never
re-recorded for this at all: it is in both baselines' `_unstable` (it differs by a few across
builds and even between two runs of one binary -- userdata walked in address order, see
`_unstableWhy` and §11). The list itself is carried over by a re-record: from the file being
overwritten, or, when that one has none (a baseline recorded to a fresh path), from the file
`--baseline` names. `--write-baseline` prints what it carried as `unstable carried: ...`;
`none` where there used to be a list is a reason to stop, not to commit.

| Target | Covers |
|--------|--------|
| `test_serialization` | Round-trip fixpoint, game-format fidelity, the registry, enums, inheritance walk, XML attrs, the filesystem graph, Save-As rebase, layout math, prototype inheritance / Priority / Sizing, button states, blend modes, isolate, DXT decode, diagnostics (incl. type-mismatch and Windows-href resolution), `addonExtractionDir` (an archive lands in a folder named by its stem). |
| `test_sound` | The full sound pipeline: decode → Vorbis/MP3 → FSB5 → .bsb round-trip; **byte-exact** FEV vs the FMOD Designer reference; Vorbis CRCs/seek tables vs the real game bank (`tests/data/mbm.bsb`). |
| `test_text` | Format-file resolution, stylesheet classes, localized strings, outline/shadow, fonts. `<rs>` spans: a span round the whole text is the widget's style with empty `spans`; spans that differ keep their own colour and size, text outside them is the root's, the block (alignment) comes from the first span; a nested span inherits the outer one, trimming moves the spans, `SetClassVal` restyles one. Markup as the game reads it: a format's spaces, tabs and line ends are one space (`markupWhiteSpaceIsOneSpace`), only `<br/>` breaks a line; a class element styles its span, the root's name is a class, text starts from `default`, the game's sheet lies under the addon's; an unset caption is empty in a run. |
| `test_inspector` | Property model editing, undo/redo, enum/ref candidates, array editing, hide-empty, colour A/R/G/B, file-ref flag, collection add-from-file. |
| `test_validator` | The validator's semantic checks (Variants, edit-widget layers, duplicates, names). |
| `test_prototypes` / `test_template_create` | The template catalog: parsing, byte-exact install, create-from-template. |
| `test_texture_preview` | The object → UITexture resolution chain of the preview dock. |
| `test_layout_pick` | Canvas hit-testing: TransparentInput / PickChildrenOnly / Visible. The run hooks' geometry with no GPU: a text scale reaches a TextView only, `textQuad` keeps the centre, 0 / negative / NaN / infinity draw no quad; a quarter turn carries the top-left corner to the bottom-left (counter-clockwise on screen), a square turned 1/8 and cut to its box is an octagon whose every corner samples its own texel; only a simple texture turns, it is cut to its own box, and `clipContent=false` is not. LOW_ABS is measured in real pixels (`lowAbsIsMeasuredInRealPixels`); a subtree turn carries the descendants about the root's centre (`aSubtreeTurnCarriesDescendantsAboutTheRootsCentre`), an own turn inside it composes (`anOwnTurnInsideASubtreeTurnComposes`), and an own turn's vertices are bit for bit those of v0.30.0 (`anOwnTurnKeepsItsVertexFloats`, hex floats). A nine-slice with no middle (`MiddleX` 0) is its caps only: `aNineSliceWithNoMiddleDrawsItsCapsOnly`. |
| `test_audio_player` | The player's input guards (no real audio device needed). |
| `test_offscreen` | Renders a layout with the offscreen QRhi and asserts pixel colours; **`QSKIP`s** where no backend is available. In pixels (under Xvfb): text at a scale of 2.0 is twice as wide and tall about the same centre, at 0 there is not a pixel of it; after a quarter turn a red-top texture has its red on the left, the child did not turn, at 1/8 the tip past the box is cut and with `clipContent=false` it shows, an angle of 0 is the same picture as no hook; "WW" in a red span and "WW" in a blue one show both colours; a subtree turn carries the child about the root's centre (`aSubtreeTurnCarriesTheChildAboutTheRootsCentre`). The wireframe is drawn only when asked: without it an empty panel yields not one pixel (`theWireframeIsDrawnOnlyWhenAsked`). |
| `test_cursor` | The own `.cur` decoder and the canvas cursor: a synthetic 4×2 8-bit CUR -- the hotspot, bottom-up rows, transparency from the mask; the hotspot clamped into the image; a 32-bit one using its own alpha; refusals as values, including a 32-bit cursor without a mask that claims 8 pixels and carries 2; the fallback shapes without a game; the client's file through `GameResources` with its hotspot; with `AOUI_PAK_DIR` -- all 22 client cursors read, `Drag` 32×32 with its hotspot at (0,0). |
| `test_emu_dnd` | Drag and drop: the full state walk, an unconfirmed pick (no drag happened) against an unconfirmed drop (`EVENT_DND_DRAG_CANCELLED`), `DRAG_OVER` as a leave/enter pair, `NOT_READY` for everything else, the drag broken off when an ancestor is hidden, `DNDUnregister` raising and interrupting, `isDragOnly`, and the whole gesture replayed from a journal. **Acceptance:** ModernDamageMeter moves its own window, through its own vendored `LibDnD`, by exactly what the cursor travelled. |
| `test_emu_combat` | A fight as data: an unknown verb refused, `repeat` unrolled, a list of `amount`s cycled, the order "the world moves before the event", the healing fields (not signed damage), a lethal blow once, buffs and their ids, a mob's cast against the avatar's, the fight advancing ONLY by the clock. A buff put on again is one `EVENT_OBJECT_BUFF_CHANGED` and one instance (a new stack is an event; the same numbers and the countdown are silence), with `interfacePriority` an `ENUM_UIBuffPriority` constant. A `combat` step with a `target` takes a mob opponent into the fight too: its `EVENT_OBJECT_COMBAT_STATUS_CHANGED` arrives, `object.IsInCombat` says yes, the same state restated sends nothing, leaving the fight sends one. |
| `test_emu_world_wall` / `_roster` / `_character` / `_quests` / `_items` / `_social` | The world an addon sees, in six domain suites: the stub wall, the roster, the character sheet, quests, items, social lists. This used to be one `test_emu_world` suite of 6.4k lines — it was split. |
| `test_emu_items` / `test_emu_talents` / `test_emu_runtime` / … | The rest of the run: bag and equipment, both talent grids, loading and the tick. In `test_emu_runtime`: the system name `"UserAddon/"` + the folder from `GetAddonSysName`, `ADDON_NAME`, `mainForm:GetAddonName` and `GetAddonInfo`, while `GetAddonName` and `rawSysName` are the descriptor's name (a graph in memory is `UserAddon/<Name>`); a LOW_ABS widget keeps its real pixels after a resize; a cursor the client ships is kept without a StandIn, and an alias it does not ship is said once. There are **twenty-five** `emu_*` suites in all. |
| `test_emu_addon` | The acceptance ladder: twenty-two cases on published addons, each behind an `AOUI_EMU_*` variable. Among them **UniverseMeter's timer** (`aMeterTimerTicksOnACycledSequence`: a probe listens to `EVENT_EFFECT_SEQUENCE_STEP` exactly as the meter's `OnTimer` does -- 4–5 ticks a second, where it used to be 0), **a slash command** (`aSlashCommandReachesTheAddonThatOwnsIt`: `/mui lock` through the chat line reaches live ModernUI's AceConsole, while the client's own `/группа` does not) and **Esc on the addon's own window** (`escClosesModernUIsOwnWindowWithoutABan`, `AOUI_EMU_MODERNUI`: the system name `UserAddon/ModernUI`, `/mui` takes a lock, Esc releases it without a ban). |
| `test_emu_effects` | Effects on the virtual clock. Sequences: the algorithm shapes the leg (a flash comes back to its start, accelerated covers a quarter of the way at half the time, the leg after a flash starts from its start); a sequence speaks in its own events with its label (a numeric one arrives as a string), a step for every leg but the last, and nothing without the flags; a cycled one announces every lap, two laps in one long frame included; a step handler may replace the sequence without getting its ending; `startOffsetMs` wraps; `needEvent` in a sequence is one remark and no event; `FinishAllEffects` and `DestroyWidget` reach rotation and text scale. `Rotate` sets the angle, refuses NaN/inf, saturates −1e300. `RotateWithChildren` pins the root's centre at the call (`rotateWithChildrenPinsTheRootsCentreAtTheCall`), the WithChildren effect turns the subtree about the live centre (`theWithChildrenEffectTurnsTheSubtreeAboutTheLiveCentre`), and a plain rotation after a subtree one turns only the widget again (`aPlainRotationAfterASubtreeOneTurnsOnlyTheWidget`). |
| `test_emu_reaction` / `test_emu_world_social` / `test_emu_world_character` / `test_emu_journal` / `test_emu_runtime` | **The player's input.** Tab round the `TabOrder` ring skips a hidden field, and every move is a `reactionFocusChanged` pair; a click gives the focus, typing sends `ReactionChanged` while a caret move and a script's `SetText` do not; a single line's Enter and Esc are its reactions, Enter in a multi-line box is a new line. Esc closes the top lock (`SCRIPT_ESCSEQUENCE_CLOSE`), an unanswered one is a ban with a remark, and after the ban the manager stays silent; the CLOSE's `addonName` is the name `GetAddonSysName` gives (`theEscCloseNamesTheAddonAsGetAddonSysNameDoes`). A command the client does not know reaches the addon as typed; the client's own (case aside) and plain text do not. A 1280×1024 window is a 1920×1536 virtual screen, `EVENT_POS_CONVERTER_CHANGED` comes after the re-layout, a 0×1080 size is refused and never journalled. A chat line, a dock event, the dock's buttons, keys and a resize are written, read and replayed; a key number from a later build is skipped on replay. The journal header on a replay: a journal saved after a replay is the journal replayed (`aJournalSavedAfterAReplayIsTheJournalReplayed`); the replay runs in the world its header carries (`aReplayRunsInTheWorldItsHeaderCarries`); a foreign fixture contradicts the journal (`aForeignFixtureContradictsTheJournal`); a screen no window can be is refused (`aScreenNoWindowCanBeIsRefused`); a CoreScripts folder this machine lacks falls back to the configured one with a remark (`aCommonFolderThisMachineLacksFallsBackWithARemark`). |
| `test_emu_coverage` | **The coverage measurement and its own honesty:** every documented function is accounted for exactly once; no library falls below its floor (`tests/emu_coverage_floor.inc`, generated by `--api-coverage --floor`); no class goes unmeasured; the counter's three states are told apart **by address** rather than by example; answers carry the fields their cards name (the shape audit, now for functions with arguments too); and **the constant ratchet holds in BOTH directions** -- a new constant answer fails the build, and a name in `tests/emu_constant_answers.inc` that stopped being a finding fails it too until the list is re-recorded (`--api-coverage --constant --floor`); on top sits the hand-written `tests/emu_constant_exempt.inc`: a name plus the REASON its constant answer is right, and an obsolete reason is a failure. The probe asks a mixed pool of subjects -- creatures AND the avatar's items (slots walked by index, not `lua_next`: the bag has holes) -- because 48 of the recorded "constants" were item readers being fed creatures. Both probes refuse to pass by measuring nothing: `checked > 0`, two different creatures, and a world checked against itself after the walk. On top, a structural guard over the sources (`AOUI_EMU_SOURCE_DIR`): no function in `src/emu` takes an unnamed `lua_State*` except `answerNothing` -- a no-op the counter would call real shows in its signature. |
| `test_lint_std` / `test_apigen` | **What the addons' lint gate (allods-lua-guidelines) tells an API name from a typo with.** `test_lint_std`: the luacheck std (`--lint-std`) names the emulator's whole API and the cards' mixed-case constants, brings back nothing the sandbox closes, and is deterministic; the embedded `api_names.txt` equals, byte for byte, what `--api-names` renders from the embedded cards (a list gone stale after a docs update fails with the command that fixes it); in a real run every constant an enum card lists is a declared global, the values within one enum are pairwise distinct, and `ENUM_UIBuffPriority` rises strictly from Low to Absolute. `test_apigen`: the LuaCATS stubs (`--api-stubs`) -- the cards' type spellings ("Number(int) or nil", "массив number", "FormSafe or false or nil"), a method's owner from the file stem, arity from the declaration (or from a title that names more of the documented parameters), the effect cards' template page, "nil, если…" before a table as one optional value, `EventName` with the Esc protocol; the real docs compile under `luaL_loadbuffer`, untyped parameters stay within a budget, and two runs give the same bytes. |
| `test_emu_world_clock` | The world's clocks: a buff ring runs down and expires WITH its event exactly once (the id still readable during the removal), a permanent aura (durationMs 0) never ticks, a spell cooldown reaches zero and `CanRunAvatar` FLIPS, the global/context/psionic/kick/adventure/rate-boost/mentor countdowns and the collapsing island run down quietly and stop at zero, a letter with a deadline leaves the box with `EVENT_MAILBOX_CHANGED_ON_SERVER` (one notice for however many expired; a letter without one lives forever), an SOS call and a track finish with their documented events carrying the id BEFORE the removal, loot rolls resolve with unanswered choices counted as passes, and the whole tick's negative control: without a step, nothing moves. |
| `test_xml_repair` | The one class of authored XDB damage the client tolerates and we therefore must: a closing tag whose name is open nowhere on the stack (StatManager's `<Name>BuildNameEdit</Text>`) is respelled to the innermost element; crossed tags, an orphan closer and a truncated file stay ParseError; the loader reads a repaired file and says so with a `RepairedMarkup` diagnostic (warning, not error), and still refuses real garbage. |
| `test_xml_patch` / `test_xml_patch_corpus` | **The save that patches a file's text instead of rewriting it.** `test_xml_patch` is the pure functions: parsing with positions (a comment, CDATA and a PI are not elements; a truncation, crossed tags, `<!DOCTYPE>`, depth are refusals), an empty plan gives the file back byte for byte, a changed value, a field inserted in the file's indentation and line breaks (and on the same line for a one-line element), removal with the line and with duplicates, attributes, an untouched href keeps its `#xpointer`, lists (comments between `Item`s and inside one changed in place, a move as its own text, a list with an empty `Item` written whole), escaping comes from the serializer, non-UTF-8 is not patched; the read-back check refuses the wrong file and a damaged plan. `test_xml_patch_corpus` holds the same promise on every `.xdb` of the addon corpus (read-only; without `AOUI_EMU_CORPUS_DIR` it is skipped with code 77): the object is changed in memory (three values, an `Item` removed, a swap), and the text a save would write has to keep the author's in every case, lose no comment and change or add one line where the serialization changed by one; every seventh plan is tried with a splice left out, and the check has to refuse them all. |
| `test_emu_stock` | The client's own interface: the registry of 179+27 addons with priorities and the form-name rule; the registry checked against what was seen in the game (`Castbar`/`Buffs`/`Minimap` are managed, `Player`/`Group` are not); a form holds the client's form's children; `strict` refuses a child the client has not got; `off` goes back to minting anything; a form with no walked tree stays UNKNOWN rather than empty; loading and unloading managed addons; **a stock form is a stand-in with the whole wall** (a method we do not model is a talking stub, never nil; the addon's OWN form does NOT get the wall; the form's apitype is honest -- FormSafe); **the class column is optional per row** (`StockInterface::fromRows` + `classOf`; `standInModelFor` constructs the mapped model type, a typo or WidgetSafe stays the guessing panel). With an installed client, covers BossPlate targeting and dragging, starting ReadyCheck from the portrait, replies, timeout, frame indicators, chat and journal replay. The member menu test covers leadership and rights, preserving the target, swapping raid members, moving to an empty group and cancelling on leadership loss. `test_emu_world_roster` checks member order, restrictions and Lua event fields without an installed client. |
| `test_emu_together` | Several addons in one world: an event crosses with its fields; alone, nobody but the sender hears it; both hear it in ONE tick whichever way round the set holds them; the payload is a copy, not the same table; a payload the client would refuse (a cycle, a function) does not cross and complains against the sender; the world is one (what one does, the other sees); a fight is played once for everybody; a peer's form exists -- and is found by the system name `UserAddon/<folder>`, not by the descriptor's name. |
| `test_emu_panel` | The emulator dock: the event field and its briefs; a journal round trip; the report tab; the dock adopts the session's settings rather than imposing its own; **a journal carries its own fixture** (or a replay runs against somebody else's world), and a replay from the dock runs in the world the journal carries whatever the dock has chosen since, while the replayed run's journal is the one replayed rather than empty (`aReplayRunsInTheWorldTheJournalCarries`); **a set driven from the session** -- one clock for all, the canvas showing one member, an empty journal for a set; **acceptance on published addons** -- ModernUI's LibGS handshake reaches the addon beside it. The Chat line carries a slash command to the addon and clears; the Window box changes the run's screen and reports `screenResized`; Qt keys map to the run's keys (Shift+Tab is BackTab, Return and the keypad's Enter are one key). |
| `test_emu_report` | The report as data: eighty repetitions of one error are one finding with a count, first-seen order and the first traceback kept; the baseline comparison names the field with both sides, respects the unstable list (and only for its own addon), reports an addon that came or went by name, and hides machine paths before comparing -- BOTH the corpus root and the `--common` root (a LuaJIT-cut fragment of the SampleCommon path once reached the committed baseline through an error MESSAGE; chunk names are now spelled in full from what the run loaded, and the root is masked to `<common>`). Two findings a run could not see before: a handler on an `EVENT_*` no doc names is reported unless the run sent that event itself (a prefix other than `EVENT_` is no finding); pictureless textures are counted by name and told apart in `==`. The `cursor` field only when the cursor is not `"default"`, and a report without it matches a baseline without it. |
| `test_pak` / `test_pak_browser` / `test_pak_resources` / `test_texture_probe` | Client `.pak` archives: reading the central directory, indexing every archive, paks as a source of stock references, recovering a texture's geometry from its pixels (against the live client: top-1 87.3 %, top-3 98.4 %). |
| `test_inflate` | The one zlib inflater (`io/zlib_inflate.h`) the pak, texture and sound-bank readers stand on: both framings whole, input and output in pieces, a stream cut short (`Truncated`), a foreign header and a broken adler32 (`Corrupt`), a cap that fits exactly and one a byte short (`TooLarge`); a zlib bomb of 64 MiB + 1 zeros in a sound bank is refused instead of growing until memory runs out. |
| `test_addon_file_watch` | The watch over the addon's files names the files that vanished -- only those removed from outside: a removal the editor made itself (inside the echo of its own write) and those of an addon no longer watched stay out of the next notice. Both used to pile up and turn up in a notice about something else. |
| `test_standard_keys` | File ▸ Save As and Exit carry the sequences the user guide promises (Ctrl+Shift+S, Ctrl+Q) on every platform, after the platform's own and without duplicates. Qt's Windows keyboard scheme binds nothing to `QKeySequence::Quit` (measured under Wine against the Windows build; the offscreen platform uses the same scheme, so ctest sees the same), while `SaveAs` has Ctrl+Shift+S there already. The test's log names what the platform gave. Redo is not topped up this way: a sequence the platform does not call Redo is not claimed by a text view, and the window would redo a widget edit while the user types a script. |
| `test_mcp` / `gui_mcp` | Everything BELOW the socket, and the socket itself. The HTTP parse is tested on what it gets wrong in the field: a frame split across packets (in the head and in the body), two frames in one, a header without a colon, a `Content-Length` spelled in words / negative / past the ceiling, chunked, a head that never ends, keep-alive by version and by header. The JSON-RPC envelope: a batch, broken JSON, `params` as an array, and above all that **the id travels with a refusal** (an answer without it cannot be matched to its question, and the client waits for ever). The catalog as an invariant: names unique, descriptions non-empty, the schema saying exactly what the fields say. The gate hides a tool from `tools/list` AND from `tools/call` -- **destructive probe**: without the gate check in `callTool` the case fails. The deferred answer: a handler keeps a `ToolReply`, lets the call return, answers later, and a second answer never reaches the wire. `gui_mcp` reaches what the suite cannot: the listener bound, the token enforced, a request served FROM THE SAME event loop (hence a client that pumps the loop instead of blocking on the socket -- `waitForReadyRead` would stop the server's thread). It also walks a debugging session over the socket the way an agent drives one: `break_add` → `run_start {debugging}` → at the stop `debug_wait` / `debug_stack` / `debug_evaluate` / `run_status` (with its `stop` field) → `debug_resume` → `debug_wait` answered by the run ending rather than by the timeout → `break_remove`. What is asked at the stop is asked from a timer: a stop is a nested event loop inside the wait for `run_start`'s answer, and that is exactly where a real agent's next request is served from. For this the gate launches with `AOUI_DEMO` beside `AOUI_MCP` and expects `debug 1` in the output. |
| `test_docks` (perspectives) / `gui_perspectives` | A layout per job: perspective names round-trip and forgive neither a space nor a case fold; the run's state picks the job (a finished run goes to Profile only when there is a profile); seeding builds ONLY the missing ones and leaves none of its scratch work on screen; **leaving a perspective photographs it** -- a panel opened by hand is there next time, and the negative control beside it shows a plain `openPerspective` losing it; a perspective stored before a panel existed leaves that panel with no dock area (the contract the window's re-home answers). On the live window with nineteen docks: all four perspectives present, the debugger toolbar coming and going with the job, zero homeless docks. |
| `test_docks` / `test_emu_panel` | Dock layout (including the floating docks that had no close button on Linux) and the emulator dock's rows: opening a table in Variables (one handle is read once, and after a resume it honestly answers with nothing), the breakpoint editor for all four kinds, the On box over `Breakpoint::armed`, and a round trip of the armed set through the settings text. Second wave: the state-transition table forbids Broken→Stopped; the condition and the skip are edited in place and reach the armed set (a non-number is zero), the tooltip lays requested beside obtained; consecutive C frames fold into one stack row; value formats (`0xff`, `"a\nb"`, `61 0a 62`); the hover answers from the frame's snapshot without touching the run, a dotted path by evaluating; the profile outlives Stop until the next run; `formatCost` in its three readings. The console: an unfinished chunk collects until the run's parser calls it whole (Esc drops it); ↑/↓ walk the history, a repeat in a row is one entry, Ctrl+R runs the newest again; a debugger command lands in both console panes, the run's lines only in the right one. Tails (`test_emu_panel`): a standing run takes no input -- `inputRuntime()` answers with nothing, and a path that forgot to ask is turned away by the run itself; a console line at a stop is asked in the selected frame rather than dropped; a logpoint is read in the run's log; the Debug the run tick follows the session's switch. |
| `test_output` / `gui_goto_panel` | The Output dock: `path:line` links out of log text (tracebacks, Windows and relative paths; a time or a resolution is never a link), the filter with context lines and hidden categories, an invalid regex filters nothing, the bounded document with its notice, the dimmed previous run, later lines following the filter; and Alt+1…9 on a live window — a panel shown → focused → hidden, nine shortcuts with no duplicates (a doubly bound key fires nowhere in Qt). |
| `test_measure` / `test_script_check` / `test_form_fix` / `test_cp1251` | The Alt measuring overlay, the Lua widget-name scanner, form repair, the Windows-1251 codec. |
| `test_narrow_number` | Narrowing an untrusted number (`base/narrow_number.h`): `saturateToInteger` saturates rather than wraps, NaN is zero, the bounds themselves survive; `addSaturating`; `saturateToFloat` saturates a finite value past float's range to the largest float of its sign, passes infinities and NaN through as they are, and equals the cast within range; the answers are available in `constexpr`. |
| `contract_fires` | The C++26 contract canary: a violation MUST fire. The oracle is a grep wrapper, because SIGABRT counts as FAIL for ctest no matter what `PASS_REGULAR_EXPRESSION` says. |
| `sanitizer_fires` | The sanitizer lane's canary (present only in a build whose `AOUI_SANITIZE` includes `undefined`): a raw `static_cast<std::int64_t>(1e300)` MUST produce a UBSan report. GCC does not include `float-cast-overflow` in `undefined`, and without it the lane was blind to exactly the UB the saturating readers at the Lua boundary exist for; `cmake/AouiOptions.cmake` adds the check itself, and the canary turns red if that addition gets lost. |
| `gui_boot` / `gui_emulate` / `cli_emulate` / `cli_emulate_json` / `cli_emulate_scenario` | Smoke tests of the binary itself: bring up the whole window with every dock and quit; run the demo addon in the emulator from the GUI and from the CLI; read a fight scenario and play it to its end. |
| `cli_lua_encoding` / `cli_bindcast` | Check encoding per VM, shared runs, journal replay, direct binds and button binds under both input policies. |
| `cli_help` / `cli_unknown_option` | The mode list prints and names `--emulate`; a flag naming no mode is refused with code 2 rather than opening the editor (`--help` used to print nothing and raise a window -- the worst answer available to a headless caller). |
| `cli_screenshot_usage` / `cli_screenshot_no_display` | `--screenshot` with no display (the test unsets `DISPLAY`, `WAYLAND_DISPLAY` and `QT_QPA_PLATFORM`) answers in words: a short command line with its usage, a full one with "no display to render on". The `QGuiApplication` used to be built before any check, and the answer to every such call was a qFatal -- an abort and a core file in the working directory. |
| `gui_edit_guard` | Editing during a run is refused: the tree shows the run's graph, and that dies at Stop -- before the guard, Ctrl+] recorded a `ReparentCommand` against it. |
| `gui_run_cursor` / `gui_run_cursor_client` | The run's cursor on a live window: `common.SetCursor('drag')` puts it on the canvas in Play, `'default'` replaces it, editing drops it and Play puts it back, Stop drops it. WHICH cursor it must be is said by the caller, not by the run: `AOUI_RUNCURSOR=system` -- no game, the closed hand; `AOUI_RUNCURSOR=client` -- the client's `Drag.cur` bitmap (the second suite; registered when `AOUI_PAK_DIR` is known, and writes itself a config with the game root). The self-test used to accept either and could not tell one from the other. |
| `gui_watch_config` / `gui_watch` | View ▸ Auto-reload on external changes is the setting: a window started with it off (`ui/watchFiles=false`, put back by a fixture before every run) shows the item unticked and watches nothing; turning it on from the Options page ticks it and watches the open addon at once; turning it off from the menu writes the setting. The tick used to be on whatever the setting said, and turning it on from Options touched neither the menu nor the watches. |
| `gui_script_save` | A refused script write loses nothing: an arrow, which has no Windows-1251 byte, is typed into the demo's cp1251 script. "Save" at the close question keeps the window open, the same answer on a switch to another script keeps the buffer where it was with its edit, and only "Discard" lets it go. The window used to close (and drop the draft), and the switch used to load the disk copy over the buffer. |
| `gui_script_bookmarks` | A script's bookmarks belong to that script: the first script of another addon, standing where the bookmarked one stood in the list, gets none, and the mark is found again when its addon comes back. Bookmarks used to be kept by list number and moved to whichever file took that place. |
| `gui_canvas_gesture` | A canvas drag cut short by a run start (Emulator ▸ Run under the held button) leaves no edit: the widget goes back where it was picked up BEFORE the run copies the document, and the release after the run stops files nothing either. An offscreen run paints no frames, so the scene is laid out by the testing helper `RenderView::layOutForTest` -- the CPU half of a frame. The widget used to stay moved behind the undo stack's back. |
| `test_emu_perf` | Profiling a run: every seam is charged to its own subject, the dear handler ranks first (and the ranking flips when the loops are swapped), a Count profile is a function of its inputs, API calls are counted exactly, the watchdog still fires under a profiler, and the report's shape follows its mode. Plus two shadow-stack invariants obtained by MEASUREMENT: a function that calls the API two thousand times keeps every one of its own ticks (LuaJIT fires the CALL hook for a C function but not the RET hook), and after five hundred tail calls the functions' self-ticks still EQUAL what the seam was charged. Second wave: inclusive covers the callees and self does not; the per-call histogram is exact in Count mode and repeats across runs; a recursion is charged once, to the outermost instance (inclusive == self); the edges name caller and callee (a C callee carries calls only) and are **merged by name** -- address order was breaking the JSON's determinism; every old JSON key stays, and the edges are capped with the function list. |
| `cli_emulate_profile` | The same across PROCESSES, plus the milestone's central promise: the run report of a profiled run equals the report of an unprofiled one, byte for byte. An instrument that changes what it measures is not one. |
| `test_emu_debug` | The debugger: an opened table hands back its entries and **does not count as touching the run** (`touchedTheRun` stays false -- unlike a watch expression, which is the control in the same case), a **console line does count**, debugger or no debugger, and a replay of the journal comes out flagged the same (the flag is the run's: `AddonRuntime::touchedTheRun`), a breakpoint stops on its line and nowhere else, a frame names its locals and its upvalues, stepping in descends into a call while stepping over does not, stepping out returns to the caller, a false condition does not stop and a BROKEN one behaves like a false one and complains exactly once, a logpoint never stops, an error stop lands on the raising line (not on the seam), and Stop from a stop unwinds the run through Lua. Plus two facts obtained by measurement: the watchdog's budget does NOT drain while stopped (LuaJIT does not re-enter its hook), and a line breakpoint in a stripped chunk is **refused out loud**. Second wave: run-to fires once and is forgotten, and an earlier stop cancels it; stepping out of an OUTER frame comes back two frames up; a breakpoint's "obtained" is the chunk its suffix bound to (announced by the loader, or seen at the hit); a number carries its value and a string its bytes, table entries tell an index from a name; an incomplete console chunk is recognised without running; a table at the console prints through `inspect` with sorted keys, and `inspect` itself is nobody the addon can see (`rawget(_G, …) == nil`). Tails: a table cut at 200 entries leaves the Lua stack where it found it (a walk cut short still holds its last key on the stack); a seam breakpoint's condition **is asked** -- in the globals, the handler has no frame yet; an API breakpoint's condition and logpoint read the locals of the calling Lua frame, an error breakpoint's condition those of the frame the error arose in; skipping the first N hits counts every one and only the later ones stop; Stop at a seam keeps its handler from starting, and Stop at an error keeps the next ones from running; a condition on a local does not break a journal's replay (a `probe` is not run by a replay). |
| `cli_emulate_debug` | An armed but unhit breakpoint leaves the run report byte for byte as it was, and two watched sessions agree across processes. |
| `cli_emulate_debug_break` | The control for the one above: a breakpoint that MUST fire stops where it was put. Without it the first gate would pass on a debugger that never stops at all. |
| `cli_emulate_debug_attached` | What the command line attaches to a breakpoint is honoured, and by the right one: a seam breakpoint stops; the same one under a false condition is a hit without a stop (the condition used to be taken and never asked); a logpoint's text that reads like a flag (`--log-point '--break-error'`) stays a text, not a second breakpoint. |
| `cli_emulate_deterministic` / `cli_emulate_replay` | The report is a function of the inputs, not of the process: two runs of one input match byte for byte, and a journal recorded by one process reproduces the same report in another. This gates OUR output (addresses, unordered-container order); it promises nothing about an arbitrary addon -- see §11. |
| `cli_emulate_replay_fixture` / `cli_emulate_replay_foreign_fixture` | A replay's world comes from the journal's header: a journal recorded with `--fixture world_raid.json` replays without the flag, the replay's journal equals the recorded one byte for byte (`cmp`) and the reports are equal; a foreign `--fixture` with `--replay` exits 2 with "different world". |

### Testing ContextSocial

The window opened by `ToggleSocial`, member menus and the Lua `social` API share the
`friends` and `ignored` lists from the world fixture. With an installed client, `emu_stock`
checks sorting, filtering, paging, whispers, best friends and replay. It also checks
that removal still targets the selected name if Lua changes the list during confirmation.

`emu_world_social` runs without a client. After a successful addition or removal,
the corresponding `EVENT_AVATAR_FRIEND_*` or `EVENT_AVATAR_IGNORE_*` event carries
`name` (WString). Only `EVENT_AVATAR_IGNORE_ADDED` also carries the entry's `id` (ObjectId).
The matching `EVENT_AVATAR_FRIEND_LIST_CHANGED` or `EVENT_AVATAR_IGNORE_LIST_CHANGED`
event follows with an empty payload.
For compatibility with older scripts and recordings, the emulator then sends
`EVENT_FRIEND_LIST_CHANGED` or `EVENT_IGNORE_LIST_CHANGED`.

Run both tests with the path to the client's `data` directory.

```bash
QT_QPA_PLATFORM=offscreen AOUI_TEST_CLIENT_ROOT=/path/to/Allods/data \
  ctest --test-dir build -R '^(emu_stock|emu_world_social)$' --output-on-failure
```

### Testing ContextGuild

In client 18.0.00.20 build 630, `ToggleGuild` opens `ContextGuild`. The implementation in
`client_guild.cpp` sorts member IDs and fills copies of `MemberPlate`. The menu and note
editor keep the same ID when rows move. `GuildWorld` checks rights and truncates text to
the fixture limits. Rank 0 belongs to the leader. Both the member's current and proposed
ranks must be below the avatar's. Lua's `guild.ChangeRank` takes the destination rank.

`WorldHost` sends `EVENT_GUILD_MESSAGE_CHANGED` and `EVENT_GUILD_DESCRIPTION_CHANGED`
with no fields. Editing a note sends `EVENT_GUILD_MEMBER_CHANGED`. A rank change sends
`EVENT_GUILD_MEMBER_RANK_CHANGED` followed by `EVENT_GUILD_MEMBER_CHANGED`. Both member
events supply the member's `id`, a WString `name`, and `playerId` when the player is visible
in the world. Description changes also send `EVENT_GUILD_INFO_CHANGED` for compatibility.
Denied or unchanged writes produce no events.

Run the command above with the filter `^(emu_stock|emu_world_social|emu_journal|emu_together)$`.
The first suite uses the installed client for input, replaying Тихомир’s promotion, scrolling
and reloading the form. The other suites cover rights, events and a world shared by two addons
without the client. Widget map mode leaves the window shortcut unregistered. The window does
not yet offer banking, storage, talents, the guild hall, invitations, expulsion or leadership
transfer.

### Testing ContextStable

Client 18.0.00.20 build 630 opens `ContextStable` with `ToggleStable` (**J**).
`client_stable.cpp` keeps the preview selection separate from `MountWorld`. Both a mount
in `stable.mounts[]` and an entry in its `skins[]` can set `imageRef`, for example
`/Interface/Icons/Mounts/KaniaHorse.(UITexture).xdb`. The preview falls back to the mount icon.
With the installed client UI, `mount.GetInfo` and `mount.GetSkinInfo` return an `image`
texture ID for entries with an `imageRef`. Widget map mode leaves this field absent.
The existing build format stores `Mount`, `MountSkin` and `Metamorph` actions.

Run `mount.Ride(mount.GetMountSkins(mount.GetExoMount())[0])` in the console.
The default horse remains active at 1499 ms. At 1500 ms the exoskeleton replaces it.
`WorldHost` commits the change when the `CastAction` completes. Zero duration is instant.
Death, another action or `avatar.StopCasting()` cancels a pending summon. `mount.Ride`
ignores mount IDs. `mount.SetSkin` raises for the current skin, another animal's skin
or an unavailable one. The metamorph keeps its own choice of appearance.

`EVENT_ACTIVE_MOUNT_CHANGED`, `EVENT_ACTIVE_MOUNT_SKIN_CHANGED` and `EVENT_STABLE_FOOD_CHANGED`
have empty payloads. Feeding also sends `EVENT_STABLE_MOUNT_CHANGED` with the mount's `id`.
Only changes to the list belong to `EVENT_STABLE_MOUNTS_CHANGED`.
Checked against the 18.0 reference and errata
at `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

Use the CTest filter `^(emu_stock|emu_world_social|emu_world_character|emu_reaction|emu_together|emu_journal)$`.
Widget map mode leaves the shortcut unregistered. The preview uses an enlarged icon.
Exoskeleton talent editing, purchasing slots, paid transformations and lifetime expiry remain outside the simulation.

### Detecting the stock UI layout

`ClientDatabase` maps each unpacked database and indexes object types, relocations and
file references. The first eight bytes identify the schema. The next four identify the
build and must match the beginning of the string table. The localized database must
match both values. Its object directory is found through `LocalizedResources`.

`ClientUiProfile` uses typed references, strings, repeated records and the constraints
on both placement axes to identify field groups. Relative positions within a group
follow the reference layout. The button variant occupies 416 bytes on builds 630,
633, 635 and CTS 44. A new container format, changed field semantics or indistinguishable
candidates can require an update to the reader. Check the log for the failed field
and for changed offsets. The runtime reports missing controls separately.

The cache stores resolved fields in `stock-interface/<fingerprint>/profile.json`.
Changes to the analysis rules require a bump to `kAlgorithm`. On load the reader
checks the fingerprint, version, checksum and field constraints. It recalculates
invalid profiles. Each unpacked database has a SHA-256 digest tied to its source
entry and fingerprint. The importer checks that digest before mapping a cached
database and extracts the entry again if the copy has changed.

The main and localized databases have separate pack lists. Each texture reference
must identify a safe binary entry in the corresponding archive. On build 635,
285 textures live outside `Interface.Mini.pak`, including 168 localized textures.
New journals also fingerprint these external entries. Replay accepts older
fingerprints with their original coverage. Changing the analysis algorithm alone
does not invalidate a journal.

Run `AOUI_TEST_CLIENT_ROOT="$GAME_ROOT" ctest --test-dir build -R '^emu_stock$' --output-on-failure`
once per installation. The synthetic layout and fallback tests also run without a client.

### Testing talents, emotes and NPC services

Set `AOUI_TEST_CLIENT_ROOT` to the client installation directory for the
`emu_stock` interaction and journal tests. Run `emu_talents`, `emu_world_items`,
`emu_world_social` and `emu_together` for the underlying world without the installed UI.
The widget map does not register `ToggleTalents` or `Interact`.

- `ContextTalents` maps each visible cell to its fixture coordinates. Larger tables
  are paged in blocks of 10 × 6 for base talents and 9 × 9 for rubies. The default
  generated ranks use sample warrior icons. Set `imageRef` on a rank or emote to supply
  a client texture. `ContextEmotions`, chat aliases and action slots use the same
  emote index. Only a change of mood emits `EVENT_UNIT_MOOD_CHANGED`.
- `NpcTalk` keeps the conversation separate from its selected service. The default
  interactor has `isMailBox` and `auctions: ["Новоград"]`. The top-level `atMailBox`
  flag still allows direct access outside a conversation. `ContextVendorTrade` and
  Lua share purchase validation and stack placement. The world commits inventory,
  stock and balance together before the first Lua callback.
- `MailBox` accepts item descriptions in `mail[].items[]` using the inventory item
  format. The old `hasItems` flag alone supplies no collectible item. Mail IDs survive
  row deletion. The API returns a zero-based requested page, while group commands
  take a one-based list of IDs. A failed transfer leaves attachments and money intact.
- `ContextAuction` shows eight rows of the ten-entry Lua page. Requests complete on
  a later tick of the shared clock. Set `auctionPropertiesFailures` to 1 to test the
  ten-second retry. Switching auction sessions invalidates pending responses.
  Listings do not reserve items, settle payments or generate delivery mail.

Checked against the Lua API and client errata
at `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### Loot and context actions in build 630

Use `world_raid.json` with `scenario_raidboss.json` for a complete example.
The optional `loot.source` names a unique mob. Its death loads the bag and starts
`loot.rolls` once. Set `open` to false for manual pickup. Without a source, the
fixture loads immediately. Each `filled` entry contains a zero-based `slot` and an
`item`. Money is in copper. Only the avatar has an inventory. Other winners generate
`EVENT_AVATAR_ITEM_TAKEN_BY_GROUPMATE` with an item `ValuedObject`.

`WorldHost` serves the native controls and Lua. Set `greedNeed`, `remainingMs`,
`looters` and parallel `choices` on each roll. Empty choices wait for a response.
The world generator rolls 1–100 for eligible players in fixture order. The first
highest roll wins. `EVENT_GREED_NEED_ROLLS.results` starts at zero. A unanimous pass
moves the same stack to the loot bag. A master timeout ends distribution without
an award. In a party the leader assigns loot. In a raid the designated loot master
has priority over the leader. A full inventory defers delivery until a later tick.

`ContextActions` orders visible slots by descending priority. Lua keeps the fixture
order and a one-based list of IDs. A generated loot action follows the configured
entries. `mission_actions/context_01` shares a binding with `Interface/Interact`.
Test the clock and Lua events in `emu_world_clock`, `emu_world_items`,
`emu_world_character` and `emu_together`. Set `AOUI_TEST_CLIENT_ROOT` to run
the installed forms, reload and replay cases in `emu_stock`.

### Player trades and stacks in build 630

`WorldHost` shares a trade across Lua VMs. Set `exchangePartner` to a unique player
name and `exchangeIncoming: true` to invite the avatar on the first step.
`inExchange: true` takes precedence and starts with an active trade. An empty name
selects the first eligible friendly player. Set `exchangeAutoAccept: false` to decline
outgoing invitations. A manual invitation is a journaled `poke` with the participant ID.
Automatic invitations replay from the fixture.

`exchangeItems` selects starting bag stacks by `slot` and `sysName`.
`exchangePartnerItems` follows `loot.filled` with slots 0 through 4.
`exchangePartnerMoney` is in copper. The run has one counteroffer, consumed on the
first successful trade. Each incoming stack keeps its ObjectId and needs a separate
slot. Slots freed by outgoing stacks count. Only the avatar has an inventory.
The partner replies on the next world step. The API does not specify a final countdown.

`ContextDragNDrop/Split` passes the quantity to the same transfer logic as
`containerLib.MoveSlotItem`. For NPC purchases, `ContextSplitstack/BuyItemsStack`
uses the checks and payment logic of `avatar.Buy`. The dialog caps orders at
10,000 units for unlimited stock.

Allods Lua API · api-errata.md · `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### Combat text and resurrection in build 630

The bundled `world_purgatory.json` and `scenario_purgatory.json` exercise the
18.0 API and client corrections.
Use `--fixture purgatory --scenario purgatory` with `--emulate`.

| Scenario step | Fields and effect |
|---|---|
| `resurrect-offer` | `source` names the healer. A positive integer `durationMs` sets the reply deadline. Only a dead avatar outside Purgatory receives an offer. |
| `spark-cost` | `amount` sets a nonnegative integer price. Repeats can cycle through an array of prices. |
| `points-announce` | Nonempty `text` becomes a WString in `EVENT_CLIENT_MESSAGE` with `sysId` set to `ENUM_POINTS_ANNOUNCE`. Optional `source` defaults to the avatar. |

Set `classMechanics.sparkCost`, `classMechanics.sparkReturnDelayMs` and the
`currencies` entry with `sysName` equal to `myrrh`. The timer starts on
`avatar.Respawn()`. The interface map and its markers disappear in `DeathRealm`.
`avatar.CallSpark()` spends the price once on success. After the spark returns,
`avatar.FinallyRespawn()` uses the top-level fixture override
`"respawnPoint":{"posX":10,"posY":20,"posZ":3}` if present (Z defaults to zero).
Otherwise it uses the nearest `VENDOR_MYRRH` on the original map, falling back
to the death coordinates. Set `zonesMap` on vendors on other maps. The direct
`resurrect` step still revives a unit immediately.

`ContextDamageVisualization` keeps five rows per avatar, active pet and selected
target for 2250 ms. `ScrollingCombatText` keeps up to 20 announcements for 1200 ms.
Both use virtual time and screen anchors because the emulator has no 3D camera.
The experience panel stays hidden until progress events are supported.
The two stock forms can be unloaded independently by addons such as ModernScrollingBattleText.

### Class mechanics in build 630

The installed client's `BaseLocall.pak` contains both `Bin/pack.bin` and
`Bin/pack.rus.bin`. The latter supplies the priest's full and empty segments
and the paladin's third proc. The importer resolves localized references in
that database's own object table and pack list. If the language database is
absent, these textures are unavailable.

`resources/emu/class_mechanics.json` supplies the class worlds. The three
`effects` entries correspond to action slots 0–2. Their signed `classDelta`
values are emulator rules chosen for testing. Server formulas are unknown.
A spell with `needsTarget` checks the current target on start and completion.
Instant spells apply the change on acceptance. A timed spell applies it once on
completion. Interrupted and rejected casts leave the resource unchanged.

`sheet.variables` takes precedence over the following defaults. The variable
event reports the actual difference after clamping. Pet command points come
from `pet.druidCommandPoints` and `pet.druidCommandPointsMax`.

| Alias | Range |
|---|---|
| `WarriorCombatAdvantage` | 0…100 |
| `LightCanon` | 0…3 |
| `PurityCanon` | 0…3 |
| `MageFireInstability` | 0…3 |
| `MageIceInstability` | 0…3 |
| `MageEnergyInstability` | 0…3 |
| `Drive` | 0…7 |
| `PriestFaith` | 0…7 |
| `PriestZeal` | 0…2 |
| `BloodPool` | 0…10 |
| `EngineerOverheating` | -200…200 |
| `MaterielEnergyType` | 0…20 |
| `StressManaType` | 0…100 |
| `DemonRage` | 0…100 |

Scenario steps use the virtual clock. Pass them as entries in `steps`.

- `variable` sets `sysName` to an absolute `amount`, including `druidCommandPoints`.
- `barrier` uses `id`, damage in `amount` and `durationMs`. Paladin IDs run from 1 to 4.
  A scout wound has a persistent ID. The display groups wounds into five time intervals
  and warns at four and two seconds. For a warrior the last field is the pool limit.
  Use zero to remove a barrier.
- For a psionicist, `contact` uses `sysName` (`PSIONIC_CONTACT_NORMAL` or `PSIONIC_CONTACT_CRUDE`),
  `target` and `durationMs`. Zero duration removes the contact.
- For `buff-add`, use `groups` to select `Proc_PanelNN_NoStack` (01–05 or A01)
  or `Proc_PanelNN_Stack` (01, 02, 03 or 05). `gainSpells` lists spell sysNames.
  More than 500 ms must remain on admission. The latest accepted instance owns the
  panel until removal or expiry. The last 500 ms fade out. Only existing parts up
  to 10 are used. A refresh with no `groups` or `gainSpells` preserves that field.

`--stock-ui map` retains the old addon registry. Use the installed client to inspect
forms and textures. Pet portraits use stock spell icons. The contact portrait
falls back to the client's default image.

### Workshop in build 630

Use `--stock-ui client --game-root "$GAME_ROOT" --fixture :/emu/world_workshop.json`
to exercise `CraftV22` and `AlchemyV2`. The emulator commands `Interface.ToggleCraft`
and `Interface.ToggleAlchemy` open one profession at a time.
The crafting window has four material slots. Each requires the item named in the
recipe. The workshop does not support joker substitutions. Alchemy supports up to five drums.

- `craft.samples` contains item templates in bag item format. Each has an ObjectId
  outside the bag. Set `craft.skill` to the skill and `craft.tool` and `alchemy.tool`
  to the tools' sysNames. Worlds without samples retain the earlier Lua resource
  handling and preset `alchemy.matches`.
- Component order in `craft.diceRecipes` determines the slots. Filling the last
  matching slot through Lua starts the game. The HUD has a separate Start button.
  The run's seeded generator rolls dice in slot order. Equal faces matching a
  `results` entry award that product, with `bonusQuantity` added once if rerolls remain.
  Other rolls yield `defaultItem`. The emulator tracks inspiration spending.
  The reference does not specify how it affects rolls.
- `alchemy.recipeDetails` maps entries in `alchemy.recipes` to ordered `components`
  and a `result`. Each drum reads the reagent's `craft.components` cyclically at
  `position + correction + line`. Rows −1, 0 and 1 prefer exact order over a
  permutation. The emulator awards `defaultResultCount + perComponentBonus × component count`.
  Exact order adds `perfectBonus` and the floor of `unusedRollsBonus × remaining turns`.
- Collection rechecks the selected stacks, ownership and capacity after consumption.
  Failure preserves the game. Both the bag and profession are committed before
  `EVENT_INVENTORY_CHANGED`. Protected actions are available through the HUD.

Allods Lua API · api-errata.md · `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### Yar checkpoints and scoreboard in build 630

To exercise `BattleGrounds` and `MatchMakingScoreBoard`, set `GAME_ROOT` to the
installed client folder. From the project root, run an addon in `./MyAddon` with

```sh
build/aas --emulate ./MyAddon --game-root "$GAME_ROOT" --stock-ui client \
  --fixture :/emu/world_yar.json --scenario :/emu/scenario_yar.json --ticks 1820
```

In `resources/emu/world_yar.json`, `queues.currentBattle` references
`queues.events[].sysName`. The fixture stores members and team achievements
in `queues.battle`, and checkpoints and the avatar mark in `battle`.
Setting `queues.battle.waitForScenario` delays the battle clock until a script
with PvP actions starts. Other worlds start their clocks at launch by default.
A member's `unit` resolves to an ObjectId by unique roster name or the `avatar`
alias. Member and team achievements accept optional `sysName` and `description`
fields. Legacy entries match by `name`. The team score sums each `value` times
its `finalWeight`. The `showInTable` flag controls column visibility independently
of the weight.

| Action | Fields and effect |
|---|---|
| `checkpoint` | Supply `sysName`, the full `ENUM_RecapturablePlayerSpawnPlaceState_…` name in `state`, and a team mark in `owner`. Optional fields include `captureDurationMs`, remaining `capturedTimeMs`, `attackersCount`, `defendersCount` and `gain`. `AssaultFrozen` preserves remaining time until the assault resumes. |
| `battle-score` | Set either `team` (mark) or `member` (name), plus `achievement` and an absolute `amount`. Repeated steps can cycle through an array of amounts. |
| `battle-finish` | Record the actual duration and optional `winnerMark`. With no winner the scoreboard shows a draw. The script determines when the battle ends. |

The `emu_together` suite compares events for two addons at 137 ms and 60,000 ms
steps. `emu_stock` checks gestures, journal replay, form reloads and timer boundaries.
The panel displays up to 18 points, counting a linked pair once. Server matchmaking,
rewards, football, rated arenas and Dominion are outside this scenario.

### Group finder and calendar in build 630

Test `LFG` and `EventCalendar` with the installed client as the Stock UI source.
The `emu_stock` cases `clientLfgAndReplay` and `clientCalendarAndReplay` replay
their input journals. `clientActivitiesScrollRebindAndReload` checks scrolling,
rebinding, unloading the forms and loading them again in the same world.

The `LFG` form and Lua call the same `WorldHost` methods. Give each entry in
`queues.destinations` a unique, nonempty `sysName`. Search checks `lfgAvailable`
and `available`. Departure checks `lfgAvailable` and `departAvailable`.
Set the initial search and roles with `queues.currentDestination` and `queues.roles`.
For example, an empty `builds` array under `queues.roleAvailability.ENUM_LFGRole_Healer`
disables the healer role. Omitting the role entry allows any build.

A change of search destination sends `EVENT_LFG_DESTINATION_CHANGED`, followed by
`EVENT_LFG_JOIN` with `destination` and a one-based `roles` list.
A call to `lfgLib.Leave()` from a handler waits for the other addons to receive
the notification. Ending a search sends `EVENT_LFG_LEAVE`. An invalid request
sends `EVENT_LFG_ACTION_FAIL`. The emulator still sends `EVENT_LFG_STATE_CHANGED`.
Departing records the destination and ends the search. Party matching, voting,
instance transfer and reward delivery require a server.

To test an addon's vote handler, use `EventBus::postWithResponse` to inject
`EVENT_LFG_VOTE` with an empty response table. The first valid call to
`lfgLib.VoteYes` or `lfgLib.VoteNo` during delivery records `accepted` and an
optional copy of `roles` in this test-only table. The emulator does not start
a server vote. Replying leaves the current search roles intact.

The PvP tab reads `queues.events` with `pve: false` independently of the Lua
subscription. It leaves `matchMaking.ListenEvents(true)` under addon control.
List initial queues by `sysName` in `queues.joined`. With `leaderOnly` set, only
the leader may leave the queue. Leaving the selected queue sends
`EVENT_MATCH_MAKING_EVENT_QUEUE_REMOVED` with `eventId`, followed by
`EVENT_MATCH_MAKING_AVATAR_QUEUE_CHANGED`. For compatibility with existing
emulator scenarios, `matchMaking.GetEvents()` and `matchMaking.GetMembersRoles()`
keep their zero-based indexing.

The calendar reads `rules.events`, skips `hidden` entries and takes `active`
from the world regardless of the displayed date. The clock starts at `epochMs`
in UTC. In `intervals`, January is month 0 and Monday is day 1. Positive
`durationMs` runs forward from `start`, or backward from `finish` for
`monthly_reverse`. The timeline merges overlapping intervals and clips them
at day boundaries. Above 31 intervals it marks occupied hours. In month view
each mark means the event occupies part or all of that day. For `cyclic` the
API provides only the first interval and leaves the repetition period unspecified.

Allods Lua API · api-errata.md · `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### 9.1 Lua API coverage, and how to check it again

The resource checks in 0.50.2 follow the client errata.
`SetBackgroundColor` checks the prototype chain for a declared reference so
offline game paths still work. Both addon and state texture groups raise on
unknown keys. A declared item still returns a `TextureId` without image data.

The emulator measures itself. The counter tells **three** states apart
(`api_coverage.h`), and the third exists precisely so that registering shared
no-ops does not read as progress: a two-state counter is gamed by installing
`answerNothing` under every documented name. A state is recognised by the
`lua_CFunction` address -- which is why the bindings are templates: a table of
`{name, offsetof}` run through one shared reader would give every binding the
SAME address.

```sh
python3 scripts/build-api-conformance.py --offline
export AOUI_TEST_SAMPLE_COMMON=/path/to/SampleCommon
python3 scripts/run-api-conformance.py --json > conformance.json
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage            # the table
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --shapes   # "real" != "correct"
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --missing  # what is still on the wall
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --floor > tests/emu_coverage_floor.inc
```

Build the test executables for the full report. The runner looks for them next
to the editor. For a different build tree, pass `--editor build-rel/aas`.
Point it at SampleCommon from the client 18.0 examples. Without that directory
the external checks are marked `external-required`. To inspect one card, run

```sh
python3 scripts/run-api-conformance.py --card containerLib.MoveItem --json
```

With all dependencies available, the 0.48.0 report covers 1,573 Lua scenarios
and 114 QtTest checks. Compare `revision`, `errata` and `registrySha256` across
runs. Inspect the statuses in `totals` as well. A zero exit code allows open
questions and skipped external checks.

The floor is a **table per library**, not one number: a global floor would let
`avatar` fall while `guild` rose and still report green.

The registry in `resources/emu/api_conformance.json` maps each reference card
to its checks. The [coverage guide](API_COVERAGE.en.md) explains the statuses,
client probes and how to add a scenario. Event delivery and world actions are
reported separately. Use `--card` with a symbol or a path such as
`functions/GroupIsLeader.md` to investigate one card.

`scripts/build-emu-api-shapes.py` extracts return fields from `api.json` for
`--shapes` and stores them in `resources/emu/api_shapes.txt`. The generator also
recognizes unindented fields in record descriptions. A developer-only section
ends the list of required fields. The default fixture supplies the experience
caps and bonuses. When a class has no localized name, `unit.GetClass` still
returns `greatName` and `raceClassName` as empty `WString` values.

[`API_COVERAGE.en.md`](API_COVERAGE.en.md) is generated by the same measurement
and is **never typed by hand** -- otherwise it drifts from the code exactly when
it starts to matter:

```sh
SHAPES=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --shapes \
  | tail -1 | sed -E 's/^-- ([0-9]+) of ([0-9]+).*/\1\/\2/')
CONSTANT=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --constant \
  | sed -n 's/^-- \([0-9]*\) of \([0-9]*\) functions.*/\1\/\2/p')
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --json \
  | scripts/build-api-coverage-doc.py - --shapes "$SHAPES" --constant "$CONSTANT"
```

Without `--constant` the script writes the constant probe's line as `0/0` -- not a
measurement, a missing input (which is what the first run of v0.31.0 did).

**Three generators from the embedded cards -- modes of the binary, not scripts.** Each
writes its file whole or not at all (the shared `writeGenerated` tail in `cli/common.cpp`,
`QSaveFile`), and to stdout when given no path. After updating `api.json`
(`build-api-db.py`), regenerate the first two:

```sh
QT_QPA_PLATFORM=offscreen ./build/aas --api-names resources/emu/api_names.txt  # the emulator's wall
QT_QPA_PLATFORM=offscreen ./build/aas --api-stubs resources/apidocs/allods_api.lua --report
QT_QPA_PLATFORM=offscreen ./build/aas --lint-std <out.lua>   # luacheck std for the addons' gate
```

`test_lint_std` keeps `api_names.txt` fresh (a stale list fails with this very command),
`test_apigen` keeps `allods_api.lua`. Names the generator does not find in the cards live in
the hand-written `resources/emu/api_names_extra.txt`, a line with its reason. That is how
`WidgetSafe:RotateWithChildren` reached the wall: the card exists, but its heading is
misspelled "RotateWithChildrenChildren( self, angle )" with no owner, while the same card's
«семантика» line and example spell the method. Run `--api-stubs <out.lua> --report` for
current counts. The allods-lua-guidelines project keeps the luacheck standard
in `luacheck/allods_runtime.lua`. The C++ generators replaced the Python scripts
`build-emu-api-names.py` and `build-api-stubs.py`
(`emu/api_names_gen`, `io/luacats_stubs`, `emu/lint_std`).

**Headless hooks** (in `app/startup_hooks.cpp`) for scripted runs/screenshots:
`AOUI_SELFTEST` (clean-exit smoke + stderr echo of the log), `AOUI_OPEN=<file>`,
`AOUI_DEMO` / `AOUI_TEXDEMO` / `AOUI_AIDDEMO` (built-in scenes), `AOUI_SHOT=<png>` (grab),
`AOUI_OFFSCREEN_SHOT=<png>` (offscreen render), and the aid toggles `AOUI_XRAY` /
`AOUI_BUTTONSTATE=<state>` / `AOUI_RES=<WxH>` / `AOUI_RHI=<backend>`, `AOUI_NAVIGATOR=1`
(show the navigator for a frame WITHOUT recording the choice in the settings — otherwise the
frame would switch it on for every frame shot after it) and `AOUI_DOCSTATS=1` +
`AOUI_SHOT_WINDOW=dialog` (photograph a separate top-level window: `window.grab()` paints
ONLY the main window's tree). The window's own self-tests are `AOUI_GOTOPANEL=1`,
`AOUI_PERSPECTIVES=1`, `AOUI_PINS=1` (pinned values: two of them stand beside their lines
inside the viewport, dim together and go together) and `AOUI_MULTISELECT=1` (one edit onto a
whole multi-selection as one undo step — with a negative control: with the extras dropped the
same edit reaches only the primary) and
`AOUI_RUNCURSOR=client|system` (the run's cursor, in Play only and exactly the one named --
see `gui_run_cursor`); each exits 1 when its invariant does not hold, and
writes its own `… — ok` line to the log. The stress hooks `AOUI_EDITSTRESS` and
`AOUI_INSERTPROTO` now behave the same way: their failure used to be written to the log but
never reached the exit code. For emulator frames, next to `AOUI_EMULATE=N` there is
`AOUI_EMUSCENARIO=<fight.json>`: the fight plays over the run from the first frame, as if by
the dock's "Play" button, and the log says "fight … plays over the run". The hook reads and
parses the file itself BEFORE it reaches the dock: choosing a fight in the dock answers a
bad file with a message box, and in a headless run nobody is there to close it (a bad file
is a line with the reason and exit code 1).

**The graphics context.** Loading, editing and saving need no GPU. **Rendering does.** On
this class of headless machine there is *no* GPU/display context for Qt: the OpenGL RHI can't
create a context under the `offscreen`/`minimal` QPA platforms, and although a software Vulkan
ICD (lavapipe) works at the raw level, `QVulkanInstance::create()` fails under those QPA
platforms (they provide no `QPlatformVulkanInstance`). So **render screenshots and the
offscreen test require a display** — run them under `xvfb-run` with software GL:

```sh
xvfb-run -a -s "-screen 0 1440x900x24" \
  env QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 AOUI_RHI=gl \
  AOUI_OPEN="<AddonDesc.(UIAddon).xdb>" AOUI_SHOT=out.png ./build/aas
```

The offscreen renderer is backend-agnostic and *would* run truly headless on a host whose QPA
provides a Vulkan instance integration (or with a real GPU/DRM device).

### Comparing behavior with client 18.0

[AOUICompatibilityProbe](../scripts/compatibility-probe/README.md) records
the return count, types, event order and handler state in the client log
and in `--emulate` output. Check the [open questions](API_COVERAGE.en.md)
and use the same world conditions in both runs.

- NPC purchases check stock, funds and space in the bag. The first event
  handler already sees the new balance, stock and purchased items.
- Set `equipment[].owner` to the wearer's name and call `avatar.StartInspect`.
  See `inspectedEquipmentUsesWearerBuffs` in the
  [inventory tests](../tests/test_emu_world_items.cpp). The world tracks
  only the avatar's ritual preset. For other players
  `unit.GetRitualActivePreset` returns 0.
- The first four entries in `paladinBarriers` supply damage and the time
  to resolution in milliseconds. For `guild.GetTexture` to return a crest,
  the guild must exist and have a `texture` field. See the
  [queue fixture](../resources/emu/world_queue.json).

---

### Shared forms and server timing in 0.48.0

`AddonSet` owns the peer registry. Only handles cross VM boundaries. A widget's
owner resolves children and visibility. Changes are posted to observers on a
shared step, after checking lifetime and subscription count. Test these invariants
in `emu_together`. Keep the [external compatibility run](../tests/sbulatnikov/README.md)
separate from offline CTest.

`WorldHost::advanceCombat` orders raid changes, item use and vote deadlines by
virtual time. Remove a due operation before calling Lua and recheck identity,
placement and rights at execution time. Run `emu_combat`, `emu_world_social`,
`emu_world_items`, `emu_stock`, `cli_frame_test` and `cli_addon_workflow` after
changes. The fixtures model delays explicitly. Their values are test inputs.

## 10. C++ Core Guidelines posture

**The norm lives in [`docs/conventions.md`](conventions.md); deviations are numbered
entries in [`docs/guideline-exceptions.md`](guideline-exceptions.md).** This section is
the overview.

Compliance is gated, not declared:

| Gate | By | State |
|---|---|---|
| Warnings | `aoui_warnings` (`-Wall -Wextra -Werror` + strict conversions) | zero, binary |
| clang-tidy | `tools/run_tidy.sh` (`.clang-tidy`, `WarningsAsErrors: '*'`); the cross band — `tools/run_tidy.sh build-win --built-only` | binary, zero diagnostics on both bands |
| Spelling rules | `tools/check_conventions.sh` (the `conventions` ctest suite): no `lua_tointeger` and no raw cast of a Lua number, no `QPair`, a registry reference on every NOLINT, a `namesCoverEnum` guard on a name table beside its enum, the layer table and includes written from `src/`, a library layer's source named in `CMakeLists.txt` exactly once, a header with `tr()` named for `lupdate`, a function body of at most 150 lines (the debt lists only shrink) | binary; its blind spots are named in the script's header |
| Sanitizers | `-DAOUI_SANITIZE=address,undefined` in a tree of its own (`float-cast-overflow`, which GCC leaves out of `undefined`, is added) | before a release, on the emulator suites |
| Formatting | `.clang-format`, **only** via `git-clang-format` on changed lines | — |
| C++26 contracts | `src/base/contracts.h`, the `contract_fires` ctest canary | dev=enforce, Release=ignore |
| XDB byte fidelity | `test_serialization` (write→read→write) | sacred |

Substance: RAII ownership (`std::unique_ptr` + Qt parent-ownership; a naked `new` only
under a parent, registry #3); `Ref<T>` is a documented non-owning pointer; named casts
only, every `reinterpret_cast`/`const_cast` justified in a comment; `[[nodiscard]]` on
pure and fallible functions, a deliberate discard spelled `static_cast<void>` with a
reason; `enum class` instead of bool both in parameters and in template arguments;
T.10 concepts with negative `static_assert`s; narrowing at the Lua boundary only through
`indexArgument`/`intArgument`/`intFromStack`, and `double` → `float` (effect numbers,
`SetTextScale`, `Rotate`) through `base::saturateToFloat`; untrusted input (game files, Lua) answers
with values, never with a contract violation or an exception.

The ES.42 bounds profile is paid down by a ladder of forms (remove the index → `.at()`
where an exception is legal → encapsulate with `AOUI_PRE` → a targeted NOLINT carrying
its proof); the ladder and its three prohibitions are in `conventions.md`.

Boundaries recorded as registry entries: the render→app `const_cast` (#5), `AOUI_XDB` as
the one function-like macro (#4, see §4.3), public fields of serialized aggregates (#8),
reflective TUs outside the tidy gate (#9), `dynamic_cast` at the Lua boundary (#11), and
a proven index in GUI code and at the Lua boundary (#13).

---

### 9.2 Run fidelity: the corpus triage

Fifteen distinct corpus errors became ten, and every remaining one carries a class and a
decision, so the next triage does not start from zero:

| Error | Class | Decision |
|-------|-------|----------|
| ArcHUD `script not found` ×1, ClassAddonPro ×2 | addon packaging | scripts absent from the archives; recorded in the baseline |
| InspectWidgets `WidgetFactory.lua:97: Assertion failed` | the CLIENT script's own assert | the path is spelled `<common>/…` now; the assert itself is the client factory's business |
| ArcHUD `entries nil`, HelpAura `spellState nil` | `--exercise` artefact | the exerciser presses a button the client keeps hidden (HelpAura's until an aura is found; zero errors without `--exercise`); reachability is deliberately NOT modelled -- it would gut the exerciser |
| PetsSearch2 `items nil` ×13 | the auction subsystem | deliberate emptiness; `auction.Search` is on the known-gaps list |
| TargetMountHP `wtHungry nil` | the classless stock map | waits for classes from a walker-addon walk |
| Universe "5th group" (raid) | the addon's own limit | `for i = 1, 4` in the addon itself; reproduces in the game |
| ShipControlZ `no child named '2:14:1'` | needs a decompiler | the name is a side:slot/type:index triple; "14" exists neither in the fixture nor among 40+ authored names |
| DepositeBoxList `ItemFilter` | needs a decompiler | proved by probes: ItemFilter is alive BEFORE its own script; the script takes it apart into a desc (~20 ItemText clones) and asks for the name again; in the client something still bears it afterwards |
| PetsSearch2 `no child named 'Name'` ×17 | needs a decompiler | the walk reaches an element wrapper now; the `.luac.x64` is stripped and the archive holds no MyPetsCount templates |

Eliminated outright: StatManager (broken XDB -- now `xml_repair.h`), Healer's
"widget is destroyed" ×18/×94 (dead handles: the methods vanish, so the
published guard `if widget.IsVisible` finally fires; retirement also covers a
widget that died before its event was delivered) and Healer's
`GetElementCount` ×4 (the client's element parent chain).

### 9.3 Checked and left as is

Tails that turned out, on inspection, not to be defects or to have no data -- recorded so
nobody reopens them:

- **LOW_ABS and frames on the canvas.** In edit mode the canvas lays out with `PixelScale` 1
  (the scale comes only from the run's screen), and editing the run's graph is refused. So
  the frames, handles and dragging of a LOW_ABS widget cannot drift from what is drawn.
- **`HighPos` on LOW_ABS.** The `WidgetPlacementLua` card: "При WIDGET_ALIGN_LOW /
  WIDGET_ALIGN_LOW_ABS / WIDGET_ALIGN_CENTER — highPosX / highPosY" are not valid, the
  setters ignore them. `calcAxis` does not read it either.
- **Icons without a picture.** 31 places in `src/emu/host_*.cpp` answer a `TextureId` with a
  name but no picture (`pushTextureId(nullptr, …)`): astral stars, battle points, item and
  creature marks, map markers, orders, quests, crafting, catalogues, ships, the guild, rest,
  NPCs. The client's data has no "entity → icon" link (it lives in the unopened `pack.bin`),
  and the fixture has no `imageRef` for these entities. The report counts them in
  `texturesWithoutPicture`.
- **A fight in a "Together" run.** A set's fight belongs to the SET (one director over the
  shared world), and a member runtime has none of its own. The dock's "Play" button asked the
  member -- and silently played nothing; now the fight goes through
  `EmulatorSession::playScenario`, and `AddonRuntime::playScenario` /
  `AddonSet::playScenario` answer `bool`.

## 11. Gotchas

- The IDE will show **clangd errors everywhere** — clang doesn't accept `-freflection`.
  Trust the GCC build / `ctest`.
- `resolveCaseInsensitive` fixes the case of **every path component** (walks from the
  deepest existing ancestor, matching one component at a time).
- Texture descriptors are saved (the C# original was reference-only there), but a layer with
  no `.bin` on disk renders as its solid colour. The exception is a layer of **the game's own**
  with neither texture nor `Color`: that is a runtime slot a script paints through
  `SetBackgroundColor`, and drawing it white (as the engine would before the script gets
  there) would flood 176 widgets of the corpus.
- **A game resource's reference is written back verbatim.** `SaveCtx::emitRef` receives the
  href the reference was read with and returns it unchanged for "/..." — a decision made on the
  string, before anything about the target matters. That leaves an `isIngame` object free to
  say where it lives on THIS machine (`directory`/`file` is the real path, which is where the
  renderer reads its `.bin` from) while a save still reproduces the game's own name. Guarded by
  `test_serialization` (`ingameHrefRoundTrip`), plus the opt-in
  `realAddonSurvivesLoadAndSave` on a real addon.
- **A container's element is a real `Children` entry.** Only a child is laid out, drawn and
  picked, so `pushElement` attaches the widget to the container and a separate vector in the
  registry only says *which* of the children are elements and *in what order*. BUT an
  element's `GetParent` chain is the CLIENT'S: element → slot → area → container, two
  wrappers deep (Healer climbs `getParent` four times from a row's button to the container,
  and works in the game). The wrappers are real adopted panels linked ONLY through registry
  records (`linkParent`): not in `Children`, so not laid out, not drawn, not found by child
  search; child search looks THROUGH them (`wrappedElements`), and a released element's slot
  answers for nothing. See `elementParentChain` in `widget_binding.h`. The flip side:
  every way a widget can leave the tree (`AddChild`, `destroy`) has to strike it off that list,
  or `At(i)` hands back somebody else's widget, or a dead one. Both strikes live in the
  registry itself, because only it sees those events.
- **List order is not draw order.** `effectiveChildren` stable-sorts by `Priority` and mixes in
  `border`/`scrollBar`; `At(i)` must read the registry's list and **never** `childrenOf()`. The
  mistake survives every simple check and only shows where priorities disagree with insertion
  order (case `theListOrderIsNotThePriorityOrder`).
- **Arranging elements does not mutate the model.** It is computed in `layoutNode` from the
  `RunHooks::containerState` hook (`LayoutOptions::run`), which is what keeps the editor
  without a run behaving exactly like the C# original, which never read `widgetsArrangement`
  at all. Stamping the computed positions into `Placement` is not an option: an addon writes
  an element's size there AFTER the push and expects to find its size still there.
- **The run hooks are one value, and not for looks.** Every `render::RunHooks` hook borrows
  the run that made it. While they were six separate `LayoutOptions` fields with six
  `RenderView` setters, `resetCanvas` once forgot one -- the front layer's texture -- the
  hook outlived its run, and the next repaint read a freed runtime. Now the set is
  installed and dropped whole (`setRunHooks(run.canvasHooks())` / `setRunHooks({})`), and a
  new hook (which is how `textScale` and `turn`, formerly `rotation`, arrived) is a field of
  that struct, not a seventh setter. The pixel scale was deliberately NOT added to the set:
  it borrows nothing from the run, it is a property of the screen, and it travels with that
  screen's virtual size (`RenderView::RunScreen`).
- **`WIDGET_ALIGN_LOW_ABS` after a mid-run resize** stands where the client would put it:
  such an axis's `Pos` and `Size` are real pixels, the layout divides them by
  `PixelScale::pixelsPerUnit` (§7), and after `resizeScreen` (the dock's Window box,
  `--screen`, `run_resize`) the widget stays at the same pixels, which is to say at other
  virtual units. **A divergence from an addon, recorded on purpose:** ModernUI's
  `LibDnD.lua` reads a LOW_ABS widget's `sizeX` as virtual units; the emulator follows the
  card, not the library.
- **A field the model does not declare disappears on save, silently** — the reader walks the
  struct's members and the writer emits only those. It happens only to a file whose object
  changed: an untouched file is not rewritten at all. Before "fixing" such a loss, check the docs
  and the C# original for whether the field belongs to that type at all: real addons carry
  hand-written fields from another widget entirely (`pickObjectsOnly` on a panel,
  `ReactionRightClick` outside a button variant), and dropping those is correct.
  `realAddonSurvivesLoadAndSave` prints the list.
- **A Lua error must not be attributed to a chunk that did not raise it**: a message from the
  client's shared scripts carries THEIR `file:line`, and taking that line for the addon's chunk
  points at the wrong file. `splitLocation` claims a line only when the location names the
  chunk being run (by suffix — LuaJIT truncates long paths); otherwise there is no line and the
  stack says where it happened.

> The English developer guide lags the Russian one (§§ on the LSP stack and the emulator's own
> layer map are only there); the Russian file is the primary.
- **An addon's run repeats across processes only under TWO levers at once.** There are two
  iteration orders and each has its own source of randomness: `pairs()` over string keys
  wanders because LuaJIT seeds the string hash from the OS per process (`lj_str_init`), and
  `pairs()` over object keys wanders because userdata is hashed by pointer -- and widgets
  reach Lua as userdata. The first is removed by building with `-DAOUI_DETERMINISTIC_LUA=ON`,
  the second by running under `setarch -R`. **Neither alone is enough**: with either one, a
  sample of eight ModernUI runs still gives 34/35/36 (only `dndRegistrations` moves;
  everything else is byte-stable at all times). With both: 34 eight times out of eight, and
  a byte-identical corpus, plain and with a fight.
  **Two methodological mistakes cost this milestone more than the finding did.** First, the
  control used THREE runs per cell -- all three matched and it looked like proof, until
  eight said otherwise. **Three matching runs do not prove determinism.** Second, I checked
  that the flag was in the generated makefile and treated that as checking it had taken
  effect. Check the instrument, not the intent:
  `build/luajit/src/luajit -e 'print(jit.security("prng"))'` answers 0 or 1 in one command.
  What is ours to gate is gated separately: `cli_emulate_deterministic` and
  `cli_emulate_replay` demand that OUR report be a function of its inputs.
- **The profiler falls into the same class -- measured, not assumed.** On a deterministic
  build under `setarch -R` the corpus report (32 addons) is byte-identical with and without a
  profile, except for ONE field: ModernUI's `dndRegistrations` reads 38 unprofiled, **34**
  under `--profile count`, **36** with `--profile-functions` and **38** again under
  `--profile time`. Same cause as above: `pairs()` over userdata keys follows addresses, and
  the profiler's own allocations move them -- the more it allocates, the bigger the shift
  (Time mode allocates almost nothing and moves nothing). The lesson for gates: a profiled run
  may only be compared with an unprofiled one on what follows from the inputs, which is what
  `cli_emulate_profile` does on the demo addon. The profiles themselves are reproducible: two
  processes over the whole corpus produce a byte-identical report AND profile.
- **While the debugger has the run stopped, THE CANVAS LETS GO of its graph -- and that is
  not cosmetic.** A stop lands in the middle of a Lua call, and the call a run most often
  stands in is the one that builds the graph: half a window, a container still being given
  its children. Drawing that is pointless, and by measurement it is a segfault: the trace
  from the core ran into `layoutNode` → the front-texture hook, on a widget the run had not
  finished. So on the way into `State::Broken` `MainWindow` does `m_render->setRoot(nullptr)`
  and puts the graph back on the way out of the stop. The run itself is not touched.
  **Found by shooting the documentation, not by a test** -- the headless shot of the debugger
  tab crashed every time and never once under gdb (different timing). The lesson: when a
  crash does not show under a debugger, read the core rather than change the conditions.
- **The debug hook of the shot photographs a LIVE stop.** That cost one fork in `app/startup_hooks.cpp`:
  by default the `AOUI_EMULATE` frames are turned BEFORE the event loop is entered (which is
  exactly what makes `gui_emulate`'s frame count deterministic), but when `AOUI_SHOT` and
  `AOUI_EMUDEBUG` stand side by side they move into `QTimer::singleShot(0, …)` -- that is,
  inside the loop. The shot's timer is then already armed when the first stop spins its
  NESTED loop, and the hook holds the first stop for 4 s (`kHoldFirstStopMs`) -- with room to
  spare over the shot's 2500 ms delay. Every other stop the hook answers at once: without
  that the process would never end, because `QApplication::quit()` does not leave a nested
  loop. `return 1` cannot be said in the deferred branch, so the refusal is
  `QCoreApplication::exit(1)`.
  **The canvas is blank in the shot, and that is the truth about a stop, not a flaw in the
  picture** -- see the item above. The shot's breakpoint does not get into the stored set:
  `saveBreakpoints()` refuses to write while `AOUI_EMUDEBUG` is set (the same bargain the
  guides have with `AOUI_GUIDES`).
- **The addon's Lua has one door, and the refusal is asked at it.** Every seam enters Lua
  through `callWithHandler` (`lua_vm.cpp`), which asks `Debugger::entryRefusal()` before it
  calls anything: a run that was told to stop, and a run standing at a stop, do **not start**
  a new handler -- the seam gets a `ScriptError` naming the reason. The count hook that
  honours `pending()` fires once in ten thousand instructions, and a short handler never
  lived to see it: Stop at a seam or at an error let the next handler run to its end. And a
  handler started on a standing run would have landed on top of the stopped frames.
- **GUI input takes `EmulatorSession::inputRuntime()`, not `runtime()`.** The first answers
  `nullptr` at a stop; the second is for looking only. Every caller that acted through
  `runtime()` used to have to remember `busy()` itself, and most did not: the canvas in Play
  kept sending clicks and keys, the dock's buttons kept sending events. The dock has the same
  pair -- `inputWorld()` beside `worldHost()`. The door in the item above is the guard for a
  path of input that forgot to ask.
- **A debugger's expression is journalled under the `Probe` verb, and a replay does NOT run
  it.** A condition, a watch, a logpoint's braces and a console line at a stop read the
  locals of a stopped frame. Written down as `Eval`, they were run by a replay as a console
  line -- where no such local exists: the line raised, or, when it happened to compile
  against the globals, printed what the recorded run never had. `Probe` says the run was
  looked into and nothing more; a replay under the same breakpoints asks the expressions
  again by itself. `Eval` is left to a console line in a run that is going.
- **A control aims where the check is the ONLY guard.** Removing the CUR colour-rows length
  check was caught only by a 32-bit cursor without a mask: for paletted cursors the mask
  check downstream covers it, and a control built on them would have stayed green.
- **A negative control that did not compile tests the OLD binary.** The control's edit
  fails on `-Werror` (unused-function), the build never reaches the link, and ctest dutifully
  runs the previous binaries and reports green. The build's exit code first, the control's
  results second.
- **A run works on a CLONE of the graph.** `run.layout().rectOf(aDocumentWidget)` is
  `nullopt`: the run's layout holds copies; take widgets to ask it about from
  `sandboxForm()`.
- **`grep --include=*.lua` over SampleCommon's cp1251 files silently misses** -- that is how
  `AddonBase.lua:144` (`Global("ADDON_NAME", common.GetAddonSysName())`) was missed, the very
  line that decides which name `ADDON_NAME` speaks (§8). Search the client's scripts with
  `grep -rna`.
- **`kMethods` in `widget_binding.cpp` is a fixed-size `std::array`**: a new widget method is
  also an N+1 in its type.
