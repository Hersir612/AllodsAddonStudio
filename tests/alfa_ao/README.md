# Alfa-ao compatibility suite

Run on Linux with Bash, bubblewrap, curl and Python 3.
Pass the client's `SampleCommon` directory. Add the game directory for the two
tests that load the client's own stable and alchemy forms from `data/Packs`.

```sh
GAME_ROOT=/path/to/game
tests/alfa_ao/run.sh build/aas "$GAME_ROOT/data/Mods/SampleCommon" "$GAME_ROOT"
```

This suite needs access to GitHub and is separate from offline CTest. The script
checks the commit of each source archive against `revisions.txt` before extracting
it into a temporary directory. Each emulator runs without network access and
sees the addon, common scripts and optional game packs as read-only inputs.
The five projects with addon manifests must also pass `--deps check` offline.

- AA_AvatarDamageAlert runs the training dummy scenario, checks the alert before
  and after a hit and verifies that the personal event claim is released after
  combat. A separate run moves the panel and cancels another drag.
- Console opens via chat, receives 16 messages with a 15-line limit and resizes
  its text container using DnDManager.
- EasyMountFeed and LibreAlchemyV2 start with the emulator's built-in interface
  map. The optional client pass requires their target forms without stand-ins.
- Test loads its bundled library. The var_dump sample checks that
  `ClassesImplementation.lua` takes effect with automatic common scripts disabled.
- TestTextContainer runs as shipped and with its missing dependency at two resolutions.

## Running the upstream examples

[TestTextContainer/test.lua](https://github.com/Alfa-ao/TestTextContainer/blob/6080b5c1466fe40c7ebca6e705216d83cb3d0e22/test.lua)
loads unchanged. In the first run the descriptor references an absent
`DnDManager.lua`. Exactly one script must be missing and `Class` must resolve.
For the positive cases the runner adds [DnDManager v1.1.0](https://github.com/Alfa-ao/DnDManager/blob/70cf59c12ea617c02ff1475a62b5cdb3394fd9fc/src/DnDManager.lua)
in the temporary directory and checks its SHA-256. Later versions require
`advEvent`, which the sample does not import. The original code adds five
rows and registers a drag handler. [container.lua](container.lua) checks the
internal panels, padding and height at 1920×1080 and 1280×720 after adding a row, sending
`EVENT_POS_CONVERTER_CHANGED` and removing the row. The test checks geometry.
It also compares the height of the same label as a templated WString and as
a 42-pixel ValuedText. The offline `emu_widget` tests inspect actual pixels
for inline and CSS colours, check nested substitutions and verify that rows
retain their styles after removal and rotation. The `text` suite checks row
bounds, clipping, wrapping and fixed heights.

[var_dump/UnitTest.lua](https://github.com/Alfa-ao/var_dump/blob/55e0bae8a8c2f6a5910b9f10d167f827dab1eacb/UnitTest.lua)
contains commented examples and pasted output. [probes.py](probes.py) extracts
45 examples by source line and runs each with the original library in a fresh
VM. The runner adds assertions on argument types, dump output, cycles and
event delivery. Specific examples need more than the default avatar.

- The `yar`, `purgatory`, `vessel` and `merchant` fixtures supply the battlefield
  mark, myrrh, a reforge item, banners and portraits. The runner selects a
  reforge recipe before querying it.
- Line 185 runs alongside the pinned LibreAlchemyV2 via `--together` and reads
  its main form. Examples using their own `mainForm` get a minimal form in a
  temporary copy of the otherwise formless addon.
- Line 229 starts a conversation with a vendor to trigger the interaction
  handler. Line 234 receives a synthetic `EVENT_VALUED_OBJECT_CLICKED`.
  This checks the handler without performing a mouse click.
- The example leaves `test` undefined on line 89. The 18.0 errata defer
  `common.LoadCustomCss` on line 306. Only these two unresolved names are
  expected. The coroutine example runs under the LuaJIT supplied with AAS.

The regalia card
lists titles, banners and portraits in order without specifying numbers.
AAS uses 0, 1 and 2 in that order. Line 201 requests titles by passing 0.
The other two examples use named constants. The numbers have not been
verified against a running client.

Checked against Lua API 18.0 and the client errata
at `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

## A moved GitHub tag

The pinned [Console lock](https://github.com/Alfa-ao/Console/blob/d1dc016893ad6fe7a98b391f922a711cf6f69675/Packages/packages.json)
records [38ec6e5](https://github.com/Alfa-ao/DnDManager/commit/38ec6e5f79beb7678cc60f840306a7127f077b0c)
for DnDManager v1.5.0. On 2026-12-21 the same tag resolved to
[f3db6c9](https://github.com/Alfa-ao/DnDManager/commit/f3db6c9171110befbe95de9e64a8be91ec2ea1a6).
To check this manually, use a disposable copy of the pinned Console checkout.

```sh
aas --deps install Console
aas --deps update Console Alfa-ao/DnDManager --tag v1.5.0 --dry-run --json
```

The first command verifies the installed files against the locked archive and
adds file hashes. If the second shows `movedTag`, inspect both commits. Applying
the update requires `--accept-retag`. Run `aas --deps rollback Console` after the
update to restore the previous files. The automated suite uses the pinned
checkout so it stays independent of future changes to the tag.
