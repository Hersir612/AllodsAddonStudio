"""Activate the commented examples in the pinned Alfa-ao/var_dump UnitTest.lua.

Run through run.sh. Each case gets its own addon VM and an unmodified var_dump.
The line numbers refer to the upstream file at the commit in revisions.txt.
"""
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


# Expected first argument of each dump. Load existing worlds with the required
# inventory, battlefield or regalia for examples that need them.
# These are smoke checks, not a reference for the contents of the game's world.
TYPES = {
    9: "table", 15: "table", 21: "table", 27: "ValuedText", 37: "AbilityId",
    42: "BattlegroundMarkId", 47: "number", 54: "CharacterClassId", 60: "CharacterFormId",
    66: "CurrencyId", 71: "FactionId", 77: "table", 84: "table", 89: "nil", 94: "table",
    99: "table", 104: "table", 109: "table", 114: "table", 120: "table",
    125: "table", 131: "table", 136: "table", 142: "table", 149: "table",
    154: "table", 162: "table", 167: "OrderBonusId", 173: "table", 178: "table",
    185: "FormSafe", 186: "FormSafe", 190: "FactoryCacheSafe", 191: None, 196: "thread",
    201: "table", 206: "table", 211: "table", 216: "number", 218: "table",
    229: "table", 234: "table", 291: "string", 299: "string", 306: "string",
}
FIXTURES = {42: "yar", 66: "purgatory", 173: "vessel", 206: "merchant", 211: "merchant"}
SETUP = {
    173: """local item = avatar.GetInventoryItemId(1)
        assert(craft.SetReforgeRecipe(craft.GetReforgeInfo(item, true).recipe, item))""",
}
# Extra checks for cases where a type alone cannot distinguish a useful dump.
CHECK = {
    9: 'assert(apitype(first[1]) == "ForgeRecipeId")',
    15: 'assert(apitype(first[1]) == "SpellId")',
    27: 'assert(apitype(second) == "RelatedTextsLua")',
    47: 'assert(apitype(second.buffId) == "BuffId")',
    77: 'assert(apitype(first.category.categoryId) == "UnlockCategoryId")',
    84: 'assert(apitype(first[1]) == "CheckRoomCategoryId")',
    94: 'assert(apitype(first[1]) == "GoalId")',
    99: 'assert(apitype(first[1]) == "InstancedEventCategoryId")',
    104: 'assert(apitype(first.groupEventResource) == "InstancedEventResourceId")',
    109: 'assert(apitype(first[0]) == "InterfaceMapMarkerId")',
    114: 'assert(apitype(first[0]) == "ItemCategoryId")',
    120: 'assert(apitype(first[0]) == "MapModifierId")',
    131: 'assert(apitype(first[1]) == "ShipSkinId")',
    142: 'assert(apitype(first[1]) == "TutorialCategoryId" and apitype(second[1]) == "TutorialId")',
    149: 'assert(apitype(first[0]) == "VariableId")',
    154: """assert(first.d.a == first and result:find("*RECURSION*", 1, true))
        assert(result:find("rrr", 1, true))""",
    162: 'assert(apitype(first[0]) == "ItemClassId")',
    173: 'assert(apitype(first.recipe) == "ReforgeResourceId" and first.itemId ~= nil)',
    201: 'assert(apitype(first[1]) == "TitleId" and ENUM_PLAYER_REGALIA_TITLE == 0)',
    206: 'assert(apitype(first[1]) == "BannerId")',
    211: 'assert(apitype(first[1]) == "PortraitId")',
    216: 'assert(apitype(second) == "GuildRankId")',
    218: 'assert(result:find("WidgetPlacementLua", 1, true))',
    229: 'assert(first.isVendor and first.interactorId == avatar.GetInterlocutor())',
    234: 'assert(first.cursorPosX == 50 and first.cursorPosY == 10)',
    291: 'assert(second == nil and third == nil)',
    299: 'assert(type(second) == "userdata" and apitype(second) == "UniqueId")',
    306: 'assert(second == nil)',
}
# A synthetic event exercises the original handler, not a physical mouse click.
TRIGGER = {
    229: """for _, id in ipairs(avatar.GetUnitList()) do
        if object.GetName(id) == userMods.ToWString("Торговец Ждан") then
            avatar.StartInteract(id)
            avatar.RequestInteractions()
            break
        end
    end""",
    234: '''common.SendEvent("EVENT_VALUED_OBJECT_CLICKED",
        {cursorPosX=50, cursorPosY=10, kbFlags=0, mouseButton=0, widget=mainForm})''',
}
# The sample leaves "test" undefined. Explicit CSS loading was postponed in 18.0.
MISSING = {89: ["test"], 306: ["common.LoadCustomCss"]}


