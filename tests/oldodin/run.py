#!/usr/bin/env python3
"""Exercise the published and readable variants against the same AAS baselines."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import subprocess
import tempfile

from prepare import prepare

HERE = Path(__file__).resolve().parent
RES = HERE.parents[1] / "resources/emu"
PROBES = ("TargetShipInfo", "AstralTargeter", "TargetHighlighter", "EffectSwitchBG",
          "BuffEncyclopedia", "MBRStatHelper")


def emulate(editor, common, addon, *args):
    root = "/addons/" + addon.name
    command = [
        "bwrap", "--unshare-all", "--die-with-parent", "--clearenv",
        "--setenv", "PATH", "/usr/bin", "--setenv", "HOME", "/tmp",
        "--setenv", "LANG", "C.UTF-8", "--setenv", "QT_QPA_PLATFORM", "offscreen",
        "--ro-bind", "/usr", "/usr", "--symlink", "usr/bin", "/bin",
        "--symlink", "usr/lib", "/lib", "--symlink", "usr/lib", "/lib64",
        "--ro-bind", "/etc/fonts", "/etc/fonts", "--tmpfs", "/tmp", "--dev", "/dev",
        "--proc", "/proc", "--chdir", "/tmp", "--ro-bind", editor, "/aas",
        "--ro-bind", common, "/common", "--ro-bind", HERE, "/tests",
        "--ro-bind", RES, "/res", "--ro-bind", addon, root,
        "/aas", "--emulate", root, "--common", "/common", "--json", *args,
    ]
    completed = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               text=True, timeout=180)
    report = json.loads(completed.stdout.replace("/addons/", "<corpus>/"))
    if completed.returncode != report["exitCode"] or report["addon"].lower() != addon.name.lower():
        raise RuntimeError(f"{addon}: unexpected process status or addon name: {report}")
    return report


def errors(items):
    # Stripped dumps merge repeated errors on different source lines in the same file.
    counts = Counter()
    for item in items:
        message = re.sub(r"\.luac?:\d+:", ".lua:", item["message"])
        chunk = re.sub(r"\.luac$", ".lua", item["chunk"])
        counts[chunk, message] += item["count"]
    return counts


def compare(actual, expected, source):
    # The published baselines before journal v4 did not record VM options.
    actual = actual.copy()
    for field in ("luaEncoding", "spellInputPolicy"):
        if field not in expected:
            actual.pop(field, None)
    if source:
        actual, expected = actual.copy(), expected.copy()
        for key in ("loadErrors", "handlerErrors"):
            actual[key], expected[key] = errors(actual[key]), errors(expected[key])
    if actual != expected:
        changes = {key: (expected.get(key), actual.get(key)) for key in actual.keys() | expected.keys()
                   if actual.get(key) != expected.get(key)}
        raise RuntimeError(f"{actual['addon']}: expected vs actual {changes}")


def startup(editor, common, addon, normal, source):
    # Isolate initialization from errors triggered only by exercising reactions.
    report = emulate(editor, common, addon, "--ticks", "120")
    expected = {key: normal[key] for key in ("scriptsMissing", "scriptsRun", "loadErrors")}
    expected.update(exitCode=int(bool(normal["loadErrors"])), handlerErrors=[], unimplemented=[])
    compare({key: report[key] for key in ("addon", *expected)},
            {"addon": normal["addon"], **expected}, source)


def probe(editor, common, addon, normal):
    args = ["--test", f"/tests/{addon.name}.lua", "--ticks", "5"]
    if addon.name in ("BuffEncyclopedia", "TargetHighlighter"):
        args += ["--fixture", "/res/world_vessel.json"]
    report = emulate(editor, common, addon, *args)
    missing = addon.name == "AstralTargeter"
    ship = addon.name == "TargetShipInfo"
    expected_handlers = []
    if ship:
        expected_handlers = [{"chunk": "<corpus>/TargetShipInfo/Scripts/ShipHUD.lua",
                              "message": "attempt to call field 'SendEvent' (a nil value)", "count": 1}]
    if (not report["test"]["passed"] or report["exitCode"] != int(missing or ship)
            or report["scriptsMissing"] != int(missing)
            or report["loadErrors"] != (normal["loadErrors"] if missing else [])
            or errors(report["handlerErrors"]) != errors(expected_handlers)
            or report["unimplemented"] != (["transport.GetHealth"] if ship else [])):
        raise RuntimeError(f"{addon.name} probe: {report}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("editor", type=Path)
    parser.add_argument("common", type=Path)
    parser.add_argument("--offline", type=Path, help="directory of pinned release assets")
    args = parser.parse_args()
    editor, common = args.editor.resolve(), args.common.resolve()
    if not (common / "CoreScripts/ClassesImplementation.lua").is_file():
        parser.error("Pass the client's SampleCommon directory")
    baselines = []
    for suffix in ("", "_raid"):
        path = HERE.parent / f"emu_corpus_baseline{suffix}.json"
        baselines.append({r["addon"].lower(): r for r in json.loads(path.read_text())["reports"]})
    normal, raid = baselines
    with tempfile.TemporaryDirectory() as work:
        cache = args.offline or Path(work, "packages")
        for source in (False, True):
            root = Path(work, "source" if source else "release")
            prepare(root, cache, sources=source, offline=source or bool(args.offline))
            names = {path.name for path in root.iterdir() if path.is_dir()}
            if len(names) != 14 or not names.issuperset(PROBES):
                raise RuntimeError(f"Unexpected addon set: {names}")
            for name in [*PROBES, *sorted(names.difference(PROBES))]:
                print(root.name, name, flush=True)
                addon = root / name
                key = name.lower()
                startup(editor, common, addon, normal[key], source)
                compare(emulate(editor, common, addon, "--exercise", "--ticks", "120"),
                        normal[key], source)
                compare(emulate(editor, common, addon, "--exercise", "--ticks", "2400",
                                "--fixture", "/res/world_raid.json",
                                "--scenario", "/res/scenario_raidboss.json"), raid[key], source)
                if name in PROBES:
                    probe(editor, common, addon, normal[key])
    print("Passed 28 startup checks, 56 corpus comparisons and 12 focused checks")


if __name__ == "__main__":
    main()
