#!/usr/bin/env python3
"""Build the emulator's map of the client's OWN interface.

Two outputs, from two different pieces of evidence:

  resources/emu/stock_addons.txt   which stock addons exist, and their z-order
  resources/emu/stock_forms.txt    which named widgets each of their forms holds

Why this exists: common.GetAddonMainForm( name ) is documented to answer nil for
an addon that does not exist and false for one that is unloaded, and an addon
that reaches into the client's interface asks its forms for children by name.
The emulator used to mint an empty form for ANY name and a child for ANY ask, so
every one of those questions came back "yes" -- and an addon feature-detecting a
stock widget took the wrong branch about the client it was running in.

Neither input is guesswork:

  * The registry comes from the client's own prelude, Interface/Common/Script/
    AddonBase.lua, decompiled and verified byte-identical on recompile. It holds
    two lists: the state-managed addons (whose priority it then computes as
    (N - i + 1) * 100 and stamps on the form with SetPriority) and the wrap
    addons of the login flow (which it lists only so that "addon has no entry"
    is not logged for them). Their names are what StateLoadManagedAddon and
    GetAddonMainForm are asked about.

    Cross-check that this list is the real one: it contains Castbar, Buffs,
    TargetSelection, Minimap and Raid, and does NOT contain Group, Party,
    Player, PlayerFrame or WorldMap -- which is exactly what was observed in the
    game by calling common.GetStateManagedAddons() (the stock party panel and
    player frame are core UI and cannot be unloaded).

  * The tree comes from a walk of the live client's widget graph, kept as a
    directory skeleton: one directory per named widget, nested as the widgets
    are. Names only -- no classes, no geometry, no textures.

The tree is INCOMPLETE and says so: it holds 135 of the registry's names, and
seven of those have no children recorded. That is why the emulator treats "not
in the tree" as unknown rather than as absent by default (--stock lenient), and
why this file records, per form, whether a tree was captured for it at all.

Usage: scripts/build-stock-interface.py <lua-decompiled dir> <xdb skeleton dir> <out dir> [walker dump]
  e.g. scripts/build-stock-interface.py ../stockaddons/lua-decompiled \
                                        ../stockaddons/xdb resources/emu

The optional fourth argument is a client log holding AOUIWALK lines from
scripts/walker-addon -- a FRESH walk that records each widget's class beside
its name. With a dump the tree comes from it (paths AND classes, written as an
optional second tab-separated column of stock_forms.txt); without one the tree
comes from the directory skeleton exactly as before, names only.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

# AddonBase.lua declares the two lists back to back; the decompiler names them
# gv35 and gv36. Matched by shape rather than by name, so a re-decompile that
# numbers its locals differently still parses: two brace-delimited lists of bare
# string literals, followed by the loop that turns the first into priorities.
LISTS = re.compile(
    r"local\s+(\w+)\s*=\s*\{\s*((?:'[^']*',?\s*)+)\}\s*"
    r"local\s+(\w+)\s*=\s*\{\s*((?:'[^']*',?\s*)+)\}",
    re.S,
)
PRIORITY_LOOP = re.compile(r"\(\s*(\w+)\s*-\s*(\w+)\s*\+\s*1\s*\)\s*\*\s*(\d+)")

# The one form the client does NOT rename to its addon's name (AddonBase.lua
# keeps it when mainForm:GetName() already says so), which is why the tree has
# MainAddonMainForm where the registry has Main.
FORM_NAME_EXCEPTIONS = {"Main": "MainAddonMainForm"}


def read_registry(addon_base: Path) -> tuple[list[str], list[str], int]:
    text = addon_base.read_text(encoding="utf-8", errors="replace")
    match = LISTS.search(text)
    if not match:
        sys.exit(f"{addon_base}: the two addon lists are not where they used to be")
    def names(block: str) -> list[str]:
        return [line.strip().strip("',") for line in block.split("\n") if line.strip().startswith("'")]
    managed, wrap = names(match.group(2)), names(match.group(4))
    step = PRIORITY_LOOP.search(text)
    if not step:
        sys.exit(f"{addon_base}: the priority formula is not where it used to be")
    return managed, wrap, int(step.group(3))


def read_tree(root: Path) -> dict[str, list[str]]:
    """Every captured widget path, as parent -> children (both '/'-joined)."""
    tree: dict[str, list[str]] = {}
    for directory in sorted(p for p in root.rglob("*") if p.is_dir()):
        path = directory.relative_to(root).as_posix()
        parent = path.rsplit("/", 1)[0] if "/" in path else ""
        tree.setdefault(parent, []).append(path)
        tree.setdefault(path, [])
    return tree


def read_dump(dump: Path) -> tuple[dict[str, list[str]], dict[str, str]]:
    """The walker's lines: parent -> children, and path -> apitype class."""
    tree: dict[str, list[str]] = {}
    classes: dict[str, str] = {}
    for line in dump.read_text(encoding="utf-8", errors="replace").split("\n"):
        at = line.find("AOUIWALK\t")
        if at < 0:
            continue
        cells = line[at:].split("\t")
        if len(cells) < 3 or not cells[1]:
            continue
        path, klass = cells[1], cells[2].strip()
        parent = path.rsplit("/", 1)[0] if "/" in path else ""
        tree.setdefault(parent, []).append(path)
        tree.setdefault(path, [])
        if klass:
            classes[path] = klass
    return tree, classes


