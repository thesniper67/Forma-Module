
local args = ...
if type(args.path) == "nil" then return { error = "path is required" } end
if type(args.name) ~= "string" or args.name == "" then return { error = "name is required" } end
if args.value == nil then return { error = "value is required" } end
local inst, err = resolve(args.path)
if not inst then return { error = err } end
local prop = args.name
local safe = {
    Name = true, Value = true, Text = true, Visible = true, Transparency = true, Reflectance = true,
    Color3 = true, Size = true, Position = true, CFrame = true, Orientation = true, Anchored = true,
    CanCollide = true, CanTouch = true, CanQuery = true, Massless = true, WalkSpeed = true,
    JumpPower = true, JumpHeight = true, Health = true, MaxHealth = true, Enabled = true,
    Image = true, ImageColor3 = true, BackgroundColor3 = true, TextColor3 = true, TextSize = true,
    ZIndex = true, LayoutOrder = true, LocalTransparencyModifier = true, Volume = true,
    PlaybackSpeed = true, TimePosition = true, Looped = true, Brightness = true, Range = true,
    Angle = true, Face = true, CanAutoRotate = true, RotVelocity = true, Velocity = true,
}
local sensitive = {
    Parent = true, Archivable = true, Locked = true, Disabled = true, RunContext = true,
    Source = true, HttpEnabled = true, Team = true, RespawnLocation = true, Character = true,
}
if not safe[prop] and not sensitive[prop] then
    return { error = "property '" .. prop .. "' is not in the write whitelist" }
end
if sensitive[prop] and args.confirm ~= true then
    return { error = "property '" .. prop .. "' is sensitive; pass confirm=true",
             requires_confirmation = true, property = prop }
end
local okPrev, previous = pcall(function() return inst[prop] end)
local decoded, value = pcall(decodeValue, args.value)
if not decoded then return { error = tostring(value), property = prop } end
local okSet, setErr = pcall(function() inst[prop] = value end)
if not okSet then
    return { error = tostring(setErr), full_name = inst:GetFullName(), class = inst.ClassName, property = prop }
end
local okNow, current = pcall(function() return inst[prop] end)
return {
    ok = true,
    full_name = inst:GetFullName(),
    class = inst.ClassName,
    property = prop,
    sensitive = sensitive[prop] == true,
    previous = okPrev and ser(previous) or nil,
    value = okNow and ser(current) or ser(value),
}
