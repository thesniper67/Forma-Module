local HS = game:GetService("HttpService")
local inst = resolvePath(path, indices)
if not inst then return HS:JSONEncode({ error = "Instance not found" }) end
local ok, msg = pcall(function() inst:Destroy() end)
if not ok then return HS:JSONEncode({ error = tostring(msg) }) end
return HS:JSONEncode({ ok = true })
