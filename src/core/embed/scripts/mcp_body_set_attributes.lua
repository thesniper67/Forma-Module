
local args = ...
if type(args.path) == "nil" then return { error = "path is required" } end
if type(args.attributes) ~= "table" then return { error = "attributes object is required" } end
local inst, err = resolve(args.path)
if not inst then return { error = err } end
local existing = {}
pcall(function() existing = inst:GetAttributes() end)
local sensitive = false
local keys, count = {}, 0
local risky = { "admin", "owner", "permission", "role", "script", "internal" }
for k, raw in pairs(args.attributes) do
    if type(k) ~= "string" or k == "" or #k > 100 then
        return { error = "attribute names must be strings of 1-100 characters" }
    end
    if string.sub(k, 1, 2) == "__" then return { error = "attribute name is reserved: " .. k } end
    local lower = string.lower(k)
    for _, word in ipairs(risky) do
        if string.find(lower, word, 1, true) then sensitive = true end
    end
    if existing[k] ~= nil then sensitive = true end
    count += 1
    if count > 32 then return { error = "too many attributes (max 32)" } end
    keys[#keys + 1] = k
end
if count == 0 then return { error = "attributes object is empty" } end
if sensitive and args.confirm ~= true then
    return { error = "attribute write is sensitive (replaces existing or uses a reserved name); pass confirm=true",
             requires_confirmation = true }
end
local changed = {}
for _, k in ipairs(keys) do
    local decoded, value = pcall(decodeValue, args.attributes[k])
    if not decoded then
        return { error = tostring(value), failed_attribute = k, changed = changed }
    end
    local okSet, setErr = pcall(function() inst:SetAttribute(k, value) end)
    if not okSet then
        return { error = tostring(setErr), full_name = inst:GetFullName(), failed_attribute = k, changed = changed }
    end
    changed[#changed + 1] = k
end
local current = {}
pcall(function()
    for _, k in ipairs(changed) do current[k] = ser(inst:GetAttribute(k)) end
end)
return {
    ok = true,
    full_name = inst:GetFullName(),
    class = inst.ClassName,
    attributes = current,
    changed = changed,
    confirmed = sensitive,
}
