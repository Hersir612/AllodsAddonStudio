return {
    [1] = function()
        local page = options.GetPageIds()[1]
        local group = options.GetGroupIds(page)[1]
        local block = options.GetBlockIds(group)[1]
        local id = options.GetOptionIds(block)[1]
        local original = options.GetOptionIndex(id)
        assert(original ~= 0)
        SetOptionIndex(id, 0)
        assert(options.GetOptionIndex(id) == 0)
        SetOptionIndex(id, original)
        assert(options.GetOptionIndex(id) == original)

        local effects = "InterfaceEnemyFxTransparency"
        assert(ReadGameSettings().effectTransTxt == "100")
        assert(options.GetOptionIndex(effects) == 9)
        OnBattleChanged(true)
        assert(options.GetOptionIndex(effects) == 2)
        OnBattleChanged(false)
        assert(options.GetOptionIndex(effects) == 9)
    end
}
