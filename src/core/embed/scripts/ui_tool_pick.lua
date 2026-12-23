
local mx, my, state = ...
local cam = get_cam()
if not cam then return nil, { picked = false } end
local ok, ray = pcall(function() return cam:ViewportPointToRay(mx, my) end)
if not ok or not ray then return nil, { picked = false } end
local found = nil
pcall(function()
    local params = RaycastParams.new()
    params.FilterType = Enum.RaycastFilterType.Exclude
    params.FilterDescendantsInstances = {}
    local res = workspace:Raycast(ray.Origin, ray.Direction * 5000, params)
    if res then found = res.Instance end
end)
if not found then
    pcall(function()
        local part = workspace:FindPartOnRay(Ray.new(ray.Origin, ray.Direction * 5000))
        if part then found = part end
    end)
end
if not found then return nil, { picked = false } end
local st = make_state(found)
st.picked = true
st.has_target = true
st.full_name = tostring(found:GetFullName())
st.class_name = tostring(found.ClassName)
st.instance_id = 0
if type(state) == "table" and type(state.ids) == "table" then
    local id = state.ids[found]
    if type(id) == "number" then st.instance_id = id end
end
return found, st
