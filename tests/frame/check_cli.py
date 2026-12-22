"""Black-box checks for --emulate --test. Run with the path to aas."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


editor = Path(sys.argv[1]).resolve()
here = Path(__file__).parent.resolve()


def snapshot(root):
    return {p.relative_to(root): p.read_bytes() for p in root.rglob("*") if p.is_file()}


def check(root):
    addon = root / "addon"
    shutil.copytree(here / "contacts/addon", addon)
    original = snapshot(addon)
    test = root / "frame assertions.lua"
    command = [editor, "--emulate", addon]

    def run(code, *args):
        process = subprocess.run([*command, *args], capture_output=True, timeout=15)
        assert process.returncode == code, (args, process.returncode, process.stdout, process.stderr)
        return process.stdout

    def report(source, code=0, *flags):
        test.write_text(source, encoding="utf-8")
        raw = run(code, "--test", test, "--json", *flags)
        result = json.loads(raw)
        assert result["exitCode"] == code and result["test"]["file"] == str(test), result
        return result

    # Out-of-order keys, an edited schedule, and callbacks sharing addon state.
    source = """
assert(Contacts and not userMods.GetAvatarConfigSection("contacts"))
local schedule = {}
schedule[2] = function() assert(Contacts.arrived == 2) end
schedule[0] = function()
    schedule[2] = nil
    Contacts.pin("first")
    common.DelayedCall(60, function() Contacts.arrived = 2 end)
    assert(not Contacts.arrived)
end
schedule[1] = function() assert(not Contacts.arrived) end
return schedule
"""
    flags = ["--ticks", "2", "--screen", "1280x1024", "--fixture", here / "contacts/world.json"]
    passed = report(source, 0, *flags)
    assert passed["virtualMs"] == 66 and passed["test"]["passed"]
    assert passed["test"]["stages"] == [
        {"frame": i, "status": "passed"} for i in range(3)
    ]
    first = run(0, "--test", test, "--json", *flags)
    assert first == run(0, "--test", test, "--json", *flags)
    short = report(source, 1, "--ticks", "0")["test"]
    assert not short["passed"]
    assert [s["status"] for s in short["stages"]] == ["passed", "unreached", "unreached"]
    assert b"not reached" in run(1, "--test", test, "--ticks", "1")
    failed = report("""local function check()
    assert(false, "deliberate failure")
