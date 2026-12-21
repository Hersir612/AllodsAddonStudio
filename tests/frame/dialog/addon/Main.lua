Global("Dialog", {answers = 0, updates = 0})
common.RegisterEventHandler(function()
    avatar.RequestInteractions()
end, "EVENT_TALK_STARTED")
common.RegisterEventHandler(function()
    Dialog.updates = Dialog.updates + 1
    Dialog.text = userMods.FromWString(avatar.GetInteractorCue().text)
    if Dialog.pending or not avatar.IsInteractorRootCue() then return end
    for index, cue in pairs(avatar.GetInteractorNextCues()) do
        if userMods.FromWString(cue.name) == "Collect" then
            Dialog.pending = true
            common.DelayedCall(60, function()
                Dialog.answers = Dialog.answers + 1
                avatar.SelectInteractorCue(index)
                Dialog.pending = false
            end)
        end
    end
end, "EVENT_INTERACTION_STARTED")
