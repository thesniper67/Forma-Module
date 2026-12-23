
local genv = (getgenv and getgenv()) or _G
local HttpService = game:GetService("HttpService")

local function ensureConsole()
    if genv.__mcp_console then return genv.__mcp_console end
    local c = { seq = 0, items = {} }
    genv.__mcp_console = c
    local function add(msg, ty)
        c.seq += 1
        local name = string.gsub(tostring(ty), "Enum%.MessageType%.", "")
        c.items[#c.items + 1] = { seq = c.seq, type = name, text = tostring(msg) }
        if #c.items > 1000 then table.remove(c.items, 1) end
    end
    pcall(function()
        local LogService = game:GetService("LogService")
        for _, e in ipairs(LogService:GetLogHistory()) do add(e.message, e.messageType) end
        LogService.MessageOut:Connect(function(msg, ty) add(msg, ty) end)
    end)
    return c
end
ensureConsole()

local function resolve(p)
    if p == nil then return game end
    local parts
    if type(p) == "table" then
        parts = {}
        for i, v in ipairs(p) do parts[i] = tostring(v) end
    else
        parts = {}
        for seg in string.gmatch(tostring(p), "[^%.]+") do parts[#parts + 1] = seg end
    end
    if parts[1] == "game" then table.remove(parts, 1) end
    local cur = game
    for i, name in ipairs(parts) do
        local nxt = cur:FindFirstChild(name)
        if not nxt and cur == game then
            local ok, svc = pcall(game.GetService, game, name)
            if ok then nxt = svc end
        end
        if not nxt then return nil, "not found: " .. table.concat(parts, ".", 1, i) end
        cur = nxt
    end
    return cur
end

local function ser(v)
    local t = typeof(v)
    if t == "string" or t == "boolean" then return v end
    if t == "number" then
        if v ~= v or v == math.huge or v == -math.huge then return tostring(v) end
        return v
    end
    if t == "nil" then return "nil" end
    if t == "Instance" then return { type = "Instance", value = v:GetFullName(), class = v.ClassName } end
    return { type = t, value = tostring(v) }
end

local function pathOf(inst)
    local p, c = {}, inst
    while c and c ~= game do
        table.insert(p, 1, c.Name)
        c = c.Parent
    end
    return p
end

local function decodeValue(v)
    if type(v) ~= "table" then return v end
    local kind = v.__type or v.type
    if kind == "Vector3" then
        local x, y, z = v.x, v.y, v.z
        if type(v.value) == "table" then x, y, z = v.value[1], v.value[2], v.value[3] end
        return Vector3.new(tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0)
    elseif kind == "Vector2" then
        local x, y = v.x, v.y
        if type(v.value) == "table" then x, y = v.value[1], v.value[2] end
        return Vector2.new(tonumber(x) or 0, tonumber(y) or 0)
    elseif kind == "CFrame" then
        local p = v.position or v.value or { 0, 0, 0 }
        local c = CFrame.new(tonumber(p[1]) or 0, tonumber(p[2]) or 0, tonumber(p[3]) or 0)
        local o = v.orientation or v.rotation
        if type(o) == "table" then
            c = c * CFrame.Angles(math.rad(tonumber(o[1]) or 0), math.rad(tonumber(o[2]) or 0),
                                  math.rad(tonumber(o[3]) or 0))
        end
        return c
    elseif kind == "Color3" then
        if type(v.rgb) == "table" then
            return Color3.fromRGB(tonumber(v.rgb[1]) or 0, tonumber(v.rgb[2]) or 0, tonumber(v.rgb[3]) or 0)
        end
        local c = v.value or { 0, 0, 0 }
        local r, g, b = v.r, v.g, v.b
        if type(c) == "table" then r, g, b = c[1], c[2], c[3] end
        return Color3.new(tonumber(r) or 0, tonumber(g) or 0, tonumber(b) or 0)
    elseif kind == "BrickColor" then
        return BrickColor.new(v.name or v.value or "Medium stone grey")
    elseif kind == "UDim" then
        local s, o = v.scale, v.offset
        if type(v.value) == "table" then s, o = v.value[1], v.value[2] end
        return UDim.new(tonumber(s) or 0, tonumber(o) or 0)
    elseif kind == "UDim2" then
        local x, y = v.x, v.y
        if type(v.value) == "table" then x, y = v.value[1], v.value[2] end
        local function pair(t)
            if type(t) == "table" then return tonumber(t[1] or t.scale) or 0, tonumber(t[2] or t.offset) or 0 end
            return 0, 0
        end
        local x1, x2 = pair(x)
        local y1, y2 = pair(y)
        return UDim2.new(x1, x2, y1, y2)
    elseif kind == "NumberRange" then
        local lo, hi = v.min, v.max
        if type(v.value) == "table" then lo, hi = v.value[1], v.value[2] end
        return NumberRange.new(tonumber(lo) or 0, tonumber(hi) or lo or 0)
    elseif kind == "Enum" then
        local e = Enum[v.enum or v.enum_name or ""]
        if not e then error("unknown Enum: " .. tostring(v.enum or v.enum_name)) end
        local item = e[v.item or v.name or v.value or ""]
        if not item then error("unknown Enum item: " .. tostring(v.item or v.name or v.value)) end
        return item
    end
    return v
end
