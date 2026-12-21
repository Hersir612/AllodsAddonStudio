"""Exercise AOPanel startup, registration, clicks and live slot replacement."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile


PANELS = ("AOPanel", "AOPanelMod", "AOPanelModFetish")
ORDERS = ("absent", "early", "loaded", "late")


def fixture(root, name, order, client):
    panel = root / name
    panel.mkdir(exist_ok=True)
    form = '<Form href="Form.(WidgetForm).xdb"/>' if order == "slot" else ""
    (panel / "AddonDesc.(UIAddon).xdb").write_text(f"""
    <UIAddon><Name>{name}</Name><AutoStart>true</AutoStart>
      <ScriptFileRefs><Item href="Panel.lua"/></ScriptFileRefs>
      {form}
    </UIAddon>""")
    if order == "slot":
        live_panel(panel, client)
        return panel
    # START is queued until the next step. "loaded" advertises only through
    # GetAddonInfo until the restart, so missing startup discovery is visible.
    announce = {
        "early": "start()",
        "loaded": "",
        "late": "common.DelayedCall(2000, start)",
    }[order]
    (panel / "Panel.lua").write_text("""
        local registrations = 0
        local function start() common.SendUserModsEvent("AOPANEL_START", {}) end
        common.RegisterEventHandler(function(p)
            assert(type(p.name) == "string" and p.name ~= "" and p.sysName == p.name,
                   "invalid AOPanel name")
            assert(p.param and p.param.ptype == "button" and p.param.size > 0,
                   "invalid AOPanel button")
            registrations = registrations + 1
        end, "AOPANEL_SEND_ADDON")
    """ + announce + """
        common.DelayedCall(3000, function()
            assert(registrations > 0, "missing initial registration")
            registrations = 0
            start()
        end)
        common.DelayedCall(3800, function()
            assert(registrations == 1, "expected exactly one registration after restart")
        end)
    """)
    return panel


# The real UI callbacks can be observed through the addon's exported Lua table.
# No production script or descriptor is edited for the probe.
PROBES = {
    # addon: (UI, standalone control, left action, right action)
    "BestAutoAccept": ("BAA.UI", "BAAHost", "ToggleWindow", "OnPause"),
    "MyContacts": ("MC.UI", "MCHost", "ToggleWindow", "OnButtonTarget"),
    "MyLabs": ("ML.UI", "MLHost", "ToggleWindow", ""),
    "MyrrhAlert": ("MA.UI", "MAButton", "ShowWindow", ""),
    "StatsCopy": ("SC.UI", "Copy", "onClick", ""),
    "TrackLink": ("TL", "Launch", "", ""),
}


def live_panel(panel, client):
    """Observe the addon through its actual form, without patching its scripts."""
    links = []
    for child in ("MainPanel", "SettingsMain", "Prototype"):
        filename = f"{child}.(WidgetPanel).xdb"
        links.append(f'<Item href="{filename}"/>')
        (panel / filename).write_text(f"<WidgetPanel><Name>{child}</Name></WidgetPanel>")
    (panel / "Form.(WidgetForm).xdb").write_text(f"""
    <WidgetForm><Name>Panel</Name><Children>{''.join(links)}</Children></WidgetForm>""")
    (panel / "Panel.lua").write_text(f"""
        local name, host = "{client}", "{PROBES[client][1]}"
    """ + """
        local main = mainForm:GetChildChecked("MainPanel")
        local settings = mainForm:GetChildChecked("SettingsMain")
        local prototype = mainForm:GetChildChecked("Prototype"):GetWidgetDesc()
        local descriptor, slot, icon, before
        local registrations = 0
        common.RegisterEventHandler(function(p)
            assert(p.name == name and p.sysName == name, "wrong panel sender")
            registrations = registrations + 1
            if name == "TrackLink" or name == "StatsCopy" then
                local label = name == "TrackLink" and "TL" or "SC"
                assert(userMods.FromWString(p.param.header.val) == label, "panel label")
            else
                assert(p.param.icon:IsValid(), "missing icon")
                descriptor = p.param.icon:GetWidgetDesc()
            end
        end, "AOPANEL_SEND_ADDON")
        local function standalone(expected, reason)
            local f = common.GetAddonMainForm("UserAddon/" .. name)
            assert(f:GetChildChecked(host, true):IsVisible() == expected, reason)
        end
        local function create()
            slot = main:CreateChildByDesc(prototype)
            slot:SetName(name)
            slot:Show(true)
            if descriptor then
                icon = slot:CreateChildByDesc(descriptor)
                icon:SetName(name .. "icon")
                icon:Show(true)
            end
            settings:Show(not settings:IsVisible())
        end
        common.DelayedCall(1500, function()
            assert(registrations > 0, "missing initial registration")
            standalone(true, "excluded at login")
            create()
        end)
        common.DelayedCall(2800, function()
            standalone(false, "new slot was not discovered")
            main:Show(false)
        end)
        common.DelayedCall(3100, function()
            standalone(false, "hiding the panel disabled the slot")
            main:Show(true)
        end)
        common.DelayedCall(3400, function() slot:Show(false) end)
        common.DelayedCall(3700, function()
            standalone(true, "standalone button not restored")
            slot:Show(true)
        end)
        common.DelayedCall(4100, function()
            standalone(false, "slot not re-enabled")
            if name == "BestAutoAccept" then
                before = assert(icon:GetBackgroundTexture(), "missing initial texture")
                common.SendUserModsEvent("AOPANEL_BUTTON_RIGHT_CLICK", {sender=name})
            end
        end)
        common.DelayedCall(4500, function()
            if name == "BestAutoAccept" then
                local after = assert(icon:GetBackgroundTexture(), "missing pause texture")
                assert(after ~= before, "copied icon did not follow pause")
            end
            slot:DestroyWidget()
            create()
        end)
        common.DelayedCall(5900, function()
            standalone(false, "visible replacement")
            if name == "BestAutoAccept" then
                assert(icon:GetBackgroundTexture() ~= nil, "replacement icon not painted")
            end
            slot:Show(false)
        end)
        common.DelayedCall(6300, function()
            standalone(true, "missing subscription on replacement")
            common.SendUserModsEvent("SCRIPT_AOUI_SLOT_CHECKED", {})
        end)
    """, encoding="utf-8")


def lifecycle(editor, addon, common, panel, root):
    name = addon.name
    ui, host, left, right = PROBES[name]
    spec = root / "lifecycle.lua"
    spec.write_text(f"""
