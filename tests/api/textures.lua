-- case textures.resource default types/TextureId functions/ResourceIdGetInfo functions/ResourceIdGetPath functions/ResourceIdGetIntId functions/ResourceIdIsEqual functions/ResourceIdGetInstanceId
local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)
local red, blue = itemLib.GetIcon(bag[0]), itemLib.GetIcon(bag[1])
local copy = itemLib.GetItemInfo(bag[0]).icon
assert(apitype(red) == 'TextureId' and type(red:GetInfo()) == 'table')
assert(red:GetPath() == '/Interface/Icons/Misc/Potions/BigBottleRed.(UITexture).xdb')
assert(blue:GetPath() == '/Interface/Icons/Misc/Potions/BigBottleBlue.(UITexture).xdb')
assert(red:GetIntId() == nil and red:GetPath() == copy:GetPath())
assert(red == copy and copy:IsEqual(red) and not red:IsEqual(blue))
assert(not red:IsEqual(itemLib.GetResourceId(bag[0])))
local key = red:GetInstanceId()
assert(type(key) == 'userdata' and key ~= red and key ~= blue:GetInstanceId())
local index = {[key] = 'red'}
assert(index[copy:GetInstanceId()] == 'red')
local symbolic = itemLib.GetActivators(bag[7])[0].image
assert(symbolic:GetPath() == nil and symbolic:GetInstanceId() ~= key)
assert(symbolic:GetInstanceId() == itemLib.GetActivators(bag[7])[0].image:GetInstanceId())
