#!/usr/bin/env bash
# Re-shoot the user-guide screenshots at 4K with the Russian UI.
# Usage: scripts/shoot-docs.sh <aas-binary> [outdir]
# Needs Xvfb + software GL. Resets the saved dock layout before EVERY shot
# (each run's closeEvent re-saves whatever tab was raised).
#
# The shots run on a COPY of the user's settings, in an XDG_CONFIG_HOME of
# their own: reset_layout rewrites the file before every shot, and doing that to
# the live Hersir/AllodsAddonStudio.conf would overwrite the user's dock layout,
# breakpoints and language with it. The copy keeps what the frames need from
# the original (the game root and packs folder game-paks.png shows).
set -euo pipefail

BIN=${1:?usage: shoot-docs.sh <binary> [outdir]}
OUT=${2:-docs/images}
UM="../UniverseMeter-reference/AddonDesc.(UIAddon).xdb"
MUI="../ModernUI/src/ModernUI/AddonDesc.(UIAddon).xdb"
USER_PROFILE="${XDG_CONFIG_HOME:-${HOME}/.config}/Hersir"
SHOT_TMP=$(mktemp -d)
trap 'rm -rf "$SHOT_TMP"' EXIT
SHOT_CONFIG="$SHOT_TMP/config"
mkdir -p "$SHOT_CONFIG/Hersir"
# The whole folder: the settings file and the per-app data beside it (a user
# theme lives in Hersir/AllodsAddonStudio/themes).
if [[ -d "$USER_PROFILE" ]]; then
    cp -r "$USER_PROFILE/." "$SHOT_CONFIG/Hersir/"
fi
CONF="$SHOT_CONFIG/Hersir/AllodsAddonStudio.conf"
# game-paks.png needs a real client. A packs folder the copy names but that is
# gone (the client moved once: data/Packs -> current/data/Packs) is replaced
# in the COPY by the client that is there; the user's own setting is theirs.
CLIENT_PACKS=${AOUI_PAK_DIR:-../../AllodsClient/current/data/Packs}
python3 - "$CONF" "$CLIENT_PACKS" <<'PYEOF'
import configparser, os, sys
c = configparser.RawConfigParser(); c.optionxform = str; c.read(sys.argv[1])
named = c.get("resources", "packsDir", fallback="")
if (not named or not os.path.isdir(named)) and os.path.isdir(sys.argv[2]):
    if not c.has_section("resources"):
        c.add_section("resources")
    c.set("resources", "packsDir", sys.argv[2])
    with open(sys.argv[1], "w") as f:
        c.write(f)
PYEOF

reset_layout() {
    python3 - "$CONF" <<'PYEOF'
import configparser, sys
c = configparser.RawConfigParser()
c.optionxform = str
c.read(sys.argv[1])
for sec in list(c.sections()):
    for k in list(c[sec]):
        # "breakpoints" too: a debugger shot arms one through AOUI_EMUDEBUG,
        # and a red dot left in the config would turn up in the NEXT shot of
        # the script editor. "Perspectives"/"perspective" for the same reason:
        # a per-job layout saved by one shot would arrange the next one.
        if k.startswith(("dockState", "geometry", "windowState", "breakpoints",
                         "Perspectives", "perspective")):
            c.remove_option(sec, k)
if not c.has_section("ui"):
    c.add_section("ui")
c.set("ui", "language", "ru")
with open(sys.argv[1], "w") as f:
    c.write(f)
PYEOF
}

shot() { # <output.png> [ENV=VALUE…]
    local out=$1
    shift
    reset_layout
    xvfb-run -a -s "-screen 0 3840x2160x24" \
        env XDG_CONFIG_HOME="$SHOT_CONFIG" QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 \
        GALLIUM_DRIVER=llvmpipe \
        AOUI_WINSIZE=3840x2160 AOUI_SHOT="$OUT/$out" AOUI_SHOT_DELAY_MS=2500 \
        "$@" "$BIN"
    echo "shot: $out"
}

# What the window opens on with no addon: the start page in the Editor tab and
# the note in the empty tree. No AOUI_OPEN on purpose (a shot run never reopens
# the last addon).
shot start-page.png      env
shot editor-overview.png env AOUI_OPEN="$UM"
shot editor-modernui.png env AOUI_OPEN="$MUI"
shot canvas-xray.png     env AOUI_OPEN="$UM" AOUI_XRAY=1
# The navigator over a real form. AOUI_NAVIGATOR shows it WITHOUT recording the
# choice in the settings -- otherwise this frame would switch the navigator on
# for every frame shot after it.
# Zoomed in on purpose (AOUI_ZOOM): at a fit-all zoom the viewport rectangle
# covers the whole map, which is a picture of the navigator doing nothing.
shot canvas-navigator.png env AOUI_OPEN="$UM" AOUI_NAVIGATOR=1 AOUI_ZOOM=260
shot canvas-guides.png   env AOUI_OPEN="$UM" AOUI_GUIDES="200,640;150,500"
shot canvas-measure.png  env AOUI_AIDDEMO=1 AOUI_SELECT=Base AOUI_HOVER=Overlap AOUI_MEASURE=1
# The Sounds dock with something in it: the gui_sounds self-test, which adds two
# sounds to the demo addon, makes its button play one on press and leaves the
# window on exactly that -- the button selected, the dock forward. A demo folder
# of its own, emptied first (the test writes a bank into it).
SOUNDS_DEMO="$SHOT_TMP/sounds-demo"
mkdir -p "$SOUNDS_DEMO"
shot sounds.png          env AOUI_DEMO="$SOUNDS_DEMO" AOUI_SOUNDS=1
shot script-editor.png   env AOUI_OPEN="$MUI" AOUI_RAISE=dock_scripts
shot api-help.png        env AOUI_OPEN="$UM" AOUI_APIHELP=GetChildChecked
# The Search dock over a real addon: a name that lives in scripts AND in
# descriptors, so the grouped result list shows both kinds at once.
shot global-search.png   env AOUI_OPEN="$MUI" AOUI_RAISE=dock_search \
    AOUI_SEARCH='GetChildChecked' AOUI_SHOT_DELAY_MS=4000