local UI, host, name = {ui}, "{host}", "{name}"
local panel = "UserAddon/{panel}"
local send = common.SendUserModsEvent
local function state(who, value)
    send("EVENT_ADDON_LOAD_STATE_CHANGED", {{name=who, state=value}})
end
local function clicks(sender)
    for _, button in ipairs({{"LEFT","RIGHT"}}) do
        send("AOPANEL_BUTTON_" .. button .. "_CLICK", {{sender=sender, kbFlags=5}})
    end
end
local left, right, registered, flags = 0, 0, 0, nil
local widget, window
return {{
  [60] = function(input)
    if name == "TrackLink" then
        window = mainForm:GetChildChecked("Window", true)
        assert(not window:IsVisible(), "unexpected open window")
    else
        UI["{left}"] = function() left = left + 1 end
    end
    if "{right}" ~= "" then UI["{right}"] = function() right = right + 1 end end
    common.RegisterEventHandler(function(p)
        if p.sender == name then flags = p.kbFlags end
    end, "AOPANEL_BUTTON_RIGHT_CLICK")
    common.RegisterEventHandler(function(p)
        assert(p.name == name and p.sysName == name)
        registered = registered + 1
    end, "AOPANEL_SEND_ADDON")
    if host ~= "" then
        widget = mainForm:GetChildChecked(host, true)
        assert(widget:IsVisible(), "standalone button initially hidden")
    end
    if name == "StatsCopy" then
        input.beginDrag(host, 40, 30)
        assert(DnD.IsDragging(), "no active drag")
    end
    send("AOPANEL_START", {{}})
  end,
  [64] = function()
    assert(registered == 1, "initial registration")
    if widget then assert(not widget:IsVisible(), "standalone button still visible") end
    if name == "StatsCopy" then assert(not DnD.IsDragging(), "drag not cancelled") end
    state(panel, ADDON_STATE_LOADED)
    -- A standalone press before the panel appeared is outside this check.
    left, right = 0, 0
    clicks("ForeignAddon")
  end,
  [68] = function()
    assert(registered == 1, "duplicate registration on LOADED")
    assert(left == 0 and right == 0, "accepted foreign sender")
    if window then assert(not window:IsVisible(), "foreign sender opened window") end
    clicks(name)
    send("AOPANEL_START", {{}})
  end,
  [72] = function()
    if window then
        assert(window:IsVisible(), "left click did not open window")
    else
        assert(left == 1 and right == ("{right}" ~= "" and 1 or 0), "click count")
    end
    assert(flags == 5, "lost kbFlags")
    assert(registered == 2, "restart registration")
    state("UserAddon/Other", ADDON_STATE_UNLOADING)
  end,
  [75] = function()
    if widget then assert(not widget:IsVisible(), "foreign unload") end
    state(panel, ADDON_STATE_UNLOADING)
  end,
  [78] = function()
    if widget then assert(widget:IsVisible(), "button not restored") end
    state(panel, ADDON_STATE_LOADED)
  end,
  [82] = function() assert(registered == 3, "missing registration after reload") end
}}
""", encoding="utf-8")
    command = [editor, "--emulate", addon, "--test", spec, "--ticks", "83", "--json"]
    if common:
        command.extend(["--common", common])
    result = subprocess.run(command, capture_output=True, timeout=120)
    report = json.loads(result.stdout)
    errors = report.get("loadErrors", []) + report.get("handlerErrors", [])
    test = report.get("test", {})
    if test.get("loadError"):
        errors.append(test["loadError"])
    errors.extend(stage["error"] for stage in test.get("stages", []) if "error" in stage)
    return dict(panel=panel, order="lifecycle", passed=result.returncode == 0 and not errors,
                errors=errors)


def matrix(editor, addon, common=None):
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for name in PANELS:
            if addon.name in PROBES:
                rows.append(lifecycle(editor, addon, common, name, Path(tmp)))
            orders = ORDERS
            if name == "AOPanelModFetish" and addon.name in PROBES:
                orders += ("slot",)
            for order in orders:
                members = [addon]
                if order != "absent":
                    panel = fixture(Path(tmp), name, order, addon.name)
                    members.insert(1 if order == "late" else 0, panel)
                ticks = "205" if order == "slot" else "150"
                cmd = [editor, "--emulate", "--together", "--ticks", ticks, "--json"]
                if common:
                    cmd.extend(["--common", common])
                for path in members:
                    cmd.extend(["--addon", path])
                result = subprocess.run(cmd, capture_output=True, timeout=120)
                try:
                    report = json.loads(result.stdout)
                except ValueError:
                    raise RuntimeError((result.stdout + result.stderr).decode(errors="replace"))
                errors = list(report.get("errors", []))
                for member in report.get("addons", []):
                    errors.extend(member.get("loadErrors", []))
                    errors.extend(member.get("handlerErrors", []))
                registrations = sum(
                    item["times"] for item in report.get("crossings", [])
                    if item["event"] == "AOPANEL_SEND_ADDON" and item["to"] == name
                )
                if order == "slot" and not any(
                    item["event"] == "SCRIPT_AOUI_SLOT_CHECKED" and item["to"] == name
                    for item in report.get("crossings", [])
                ):
                    errors.append("live slot check did not finish")
                rows.append(dict(panel=name, order=order, registrations=registrations,
                                 passed=result.returncode == 0 and not errors, errors=errors))
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("editor", type=Path)
    parser.add_argument("addon", type=Path)
    parser.add_argument("--common", type=Path)
    args = parser.parse_args()
    checks = matrix(args.editor.resolve(), args.addon.resolve(), args.common)
    print(json.dumps(checks, ensure_ascii=False, indent=2))
    raise SystemExit(0 if all(row["passed"] for row in checks) else 1)
