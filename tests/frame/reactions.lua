-- Exercise the same controls as the in-client ReactionProbe.
local events = {}
local function record(p)
    events[#events + 1] = {p.name, p.sender, p.active, p.count}
end
for _, name in ipairs({"RP_Left", "RP_Right", "RP_Middle"}) do
    common.RegisterReactionHandler(record, name)
end

local function expect(name, sender)
    assert(#events == 1, "expected one reaction, got " .. #events)
    local e = table.remove(events)
    assert(e[1] == name and e[2] == sender)
    assert(e[3] == true, sender .. " active=" .. tostring(e[3]))
    assert(e[4] == 0, sender .. " count=" .. tostring(e[4]))
end

return {
    [1] = function(ui)
        ui.press("Down")
        expect("RP_Left", "Down")
    end,
    [2] = function(ui)
        ui.release("Down")
        ui.press("Up")
        assert(#events == 0)
    end,
    [3] = function(ui)
        assert(#events == 0)
        ui.release("Up")
        expect("RP_Left", "Up")
        ui.press("Up")
        ui.release("Down")
        assert(#events == 0)
    end,
    [4] = function(ui)
        ui.click("Drag")
        expect("RP_Left", "Drag")
        local x = ui.position("Drag")
        -- Drop inside the original button. Moving off it would mask a pending click.
        ui.drag("Drag", 30, 0)
        local moved = ui.position("Drag")
        assert(moved > x, "drag did not move the button")
        ui.beginDrag("Drag", 30, 0)
        ui.cancel()
        assert(ui.position("Drag") == moved, "cancel did not restore the button")
        ui.release("Drag")
        assert(#events == 0)
    end,
    [5] = function(ui)
        for _, name in ipairs({"Down", "Up"}) do
            ui.rightClick(name)
            expect("RP_Right", name)
            ui.middleClick(name)
            expect("RP_Middle", name)
        end
    end
}
