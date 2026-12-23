
local args = ...
local inst, err = resolve(args.path)
if not inst then return { error = err } end
local names = args.properties
if type(names) ~= "table" or #names == 0 then names = { "Name", "ClassName", "Parent" } end
local props, errs = {}, {}
for _, n in ipairs(names) do
    local ok, v = pcall(function() return inst[tostring(n)] end)
    if ok then props[tostring(n)] = ser(v) else errs[tostring(n)] = tostring(v) end
end
local attrs = {}
pcall(function() for k, v in pairs(inst:GetAttributes()) do attrs[k] = ser(v) end end)
local tags = {}
pcall(function() tags = inst:GetTags() end)
return { full_name = inst:GetFullName(), class = inst.ClassName, properties = props,
         property_errors = errs, attributes = attrs, tags = tags }
