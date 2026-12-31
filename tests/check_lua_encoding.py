"""Exercise Lua string encoding across the CLI, two VMs and journal replay."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("editor", type=Path)
parser.add_argument("--baseline", action="store_true", help="expect AAS 0.50.2 GetString bytes")
args = parser.parse_args()
editor = args.editor.resolve()


def run(*arguments, status=0, commands=None):
    result = subprocess.run([editor, "--emulate", *arguments], capture_output=True, input=commands, timeout=20)
    assert result.returncode == status, (arguments, result.returncode, result.stdout, result.stderr)
    return result.stdout


def make_addon(folder, name, encoding):
    addon = folder / name
    addon.mkdir()
    (addon / "AddonDesc.(UIAddon).xdb").write_text(
        f'<UIAddon><Name>{name}</Name><AutoStart>true</AutoStart>'
        '<Form href="Main.(WidgetForm).xdb"/>'
        '<ScriptFileRefs><Item href="Main.lua"/><Item href="Extra.lua"/></ScriptFileRefs></UIAddon>',
        encoding="utf-8")
    (addon / "Main.(WidgetForm).xdb").write_text(
        '<WidgetForm><Name>Main</Name><Children><Item href="Field.(WidgetEditLine).xdb"/>'
        '</Children></WidgetForm>', encoding="ascii")
    (addon / "Field.(WidgetEditLine).xdb").write_text(
        '<WidgetEditLine><Name>Field</Name></WidgetEditLine>', encoding="ascii")
    comment = "-- Ёжик\n" if encoding != "ascii" else "-- plain\n"
    (addon / "Main.lua").write_text(
        comment + "local held = userMods.FromWString(object.GetName(avatar.GetId()))\n"
        "assert(#held > 0)\n", encoding=encoding)
    (addon / "Extra.lua").write_bytes(b"-- portable\n")
    return addon


def byte_list(codec):
    return ", ".join(str(byte) for byte in "Тестировщик".encode(codec))


def check_edit(addon, test, codec, *options):
    # AAS 0.50.2 used UTF-8 even for a CP1251 addon. Measure that release
    # separately, comparing both return paths with independent byte strings.
    returned = "utf-8" if args.baseline else codec
    test.write_text(f"""return {{[0] = function()
        local field = mainForm:GetChildChecked('Field', false)
        local wide = object.GetName(avatar.GetId())
        field:SetText(wide)
        assert(field:GetText() == wide)
        assert(userMods.FromWString(wide) == string.char({byte_list(codec)}))
        assert(field:GetString() == string.char({byte_list(returned)}))
    end}}
    """, encoding="ascii")
    report = json.loads(run(addon, "--test", test, "--ticks", "1", "--json", *options))
    assert report["test"]["passed"], report
    print(addon.name, "FromWString", codec, "GetString", returned)
    return report


def check_debugger(addon, codec):
    commands = "p #held\np #'Тестировщик'\np held == 'Тестировщик'\n"
    output = run(addon, "--debug", "--debug-interactive", "--break", "Main.lua:3", "--ticks", "1",
                 commands=commands.encode() + b"c\n").decode("utf-8", errors="replace")
    answers = [s.splitlines()[0].strip() for s in output.split("(debug) ")[1:4]]
    actual = str(len("Тестировщик".encode(codec)))
    typed = "22" if args.baseline else actual
    assert answers == [actual, typed, str(actual == typed).lower()], output
    print(addon.name, "debugger", *answers)
    if not args.baseline:
        assert 'held = "Тестировщик"' in output, output
        invalid = run(addon, "--debug", "--debug-interactive", "--break", "Main.lua:3",
                      commands=b"p '\xff'\nc\n")
        assert b"Invalid UTF-8 in debugger command" in invalid, invalid


def check(root):
    corpus = root / "addons"
    corpus.mkdir()
    cp = make_addon(corpus, "Cyrillic", "cp1251")
    utf = make_addon(corpus, "Unicode", "utf-8")
    ascii_only = make_addon(corpus, "Ascii", "ascii")
    original = {p: p.read_bytes() for p in corpus.rglob("*") if p.is_file()}
    test = root / "probe.lua"
    check_edit(cp, test, "cp1251")
    check_edit(utf, test, "utf-8")
    check_debugger(cp, "cp1251")
    check_debugger(utf, "utf-8")
    if args.baseline:
        return
    # Keep the test ASCII. Its own file must never vote for the addon's encoding.
    for name, codec in (("cp1251", "cp1251"), ("utf8", "utf-8")):
        report = check_edit(ascii_only, test, codec, "--lua-encoding", name)
        assert report["test"]["passed"] and report["luaEncoding"] == {
            "requested": name, "effective": name}, report
    for extra in ([], ["--together"]):
        for mode in ("auto", "cp1251", "utf8"):
            data = json.loads(run("--corpus", corpus, *extra, "--lua-encoding", mode,
                                  "--ticks", "1", "--json"))
            members = data["addons"] if extra else data
            expected = {"Cyrillic": "cp1251", "Unicode": "utf8", "Ascii": "utf8"}
            assert len(members) == len(expected)
            for report in members:
                actual = expected[report["addon"]] if mode == "auto" else mode
                assert report["luaEncoding"] == {"requested": mode, "effective": actual}, report
    baseline = root / "baseline.json"
    run("--corpus", corpus, "--write-baseline", baseline)
    run("--corpus", corpus, "--baseline", baseline)
    run("--corpus", corpus, "--baseline", baseline, "--lua-encoding", "cp1251", status=1)
    run("--corpus", corpus, "--baseline", baseline, "--spell-input-policy", "strict", status=1)
    legacy = json.loads(baseline.read_bytes())
    for item in legacy["reports"]:
        del item["luaEncoding"], item["spellInputPolicy"]
    baseline.write_text(json.dumps(legacy), encoding="utf-8")
    run("--corpus", corpus, "--baseline", baseline)
    legacy["reports"][0]["scriptsRun"] += 1
    baseline.write_text(json.dumps(legacy), encoding="utf-8")
    run("--corpus", corpus, "--baseline", baseline, status=1)
    journal = root / "run.log"
    recorded = json.loads(run(cp, "--record", journal, "--spell-input-policy", "strict",
                              "--ticks", "2", "--json"))
    assert recorded["spellInputPolicy"] == "strict"
    assert recorded["luaEncoding"] == {"requested": "auto", "effective": "cp1251"}
    assert original == {p: p.read_bytes() for p in corpus.rglob("*") if p.is_file()}
    # A recorded automatic choice survives a change in the source files.
    (cp / "Main.lua").write_text((cp / "Main.lua").read_text(
        encoding="cp1251").replace("Ёжик", "ASCII"), encoding="ascii")
    replayed = json.loads(run(cp, "--replay", journal, "--json"))
    assert recorded == replayed, (recorded, replayed)
    run(cp, "--replay", journal, "--lua-encoding", "utf8", status=2)
    run(cp, "--replay", journal, "--spell-input-policy", "compatible", status=2)
    run(cp, "--lua-encoding", "latin1", status=2)
    run(cp, "--lua-encoding", "auto", "--lua-encoding", "utf8", status=2)
    run(cp, "--spell-input-policy", "maybe", status=2)
    (utf / "Extra.lua").write_text("-- Язык\n", encoding="cp1251")
    mixed = json.loads(run(utf, "--json"))["luaEncoding"]
    assert mixed["effective"] == "cp1251", mixed
    assert mixed["mixedSources"] == ["utf8: Main.lua", "cp1251: Extra.lua"], mixed
    assert b"mixed Lua source encodings" in run(utf)


with tempfile.TemporaryDirectory() as work:
    check(Path(work))