def main() -> int:
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    decompiled, skeleton, out_dir = (Path(a) for a in sys.argv[1:4])
    managed, wrap, factor = read_registry(
        decompiled / "Interface/Common/Script/AddonBase.lua")
    classes: dict[str, str] = {}
    if len(sys.argv) == 5:
        tree, classes = read_dump(Path(sys.argv[4]))
    else:
        tree = read_tree(skeleton)
    version = "unknown client"
    info = decompiled / "info.txt"
    if info.exists():
        first = info.read_text(encoding="utf-8", errors="replace").strip().split("\n")[0]
        version = first.strip() or version

    forms = {name: FORM_NAME_EXCEPTIONS.get(name, name) for name in managed + wrap}
    # A form counts as captured only if the walk recorded CHILDREN for it. Seven
    # top-level names were recorded with none -- Main among them, whose form the
    # client certainly does fill -- which means the walk saw the name and not the
    # form. Treating those as captured would let the emulator answer "the client
    # has no such child" about a form nobody actually looked inside.
    captured = {name: form for name, form in forms.items() if tree.get(form)}

    addons = out_dir / "stock_addons.txt"
    with addons.open("w", encoding="utf-8") as f:
        f.write("# Generated by scripts/build-stock-interface.py from the client's own\n"
                f"# Interface/Common/Script/AddonBase.lua ({version}).\n"
                "# <name>\\t<state|wrap>\\t<priority>\\t<main form name>\\t<tree|->\n"
                "# priority: state addons get (N - i + 1) * "
                f"{factor} from the prelude; wrap addons keep the form's own.\n")
        for index, name in enumerate(managed, start=1):
            has = "tree" if name in captured else "-"
            f.write(f"{name}\tstate\t{(len(managed) - index + 1) * factor}\t{forms[name]}\t{has}\n")
        for name in wrap:
            has = "tree" if name in captured else "-"
            f.write(f"{name}\twrap\t0\t{forms[name]}\t{has}\n")

    paths = out_dir / "stock_forms.txt"
    written: list[str] = []
    with paths.open("w", encoding="utf-8") as f:
        f.write("# Generated by scripts/build-stock-interface.py from a walk of the live\n"
                f"# client's widget graph ({version}). One path per named widget, parents\n"
                "# before children. An optional second tab-separated cell is the widget's\n"
                "# class as apitype() spells it, present only where a walker dump recorded\n"
                "# one; a row without it carries a name and nothing else.\n")
        roots_without_children = {p for p in tree if p and "/" not in p and not tree[p]}
        written = sorted(p for p in tree if p and p not in roots_without_children)
        for path in written:
            klass = classes.get(path, "")
            f.write(path + ("\t" + klass if klass else "") + "\n")

    print(f"{addons}: {len(managed)} state + {len(wrap)} wrap addon(s), "
          f"{len(captured)} with a captured tree")
    print(f"{paths}: {len(written)} named widget(s), "
          f"{len(roots_without_children)} root(s) left out for having none, "
          f"{sum(1 for p in written if p in classes)} with a recorded class")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
