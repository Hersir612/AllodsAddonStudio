return {
    [0] = function()
        assert(Stock.myrrh == 99 and Stock.cells == 8)
        assert(Stock.lowMyrrh and Stock.lowCells)
        Stock.check(99, 8)
        assert(not Stock.lowMyrrh and not Stock.lowCells)
        Stock.check(100, 0)
        assert(Stock.lowMyrrh and not Stock.lowCells)
    end
}