def extract(source):
    examples = {}
    pattern = r"^--(?:\[\[([\s\S]*?)\]\]|((?:\?\?\?)?var_dump\(.*))"
    for match in re.finditer(pattern, source, re.MULTILINE):
        body = (match[1] or match[2]).strip()
        # The large table and release notes also include pasted console output.
        if body and not body.startswith(("table(", "function(", "userdata(")):
            line = source.count("\n", 0, match.start()) + 1
            examples[line] = body.removeprefix("???")
    if examples.keys() != TYPES.keys():
        raise ValueError(f"Unexpected UnitTest.lua lines: {examples.keys() ^ TYPES.keys()}")
    return examples


def frame_test(line, body):
    if line == 191:  # The second cache example uses common.LogInfo directly.
        return f'''return {{[0]=function()
{body}
assert(apitype(cache) == "FactoryCacheSafe")
end}}'''
    return f'''
local original = var_dump
local calls = 0
local function var_dump(...)
    local first, second, third = ...
    local result = original(...)
    assert(type(result) == "string" and result:find("BEGIN") and result:find("END"))
    assert(apitype(first) == "{TYPES[line]}", "unexpected type " .. apitype(first))
    {CHECK.get(line, "")}
    calls = calls + 1
end
return {{
    [0] = function()
        __CONFIG_VAR_DUMP.DEBUG.returnDump = true
        {SETUP.get(line, "")}
        {body}
        {TRIGGER.get(line, "")}
    end,
    [3] = function() assert(calls > 0, "example did not call var_dump") end
}}
'''


def peer_example(addon, peer, sandbox, test):
    # --together loads the scripts of both addons. Run the assertions at load
    # time in a temporary copy so the sample can access LibreAlchemyV2's form.
    source = addon / "UnitTest.lua"
    original = source.read_bytes()
    source.write_bytes(original + f"""
local frames = (function()
{test}
end)()
frames[0]()
frames[3]()
""".encode())
    try:
        process = subprocess.run([
            *sandbox, "--ro-bind", peer, "/addons/LibreAlchemyV2",
            "--ro-bind", addon, "/addons/var_dump",
            "/aas", "--emulate", "--together", "--addon", "/addons/LibreAlchemyV2",
            "--addon", "/addons/var_dump", "--common", "/common", "--ticks", "5", "--json"
        ], stdin=subprocess.DEVNULL, capture_output=True, timeout=30)
        data = json.loads(process.stdout)
        if (process.returncode or data["errors"] or len(data["addons"]) != 2
                or data["addons"][1]["scriptsRun"] != 2 or data["addons"][1]["unimplemented"]):
            print("UnitTest.lua:185", data, process.stderr.decode(errors="replace"))
            return False
        return True
    finally:
        source.write_bytes(original)


def run(addon, peer, sandbox):
    cases = extract((addon / "UnitTest.lua").read_text(encoding="utf-8"))
    script = addon.parent / "probe.lua"
    descriptor = addon / "AddonDesc.(UIAddon).xdb"
    original = descriptor.read_bytes()
    form = addon / "Main.(WidgetForm).xdb"
    # The upstream addon is formless. Add a form only for examples that need one.
    failures = []
    for line, body in cases.items():
        test = frame_test(line, body)
        script.write_text(test, encoding="utf-8")
        if "mainForm" in test:
            form.write_text("<WidgetForm><Name>Main</Name></WidgetForm>", encoding="utf-8")
            descriptor.write_bytes(original.replace(
                b"<ScriptFileRefs>", b'<Form href="Main.(WidgetForm).xdb"/><ScriptFileRefs>'))
        else:
            descriptor.write_bytes(original)
            form.unlink(missing_ok=True)
        if line == 185:
            if not peer_example(addon, peer, sandbox, test):
                failures.append(line)
            continue
        fixture = []
        if line in FIXTURES:
            world = Path(__file__).resolve().parents[2] / "resources/emu" / f"world_{FIXTURES[line]}.json"
            fixture = ["--ro-bind", world, "/world.json"]
        process = subprocess.run([
            *sandbox, *fixture, "--ro-bind", addon, "/addons/var_dump", "--ro-bind", script, "/probe.lua",
            "/aas", "--emulate", "/addons/var_dump", "--common", "/common",
            *(["--fixture", "/world.json"] if fixture else []),
            "--ticks", "5", "--test", "/probe.lua", "--json"
        ], stdin=subprocess.DEVNULL, capture_output=True, timeout=30)
        data = json.loads(process.stdout)
        if (process.returncode or data["loadErrors"] or data["handlerErrors"]
                or data["scriptsMissing"] or data["unimplemented"] != MISSING.get(line, [])
                or not data["test"]["passed"]):
            failures.append(line)
            print(f"UnitTest.lua:{line}", data, process.stderr.decode(errors="replace"))
    print(f"var_dump: {len(cases) - len(failures)}/{len(cases)} examples passed")
    if failures:
        raise SystemExit(f"Failing UnitTest.lua lines: {failures}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        source = Path(sys.argv[1])
        run(shutil.copytree(source, Path(work) / "var_dump"), source.parent / "LibreAlchemyV2",
            sys.argv[2:])
