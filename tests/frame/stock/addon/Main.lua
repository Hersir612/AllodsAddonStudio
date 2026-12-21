Global("Stock", {})
function Stock.check(myrrhLimit, cellLimit)
    Stock.myrrh = avatar.GetCurrencyValue(avatar.GetCurrencyId("myrrh")).value
    Stock.cells = 0
    for _, id in pairs(containerLib.GetItems(ITEM_CONT_INVENTORY)) do
        if itemLib.GetItemInfo(id).sysName == "Cell" then
            Stock.cells = Stock.cells + itemLib.GetStackInfo(id).count
        end
    end
    Stock.lowMyrrh = myrrhLimit > 0 and Stock.myrrh < myrrhLimit
    Stock.lowCells = cellLimit > 0 and Stock.cells < cellLimit
end
Stock.check(100, 9)
