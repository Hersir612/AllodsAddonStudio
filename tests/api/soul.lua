-- case soul.graph default functions/SoulProgressLibGetTalentGraph types/SocketId
local graph = soulProgressLib.GetTalentGraph()
assert(graph.version == 4 and #graph.nodes == 4 and #graph.edges == 4)
local root, rare, epic, legendary = unpack(graph.nodes)
assert(root.start == true and root.id == 1 and root.x == 0 and root.y == 0)
assert(rare.start == false and rare.id == 2 and rare.x == 40 and rare.y == 0)
assert(root.socket == nil and epic.socket == nil)
assert(graph.edges[1].firstNodeId == root.id and graph.edges[1].secondNodeId == rare.id)
assert(rare.quality == ITEM_QUALITY_RARE and legendary.quality == ITEM_QUALITY_LEGENDARY)
assert(apitype(rare.socket) == 'SocketId' and apitype(legendary.socket) == 'SocketId')
assert(rare.socket == soulProgressLib.GetTalentGraph().nodes[2].socket)
local a, b = rare.socket:GetInfo(), legendary.socket:GetInfo()
assert(a.quality == rare.quality and b.quality == legendary.quality)
assert(a.gemSlot == 1 and b.gemSlot == 2)

-- case soul.experience default functions/SoulProgressLibGetInfo functions/SoulProgressLibGetCurrentExperience functions/SoulProgressLibGetMaxLevel functions/SoulProgressLibGetSoulLevelForExperience functions/SoulProgressLibGetExperienceBySoulLevel functions/SoulProgressLibGetRerollPrice functions/SoulProgressLibGetTipProgressGain
local soul = soulProgressLib
local info = soul.GetInfo()
assert(info.minSoulExpLevel == 20 and apitype(info.talentCurrency) == 'CurrencyId')
assert(soul.GetMaxLevel() == 100 and soul.GetRerollPrice() == 250000)
assert(apitype(soul.GetTipProgressGain()) == 'ValuedText')
local xp = soul.GetCurrentExperience()
assert(xp == 8600)
local level = soul.GetSoulLevelForExperience(xp)
assert(level >= 0 and level < soul.GetMaxLevel() and level == math.floor(level))
local threshold = soul.GetExperienceBySoulLevel(level)
assert(threshold <= xp and xp < soul.GetExperienceBySoulLevel(level + 1))
assert(soul.GetSoulLevelForExperience(threshold) == level)
assert(soul.GetSoulLevelForExperience(threshold - 1) == level - 1)

-- case soul.selection default functions/SoulProgressLibGetSelectedTalents functions/SoulProgressLibSelectSoulTalents functions/SoulProgressLibRerollSoulTalents events/SoulProgressTalentsChanged
local soul = soulProgressLib
local changes = 0
common.RegisterEventHandler(function() changes = changes + 1 end, 'EVENT_SOUL_PROGRESS_TALENTS_CHANGED')
local before = soul.GetSelectedTalents()
assert(#before == 2 and before[1] == 1 and before[2] == 2)
assert(select('#', soul.SelectSoulTalents({1, 3, 3, [0] = 4, extra = 2})) == 0)
local after = soul.GetSelectedTalents()
assert(changes == 1 and #after == 2 and after[1] == 1 and after[2] == 3)
soul.SelectSoulTalents({1, 3})
assert(changes == 1)
assert(select('#', soul.RerollSoulTalents()) == 0)
local reset = soul.GetSelectedTalents()
assert(changes == 2 and #reset == 1 and reset[1] == 1)
