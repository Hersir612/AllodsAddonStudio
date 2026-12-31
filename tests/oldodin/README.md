# OLDodin compatibility tests for Allods Online 18.0

Run from the repository root on Linux with Python 3.9+, Git, curl, bubblewrap,
user namespaces, the native AAS binary and the client's SampleCommon directory.

```sh
tests/oldodin/run.py build/aas "$GAME_ROOT/data/Mods/SampleCommon"
```

The runner fetches the 14 MIT-licensed [OLDodin](https://github.com/OLDodin)
release assets. Each row of [revisions.txt](revisions.txt) pins the repository
name, tag, commit, asset SHA-256 and extension. The tag must still resolve to
that commit. The asset hash matters independently. For example, the
[UniverseHighlighter 1.8 release ZIP](https://github.com/OLDodin/UniverseHighlighter/releases/tag/1.8)
uses `common.SendEvent` while the source tree at that tag uses the removed
`userMods.SendEvent`. The assets matched the [Alloder.ru](https://alloder.ru/addons)
downloads byte for byte on 2026-12-23.

Pass `--offline DIR` to either script to read previously downloaded
`NAME.pak` and `NAME.zip` files. This skips network and tag resolution.
Each file must still match its pinned digest. Every AAS invocation runs without
network access with the addon and fixtures mounted read-only.

## Rebuild the 43-addon corpus

Start with the 32-addon snapshot of 2026-11-22. Use a new sibling directory.
The other 29 addons and their revision records are copied unchanged.
Universe, UniverseMeter and StatManager are replaced in the copy, and 11
new addons are added. Keep the original snapshot for regression comparisons.

```sh
tests/oldodin/prepare.py ../corpus-18 --base ../emu-corpus-pinned-2026-11-22
cmake -S . -B build -DAOUI_EMU_CORPUS_DIR="$PWD/../corpus-18" \
    -DAOUI_EMU_COMMON_DIR="$GAME_ROOT/data/Mods/SampleCommon"
ctest --test-dir build -R 'cli_emulate_corpus|xml_patch_corpus' --output-on-failure
```

Without `--base`, preparation creates just the 14 directories for this suite.
Add `--sources` to move each companion Lua file from `Scripts/!sources` to
the corresponding script path and remove its compiled copy. This preserves
the descriptor, config files and original script encoding. UniverseHighlighter
already ships as source. Use release mode for the shared CTest baselines.

## What the tests check

For each variant the runner isolates startup for 120 ticks, exercises the
default world and runs the 2,400-tick raid including the boss scenario.
Both exercise reports are compared with the checked-in corpus baselines.
The source comparison combines errors by file and message because stripped
bytecode loses line numbers. Changes in error counts fail the comparison.
A passing comparison can include the following known failures.

| Addon | Focused test and observations |
|---|---|
| AstralTargeter | The descriptor references a missing `Scripts/SpellCondition.lua`. The test checks empty buff lists on the ship and hides and shows the target panel. |
| TargetShipInfo | Check the HUD on a ship without devices, then verify hull health, colour and refresh on the active ship and clear observation. Bow cannon placement still fails in DeviceCreate at ShipHUD.lua line 187. Sending `CONFIG_INIT_EVENT` reaches the removed `userMods.SendEvent` at line 476. |
| TargetHighlighter | Resolve the built-in Common group and TargetSelect decal, then highlight the avatar and clear the selection in the vessel fixture. |
| EffectSwitchBG | Change and restore the video preset. Switch enemy effect transparency from the fixture's 100% to the addon's 30% battleground setting and back. |
| BuffEncyclopedia | Open and close search in the vessel fixture. The default world and raid expose a missing buff producer at mainscript.lua line 243. |
| MBRStatHelper | Open the calculator, run the first calculation and check the percentage output. |

Two refreshed addons also have recorded failures. Universe indexes a missing
party button in the five-group raid at GUIController.lua line 1227.
Exercising UniverseMeter reaches missing detail fights at AoUMeterGUI.lua
lines 335 and 372. These observations come from the emulator.

Before updating the pins, review the new packages, run both AAS versions on
the same candidate corpus and compare both reports, excluding only the
existing unstable fields. For the 2026-12-23 refresh the reports matched on
AAS 0.50.1 and 0.50.2 before the emulator fixes. The updated baselines
expect TargetHighlighter and EffectSwitchBG to complete both runs without
errors. The focused test covers the ship health path separately.

The post-fix reports were recorded with the incremental Linux Debug build
(GCC 16.2.1, Qt 6.12.1, contracts enabled, default LuaJIT settings).
Both baselines keep the existing exception for `ModernUI.dndRegistrations`.
Use a clean build for a new recording and compare builds made the same way
as described in [the project conventions](../../docs/conventions.md).

The 18.0 API notes
document the event API change.
