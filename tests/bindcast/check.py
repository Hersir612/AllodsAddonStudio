"""End-to-end tests for the standalone BindCastProbe addon and recorded input."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile


HERE = Path(__file__).resolve().parent
ADDON = HERE.parents[1] / "examples/BindCastProbe"


def files():
    return {path.relative_to(ADDON).as_posix(): path.read_bytes()
            for path in ADDON.rglob("*") if path.is_file()}


def check(editor, baseline, root):
    def run(*args):
        process = subprocess.run([editor, *args], env=dict(os.environ, QT_QPA_PLATFORM="offscreen"),
                                 capture_output=True, timeout=30)
        assert process.returncode == 0, (args, process.stdout, process.stderr)
        return process.stdout.decode("utf-8", errors="replace")

    original = files()
    run("--validate", ADDON, "--strict")
    archive = root / "BindCastProbe-0.1.0.zip"
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as bundle:
        for name, data in original.items():
            bundle.writestr("BindCastProbe/" + name, data)
    run("--validate", archive, "--strict")

    def frame(script, ticks, *options, fixture=HERE / "world.json", source=ADDON):
        snapshot = root / "snapshot.json"
        report = json.loads(run("--emulate", source, "--fixture", fixture, "--test", script,
                                "--ticks", str(ticks), "--snapshot", snapshot,
                                "--json", "--check-frames", *options))
        assert report["test"]["passed"] and not report["layout"]["issues"], report
        assert not report["unimplemented"] and not report["undocumentedEvents"], report
        return json.loads(snapshot.read_bytes())

    controls = frame(HERE / "controls.lua", 2, "--screen", "1280x1024")
    assert frame(HERE / "controls.lua", 2, source=archive)["log"] == controls["log"]
    events = frame(HERE / "events.lua", 97)
    synthetic = "\n".join(line for line in events["log"] if line.startswith("script: [BCP]"))
    assert synthetic.count(" CAST_CONFIRMED ") == synthetic.count(" REJECTED ") == 1, synthetic
    assert "sysId=ENUM_ActionFailCause_NotEnoughMana" in synthetic

    # Take the window, world, policy, timestamps and button coordinates from the
    # actual runtime. Swap only the activation click for one keyboard input.
    def trial(route, policy, fixture=HERE / "world.json"):
        script = root / "trial.lua"
        script.write_text(f"""return {{[1]=function(ui)
    ui.click("Next")
    ui.click("{route}")
    ui.click("Cast")
    ui.click("Finish")
end}}
""", encoding="utf-8")
        options = [] if baseline else ["--spell-input-policy", policy]
        snapshot = frame(script, 1, *options, fixture=fixture)
        if not baseline:
            assert f"spell-input-policy {policy}\n" in snapshot["journal"]
        return snapshot["journal"]

    def replay(journal, command=None):
        if command:
            lines = journal.splitlines()
            clicks = [i for i, line in enumerate(lines) if " click " in line]
            assert len(clicks) == 4, lines
            index = clicks[2]
            lines[index] = lines[index].split()[0] + " " + command
            journal = "\n".join(lines) + "\n"
        source, copy = root / "input.txt", root / "replayed.txt"
        source.write_bytes(journal.encode())
        result = run("--emulate", ADDON, "--replay", source, "--record", copy)
        assert copy.read_bytes() == source.read_bytes(), copy.read_bytes()
        assert " reaction " not in journal
        return "\n".join(line for line in result.splitlines() if "script: [BCP]" in line)

    for policy in (["compatible"] if baseline else ["compatible", "strict"]):
        for route, key in [("Mouse", None), ("Direct", 1), ("Pushing", 2)]:
            seed = trial(route, policy)
            cases = [None] if key is None else [f"bind usermods_0{key}"]
            if key and not baseline:
                cases.append(f"keystroke 0 Ctrl+F{key + 6}\\t")
            for command in cases:
                log = replay(seed, command)
                delivered = not (baseline and route == "Pushing")
                started = delivered and (route == "Mouse" or policy == "compatible")
                assert log.count(" REACTION_RECEIVED ") == log.count(" REQUESTED ") == delivered, log
                assert log.count(" CAST_STARTED ") == log.count(" EFFECT ") == started, log
                assert " CAST_CONFIRMED " not in log and " REJECTED " not in log, log
                assert (" REACTION_MISSING" in log) == (not delivered), log
                assert (" INCONCLUSIVE" in log) == delivered, log
                if delivered:
                    reaction = "usermods_01" if route == "Direct" else "BCP_Cast"
                    assert f"{route} REACTION_RECEIVED name={reaction} " in log, log
                    if command and command.startswith("keystroke "):
                        assert "kbFlags=4" in log, log
                print(policy, route, command or "click", "delivered", int(delivered),
                      "requested", int(delivered), "started", int(started))

    for case in ["empty", "disabled", "cooldown", "global", "mana", "target", "unbound"]:
        world = json.loads((HERE / "world.json").read_bytes())
        spell = world["spells"][0]
        if case == "empty":
            world["spells"] = []
        elif case == "disabled":
            spell["enabled"] = False
        elif case == "cooldown":
            spell["cooldownRemainingMs"] = 3000
        elif case == "global":
            world["globalCooldownRemainingMs"] = 1000
        elif case == "mana":
            spell["manaCost"] = 1000
        elif case == "target":
            spell["needsTarget"] = True
        else:
            world["bindings"][0]["binds"][1]["keys"] = []
        path = root / f"{case}.json"
        path.write_text(json.dumps(world, ensure_ascii=False), encoding="utf-8")
        if case == "unbound":
            log = replay(trial("Pushing", "compatible", path), "keystroke 0 Ctrl+F8\\t")
            assert "REACTION_MISSING" in log and " REQUESTED " not in log, log
            continue
        log = replay(trial("Mouse", "compatible", path))
        assert " CAST_STARTED " not in log and " EFFECT " not in log, log
        if case == "target":
            assert " REQUESTED " in log and " INCONCLUSIVE" in log, log
        else:
            assert " NOT_READY " in log and " REQUESTED " not in log, log

    assert files() == original
    print("BindCastProbe: controls, synthetic events, eligibility, ZIP and replay passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("editor", type=Path)
    parser.add_argument("--baseline", action="store_true", help="expect AAS v0.50.2 behavior")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="bindcast-") as directory:
        check(args.editor.absolute(), args.baseline, Path(directory))
