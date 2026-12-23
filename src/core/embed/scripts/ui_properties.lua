
local inst = ...
local skip
if inst.ClassName == "DataModel" then
    -- Reading these on the client only spams the developer console.
    skip = {
        PrivateServerId = true,
        PrivateServerOwnerId = true,
        VIPServerId = true,
        VIPServerOwnerId = true,
    }
end
local props = getproperties(inst, skip)
if type(props) ~= "table" then return {} end

local function fmt_num(n)
    if type(n) ~= "number" then return tostring(n) end
    if n ~= n then return "0/0" end
    if n == math.huge then return "math.huge" end
    if n == -math.huge then return "-math.huge" end
    return string.format("%.14g", n)
end

local function fmt_tuple(...)
    local parts = table.pack(...)
    local out = {}
    for i = 1, parts.n do out[i] = fmt_num(parts[i]) end
    return table.concat(out, ", ")
end

local function fmt_hex(c)
    local function ch(x) return math.clamp(math.floor(x * 255 + 0.5), 0, 255) end
    return string.format("#%02X%02X%02X", ch(c.R), ch(c.G), ch(c.B))
end

local function serialize(v)
    local tv = typeof(v)
    if tv == "function" or tv == "thread" or tv == "RBXScriptSignal" or tv == "RBXScriptConnection" then
        return nil
    end
    if tv == "boolean" then return tostring(v), 3, v and 1 or 0, tostring(v) end
    if tv == "string" then
        local shown = v:gsub("\r", ""):gsub("\n.*", " ...")
        return string.format("%q", v), 2, 0, shown
    end
    if tv == "number" then return fmt_num(v), 1, 0, fmt_num(v) end
    if tv == "Vector3" then
        local t = "Vector3.new(" .. fmt_tuple(v.X, v.Y, v.Z) .. ")"
        return t, 1, 0, fmt_tuple(v.X, v.Y, v.Z)
    end
    if tv == "Vector2" then
        local t = "Vector2.new(" .. fmt_tuple(v.X, v.Y) .. ")"
        return t, 1, 0, fmt_tuple(v.X, v.Y)
    end
    if tv == "Vector3int16" then
        local t = "Vector3int16.new(" .. tostring(v.X) .. ", " .. tostring(v.Y) .. ", " .. tostring(v.Z) .. ")"
        return t, 1, 0, tostring(v.X) .. ", " .. tostring(v.Y) .. ", " .. tostring(v.Z)
    end
    if tv == "Vector2int16" then
        local t = "Vector2int16.new(" .. tostring(v.X) .. ", " .. tostring(v.Y) .. ")"
        return t, 1, 0, tostring(v.X) .. ", " .. tostring(v.Y)
    end
    if tv == "Color3" then
        local t = "Color3.new(" .. fmt_tuple(v.R, v.G, v.B) .. ")"
        return t, 1, 0, fmt_hex(v)
    end
    if tv == "BrickColor" then
        return "BrickColor.new(" .. string.format("%q", v.Name) .. ")", 1, 0, v.Name
    end
    if tv == "CFrame" then
        local x, y, z, r00, r01, r02, r10, r11, r12, r20, r21, r22 = v:GetComponents()
        return "CFrame.new(" .. fmt_num(x) .. ", " .. fmt_num(y) .. ", " .. fmt_num(z) .. ", " ..
            fmt_num(r00) .. ", " .. fmt_num(r01) .. ", " .. fmt_num(r02) .. ", " ..
            fmt_num(r10) .. ", " .. fmt_num(r11) .. ", " .. fmt_num(r12) .. ", " ..
            fmt_num(r20) .. ", " .. fmt_num(r21) .. ", " .. fmt_num(r22) .. ")", 1, 0,
            fmt_tuple(x, y, z)
    end
    if tv == "UDim" then
        local t = "UDim.new(" .. fmt_tuple(v.Scale, v.Offset) .. ")"
        return t, 1, 0, fmt_tuple(v.Scale, v.Offset)
    end
    if tv == "UDim2" then
        local t = "UDim2.new(" .. fmt_tuple(v.X.Scale, v.X.Offset, v.Y.Scale, v.Y.Offset) .. ")"
        return t, 1, 0, fmt_tuple(v.X.Scale, v.X.Offset, v.Y.Scale, v.Y.Offset)
    end
    if tv == "NumberRange" then
        local t = "NumberRange.new(" .. fmt_tuple(v.Min, v.Max) .. ")"
        return t, 1, 0, fmt_tuple(v.Min, v.Max)
    end
    if tv == "Rect" then
        local t = "Rect.new(" .. fmt_tuple(v.Min.X, v.Min.Y, v.Max.X, v.Max.Y) .. ")"
        return t, 1, 0, fmt_tuple(v.Min.X, v.Min.Y, v.Max.X, v.Max.Y)
    end
    if tv == "Ray" then
        return "Ray.new(" .. fmt_num(v.Origin.X) .. ", " .. fmt_num(v.Origin.Y) .. ", " .. fmt_num(v.Origin.Z) .. ", " ..
            fmt_num(v.Direction.X) .. ", " .. fmt_num(v.Direction.Y) .. ", " .. fmt_num(v.Direction.Z) .. ")", 1, 0,
            fmt_tuple(v.Origin.X, v.Origin.Y, v.Origin.Z) .. " -> " ..
            fmt_tuple(v.Direction.X, v.Direction.Y, v.Direction.Z)
    end
    if tv == "EnumItem" then
        local enum_type = tostring(v.EnumType):gsub("^Enum%.", "")
        return "Enum." .. enum_type .. "." .. tostring(v.Name), 1, 0, tostring(v.Name)
    end
    if tv == "Font" then
        local weight = tostring(v.Weight):gsub("^Enum%.FontWeight%.", "")
        local style = tostring(v.Style):gsub("^Enum%.FontStyle%.", "")
        local t = "Font.new(" .. string.format("%q", tostring(v.Family)) .. ", Enum.FontWeight." .. weight ..
            ", Enum.FontStyle." .. style .. ")"
        return t, 1, 0, tostring(v.Family)
    end
    if tv == "Instance" then
        local ok, path = pcall(function() return v:GetFullName() end)
        if ok and type(path) == "string" then return path, 0, 0, path end
        return tostring(v), 0, 0, tostring(v)
    end
    local ok, text = pcall(tostring, v)
    if ok and type(text) == "string" then return text, 0, 0, text end
    return nil
end

local out = {}
for name, value in pairs(props) do
    local ignored = inst.ClassName == "DataModel" and
        (name == "PrivateServerId" or name == "PrivateServerOwnerId" or name == "VIPServerId" or
         name == "VIPServerOwnerId")
    if not ignored then
        local ok, text, kind, bval, disp = pcall(serialize, value)
        if ok and type(text) == "string" then
            out[#out + 1] = { tostring(name), text, kind or 0, bval or 0, disp or text }
        end
    end
end
table.sort(out, function(a, b)
    local a_edit, b_edit = a[3] ~= 0, b[3] ~= 0
    if a_edit ~= b_edit then return a_edit end
    return a[1] < b[1]
end)
return out
