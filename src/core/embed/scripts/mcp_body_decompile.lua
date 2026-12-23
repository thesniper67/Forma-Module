
local args = ...
local inst, err = resolve(args.path)
if not inst then return { error = err } end
if not inst:IsA("LuaSourceContainer") then return { error = "not a script: " .. inst.ClassName } end
if type(decompile) ~= "function" then return { error = "decompile is unavailable in this environment" } end
local ok, src = pcall(decompile, inst)
if not ok then return { error = tostring(src) } end
src = tostring(src)
local limit = math.clamp(tonumber(args.max_chars) or 200000, 1000, 1000000)
local truncated = #src > limit
if truncated then src = string.sub(src, 1, limit) end
return { full_name = inst:GetFullName(), class = inst.ClassName, source = src, truncated = truncated }
