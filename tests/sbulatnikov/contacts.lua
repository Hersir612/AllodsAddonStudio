return {
    [1] = function(ui)
        ui.mark()
        local card = assert(MC.Game.TargetRecord())
        assert(card.name == "Mage" and card.a3.s == 987 and card.a3.t == 312)
        assert(card.z3.s == 1610 and card.z3.g == 10 and card.z3.w == 7)
        assert(card.a6 == nil, "the contact inherited the avatar's 6x6 rating")
        ui.limit("matchMaking.GetRatingPvPScoreByUnitId", 3)
        MC.DB.Flush()
        local again = MC.Game.TargetRecord()
        assert(again == card and not MC.DB.IsDirty(), "unchanged ratings rewrote the contact")
    end
}
