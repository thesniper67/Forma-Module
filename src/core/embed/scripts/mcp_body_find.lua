
local args = ...
if args.query == nil and args.class_name == nil then
    return { error = "give query and/or class_name" }
end
local root, err = resolve(args.root)
if not root then return { error = err } end
local q = args.query and string.lower(tostring(args.query)) or nil
local cls = args.class_name and tostring(args.class_name) or nil
local limit = math.clamp(tonumber(args.limit) or 50, 1, 200)
local maxScan = 300000
local out, scanned = {}, 0
for _, d in ipairs(root:GetDescendants()) do
    scanned += 1
    if scanned > maxScan then break end
    if (not q or string.find(string.lower(d.Name), q, 1, true)) and (not cls or d:IsA(cls)) then
        out[#out + 1] = { name = d.Name, class = d.ClassName, full_name = d:GetFullName(), path = pathOf(d) }
        if #out >= limit then break end
    end
end
return { matches = out, scanned = scanned, truncated = (#out >= limit) or (scanned > maxScan) }
