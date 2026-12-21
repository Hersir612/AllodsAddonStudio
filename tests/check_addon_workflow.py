"""Integration checks with generated addons and no dependency on a game client."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import wave
import zipfile


EDITOR = Path(sys.argv[1]).resolve()
DESC = "AddonDesc.(UIAddon).xdb"


def invoke(code, *args, env=None):
    result = subprocess.run([EDITOR, *args], capture_output=True, timeout=30, env=env)
    assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
    return result.stdout


def emulate(code, *args):
    report = json.loads(invoke(code, "--emulate", *args, "--json"))
    assert report["exitCode"] == code, report
    return report


def addon(root, name, script, children=()):
    folder = root / name
    folder.mkdir()
    (folder / DESC).write_text(f"""
    <UIAddon><Name>{name}Raw</Name><AutoStart>true</AutoStart>
      <userAddonInfo><author>Tester</author><version>1.2</version></userAddonInfo>
      <ScriptFileRefs><Item href="Main.lua"/></ScriptFileRefs>
      <Form href="Form.(WidgetForm).xdb"/>
    </UIAddon>""")
    (folder / "Main.lua").write_text(script)
    links = ""
    for widget, kind, x, visible in children:
        filename = f"{widget}.({kind}).xdb"
        links += f'<Item href="{filename}"/>'
        (folder / filename).write_text(f"""
        <{kind}><Name>{widget}</Name>
          <Placement><X><Pos>{x}</Pos><Size>30</Size></X><Y><Pos>12</Pos><Size>30</Size></Y></Placement>
          <Visible>{str(visible).lower()}</Visible>
        </{kind}>""")
    (folder / "Form.(WidgetForm).xdb").write_text(f"""
    <WidgetForm><Name>Main</Name><Children>{links}</Children>
      <Placement><X><Align>WIDGET_ALIGN_BOTH</Align></X><Y><Align>WIDGET_ALIGN_BOTH</Align></Y></Placement>
      <PickChildrenOnly>true</PickChildrenOnly>
    </WidgetForm>""")
    return folder


def check_peers(root):
    panel = addon(root, "AOPanel", """
        local count, ref, copy, desc = 0
        common.RegisterEventHandler(function(p)
            count = count + 1
            ref = p.param.icon
            assert(ref == p.again and ref:IsValid() and ref:GetName() == "LiveIcon")
            assert(ref:GetAddonName() == "UserAddon/Client" and not ref.DestroyWidget)
            desc = ref:GetWidgetDesc()
            copy = mainForm:CreateChildByDesc(desc)
            assert(copy:GetName() == "Icon" and copy:GetAddonName() == "UserAddon/AOPanel")
            copy:SetName("Local")
            common.SendUserModsEvent("SCRIPT_ACK", {ref = ref})
        end, "AOPANEL_SEND_ADDON")
        common.DelayedCall(500, function()
            assert(count == 1 and not ref:IsValid())
            assert(copy:IsValid() and copy:GetName() == "Local")
            assert(mainForm:CreateChildByDesc(desc):GetName() == "Icon")
            local info = common.GetAddonInfo("UserAddon/Client")
            assert(info.rawSysName == "ClientRaw" and info.author == "Tester")
            assert(info.version == "1.2" and info.state == ADDON_STATE_LOADED)
            info.version = "fake"
            assert(common.GetAddonInfo("UserAddon/Client").version == "1.2")
            assert(not common.GetAddonInfo("ClientRaw"))
        end)
    """)
    client = addon(root, "Client", """
        local icon = mainForm:GetChildChecked("Icon")
        icon:SetName("LiveIcon")
        local function register()
            common.SendUserModsEvent("AOPANEL_SEND_ADDON", {param={icon=icon}, again=icon})
        end
        common.RegisterEventHandler(function(p)
            if p.name == "UserAddon/AOPanel" and p.state == ADDON_STATE_LOADED then
                assert(p.isUserAddon and common.GetAddonInfo(p.name))
                register()
            end
        end, "EVENT_ADDON_LOAD_STATE_CHANGED")
        if common.GetAddonInfo("UserAddon/AOPanel") then register() end
        common.RegisterEventHandler(function(p)
            assert(p.ref == icon and icon:GetName() == "LiveIcon")
            icon:DestroyWidget()
        end, "SCRIPT_ACK")
    """, [("Icon", "WidgetPanel", 10, False)])
    for a, b in [(panel, client), (client, panel)]:
        data = emulate(0, "--together", "--addon", a, "--addon", b)
        assert len(data["addons"]) == 2 and not data["errors"]
        assert all(not part["standIns"] for part in data["addons"])
        assert any(c["event"] == "SCRIPT_ACK" and c["to"] == "ClientRaw"
                   for c in data["crossings"])
    bad = addon(root, "Bad", 'common.DelayedCall(10, function() error("failed") end)')
    assert emulate(1, "--together", "--addon", bad)["addons"][0]["handlerErrors"]
    assert emulate(1, "--corpus", root, "--together")["exitCode"] == 1
    (bad / "Main.lua").unlink()
    missing = emulate(1, "--together", "--addon", bad)["addons"][0]
    assert missing["scriptsMissing"] == 1 and missing["exitCode"] == 1
    (bad / DESC).write_text("<WidgetPanel/>")
    assert emulate(2, "--together", "--addon", bad)["errors"]


def check_export_and_layout(root):
    demo = addon(root, "Demo", "", [
        ("Shown", "WidgetButton", 1500, True),
        ("Hidden", "WidgetButton", 4000, False),
        ("Covered", "WidgetButton", 1500, False),
    ])
    scripts = demo / "Scripts"
    scripts.mkdir()
    (demo / "Main.lua").rename(scripts / "Core.lua")
    desc = demo / DESC
    desc.write_text(desc.read_text().replace("Main.lua", "Scripts/Core.lua"))
    # On a case-sensitive filesystem two folders may share one PAK directory.
    (demo / "scripts").mkdir(exist_ok=True)
    (demo / "scripts" / "notes.txt").write_bytes(b"notes")
    (demo / "core.1234").write_bytes(b"dump")
    (demo / "ignore.png").write_bytes(b"source")
    (demo / "unused.xdb").write_text("<WidgetPanel/>")
    (demo / "Texts").mkdir()
    (demo / "Texts" / "note.txt").write_bytes(b"note")
    for suffix, prefix in [("pak", "Mods/Addons/Demo/"), ("zip", "Demo/")]:
        package = root / f"changed-name.{suffix}"
        invoke(0, "--export-addon", demo, package)
        with zipfile.ZipFile(package) as archive:
            assert archive.testzip() is None
            names = archive.namelist()
            assert prefix + DESC in names and prefix + "Scripts/Core.lua" in names
            assert prefix + "core.1234" not in names
            assert prefix + "unused.xdb" not in names and prefix + "ignore.png" not in names
            assert archive.read(prefix + "Texts/note.txt") == b"note"
            if suffix == "pak":
                assert {"Mods/", "Mods/Addons/", prefix, prefix + "Texts/"} <= set(names)
                assert [n.lower() for n in names].count((prefix + "scripts/").lower()) == 1
        assert emulate(0, package)["scriptsRun"] == 1
    invoke(2, "--export-addon", demo, root / "bad.txt")
    old = root / "keep.pak"
    old.write_bytes(b"previous")
    other = addon(root, "Other", "")
    renamed = (other / DESC).rename(other / "Alternate.(UIAddon).xdb")
    invoke(1, "--export-addon", renamed, old)
    assert old.read_bytes() == b"previous"
    options = [demo, "--screen", "1280x1024", "--check-layout", "--ticks", "1"]
    layout = emulate(0, *options)["layout"]
    assert layout["checked"] == 1 and layout["virtualWidth"] == 1920
    assert layout["virtualHeight"] == 1536 and not layout["issues"]
    assert "layout" not in emulate(0, demo)
    assert b"Off-screen" not in invoke(0, "--validate", demo)
    test = root / "show.lua"
    test.write_text('''return {[1]=function()
        mainForm:GetChildChecked("Hidden"):Show(true)
        mainForm:GetChildChecked("Covered"):Show(true)
    end}''')
    live = emulate(1, *options, "--test", test)
    assert live["test"]["passed"]
    assert {i["category"] for i in live["layout"]["issues"]} == {
        "Runtime off-screen", "Runtime button centre"}, live


def check_policy(root):
    source = b"""-- pcall(f)
