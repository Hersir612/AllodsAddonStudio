return {
    [1] = function()
        local ship = hangar.GetActiveShip()
        assert(ship and transport.CanDrawInterface(ship))
        local hp = assert(object.GetHealthInfo(ship))
        assert(hp.value == 21000 and hp.limit == 24000 and hp.valuePercents == 87)
        -- A ship without devices exercises the full HUD update.
        GetShipData(hangar.GetShips()[2])
        assert(not Insight:IsVisible() and not TCount:IsVisible())

        -- The active ship has a bow cannon. DeviceCreate only handles
        -- port and starboard cannons (AAS #5), after colouring the hull.
        local ok, err = pcall(GetShipData, ship)
        assert(not ok and err:find("attempt to index a nil value", 1, true), tostring(err))
        local hull = Ship:GetChildChecked("Ship", false)
        assert(math.abs(hull:GetBackgroundColor().r - 0.13) < 0.005)
        assert(ShipId == ship and Ship:IsVisible())
        hull:Show(false)
        ShipHealthChanged({id = ship})
        assert(hull:IsVisible())
        assert(not ShipContainer:GetChildChecked("noShipHeader", false):IsVisible())
    end,
    [2] = function()
        device.NavigatorZoom(nil)
        AvatarShip()
        assert(not Ship:IsVisible())
        assert(ShipContainer:GetChildChecked("noShipHeader", false):IsVisible())
        common.SendEvent("CONFIG_INIT_EVENT", {})
    end
}