# The Game Paks dock on a stock texture. Needs resources/packsDir (or a game
# root with Packs/ under it) pointing at a real client, or the dock has nothing
# to show; the search picks one entry so the preview and the recovered-geometry
# row are both in frame. Slower delay: the first run indexes every pak.
# NB no addon open on purpose: with one loading, the dock's first index does
# not finish before the search fires and the picture shows an empty preview.
shot game-paks.png       env AOUI_RAISE=dock_paks AOUI_PAKSEARCH='Cross/CloseNormal' \
    AOUI_SHOT_DELAY_MS=8000

# The document-statistics window over a real addon (ModernUI has both a deep
# tree and genuine duplicate names, so the frame shows the interesting rows).
# It is a separate top-level window, and window.grab() paints only the main
# one's tree -- AOUI_SHOT_WINDOW=dialog points the grab at it instead. Shot at
# the window's own size, not 4K: a 460×460 dialog blown up to a 4K screen would
# be a picture of empty desktop.
shot doc-stats.png env AOUI_OPEN="$MUI" AOUI_DOCSTATS=1 AOUI_SHOT_WINDOW=dialog

# The plugin platform: a demo plugin written into a throwaway folder, loaded and
# ASKED TO SPEAK, so the frame shows a panel with something in it and rows in
# Problems. An empty panel would say nothing about the feature.
PLUGDIR="$SHOT_TMP/plugins-demo"
mkdir -p "$PLUGDIR"
shot plugins.png env AOUI_OPEN="$MUI" AOUI_PLUGINS_DEMO="$PLUGDIR" \
    AOUI_RAISE=plugin_demo_stats

# The emulator dock mid-run: HOLD leaves the run paused with the canvas still
# showing it, which is the only state worth a picture.
shot emulator.png        env AOUI_OPEN="$MUI" AOUI_RAISE=dock_emulator \
    AOUI_EMULATE=60 AOUI_EMULATE_HOLD=1

# The same run, measured: AOUI_EMUPROFILE arms the profiler before the run
# starts (the counters go up with the sandbox) and raises the Profile tab, which
# is the only way a headless shot can reach a tab nobody can click.
shot emulator-profile.png env AOUI_OPEN="$MUI" AOUI_RAISE=dock_emulator \
    AOUI_EMULATE=90 AOUI_EMULATE_HOLD=1 AOUI_EMUPROFILE=1

# The same run stopped at a breakpoint: AOUI_EMUDEBUG arms one and raises the
# Debugger tab, for the same reason AOUI_EMUPROFILE exists -- a headless shot
# can click neither a tab nor a gutter.
#
# This one photographs a LIVE stop, and the two hooks together are what make
# that possible: with AOUI_SHOT set, AOUI_EMULATE defers its frames by one tick
# so they run INSIDE the event loop, the shot timer is already armed when the
# first stop spins its nested loop, and the hook holds that first stop for four
# seconds -- long enough for the 2500 ms grab. (It answers every later stop at
# once, which is what keeps the process from hanging: QApplication::quit() does
# not leave a nested loop.) The frame shows the script at the stopped line, not
# the canvas: the window opens the file when the run stops.
#
# The breakpoint is the camera's, not a person's, so it never reaches the
# stored per-addon set (MainWindow::saveBreakpoints refuses while AOUI_EMUDEBUG
# is set, and reset_layout above drops the key anyway).
shot emulator-debug.png  env AOUI_OPEN="$MUI" AOUI_RAISE=dock_emulator \
    AOUI_EMULATE=60 AOUI_EMULATE_HOLD=1 AOUI_EMUDEBUG='Scripts/Init.lua:17' \
    AOUI_SHOT_DELAY_MS=2500

# The Corpus dock over the real corpus. The rows have to say something, so the
# shot RUNS a couple of addons first -- AOUI_CORPUSRUN takes a comma-separated
# list and the shot timer waits them out. The folder comes from the config
# (corpus/dir), set here rather than assumed: on a machine without the corpus
# checkout the dock is empty and the frame would be a picture of nothing.
if [[ -d ../emu-corpus ]]; then
    python3 - "$CONF" <<'PYEOF'
import configparser, sys
c = configparser.RawConfigParser(); c.optionxform = str; c.read(sys.argv[1])
if not c.has_section("corpus"):
    c.add_section("corpus")
c.set("corpus", "dir", "../emu-corpus")
with open(sys.argv[1], "w") as f:
    c.write(f)
PYEOF
    # An addon is opened on purpose: the dock is about a SET, but the frame
    # should look like the session somebody is actually in, not like an empty
    # canvas with a table under it.
    shot corpus.png env AOUI_OPEN="$MUI" AOUI_RAISE=dock_corpus \
        AOUI_CORPUSRUN='UniverseMeter,BagList,ArtefactSets' AOUI_SHOT_DELAY_MS=60000
fi
