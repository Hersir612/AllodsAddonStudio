return {
    [0] = function()
        avatar.StartInteract(avatar.GetTarget())
        common.SendEvent("EVENT_INTERACTION_STARTED", {})
    end,
    [1] = function()
        assert(Dialog.updates == 2 and Dialog.text == "Choose")
        assert(Dialog.pending and Dialog.answers == 0)
    end,
    [2] = function()
        assert(Dialog.text == "Received" and not Dialog.pending)
    end,
    [4] = function()
        assert(Dialog.answers == 1 and Dialog.updates == 3)
    end
}
