-- case services.mail default functions/MailBoxOpen functions/MailBoxClose functions/MailBoxIsActive functions/MailBoxIsInteracting functions/MailBoxGetInfo functions/MailBoxRequestMails functions/MailBoxGetMails functions/MailBoxGetMail functions/MailBoxExtractMailMoney functions/MailBoxExtractMailItems functions/MailBoxReturnMailToSender events/MailBoxActivated events/MailBoxClosed events/MailBoxChangedOnServer
local opened, closed, stale = false, false, false
common.RegisterEventHandler(function() opened = mailBox.IsActive() end, "EVENT_MAILBOX_ACTIVATED")
common.RegisterEventHandler(function() closed = not mailBox.IsActive() end, "EVENT_MAILBOX_CLOSED")
common.RegisterEventHandler(function() stale = mailBox.GetMails() == nil end, "EVENT_MAILBOX_CHANGED_ON_SERVER")
assert(mailBox.IsInteracting() and not mailBox.IsActive() and mailBox.GetMails() == nil)
mailBox.Open()
assert(opened and mailBox.GetInfo().totalMessages == 2)
mailBox.RequestMails(0, 2)
local page = mailBox.GetMails()
local a, b = page[0].mailId, page[1].mailId
assert(a ~= b and page[2] == nil and mailBox.GetMail(a).remainingTime.d == 3)
local money = avatar.GetMoney()
mailBox.ExtractMailMoney(a)
assert(avatar.GetMoney() == money + 5000 and mailBox.GetMail(a).money == 0)
assert(mailBox.GetMail(a).flags.readByOwner and mailBox.GetInfo().unreadMessages == 0)
assert(mailBox.GetMail(a).items[0] and mailBox.ExtractMailItems(a, 0))
assert(not mailBox.GetMail(a).items[0] and not mailBox.ExtractMailItems(a, 0))
assert(mailBox.ReturnMailToSender(b) and stale)
assert(mailBox.GetMails() == nil and mailBox.GetMail(a) == nil)
mailBox.RequestMails(0, 2)
assert(mailBox.GetMails()[0].mailId == a and mailBox.GetInfo().totalMessages == 1)
mailBox.Close()
assert(closed and mailBox.GetMails() == nil)

-- case services.batch default functions/MailBoxRequestMailGroupOperation events/MailBoxServerOperationResult enums/MailServiceReply
mailBox.Open()
mailBox.RequestMails(0, 2)
local first = mailBox.GetMails()[0]
assert(not first.flags.readByOwner)
local result
common.RegisterEventHandler(function(p) result = p.sysResult end, "EVENT_MAILBOX_SERVER_OPERATION_RESULT")
mailBox.RequestMailGroupOperation(CmdMailGroupOperationOperationType_MARKREAD, {first.mailId})
assert(result == "ENUM_MailServiceReply_Succeeded")
mailBox.RequestMails(0, 2)
assert(mailBox.GetMail(first.mailId).flags.readByOwner and mailBox.GetInfo().unreadMessages == 0)

-- case services.bind default functions/BindingGetSections functions/BindingGetSection functions/BindingGetBind functions/BindingRemoveBind functions/BindingApply functions/BindingCancel functions/BindingResetToDefault functions/BindingStartRebind functions/BindingCancelRebind functions/BindingGetRebindKey functions/BindingIsWaitingRebind events/BindingChanged
local section = binding.GetSections()[0]
local name = binding.GetSection(section).bindNames[0]
assert(section == "Movement" and name == "MoveForward")
local function keys() return binding.GetBind(section, name).keys end
local function first() return userMods.FromWString(keys()[0][0]) end
assert(first() == "W" and userMods.FromWString(keys()[1][0]) == "Up")
local changed = false
common.RegisterEventHandler(function() changed = true end, "EVENT_BINDING_CHANGED")
binding.RemoveBind(section, name, 0)
assert(changed and first() == "Up" and not keys()[1])
binding.Cancel()
assert(first() == "W")
binding.RemoveBind(section, name, 0)
binding.Apply()
binding.Cancel()
assert(first() == "Up")
binding.ResetToDefault()
assert(first() == "W")
binding.StartRebind(section, name, 0)
assert(binding.IsWaitingRebind() and binding.GetRebindKey() == nil)
binding.CancelRebind()
assert(not binding.IsWaitingRebind() and first() == "W")

-- case services.options default functions/OptionsGetPageIds functions/OptionsGetGroupIds functions/OptionsGetBlockIds functions/OptionsGetOptionIds functions/OptionsGetCollectionInfo functions/OptionsGetOptionInfo functions/OptionsGetOptionValue functions/OptionsGetOptionIndex functions/OptionsSetOptionIndex functions/OptionsApply functions/OptionsCancel functions/OptionsResetToDefault functions/OptionsPreview functions/OptionsCancelPreview functions/OptionsUpdate events/OptionChanged
local pages = options.GetPageIds()
assert(pages[0] == nil and options.GetCollectionInfo(pages[1]).sysCustomType == "OptionsPageVideo")
local groups = options.GetGroupIds(pages[1])
local blocks = options.GetBlockIds(groups[1])
local ids = options.GetOptionIds(blocks[1])
assert(not groups[0] and not blocks[0] and not ids[0])
local id = ids[1]
local function info() return options.GetOptionInfo(id) end
assert(info().sysCustomId == "VideoQualityPreset" and info().values[0].stringValue == "low")
assert(info().baseIndex == 3 and info().defaultIndex == 2 and info().valueCount == 4)
options.SetOptionIndex(id, 1, false)
local _, applied = options.GetOptionValue(id)
assert(info().currentIndex == 1 and options.GetOptionIndex(id) == 3 and applied == "ultra")
options.Cancel(id)
assert(info().currentIndex == 3)
options.Preview(id)
assert(info().isPreview and options.GetCollectionInfo(pages[1]).isPreview)
options.CancelPreview(id)
assert(not info().isPreview)
local changed
common.RegisterEventHandler(function(p) changed = p.sysCustomId end, "EVENT_OPTION_CHANGED")
options.SetOptionIndex(id, 0)
options.Apply(pages[1])
assert(changed == "VideoQualityPreset" and options.GetOptionIndex(id) == 0)
options.SetOptionIndex(id, 1)
options.Update()
assert(info().currentIndex == 0)
options.ResetToDefault(id)
assert(info().currentIndex == 2 and info().baseIndex == 2)

-- case services.toggle default functions/OptionsSetOptionEnabled functions/OptionsIsOptionEnabled
local key = "VideoFullscreen"
assert(options.IsOptionEnabled(key))
options.SetOptionEnabled(key, false, true)
assert(not options.IsOptionEnabled(key) and options.GetOptionInfo(key).baseIndex == 0)
options.SetOptionEnabled(key, true, true)
assert(options.IsOptionEnabled(key) and options.GetOptionInfo(key).baseIndex == 1)
