local HS = game:GetService("HttpService")
local inst = resolvePath(path, indices)
if not inst then return HS:JSONEncode({ error = "Instance not found" }) end
local fn, loadErr = loadstring("return " .. expr)
if not fn then return HS:JSONEncode({ error = "Invalid value: " .. tostring(loadErr) }) end
local okv, val = pcall(fn)
if not okv then return HS:JSONEncode({ error = "Invalid value: " .. tostring(val) }) end
local ok, setErr = pcall(function() inst[propName] = val end)
if not ok then return HS:JSONEncode({ error = tostring(setErr) }) end
return HS:JSONEncode({ ok = true })
