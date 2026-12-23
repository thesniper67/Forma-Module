local players = game:GetService("Players")
local out = {}
for _, p in ipairs(players:GetPlayers()) do
    local char = p.Character
    local hum = char and char:FindFirstChildOfClass("Humanoid")
    local hrp = char and char:FindFirstChild("HumanoidRootPart")
    out[#out + 1] = {
        name = p.Name,
        display_name = p.DisplayName,
        user_id = p.UserId,
        team = p.Team and p.Team.Name or nil,
        health = hum and hum.Health or nil,
        max_health = hum and hum.MaxHealth or nil,
        position = hrp and { hrp.Position.X, hrp.Position.Y, hrp.Position.Z } or nil,
        is_local = p == players.LocalPlayer,
    }
end
return { count = #out, players = out }
