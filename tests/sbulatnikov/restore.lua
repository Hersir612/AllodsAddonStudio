return {
    [2] = function(ui)
        local x, y = ui.position("Copy")
        assert(x == 75 and y == 253)
    end
}