local f = _G['pcall']
assert(f(function() return true end))
if false then xpcall(f, f) end
"""
    demo = addon(root, "Policy", source.decode())
    main = demo / "Main.lua"
    assert b"Main.lua:2" in invoke(1, "--validate", demo)
    report = emulate(0, demo)
    assert len(report["policyErrors"]) == 1 and "Main.lua:3" in report["policyErrors"][0], report
    for suffix in ("zip", "pak"):
        main.write_bytes(source)
        target = root / f"policy.{suffix}"
        target.write_bytes(b"old")
        assert b"E.1" in invoke(1, "--export-addon", demo, target)
        assert main.read_bytes() == source and target.read_bytes() == b"old"
        invoke(0, "--export-addon", demo, target, "--profile", "debug")
        path = ("Mods/Addons/" if suffix == "pak" else "") + "Policy/Main.lua"
        with zipfile.ZipFile(target) as archive:
            assert archive.read(path) == source
        debug = b"--@debug\r\n" + source + b"--@end\r\nlocal x = '\xc0'\r\n"
        main.write_bytes(debug)
        invoke(0, "--export-addon", demo, target, "--profile", "release")
        with zipfile.ZipFile(target) as archive:
            payload = archive.read(path)
            assert b"pcall" not in payload and payload.endswith(b"local x = '\xc0'\r\n")
        assert main.read_bytes() == debug
    main.write_text("""
        local attempt = _G.xpcall
        local ok, a, b = attempt(function() return 7, 9 end, tostring)
        assert(ok and a == 7 and b == 9)
        local function xpcall(f) return f() end
        assert(xpcall(function() return true end))
    """)
    assert b"Main.lua:2" in invoke(1, "--validate", demo)
    report = emulate(0, demo)
    assert len(report["policyErrors"]) == 1 and "xpcall" in report["policyErrors"][0], report
    main.write_text("return pcall(function() end)\n")
    assert len(emulate(0, demo)["policyErrors"]) == 1
    (demo / "docs").mkdir()
    (demo / "docs/lua-exceptions.md").write_text("## 1. registered probe\nE.1\n")
    (demo / ".allods-lint").write_text("tests tests/\n")
    main.write_text("""
        local function delay()
            return pcall(function() end) -- luacheck: read globals pcall (docs/lua-exceptions.md#1)
        end
        assert(delay())
    """)
    assert "policyErrors" not in emulate(0, demo)
    main.write_text(main.read_text() + "pcall(function() end)\n")
    assert b"E.1" in invoke(1, "--validate", demo)
    assert b"E.1" in invoke(1, "--export-addon", demo, target)
    (demo / ".allods-lint").write_text("probe Main.lua\n")
    main.write_bytes(source)
    assert b"E.1" not in invoke(0, "--validate", demo)
    assert "policyErrors" not in emulate(0, demo)


def check_session(root):
    demo = addon(root, "Session", """
        local s = userMods.GetGlobalConfigSection('demo') or { n = 0 }
        s.n = s.n + 1
        userMods.SetGlobalConfigSection('demo', s)
        if s.n == 1 then userMods.SetAvatarConfigSection('other', { [0] = 'saved' }) end
    """, [("Dialog", "WidgetButton", 4000, False)])
    test = root / "login.lua"
    test.write_text("""
        return {
            [0] = function()
                assert(userMods.GetGlobalConfigSection('demo').n == 2)
                assert(userMods.GetAvatarConfigSection('other')[0] == 'saved')
                assert(pcall(function() return true end))
            end,
            [1] = function() mainForm:GetChildChecked('Dialog'):Show(true) end,
            [2] = function() mainForm:GetChildChecked('Dialog'):Show(false) end,
        }
    """)
    report = emulate(1, demo, "--test", test, "--ticks", "2", "--modal", "Dialog", "--relogin", "1")
    assert report["test"]["passed"] and "policyErrors" not in report, report
    assert [r["modalShown"] for r in report["layout"]["frames"]] == [False, True, False]
    assert [r["frame"] for r in report["layout"]["issues"]] == [1]
    assert emulate(1, demo, "--modal", "Missing")["layout"]["issues"]
    snapshot = root / "snapshot.json"
    initial = emulate(0, demo, "--ticks", "4", "--snapshot", snapshot, "--relogin", "2")
    assert json.loads(snapshot.read_text())["report"] == initial
    replayed = emulate(0, demo, "--replay", snapshot)
    assert replayed["virtualMs"] == initial["virtualMs"]


def check_saved_raid(root):
    # RaidPartyLeader: returning players can edit a saved team before leadership
    # arrives. The button revealed under the pointer must wait for its own click.
    demo = addon(root, "SavedRaid", """
        local saved = userMods.GetGlobalConfigSection("teams")
        if not saved then
            userMods.SetGlobalConfigSection("teams", {
                selected=1, cards={{"Scout", "Old", "Mage"}, {"Reserve"}}
            })
            return
        end
        local function widget(name) return mainForm:GetChildChecked(name, false) end
        local team = saved.cards[saved.selected]
        Global("RaidProbe", { invites=0 })
        common.RegisterReactionHandler(function()
            widget("Open"):Show(false)
            widget("Invite"):Show(true)
        end, "OPEN")
        common.RegisterReactionHandler(function()
            table.remove(team, 2)
            table.insert(team, widget("Name"):GetString())
            userMods.SetGlobalConfigSection("teams", saved)
        end, "SAVE")
        common.RegisterReactionHandler(function()
            if not raid.CanInvite() then return end
            local present = {}
            for _, row in ipairs(raid.GetMembers()) do
                for _, member in ipairs(row) do
                    present[userMods.FromWString(member.name)] = true
                end
            end
            for _, name in ipairs(team) do
                if not present[name] then
                    raid.InviteByName(userMods.ToWString(name))
                    RaidProbe.invites = RaidProbe.invites + 1
                    RaidProbe.last = name
                end
            end
        end, "INVITE")
    """, [("Open", "WidgetButton", 20, True), ("Invite", "WidgetButton", 20, False),
          ("Name", "WidgetEditLine", 80, True), ("Save", "WidgetButton", 160, True)])
    for name in ("Open", "Save", "Invite"):
        path = demo / f"{name}.(WidgetButton).xdb"
        reaction = f"<Reaction>{name.upper()}</Reaction>"
        on_up = "<ReactionOnUp>true</ReactionOnUp>" if name == "Invite" else ""
        path.write_text(path.read_text().replace(
            "</WidgetButton>", f"<Variants><Item>{reaction}{on_up}</Item></Variants></WidgetButton>"))
    fixture, scenario = root / "raid.json", root / "leadership.json"
    fixture.write_text(json.dumps({"raidLeader": "Scout",
                                   "raid": [[{"name": "Scout"}], [{"name": "Mage"}]]}))
    scenario.write_text('{"steps":[{"do":"raid-leader","atMs":20,"target":"avatar"}]}')
    stage = root / "team.lua"
    stage.write_text("""
        return {
            [0] = function(ui)
                assert(not raid.CanInvite())
                ui.click("Name")
                ui.type("Guest")
                ui.click("Save")
                ui.mark()
            end,
            [1] = function(ui)
                assert(raid.CanInvite())
                ui.press("Open")
                ui.release("Invite")
                ui.limit("raid.InviteByName", 0)
                assert(RaidProbe.invites == 0)
                ui.click("Invite")
            end,
            [40] = function(ui)
                ui.limit("raid.InviteByName", 1)
                assert(RaidProbe.invites == 1 and RaidProbe.last == "Guest")
            end
        }
    """)
    output = root / "teams.json"
    result = emulate(0, demo, "--fixture", fixture, "--scenario", scenario,
                     "--relogin", "1", "--config-out", output, "--test", stage, "--ticks", "40")
    assert result["test"]["passed"]
    assert json.loads(output.read_text())["global"]["teams"] == {
        "selected": 1, "cards": [["Scout", "Mage", "Guest"], ["Reserve"]]}


def check_banks(demo, package, prefix, flags):
    # Use the same FMODProject and UIRelatedSounds chain as an editor import.
    sounds = demo / "Sounds"
    sounds.mkdir()
    audio = sounds / "Chime.wav"
    with wave.open(str(audio), "wb") as wav:
        wav.setparams((1, 2, 44100, 0, "NONE", "not compressed"))
        wav.writeframes(b"\x11\x00" * 4410)
    invoke(0, "--convert-sounds", sounds, "Alerts", "Panel", "--pcm", audio)
    extra = "Голоса.BSB"
    (sounds / extra).write_bytes((sounds / "Alerts.bsb").read_bytes())
    banks = {name: (sounds / name).read_bytes() for name in ("Alerts.bev", "Alerts.bsb", extra)}
    descriptors = ["Panel.(UIRelatedSounds).xdb", "Alerts.(FMODProject).xdb"]
    sources = ["source.ogg", "output.fev", "raw.fsb"]
    for path in sources:
        (sounds / path).write_bytes(b"source")
    assert b"Missing package entries" in invoke(1, *flags, "v1.2.3")
    desc = demo / DESC
    before = desc.read_text()
    desc.write_text(before.replace(
        "</UIAddon>", '<sounds href="Sounds/Panel.(UIRelatedSounds).xdb"/></UIAddon>'))
    invoke(0, "--export-addon", demo, package)
    prefix += "Sounds/"
    with zipfile.ZipFile(package) as archive:
        for path in [*descriptors, *banks]:
            assert archive.read(prefix + path) == (sounds / path).read_bytes()
        assert all(prefix + path not in archive.namelist() for path in [*sources, audio.name])
    temp = str(demo.parent)
    env = dict(os.environ, TEMP=temp, TMPDIR=temp, TMP=temp)
    assert json.loads(invoke(0, *flags, "v1.2.3", env=env))["passed"]
    (sounds / "Alerts.bev").write_bytes(b"changed")
    assert b"Release content mismatch" in invoke(1, *flags, "v1.2.3")
    (sounds / "Alerts.bev").write_bytes(banks["Alerts.bev"])
    (sounds / extra).unlink()
    assert b"Invalid package entry" in invoke(1, *flags, "v1.2.3")
    for path, magic in zip(banks, (b"MZ", b"PK\x03\x04", b"\x7fELF")):
        (sounds / path).write_bytes(magic)
        error = invoke(1, "--check-release", demo, "--tag", "v1.2.3")
        assert ("Unexpected binary " + prefix + path).encode() in error
        (sounds / path).write_bytes(banks[path])
    desc.write_text(before)
    for path in [*banks, *descriptors, *sources, audio.name]:
        (sounds / path).unlink()
    sounds.rmdir()
    invoke(0, "--export-addon", demo, package)


def check_release(root):
    import xml.etree.ElementTree as ET

    root = root / "Тест публикации"
    root.mkdir()
    demo = addon(root, "Publish", 'local VERSION = "1.2.3"\n')
    desc = demo / DESC
    desc.write_text(desc.read_text().replace("PublishRaw", "Publish").replace("1.2", "1.2.3")
                    .replace("</ScriptFileRefs>", '<Item href="Trace.lua"/></ScriptFileRefs>'))
    (demo / "Trace.lua").write_text("--@debug-module\nerror('debug-only')\n")
    (demo / "CHANGELOG.md").write_text("## [1.2.3]\n")
    manifest = demo / "addon-manifest.json"
    fields = json.loads((Path(__file__).parents[1] / "resources/registry/addon-manifest.json").read_text())
    fields["name"] = "Publish"
    original = desc.read_text()
    for suffix, spdx in (("zip", "MIT"), ("pak", "MIT"),
                         ("zip", "GPL-2.0-or-later"), ("pak", "GPL-3.0-or-later")):
        fields["license"]["id"] = spdx
        (demo / "LICENSE").write_text(spdx)
        package = root / f"Publish.{suffix}"
        fields["release"]["asset"] = package.name
        manifest.write_bytes(json.dumps(fields, indent=3).replace("\n", "\r\n").encode())
        output = invoke(0, "--export-addon", demo, package)
        prefix = ("Mods/Addons/" if suffix == "pak" else "") + "Publish/"
        with zipfile.ZipFile(package) as archive:
            count = sum(not entry.is_dir() for entry in archive.infolist())
            assert f"Exported {count} files".encode() in output
            assert archive.read(prefix + manifest.name) == manifest.read_bytes()
            assert prefix + "Trace.lua" not in archive.namelist()
            assert b"Trace.lua" not in archive.read(prefix + DESC)
        for encoding in ("UTF-16", "windows-1251"):
            body = original.strip().replace("Tester", "Тестер")
            xml = f'<?xml version="1.0" encoding="{encoding}"?>\n{body}'
            desc.write_bytes(xml.encode(encoding))
            invoke(0, "--export-addon", demo, package)
            with zipfile.ZipFile(package) as archive:
                packed = ET.fromstring(archive.read(prefix + DESC))
                assert packed.findtext("userAddonInfo/author") == "Тестер"
                assert [e.get("href") for e in packed.findall("ScriptFileRefs/Item")] == ["Main.lua"]
            desc.write_bytes(xml.replace('<Item href="Trace.lua"/>', '').encode(encoding))
            invoke(0, "--export-addon", demo, package)
            with zipfile.ZipFile(package) as archive:
                assert archive.read(prefix + DESC) == desc.read_bytes()
        desc.write_text(original)
        invoke(0, "--export-addon", demo, package)
        flags = ["--check-release", demo, "--package", package, "--json", "--tag"]
        smoke = root / "smoke.lua"
        smoke.write_text('return {[1]=function() assert(mainForm:GetName() == "Main") end}')
        result = json.loads(invoke(0, *flags, "v1.2.3", "--test", smoke))
        assert result["run"]["test"]["passed"]
        if spdx == "MIT":
            check_banks(demo, package, prefix, flags)
        smoke.write_text('return {[1]=function() error("packaged smoke failure") end}')
        failed = json.loads(invoke(1, *flags, "v1.2.3", "--test", smoke))
        assert not failed["passed"] and not failed["run"]["test"]["passed"]
        assert result["passed"] and result["run"]["scriptsRun"] == 1
        assert not json.loads(invoke(1, *flags, "v1.2.4"))["passed"]
        manifest.write_bytes(manifest.read_bytes() + b"\n")
        assert "mismatch" in invoke(1, *flags, "v1.2.3").decode()
    invoke(0, "--export-addon", demo, package, "--profile", "debug")
    with zipfile.ZipFile(package) as archive:
        assert prefix + "Trace.lua" in archive.namelist()
        assert b"Trace.lua" in archive.read(prefix + DESC)
    main = demo / "Main.lua"
    check = ["--check-release", demo, "--tag", "v1.2.3"]
    forge = demo / "forge.json"
    forge.write_text(json.dumps({"type": "Library", "name": "Example"}))
    invoke(0, *check)
    forge.write_text(json.dumps({"type": "Addon", "ScriptFileRefs": {},
                                 "require": {"Owner/Library": "v1"}}))
    assert b"Missing or stale revision" in invoke(1, *check)
    forge.unlink()
    main.write_text('local settings = {version = "1.2.3"}')
    assert b"Missing Lua VERSION" in invoke(1, *check)
    main.write_text('local VERSION="1.2.3"\nlocal settings={version="1.1", VERSION="3.0"}')
    invoke(0, *check)
    main.write_text('local VERSION="1.2.3"\nVERSION="1.2.4"')
    assert b"Ambiguous Lua VERSION" in invoke(1, *check)
    main.write_text('local NS={}\nNS.VERSION="1.2.3"\nlocal title="Trace"')
    invoke(0, *check)
    for patch, error in (
        ({"configs": ["Config", "config"]}, b"Duplicate config"),
        ({"tags": [{"ru": "чат"}, {"ru": "чат", "eng": "chat"}]}, b"Duplicate tag"),
        ({"tags": [{"ru": "чат", "eng": "chat"}, {"ru": "беседа", "eng": "chat"}]}, b"Duplicate tag"),
        ({"authors": [{"name": " Tester"}]}, b"invalid text"),
        ({"authors": [{"name": "Tes\nt"}]}, b"invalid text"),
        ({"license": {**fields["license"], "id": "GPL"}}, b"manifest.license.id has an invalid value"),
        ({"configs": ["CON"]}, b"Invalid registry path"),
        ({"donation": [{"name": "test", "url": "https://example.org:555/test"}]}, b"Invalid HTTPS link"),
    ):
        manifest.write_text(json.dumps({**fields, **patch}))
        assert error in invoke(1, *check)
    manifest.write_text(json.dumps(fields))
    broken = demo / "Broken.(WidgetTextView).xdb"
    main.write_text(f'local VERSION="1.2.3"\nlocal path="{broken.name}"')
    for malformed in ("Not XML", "<!DOCTYPE WidgetTextView><WidgetTextView/>"):
        broken.write_text(malformed)
        invoke(0, "--export-addon", demo, package)
        with zipfile.ZipFile(package) as archive:
            assert prefix + broken.name in archive.namelist()
        assert b"Invalid XDB" in invoke(1, *check, "--package", package)
    broken.unlink()
    main.write_text('local function f() return require [=[Trace]=] end')
    assert b"Debug dependency" in invoke(1, "--export-addon", demo, package)
    main.write_text('local VERSION="1.2.3"\nrequire("Trace")')
    assert b"Debug dependency" in invoke(1, "--export-addon", demo, package)
    (demo / "Main.lua").write_text('local VERSION="1.9.9"')
    assert b"Lua version mismatch" in invoke(1, "--check-release", demo, "--tag", "v1.2.3")
    (demo / "CHANGELOG.md").write_text("## 1.2.30")
    assert b"changelog" in invoke(1, "--check-release", demo, "--tag", "v1.2.3")
    manifest.write_text('{"name":"bad","name":"duplicate"}')
    assert b"Duplicate" in invoke(1, "--check-release", demo, "--tag", "v1.2.3")


def check_boss_inputs(root):
    demo = addon(root, "Signals", """
        common.RegisterEventHandler(function(p)
            assert(userMods.FromWString(p.text) == "/probe")
            mainForm:GetChildChecked("Hidden", false):Show(true)
        end, "EVENT_UNKNOWN_SLASH_COMMAND")
    """, [("One", "WidgetButton", 20, True), ("Two", "WidgetButton", 80, True),
          ("Hidden", "WidgetButton", 150, False), ("Track", "WidgetDiscreteSlider", 210, True)])
    track = demo / "Track.(WidgetDiscreteSlider).xdb"
    track.write_text(track.read_text().replace("</WidgetDiscreteSlider>", """
        <moveArrangement>WIDGETS_ARRANGEMENT_L2R</moveArrangement>
        <reactionChanged>SLIDE</reactionChanged></WidgetDiscreteSlider>"""))
    stage = root / "probe.lua"
    stage.write_text("""
        local a = mainForm:GetChildChecked("One", false)
        local b = mainForm:GetChildChecked("Two", false)
        local h = mainForm:GetChildChecked("Hidden", false)
        local track = mainForm:GetChildChecked("Track", false)
        local changes = 0
        common.RegisterReactionHandler(function(p)
            assert(p.widget == track)
            changes = changes+1
        end, "SLIDE")
        local chat, starts = nil, 0
        common.RegisterEventHandler(function(p) chat = p end, "EVENT_CHAT_MESSAGE")
        common.RegisterEventHandler(function() starts = starts+1 end, "EVENT_MOB_ACTION_PROGRESS_START")
        return {
            [0] = function(ui)
                assert(common.GetLocalization() == "eng")
                a:SetName("Same")
                b:SetName("Same")
                assert(not pcall(ui.click, "Same"))
                assert(not pcall(ui.click, h))
                assert(ui.position(a) ~= ui.position(b))
                ui.click(a)
                ui.rightClick(b)
                local cover = mainForm:CreateChildByDesc(a:GetWidgetDesc())
                cover:SetPlacementPlain(a:GetPlacementPlain())
                cover:Show(true)
                assert(not pcall(ui.click, a) or not pcall(ui.click, cover))
                cover:DestroyWidget()
                assert(not pcall(ui.click, cover))
                track:SetStepsCount(10)
                track:SetPos(1)
                ui.click(track)
                ui.click(track)
                assert(track:GetPos() == 5 and changes == 1)
                ui.chat("/probe")
                assert(h:IsVisible())
            end,
            [6] = function()
                assert(chat and userMods.FromWString(chat.msg) == "hello" and chat.chatType == 7)
                assert(chat.senderId == avatar.GetId() and chat.isEcho and chat.senderUniqueId)
                assert(starts == 0 and unit.GetMobActionProgress(avatar.GetTarget()))
                assert(group.GetMembers()[2].state == GROUP_MEMBER_STATE_FAR)
                local count = 0
                for id,info in pairs(object.GetBuffsInfo(avatar.GetId())) do
                    local tip = object.GetBuffTooltipInfo(id)
                    assert(userMods.FromWString(tip.description:ToWString()) == "test tip")
                    count = count+1
                    assert(info.casterId == avatar.GetTarget() and info.stackCount == 3)
                end
                assert(count == 1)
            end
        }
    """)
    world = root / "signals.json"
    world.write_text(json.dumps(dict(localization="eng", avatar=dict(name="Alice", player=True),
                                     group=[dict(name="Far", player=True, farFromParty=True)],
                                     mobs=[dict(name="Bob")])))
    script = root / "actions.json"
    buff = dict(target="avatar", sysName="test", description="test tip")
    script.write_text(json.dumps(dict(steps=[
        dict(atMs=10, do="target", target="Bob"),
        dict(atMs=20, do="chat-message", source="avatar", chatType=7, text="hello", isEcho=True),
        dict(atMs=30, do="cast", source="Bob", ability="Spell", durationMs=1000, emitStart=False),
        dict(atMs=40, do="buff-add", source="avatar", **buff),
        dict(atMs=50, do="buff-add", source="Bob", **buff),
        dict(atMs=60, do="buff-add", source="Bob", stackCount=3, **buff),
        dict(atMs=70, do="buff-remove", source="avatar", **buff)])))
    snap = root / "signals-snapshot.json"
    result = emulate(0, demo, "--fixture", world, "--scenario", script, "--snapshot", snap,
                     "--test", stage, "--ticks", "6")
    assert result["test"]["coverage"]["used"] == 3
    assert "0 chat /probe" in json.loads(snap.read_text())["journal"]
    replay = emulate(0, demo, "--replay", snap)
    assert replay["widgetsShown"] == result["widgetsShown"] == 5


def check_inputs(root):
    demo = addon(root, "Inputs", "", [("Label","WidgetTextView",0,True),
                                      ("Press","WidgetButton",200,True),
                                      ("Hidden","WidgetButton",300,False),
                                      ("Edit","WidgetEditBox",400,True)])
    label = demo / "Label.(WidgetTextView).xdb"
    label.write_text(label.read_text().replace("<Size>30", "<Size>150", 1))
    press = demo / "Press.(WidgetButton).xdb"
    press.write_text(press.read_text().replace("</WidgetButton>", """
        <reactionWheelDown>SCROLL</reactionWheelDown>
        <Variants><Item><ReactionRightClick>RIGHT</ReactionRightClick></Item></Variants>
        </WidgetButton>"""))
    test = root / "input.lua"
    test.write_text("""
        local view = mainForm:GetChildChecked("Label", false)
        local box = mainForm:GetChildChecked("Edit", false)
        local narrow, right, wheel
        common.RegisterReactionHandler(function(p) right = p.kbFlags end, "RIGHT")
        common.RegisterReactionHandler(function() wheel = true end, "SCROLL")
        return {
            [0] = function(ui)
                view:SetFormat("<html>I</html>")
                assert(select(3, view:GetTextRect()) == 0)
                ui.click("Main/Press")
                ui.rightClick("Press", 1)
                ui.wheel("Press", -1)
                assert(right == 1 and wheel)
                ui.click("Edit")
                ui.type("WWWWWW")
                assert(box:IsOverflow())
                ui.escape()
                ui.mark()
                userMods.SetGlobalConfigSection("budget", {saved=true})
            end,
            [1] = function(ui)
                narrow = select(3, view:GetTextRect())
                assert(narrow > 0 and narrow < 30)
                view:SetFormat("<html>WWWWWW</html>")
                assert(select(3, view:GetTextRect()) == narrow)
                ui.limit("writes", 1)
                ui.limit("created", 0)
            end,
            [2] = function()
                local _,_,width,height = view:GetTextRect()
                assert(width > narrow and width < 150 and height > 0 and height < 30)
            end
        }
    """)
    for size in ("1280x1024", "1920x1080"):
        result = emulate(0, demo, "--test", test, "--ticks", "2", "--screen", size)
        assert result["test"]["coverage"]["used"] == 2, result
    shot = root / "failed.png"
    test.write_text('return {[0]=function(ui) ui.click("Hidden") end}')
    emulate(1, demo, "--test", test, "--failure-screenshot", shot, "--ticks", "1")
    assert shot.read_bytes().startswith(b"\x89PNG")
    test.write_text('return {[0]=function(ui) ui.mark() userMods.SetAvatarConfigSection("x", {}) ui.limit("writes",0) end}')
    assert "writes" in str(emulate(1, demo, "--test", test, "--ticks", "1")["test"]["stages"])
    test.write_text("""
        return {
            [0] = function(ui)
                ui.mark()
                for i = 1,20 do avatar.GetId() end
                ui.limit("avatar.GetId", 1)
            end,
            [1] = function(ui)
                local ref = mainForm:GetChildChecked("Press", false)
                ui.mark()
                local clone = mainForm:CreateChildByDesc(ref:GetWidgetDesc())
                clone:DestroyWidget()
                ui.limit("created", 0)
            end,
            [2] = function(ui) ui.limit("destroyed", 0) end
        }
    """)
    stages = emulate(1, demo, "--test", test, "--ticks", "2")["test"]["stages"]
    assert len(stages) == 3
    for row, expected in zip(stages, ("avatar.GetId: 20", "created: 1", "destroyed: 1")):
        assert expected in row["error"]["message"], row
    label.write_text(label.read_text().replace("</WidgetTextView>",
                     '<FormatFileRef href="Long.txt"/></WidgetTextView>'))
    (demo / "Long.txt").write_text("<html>" + "Ш" * 100 + "</html>", encoding="utf-16")
    assert b"Text overflow" in invoke(0, "--validate", demo)


def check_migration(root):
    previous = addon(root, "Legacy", """
        local s = userMods.GetGlobalConfigSection("LibDnD")
        s.posX = s.x
        userMods.SetGlobalConfigSection("LibDnD",s)
        userMods.SetAvatarConfigSection("prefs",{a=true})
    """)
    current = addon(root, "Migrated", """
        local s = userMods.GetGlobalConfigSection("LibDnD")
        assert(s.posX == 31 and not userMods.GetAvatarConfigSection("prefs"))
        s.x = nil
        userMods.SetGlobalConfigSection("LibDnD",s)
        userMods.SetAvatarConfigSection("prefs",{b=true})
    """)
    seed, output = root / "seed.json", root / "output.json"
    seed.write_text('{"global":{"LibDnD":{"x":31,"unknown":[1,2,3]}}}')
    result = emulate(0, current, "--previous-addon", previous, "--relogin", "2",
                     "--previous-character", "A", "--character", "B",
                     "--config-in", seed, "--config-out", output)
    data = json.loads(output.read_text())
    assert data["avatars"] == {"A":{"prefs":{"a":True}}, "B":{"prefs":{"b":True}}}
    assert data["global"]["LibDnD"] == {"posX":31,"unknown":[1,2,3]}
    assert result["configDiff"]["/global/LibDnD/x"]["before"] == 31

    # Unchanged settings survive two Lua states, including the distinction
    # between empty arrays and objects, and keys with the reserved prefix.
    identity = addon(root, "KeepSettings", """
        local s = userMods.GetGlobalConfigSection("demo")
        assert(s[0] == "zero" and s["$int:0"] == "literal")
        assert(type(s.empty) == "table" and next(s.empty) == nil)
        assert(s.bytes == "abc" and #s.raw == 1)
    """)
    original = {
        "global": {"demo": {
            "$int:0": "zero", "$$int:0": "literal", "empty": [], "table": {},
            "nested": [[], {}, [[], {}]], "dense": {"$int:1": 1},
            "wide": {"$wstring": "Текст"}, "id": {"$id": "9007199254740993"},
            "bytes": {"$bytes": "YWJj"}, "raw": {"$bytes": "/w=="},
            "number": 9007199254740992, "fraction": 1.25, "k" * 513: "long"
        }},
        "avatars": {"Other": {"untouched": {"a": 2}}},
    }
    seed.write_text(json.dumps(original))
    result = emulate(0, identity, "--config-in", seed, "--config-out", output,
                     "--relogin", "1", "--character", "Test")
    assert json.loads(output.read_text()) == original
    assert not result.get("configDiff"), result

    # A bad store must never reach addon code or replace a prior result.
    invalid = [
        '{"global":{"demo":7}}',
        '{"avatars":{"Other":{"demo":false}}}',
        '{"global":{"demo":{"$id":"1"}}}',
        '{"global":{"demo":{"x":1,"x":2}}}',
        '{"global":{"demo":{"n":9007199254740993}}}',
        '{"global":{"demo":{"n":18446744073709551615}}}',
        '{"global":{"demo":{"n":9.007199254740993e15}}}',
        '{"global":{"demo":{"$int:01":"leading","$int:1":"one"}}}',
        '{"global":{"demo":{"$raw":"x","$$raw":"y"}}}',
        '{"global":{"demo":{"x":{"$bytes":"!"}}}}',
    ]
    for bad in invalid:
        seed.write_text(bad)
        invoke(2, "--emulate", identity, "--config-in", seed, "--config-out", output)
        assert json.loads(output.read_text()) == original

    move = addon(root, "MoveSettings", """
        local s = userMods.GetGlobalConfigSection("demo")
        s.moved = s.empty
        s.empty = nil
        s.filled[1] = nil
        userMods.SetGlobalConfigSection("demo", s)
    """)
    seed.write_text('{"global":{"demo":{"empty":[],"filled":[1]}}}')
    emulate(0, move, "--config-in", seed, "--config-out", output)
    assert json.loads(output.read_text())["global"]["demo"] == {"moved": [], "filled": []}

    long_key = addon(root, "LongKey", """
        userMods.SetGlobalConfigSection("demo", {[string.rep("k", 513)] = true})
    """)
    emulate(0, long_key, "--relogin", "1")
    emulate(0, long_key, "--relogin", "1", "--config-out", output)


def check_preserved_settings(root):
    seed = root / "login.json"
    snapshot = root / "login-snapshot.json"
    demo = addon(root, "KeepSeed", """
        local s = userMods.GetGlobalConfigSection('M')
        assert(s.a == 'ok')
        assert(userMods.GetAvatarConfigSection('prefs').enabled)
        s.a = 'updated'
        userMods.SetGlobalConfigSection('M', s)
    """)
    settings = {"global": {"M": {"a": "ok"}},
                "avatars": {"Bob": {"prefs": {"enabled": True}}, "Alice": {"private": {"x": 1}}}}
    seed.write_text(json.dumps(settings))
    flags = ["--config-in", seed, "--config-out", seed, "--character", "Bob"]
    result = emulate(0, demo, *flags, "--snapshot", snapshot)
    data = json.loads(seed.read_text())
    assert data["global"]["M"]["a"] == "updated"
    assert data["avatars"] == settings["avatars"]
    saved = json.loads(snapshot.read_text())
    assert saved["initialSettings"]["global"] == settings["global"]
    assert list(saved["initialSettings"]["avatars"]) == ["Bob"]
    replayed = emulate(0, demo, "--replay", snapshot)
    assert replayed["configDiff"] == result["configDiff"]

    # Do not rerun an old version or a warmup when a snapshot includes the
    # already migrated settings for this login.
    previous = addon(root, "OldVersion", """
        userMods.SetGlobalConfigSection("M", {a="ok"})
    """)
    emulate(0, demo, *flags, "--snapshot", snapshot, "--previous-addon", previous, "--relogin", "1")
    (previous / "Main.lua").write_text("error('must not rerun warmup')")
    emulate(0, demo, "--replay", snapshot)

    # Replacing a file atomically must not commit an unsuccessful migration.
    old_bytes = seed.read_bytes()
    write = "userMods.SetGlobalConfigSection('M', {})"
    broken = addon(root, "BrokenMigration", write + "\nerror('migration failed')",
                   [("Outside", "WidgetButton", 4000, True)])
    emulate(1, broken, *flags)
    assert seed.read_bytes() == old_bytes
    (broken / "Main.lua").write_text(write)
    emulate(1, broken, *flags, "--check-layout")
    assert seed.read_bytes() == old_bytes
    stage = root / "bad-stage.lua"
    stage.write_text("return {[0]=function() error('stage failed') end}")
    emulate(1, broken, *flags, "--test", stage)
    assert seed.read_bytes() == old_bytes


def check_frame_boundaries(root):
    demo = addon(root, "LastFrame", "", [("Hidden", "WidgetButton", 30, False)])
    if sys.platform.startswith("linux"):
        # A stale display variable is common in CI and must not abort the CLI.
        env = dict(os.environ, DISPLAY=":31999")
        env.pop("QT_QPA_PLATFORM", None)
        env.pop("WAYLAND_DISPLAY", None)
        result = subprocess.run([EDITOR, "--emulate", demo, "--json", "--ticks", "1"],
                                env=env, capture_output=True, timeout=30)
        assert result.returncode == 0 and json.loads(result.stdout)["exitCode"] == 0, result
    stage = root / "last-frame.lua"
    stage.write_text("""
        return {
            [0] = function(ui)
                ui.mark()
                ui.limit("avatar.GetId", 0)
                ui.limit("GetTextRect", 0)
                avatar.GetId()
                ui.limit("avatar.GetId", 1)
            end,
            [1] = function()
                mainForm:GetChildChecked("Hidden",false):Show(true)
            end
        }
    """)
    report = emulate(0, demo, "--test", stage, "--ticks", "1", "--check-frames")
    assert report["layout"]["frames"][-1]["checked"] == 1
    assert report["test"]["coverage"] == {"visible": 1, "used": 0, "untested": ["stateMainForm/Main/Hidden"]}
    stage.write_text("""
        return {
            [0] = function(ui) ui.mark() avatar.GetId() ui.limit("avatar.GetID", 0) end,
            [1] = function(ui) ui.limit("writes", 0.5) end,
        }
    """)
    failed = emulate(1, demo, "--test", stage, "--ticks", "1")["test"]["stages"]
    assert "Unknown performance counter" in failed[0]["error"]["message"]
    assert "nonnegative integer" in failed[1]["error"]["message"]

    wrong = addon(root, "WrongReceiver", """
        local box = mainForm:GetChildChecked("Field", false)
        box.IsOverflow(mainForm)
    """, [("Field", "WidgetEditBox", 50, True)])
    assert "expected an edit widget" in emulate(1, wrong)["loadErrors"][0]["message"]


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    check_peers(work)
    check_export_and_layout(work)
    check_policy(work)
    check_session(work)
    check_saved_raid(work)
    check_release(work)
    check_inputs(work)
    check_boss_inputs(work)
    check_migration(work)
    check_preserved_settings(work)
    check_frame_boundaries(work)
