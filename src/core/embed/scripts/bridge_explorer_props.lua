local HS = game:GetService("HttpService")
local inst = resolvePath(path, indices)
if not inst then return HS:JSONEncode({ error = "Instance not found" }) end
local out = {}
local seen = {}
local okp, props = pcall(function() return getproperties(inst) end)
if okp and type(props) == "table" then
    local names = {}
    for k, _ in pairs(props) do
        if type(k) == "string" and k ~= "Parent" then names[#names + 1] = k end
    end
    table.sort(names)
    for _, n in ipairs(names) do
        local v = props[n]
        local t = typeof(v)
        local item = { name = n, kind = t }
        if t == "boolean" then item.value = v; item.text = tostring(v)
        elseif t == "number" then item.value = v; item.text = tostring(v)
        elseif t == "string" then item.value = v; item.text = v
        elseif t == "Color3" then
            local r = math.floor(v.R * 255 + 0.5)
            local g = math.floor(v.G * 255 + 0.5)
            local b = math.floor(v.B * 255 + 0.5)
            item.value = string.format("#%02X%02X%02X", r, g, b)
            item.text = item.value
            item.rgb = { r, g, b }
        else
            local okv, txt = pcall(tostring, v)
            item.value = okv and txt or t
            item.text = item.value
        end
        out[#out + 1] = item
        seen[n] = true
    end
end
for _, n in ipairs({ "Name", "ClassName" }) do
    if not seen[n] then
        local okv, v = pcall(function() return inst[n] end)
        if okv then out[#out + 1] = { name = n, kind = typeof(v), value = v, text = tostring(v) } end
    end
end
return HS:JSONEncode({ name = inst.Name, class = inst.ClassName, full = inst:GetFullName(), props = out })