end
return {[0] = function() check() end, [1] = function() end}""", 1)["test"]
    assert not failed["passed"]
    failure, later = failed["stages"]
    assert failure["status"] == "failed" and later["status"] == "passed"
    error = failure["error"]
    assert error["chunk"] == str(test) and error["line"] == 2, error
    assert "deliberate failure" in error["message"] and "check" in error["traceback"], error
    assert run(1, "--test", test, "--json") == run(1, "--test", test, "--json")
    assert b"deliberate failure" in run(1, "--test", test)

    syntax = report("\nreturn !!)", 1)["test"]["loadError"]
    assert syntax["chunk"] == str(test) and syntax["line"] == 2 and syntax["message"]
    for source in ("", "return 1", "return {}", "return {bad = function() end}",
                   "return {[0] = true}", "return {[-1] = function() end}",
                   "return {[0.5] = function() end}", "return {['1'] = function() end}",
                   "return {[2147483648] = function() end}", "return io.open('file')",
                   "Undeclared = 1", "assert(false, 'top level')"):
        assert report(source, 1)["test"]["loadError"]["message"], source

    invalid = report("return {[0] = function() Contacts.pin('bad') end, [1] = 42}", 1)
    assert invalid["test"]["stages"] == [] and invalid["test"]["loadError"]
    run(2, "--test", root / "missing.lua")
    run(2, "--test")
    run(2, "--test", "--json")
    for args in (["--ticks", "-1"], ["--ticks", "oops"], ["--exercise"], ["--profile"],
                 ["--break-error"], ["--record", root / "out"], ["--replay", test],
                 ["--stock", "off"], ["--debug"], ["--corpus", root], ["--together"],
                 ["--addon", addon], ["--test", test], [addon]):
        message = run(2, "--test", test, *args)
        assert b"--test" in message or b"--ticks" in message, message
    assert not (root / "out").exists()

    resources = here.parents[1] / "resources/emu"
    scenario = report("return {[70] = function() assert(raid.IsExist()) end}", 0,
                      "--fixture", resources / "world_raid.json",
                      "--scenario", resources / "scenario_raidboss.json", "--ticks", "70",
                      "--game-root", root, "--common", root)
    assert scenario["scenario"]["done"] > 0
    assert "test" not in json.loads(run(0, "--json"))
    assert snapshot(addon) == original

    # A passing test cannot mask a failing addon.
    for script, key in [("assert(false)", "loadErrors"),
                        ("common.DelayedCall(1, function() error('late') end)", "handlerErrors")]:
        (addon / "Main.lua").write_text(script, encoding="utf-8")
        result = report("return {[0] = function() assert(true) end}", 1)
        assert result[key] and result["test"]["passed"]


def check_resource_errors(root):
    addon = root / "Resources"
    addon.mkdir()
    (addon / "AddonDesc.(UIAddon).xdb").write_text("""
    <UIAddon><Name>Resources</Name><AutoStart>true</AutoStart>
      <Form href="Main.(WidgetForm).xdb"/>
      <texturesGroups><Item><groupName>Icons</groupName>
        <textures href="Icons.(UIRelatedTextures).xdb"/></Item></texturesGroups>
      <ScriptFileRefs><Item href="Library.lua"/><Item href="Main.lua"/></ScriptFileRefs>
    </UIAddon>""")
    (addon / "Main.(WidgetForm).xdb").write_text("<WidgetForm><Name>Main</Name></WidgetForm>")
    (addon / "Icons.(UIRelatedTextures).xdb").write_text("""
    <UIRelatedTextures><Items><Item><name>UnknownIcon</name>
      <textureItem href="/Interface/Unknown.(UISingleTexture).xdb"/>
    </Item></Items></UIRelatedTextures>""")
    library = addon / "Library.lua"
    library.write_text("")
    main = addon / "Main.lua"
    stage = root / "resources.lua"

    def run(code):
        proc = subprocess.run([editor, "--emulate", addon, "--test", stage, "--ticks", "2",
                               "--json"], capture_output=True, timeout=15)
        result = json.loads(proc.stdout)
        assert proc.returncode == result["exitCode"] == code, result
        return result

    main.write_text("")
    stage.write_text("""return {[1] = function()
        local g = common.GetAddonRelatedTextureGroup("Icons")
        local key = g:HasTexture("UnknowIcon") and "UnknowIcon" or "UnknownIcon"
        assert(apitype(g:GetTexture(key)) == "TextureId")
    end}""")
    assert run(0)["test"]["passed"]

    for call, message in [
        ("mainForm:SetBackgroundColor{a=0}", "Can't get current color (Back layer not exist)"),
        ('common.GetAddonRelatedTextureGroup("Icons"):GetTexture("UnknowIcon")',
         "Can't find related texture with key 'UnknowIcon'"),
    ]:
        stage.write_text("return {[1] = function() end}")
        for script, key in [(f"\n{call}", "loadErrors"),
                            (f"common.DelayedCall(1, function()\n{call}\nend)", "handlerErrors")]:
            main.write_text(script)
            error, = run(1)[key]
            assert Path(error["chunk"]).name == main.name and error["line"] == 2, error
            assert message in error["message"], error
        library.write_text(f'Global("paint", function()\n{call}\nend)')
        main.write_text("paint()")
        error, = run(1)["loadErrors"]
        assert Path(error["chunk"]).name == library.name and error["line"] == 2, error
        assert error["message"] == message, error
        library.write_text("")
        main.write_text("")
        stage.write_text(f"return {{[1] = function()\n{call}\nend}}")
        error = run(1)["test"]["stages"][0]["error"]
        assert error["chunk"] == str(stage) and error["line"] == 2, error
        assert message in error["message"], error

    # A plain Lua error retains the loading chunk and its original diagnostic.
    library.write_text('Global("broken", function()\nlocal value = nil\nreturn value.field\nend)')
    main.write_text("broken()")
    stage.write_text("return {[1] = function() end}")
    error, = run(1)["loadErrors"]
    assert Path(error["chunk"]).name == main.name and error["line"] == 0, error
    assert "Library.lua:3:" in error["message"], error


def check_pointer_and_chat(root):
    # A release over a replacement must not activate either widget.
    addon = root / "Buttons"
    addon.mkdir()
    (addon / "AddonDesc.(UIAddon).xdb").write_text("""
    <UIAddon><Name>Buttons</Name><AutoStart>true</AutoStart>
      <Form href="Main.(WidgetForm).xdb"/>
      <ScriptFileRefs><Item href="Main.lua"/></ScriptFileRefs>
    </UIAddon>""")
    (addon / "Main.(WidgetForm).xdb").write_text("""
    <WidgetForm><Name>Main</Name><PickChildrenOnly>true</PickChildrenOnly>
      <Placement><X><Align>WIDGET_ALIGN_BOTH</Align></X><Y><Align>WIDGET_ALIGN_BOTH</Align></Y></Placement>
      <Children><Item href="A.(WidgetButton).xdb"/><Item href="B.(WidgetButton).xdb"/></Children>
    </WidgetForm>""")
    for name in ("A", "B"):
        (addon / f"{name}.(WidgetButton).xdb").write_text(f"""
        <WidgetButton><Name>{name}</Name><Visible>{str(name == "A").lower()}</Visible>
          <Placement><X><Pos>40</Pos><Size>50</Size></X><Y><Pos>20</Pos><Size>30</Size></Y></Placement>
          <Variants><Item><Reaction>CLICK</Reaction><ReactionOnUp>true</ReactionOnUp></Item></Variants>
        </WidgetButton>""")
    (addon / "Main.lua").write_text("""
        Global("probe", {hits=0, messages={}})
        common.RegisterReactionHandler(function(p)
            probe.hits = probe.hits + 1
            probe.sender = p.sender
            assert(p.active == true)
        end, "CLICK")
        common.RegisterEventHandler(function(p)
            table.insert(probe.messages, p)
        end, "EVENT_CHAT_MESSAGE")
    """)
    stage = root / "phases.lua"
    stage.write_text("""
        local a = mainForm:GetChildChecked("A", false)
        local b = mainForm:GetChildChecked("B", false)
        return {
            [0] = function(ui)
                ui.press(a)
                assert(probe.hits == 0)
                a:Show(false)
                b:Show(true)
            end,
            [1] = function(ui)
                ui.release(b)
                ui.press(b)
                ui.cancel()
                ui.release(b)
                assert(probe.hits == 0)
                ui.press(b)
            end,
            [2] = function(ui)
                assert(probe.hits == 0)
                ui.release(b)
                ui.release(b)
                assert(probe.hits == 1 and probe.sender == "B")
                assert(#probe.messages == 3)
                local first, last, whisper = unpack(probe.messages)
                assert(whisper.chatType == CHAT_TYPE_WHISPER and whisper.isEcho)
                assert(userMods.FromWString(whisper.recipient) == "Guest")
                assert(first.senderId == avatar.GetId() and first.senderUniqueId)
                assert(first.chatType == CHAT_TYPE_PARTY and last.chatType == CHAT_TYPE_GUILD)
                assert(first.chatType ~= last.chatType)
                assert(userMods.FromWString(first.msg):find("example.org", 1, true))
            end
        }
    """)
    chat = here.parent / "sbulatnikov/chat.json"
    args = [editor, "--emulate", addon, "--test", stage, "--ticks", "3", "--scenario"]
    good = subprocess.run([*args, chat, "--json"], capture_output=True, timeout=20)
    assert good.returncode == 0 and json.loads(good.stdout)["test"]["passed"], good
    bad = root / "bad-channel.json"
    bad.write_text(chat.read_text(encoding="utf-8").replace("CHAT_TYPE_PARTY", "CHAT_TYPE_TYPO"),
                   encoding="utf-8")
    assert subprocess.run([*args, bad], capture_output=True, timeout=20).returncode == 2


with tempfile.TemporaryDirectory() as work:
    check(Path(work))
    check_resource_errors(Path(work))
    check_pointer_and_chat(Path(work))

subprocess.run([editor, "--emulate", here.parents[1] / "examples/ReactionProbe",
                "--test", here / "reactions.lua", "--ticks", "6", "--check-frames"],
               check=True, timeout=20)
