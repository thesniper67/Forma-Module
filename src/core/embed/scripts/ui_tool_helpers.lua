
local function get_cam()
    local ok, cam = pcall(function() return workspace.CurrentCamera end)
    if ok then return cam end
    return nil
end
local function get_cf(o)
    if not o then return nil end
    local ok, cf = pcall(function() return o.CFrame end)
    if ok and typeof(cf) == "CFrame" then return cf end
    local ok2, piv = pcall(function() return o:GetPivot() end)
    if ok2 and typeof(piv) == "CFrame" then return piv end
    return nil
end
local function set_cf(o, cf)
    if not o or not cf then return end
    local ok = pcall(function() o.CFrame = cf end)
    if not ok then pcall(function() o:PivotTo(cf) end) end
end
local function make_state(o)
    local cam = get_cam()
    if not o or not cam then return { has_target = false } end
    local cf = get_cf(o)
    if not cf then return { has_target = false } end
    local pos = cf.Position
    local okp, sv, von = pcall(function() return cam:WorldToViewportPoint(pos) end)
    if not okp or not sv then return { has_target = false } end
    local cam_pos = cam.CFrame.Position
    local dist = (pos - cam_pos).Magnitude
    local world_len = math.clamp(dist * 0.16, 1.5, 18)
    local function proj(v)
        local ok, p = pcall(function() return cam:WorldToViewportPoint(v) end)
        if not ok or not p then return 0, 0 end
        return p.X, p.Y
    end
    local x1, y1 = proj(pos + Vector3.new(world_len, 0, 0))
    local x2, y2 = proj(pos + Vector3.new(0, world_len, 0))
    local x3, y3 = proj(pos + Vector3.new(0, 0, world_len))
    local ring_x = {}
    local ring_y = {}
    local ring_r = world_len * 1.05
    for a = 1, 3 do
        local u, v
        if a == 1 then
            u = Vector3.new(0, 1, 0)
            v = Vector3.new(0, 0, 1)
        elseif a == 2 then
            u = Vector3.new(1, 0, 0)
            v = Vector3.new(0, 0, 1)
        else
            u = Vector3.new(1, 0, 0)
            v = Vector3.new(0, 1, 0)
        end
        local rx = {}
        local ry = {}
        for i = 0, 15 do
            local ang = (i / 16.0) * 6.2831853
            local pt = pos + u * (math.cos(ang) * ring_r) + v * (math.sin(ang) * ring_r)
            local px, py = proj(pt)
            rx[#rx + 1] = px
            ry[#ry + 1] = py
        end
        ring_x[a] = rx
        ring_y[a] = ry
    end
    return {
        has_target = true,
        class_name = tostring(o.ClassName),
        sx = sv.X,
        sy = sv.Y,
        on = von and sv.Z > 0,
        x1 = x1, y1 = y1,
        x2 = x2, y2 = y2,
        x3 = x3, y3 = y3,
        ring_x = ring_x,
        ring_y = ring_y,
        world_len = world_len,
    }
end
