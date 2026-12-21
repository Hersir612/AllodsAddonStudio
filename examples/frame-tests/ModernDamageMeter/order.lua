return {
    [0] = function()
        local first = MDM:GetOrderNumber()
        assert(MDM:GetOrderNumber() > first, "events in the same frame need a stable order")
    end
}
